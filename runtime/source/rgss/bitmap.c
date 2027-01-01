/* Bitmap: CPU pixel buffer + GPU texture tiles. */
#ifdef HAVE_MRUBY

#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "heap.h"
#include "pagealloc.h"
#include "worker.h"
#include "rgss/bitmap.h"
#include "rgss/blit.h"
#include "rgss/files.h"
#include "rgss/graphics.h"
#include "rgss/png.h"
#include "rgss/bigpic.h"

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STB_IMAGE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma GCC diagnostic pop

struct RClass* rgss_bitmap_class;

/* ---------------------------------------------------------------- deferred texture deletion
 * A texture freed during Ruby code may still be read by the GPU for the frame in flight,
 * so deletion waits until the next frame has started (graphics.c calls bitmap_free_pending). */

static C3D_Tex* pending;
static int pending_count, pending_cap;

/* Counts frames: bitmap_free_pending runs once per frame, right after the GPU has finished the
 * previous one, so a texture not drawn in the current frame can be deleted at once. */
static unsigned draw_frame = 1;

static void defer_tex_delete(C3D_Tex* tex)
{
	if (pending_count == pending_cap)
	{
		int cap = pending_cap ? pending_cap * 2 : 64;
		C3D_Tex* p = realloc(pending, cap * sizeof(C3D_Tex));
		if (!p)
		{
			/* No room to queue it: delete it now (at worst one frame shows a stale texel, not a crash). */
			log_printf("Warning: couldn't queue a texture deletion; deleting it now\n");
			worker_wait();
			C3D_TexDelete(tex);
			return;
		}
		pending = p;
		pending_cap = cap;
	}
	pending[pending_count++] = *tex;
}

void bitmap_free_pending(void)
{
	for (int i = 0; i < pending_count; i++) C3D_TexDelete(&pending[i]);
	pending_count = 0;
	draw_frame++;
}

/* ---------------------------------------------------------------- lifetime */

static int live_count;
static size_t live_bytes;
static int packed_count;
static size_t packed_bytes;
static int big_count;
static size_t big_bytes;
static uint32_t big_square[BITMAP_TILE * BITMAP_TILE];   /* where a big picture's square is unpacked to be used */
_Static_assert(BITMAP_TILE == BIGPIC_TILE, "a big picture's squares are its texture tiles");

/* One line on where memory has gone, for out-of-memory errors. */
const char* bitmap_mem_report(void)
{
	static char buf[512];
	struct mallinfo mi = mallinfo();
	snprintf(buf, sizeof(buf), "heap used %u KB of %u KB arena, pages %u KB (peak %u KB), linear free %lu KB, %d bitmaps holding %u KB, %d packed in %u KB, %d big in %u KB; system free %lu KB, heap up to %08lx, lowest page %08lx, %lu maps refused (first: %lu KB at %08lx, 0x%08lX)",
		(unsigned)(mi.uordblks / 1024), (unsigned)(mi.arena / 1024),
		(unsigned)(pagealloc_mapped() / 1024), (unsigned)(pagealloc_peak() / 1024),
		(unsigned long)(linearSpaceFree() / 1024), live_count, (unsigned)(live_bytes / 1024),
		packed_count, (unsigned)(packed_bytes / 1024), big_count, (unsigned)(big_bytes / 1024), (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024),
		(unsigned long)heap_top(), (unsigned long)pagealloc_lowest(), (unsigned long)heap_refused.count,
		(unsigned long)(heap_refused.size / 1024), (unsigned long)heap_refused.start, (unsigned long)heap_refused.rc);
	return buf;
}

/* ---------------------------------------------------------------- eviction
 * mruby's GC doesn't see bitmap memory, and the game's caches keep most bitmaps alive anyway,
 * so when the heap runs short we drop the CPU pixels of bitmaps that are unchanged since they
 * were loaded from a file and reload them on demand. Bitmaps whose GPU tiles are all current
 * go first: they can still be drawn without their pixels. */

static Bitmap* all_bitmaps;
static int evicted_count;

static void list_add(Bitmap* b)
{
	b->prev = NULL;
	b->next = all_bitmaps;
	if (all_bitmaps) all_bitmaps->prev = b;
	all_bitmaps = b;
}

static void list_remove(Bitmap* b)
{
	if (b->prev) b->prev->next = b->next;
	else if (all_bitmaps == b) all_bitmaps = b->next;
	if (b->next) b->next->prev = b->prev;
	b->prev = b->next = NULL;
}

static void drop_px(Bitmap* b)
{
	if (!b->px) return;
	free(b->px);
	b->px = NULL;
	live_count--;
	live_bytes -= (size_t)b->width * b->height * 4;
}

/* Whether a tile lies outside the part of the bitmap that has anything in it. */
static bool tile_blank(const Bitmap* b, const BitmapTile* t)
{
	if (b->big && !bigpic_has(b->big, (int)(t - b->tiles))) return true;
	return t->x >= b->ink_x1 || t->y >= b->ink_y1 || t->x + t->w <= b->ink_x0 || t->y + t->h <= b->ink_y0;
}

/* Whether every tile that has ever been drawn has a current texture (tiles never drawn don't
 * need one, so dropping the pixels costs nothing until they are). */
static bool gpu_current(const Bitmap* b)
{
	for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
	{
		const BitmapTile* t = &b->tiles[i];
		if (tile_blank(b, t)) continue;
		if (t->created ? t->dirty : t->last_draw != 0) return false;
	}
	return true;
}

static unsigned use_tick;
static int reload_count, unpack_count;

/* The evictable bitmap whose pixels were needed longest ago, or NULL. Level 0 takes only bitmaps
 * whose textures are all current and that weren't drawn lately (if their textures get evicted,
 * redrawing them would mean decoding the file again), level 1 also on-screen ones with current
 * textures and off-screen ones without, level 2 any. */
static Bitmap* oldest_evictable(int level)
{
	Bitmap* best = NULL;
	for (Bitmap* b = all_bitmaps; b; b = b->next)
	{
		if (!b->px || !b->src) continue;
		/* As in oldest_packable: an operation may be holding the two most recently used bitmaps' pixels. */
		if (b->last_use + 2 > use_tick) continue;
		bool current = gpu_current(b);
		if (level == 0 && (!current || b->last_draw + 30 > draw_frame)) continue;
		/* On screen and still needing its pixels for an upload: dropping them would mean a reload every frame. */
		if (level == 1 && !current && b->last_draw + 2 > draw_frame) continue;
		if (!best || b->last_use < best->last_use) best = b;
	}
	return best;
}

/* ---- packing: bitmaps drawn at runtime have no file to reload from, but most of their pixels are
 * transparent or flat, so their pixels are kept run-length encoded instead. So are those of pictures from a
 * file that pack well: unpacking is far quicker than reading the file again (LonaRPG puts each character
 * together from 6-10 sheets of 1.5 MB, which pack about 27 to 1), and a packed
 * picture can be drawn onto another as it is, passing over the transparent runs (blit.c). */

/* Moves a packed copy to where the allocator would put it now (the smallest gap that holds it, high up); if
 * only_up, only to a higher address. Small copies live in the heap and stay. Returns whether it moved. */
static bool move_packed(Bitmap* b, bool only_up)
{
	if (b->packed_size < 128 * 1024) return false;
	uint32_t* p = malloc(b->packed_size);
	if (!p) return false;
	if (only_up && (uintptr_t)p < (uintptr_t)b->packed) { free(p); return false; }
	memcpy(p, b->packed, b->packed_size);
	free(b->packed);
	b->packed = p;
	return true;
}

/* Gathers the packed copies at the top, so the free addresses below join up. Nothing may be holding a pointer
 * to one, which holds wherever memory is allocated: composite() fetches its own last. */
static int gather_packed(void)
{
	int moved = 0;
	for (int pass = 0, before = -1; pass < 8 && moved != before; pass++)
	{
		before = moved;
		for (Bitmap* b = all_bitmaps; b; b = b->next)
			if (b->packed && move_packed(b, true)) moved++;
	}
	return moved;
}

/* Packs b's pixels if that saves enough (more is asked of pictures that could be read from their file instead).
 * Returns the bytes freed. */
static size_t pack_bitmap(Bitmap* b)
{
	size_t n = (size_t)b->width * b->height;
	size_t words = pack_px((const uint32_t*)b->px, n, NULL);
	if (words * 4 > n * 4 / (b->src ? 5 : 2)) { b->no_pack = true; return 0; }
	/* In its own buffer: this runs when there's no memory to be had. Then that shrinks; if the rest won't move to a
	 * smaller block, the pages after the first 128 KB still go (pagealloc.c shrinks big blocks where they are).
	 * That makes room to move the copy into a gap of its size: left where it is, it would split the free addresses,
	 * and dozens of those leave no room for a big picture. */
	uint32_t* p = (uint32_t*)b->px;
	b->px = NULL;
	live_count--;
	live_bytes -= n * 4;
	pack_px_in_place(p, n);
	uint32_t* q = realloc(p, words * 4);
	if (!q && words * 4 < 128 * 1024 && n * 4 > 128 * 1024) q = realloc(p, 128 * 1024);
	b->packed = q ? q : p;
	b->packed_size = words * 4;
	move_packed(b, false);
	packed_count++;
	packed_bytes += words * 4;
	return n * 4 - words * 4;
}

static void unpack_done(Bitmap* b)
{
	packed_count--;
	packed_bytes -= b->packed_size;
	free(b->packed);
	b->packed = NULL;
	b->packed_size = 0;
}

static void* px_alloc(mrb_state* mrb, size_t bytes, bool zero);

static void drop_big(Bitmap* b)
{
	if (!b->big) return;
	big_count--;
	big_bytes -= bigpic_bytes(b->big);
	bigpic_free(b->big);
	b->big = NULL;
}

/* Gives up the pixels of a bitmap that has a file, keeping a packed copy if it's small. Returns the bytes freed. */
static size_t evict_px(Bitmap* b)
{
	size_t bytes = (size_t)b->width * b->height * 4;
	if (!b->packed && !b->no_pack && !b->big && bytes >= 64 * 1024)
	{
		size_t freed = pack_bitmap(b);
		if (freed) return freed;
	}
	drop_px(b);
	return bytes;
}

/* Deletes packed copies of pictures that have a file, the ones used longest ago first. */
static size_t drop_packed(size_t need)
{
	size_t freed = 0;
	while (!need || freed < need)
	{
		Bitmap* best = NULL;
		for (Bitmap* b = all_bitmaps; b; b = b->next)
			if (b->packed && b->src && b->last_use + 2 <= use_tick && (!best || b->last_use < best->last_use)) best = b;
		if (!best) break;
		freed += best->packed_size;
		unpack_done(best);
	}
	return freed;
}

/* The packable bitmap used longest ago, or NULL. The two most recently used are left alone: an
 * operation may be holding their pixels while it allocates (blt's destination while it loads the
 * source, blur's source while it allocates the result). */
static Bitmap* oldest_packable(void)
{
	Bitmap* best = NULL;
	for (Bitmap* b = all_bitmaps; b; b = b->next)
	{
		if (!b->px || b->src || b->packed || b->no_pack) continue;
		if (b->last_use + 2 > use_tick) continue;
		if (b->last_draw + 2 > draw_frame && !gpu_current(b)) continue;
		if ((size_t)b->width * b->height < 4096) continue;
		if (!best || b->last_use < best->last_use) best = b;
	}
	return best;
}

bool bitmap_reclaim(size_t need)
{
	size_t freed = 0;
	int n = 0, packed = 0;
	for (int pass = 0; pass < 2; pass++)
		for (Bitmap* b; (b = oldest_evictable(pass)); )
		{
			freed += evict_px(b);
			n++;
			if (need && freed >= need + need / 2) goto done;
		}
	for (Bitmap* b; (b = oldest_packable()); )
	{
		size_t f = pack_bitmap(b);
		if (!f) continue;   /* it's marked no_pack now */
		freed += f;
		packed++;
		if (need && freed >= need + need / 2) goto done;
	}
	if ((freed += drop_packed(need ? need + need / 2 - freed : 0)) && need && freed >= need + need / 2) goto done;
	/* Last resort: on-screen bitmaps too (they'll be reloaded when next drawn). */
	for (Bitmap* b; (b = oldest_evictable(2)); )
	{
		freed += evict_px(b);
		n++;
		if (need && freed >= need + need / 2) goto done;
	}
done:
	if (n || packed)
	{
		evicted_count += n;
		static int told;
		if (told++ < 300 || told % 100 == 0)
			log_printf("Evicted %d bitmaps' pixels, packed %d (%u KB; so far %d evicted, %d unpacked again, %d read again): %s\n", n, packed,
				(unsigned)(freed / 1024), evicted_count, unpack_count, reload_count, bitmap_mem_report());
	}
	/* Enough memory may still be in pieces too small for `need`. */
	int moved = 0;
	if (!need || !pagealloc_free_run(OS_HEAP_AREA_BEGIN, need + 4096))
	{
		moved = gather_packed();
		static int said;
		if (moved && said++ < 50)
			log_printf("Gathered packed pictures (%d moves); room for %u KB in one piece: %s\n", moved, (unsigned)(need / 1024),
				need && pagealloc_free_run(OS_HEAP_AREA_BEGIN, need + 4096) ? "yes" : need ? "no" : "not asked");
	}
	return freed > 0 || moved > 0;
}

/* Whether a failed stbi_load may have run out of memory. Some of stb's allocation failures (inside
 * its zlib and PNG decoders) return without setting a reason, so no reason counts as one too. */
static bool image_maybe_oom(void)
{
	const char* r = stbi_failure_reason();
	return !r || strcmp(r, "outofmem") == 0;
}

/* Clears stb's failure reason so a later failure isn't blamed on an old one. */
static void image_clear_reason(void) { stbi__g_failure_reason = NULL; }

/* Whether stb_image has room to decode a w x h picture: it holds the unpacked rows and the result at once. */
static bool room_to_decode(int w, int h)
{
	size_t bytes = (size_t)w * h * 4;
	void *p = malloc(bytes), *q = p ? malloc(bytes + bytes / 4) : NULL;
	free(q);
	free(p);
	return q != NULL;
}

/* PNGs that are big, or when memory is short, through png.c, which needs half the memory and, having reserved it
 * first, doesn't fail half way; the rest through stb_image, which is faster. */
static uint8_t* decode_image(const char* path, int* w, int* h)
{
	int n, oom;
	image_clear_reason();
	if (!png_size(path, w, h)) *w = *h = 0;
	if (*w && ((long long)*w * *h >= 1000000 || !room_to_decode(*w, *h)))
	{
		uint8_t* px = png_load(path, w, h, &oom);
		if (px) return px;
		if (oom) { stbi__g_failure_reason = "outofmem"; return NULL; }
	}
	return stbi_load(path, w, h, &n, 4);
}

/* decode_image, making room by eviction if the heap is short. */
static uint8_t* load_image(const char* path, int* w, int* h)
{
	uint8_t* px = decode_image(path, w, h);
	if (!px && image_maybe_oom())
	{
		/* bitmap_reclaim frees half as much again. A JPEG or BMP's size isn't known. */
		int pw, ph;
		bitmap_reclaim(png_size(path, &pw, &ph) ? (size_t)pw * ph * 4 + 256 * 1024 : 4u << 20);
		px = decode_image(path, w, h);
		if (!px && image_maybe_oom() && bitmap_reclaim(0))
			px = decode_image(path, w, h);
	}
	/* One bad read shouldn't end the game. Azahar sometimes loses half of a file's position (see
	 * File#read in io.c); holding the file open makes the next open use another record. */
	if (!px && !image_maybe_oom())
	{
		const char* why = stbi_failure_reason();
		FILE* hold = fopen(path, "rb");
		px = decode_image(path, w, h);
		if (hold) fclose(hold);
		log_printf("Couldn't read %s (%s); tried again: %s\n", path, why, px ? "worked" : "failed too");
	}
	return px;
}

/* Brings back evicted pixels. False if the file can't be read now. */
static bool restore_px(Bitmap* b)
{
	b->last_use = ++use_tick;
	if (b->px) return true;
	if (b->big)   /* rare: what draws from a big picture takes single squares */
	{
		size_t bytes = (size_t)b->width * b->height * 4;
		uint8_t* px = px_alloc(NULL, bytes, false);
		if (!px) return false;
		for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
			bigpic_unpack(b->big, i, px + ((size_t)b->tiles[i].y * b->width + b->tiles[i].x) * 4, b->width);
		unpack_count++;
		b->px = px;
		live_count++;
		live_bytes += bytes;
		return true;
	}
	if (b->packed)
	{
		size_t bytes = (size_t)b->width * b->height * 4;
		uint8_t* px = px_alloc(NULL, bytes, false);
		if (!px) return false;
		unpack_px(b->packed, (uint32_t*)px, (size_t)b->width * b->height);
		/* A picture from a file doesn't change, so its packed copy stays good for the next time. */
		if (!b->src) unpack_done(b);
		unpack_count++;
		b->px = px;
		live_count++;
		live_bytes += bytes;
		return true;
	}
	if (!b->src) return false;
	int w, h;
	uint8_t* px = load_image(b->src, &w, &h);
	if (!px) return false;
	if (++reload_count <= 200) log_printf("Reloaded %s (%dx%d)\n", b->src, w, h);
	if (w != b->width || h != b->height) { free(px); return false; }
	b->px = px;
	live_count++;
	live_bytes += (size_t)w * h * 4;
	return true;
}

uint8_t* bitmap_pixels(mrb_state* mrb, Bitmap* b)
{
	if (!restore_px(b))
		mrb_raisef(mrb, E_RUNTIME_ERROR, "Couldn't reload image %s (%s; %s)", b->src ? b->src : "?", stbi_failure_reason(), bitmap_mem_report());
	return b->px;
}

uint8_t* bitmap_pixels_w(mrb_state* mrb, Bitmap* b)
{
	uint8_t* px = bitmap_pixels(mrb, b);
	free(b->src);
	b->src = NULL;
	if (b->packed) unpack_done(b);
	drop_big(b);
	b->no_pack = false;
	return px;
}

/* Allocation for pixel buffers: on failure, evict and then collect garbage before giving up. */
static void* px_alloc(mrb_state* mrb, size_t bytes, bool zero)
{
	void* p = zero ? calloc(bytes, 1) : malloc(bytes);
	if (!p && bitmap_reclaim(bytes)) p = zero ? calloc(bytes, 1) : malloc(bytes);
	if (!p && mrb) { mrb_full_gc(mrb); p = zero ? calloc(bytes, 1) : malloc(bytes); }
	if (!p && bitmap_reclaim(0)) p = zero ? calloc(bytes, 1) : malloc(bytes);
	return p;
}

/* mruby allocates through this (it replaces the one in libmruby): evict before mruby gives up. */
void* mrb_basic_alloc_func(void* p, size_t size)
{
	if (size == 0) { free(p); return NULL; }
	void* r = realloc(p, size);
	if (!r && bitmap_reclaim(size)) r = realloc(p, size);
	if (!r && bitmap_reclaim(0)) r = realloc(p, size);
	if (!r)   /* mruby collects garbage and tries again, so one line isn't fatal by itself */
	{
		static int logged;
		if (logged++ < 20) log_printf("Allocation of %u bytes failed: %s\n", (unsigned)size, bitmap_mem_report());
	}
	return r;
}

static void release(Bitmap* b)
{
	drop_px(b);
	if (b->packed) unpack_done(b);
	drop_big(b);
	free(b->src);
	b->src = NULL;
	list_remove(b);
	for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
		if (b->tiles[i].created) defer_tex_delete(&b->tiles[i].tex);
	if (b->last_draw == draw_frame) worker_wait();   /* the list being drawn points at the textures */
	free(b->tiles);
	b->tiles = NULL;
	b->tiles_x = b->tiles_y = 0;
}

static void bitmap_free(mrb_state* mrb, void* p)
{
	if (!p) return;
	release(p);
	free(p);
}

const mrb_data_type rgss_bitmap_type = { "Bitmap", bitmap_free };

static void setup_tiles(Bitmap* b)
{
	b->tiles_x = (b->width + BITMAP_TILE - 1) / BITMAP_TILE;
	b->tiles_y = (b->height + BITMAP_TILE - 1) / BITMAP_TILE;
	b->tiles = calloc(b->tiles_x * b->tiles_y, sizeof(BitmapTile));
	for (int ty = 0; ty < b->tiles_y; ty++)
		for (int tx = 0; tx < b->tiles_x; tx++)
		{
			BitmapTile* t = &b->tiles[ty * b->tiles_x + tx];
			t->x = tx * BITMAP_TILE;
			t->y = ty * BITMAP_TILE;
			t->w = b->width - t->x < BITMAP_TILE ? b->width - t->x : BITMAP_TILE;
			t->h = b->height - t->y < BITMAP_TILE ? b->height - t->y : BITMAP_TILE;
			t->dirty = true;
			t->dx1 = (short)t->w;
			t->dy1 = (short)t->h;
		}
}

/* Pictures of this many pixels (6 MB unpacked) and more are kept as compressed squares. */
#define BIG_PIXELS 1500000

static void* big_alloc(size_t bytes) { return px_alloc(NULL, bytes, false); }

/* A bitmap of a big PNG, or NULL if it isn't one or can't be read this way (*oom: for lack of memory). */
static Bitmap* bitmap_create_big(const char* path, int* oom)
{
	int w, h;
	*oom = 0;
	if (!png_size(path, &w, &h) || (long long)w * h < BIG_PIXELS) return NULL;
	u64 t = osGetTime();
	struct BigPic* big = bigpic_load(path, &w, &h, oom, big_alloc);
	if (!big) return NULL;
	Bitmap* b = calloc(1, sizeof(Bitmap));
	if (!b) { bigpic_free(big); *oom = 1; return NULL; }
	b->width = b->ink_x1 = w;
	b->height = b->ink_y1 = h;
	b->big = big;
	big_count++;
	big_bytes += bigpic_bytes(big);
	setup_tiles(b);
	list_add(b);
	b->last_use = ++use_tick;
	log_printf("Big picture %s: %dx%d, %u KB instead of %u, %u ms\n", path, w, h, (unsigned)(bigpic_bytes(big) / 1024),
		(unsigned)((size_t)w * h / 256), (unsigned)(osGetTime() - t));
	return b;
}

/* Takes ownership of px (malloc'd RGBA). */
static Bitmap* bitmap_create(mrb_state* mrb, int w, int h, uint8_t* px)
{
	Bitmap* b = calloc(1, sizeof(Bitmap));
	if (!b) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory");
	b->width = w;
	b->height = h;
	b->px = px ? px : px_alloc(mrb, (size_t)w * h * 4, true);
	if (!b->px) { free(b); mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory for a %dx%d bitmap (%s)", w, h, bitmap_mem_report()); }
	if (px) { b->ink_x1 = w; b->ink_y1 = h; }
	live_count++;
	live_bytes += (size_t)w * h * 4;
	setup_tiles(b);
	list_add(b);
	b->last_use = ++use_tick;
	return b;
}

Bitmap* bitmap_get(mrb_state* mrb, mrb_value v)
{
	Bitmap* b = DATA_GET_PTR(mrb, v, &rgss_bitmap_type, Bitmap);
	if (!b || b->disposed) mrb_raise(mrb, rgss_error_class, "disposed bitmap");
	return b;
}

Bitmap* bitmap_get_drawable(mrb_state* mrb, mrb_value v)
{
	if (mrb_nil_p(v)) return NULL;
	Bitmap* b = DATA_CHECK_GET_PTR(mrb, v, &rgss_bitmap_type, Bitmap);
	return b && !b->disposed ? b : NULL;
}

mrb_value bitmap_new(mrb_state* mrb, int w, int h)
{
	Bitmap* b = bitmap_create(mrb, w, h, NULL);
	return mrb_obj_value(mrb_data_object_alloc(mrb, rgss_bitmap_class, b, &rgss_bitmap_type));
}

/* ---------------------------------------------------------------- GPU upload */

static int pow2(int v)
{
	int p = 8;
	while (p < v) p <<= 1;
	return p;
}

/* Notes a changed part of a tile, in tile coordinates. */
static void tile_changed(BitmapTile* t, int x0, int y0, int x1, int y1)
{
	if (!t->dirty) { t->dx0 = (short)x0; t->dy0 = (short)y0; t->dx1 = (short)x1; t->dy1 = (short)y1; }
	else
	{
		if (x0 < t->dx0) t->dx0 = (short)x0;
		if (y0 < t->dy0) t->dy0 = (short)y0;
		if (x1 > t->dx1) t->dx1 = (short)x1;
		if (y1 > t->dy1) t->dy1 = (short)y1;
	}
	t->dirty = true;
}

static bool gpu_evict(size_t need);

bool bitmap_free_linear(size_t need)
{
	if (gpu_evict(need)) return true;
	size_t all = 0, drawn = 0;
	int n = 0;
	for (Bitmap* b = all_bitmaps; b; b = b->next)
		for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
			if (b->tiles[i].created)
			{
				all += b->tiles[i].tex.size;
				n++;
				if (b->tiles[i].last_draw == draw_frame) drawn += b->tiles[i].tex.size;
			}
	log_printf("Linear memory: %lu KB free; %d textures hold %u KB, %u KB of them drawn in the last frame\n",
		(unsigned long)(linearSpaceFree() / 1024), n, (unsigned)(all / 1024), (unsigned)(drawn / 1024));
	return false;
}

/* Out of linear memory: delete tile textures not drawn this frame, least recently drawn first,
 * `need` bytes' worth plus some slack (which keeps it from running again for every tile). What is
 * free may be in pieces too small for the allocation, so it counts what it deletes, not what is
 * free: the caller tries again, and calls again while this returns true. Tiles whose bitmap still has its pixels go a little sooner: bringing those back is a
 * swizzle, not a file decode. The GPU has finished every earlier frame (frames begin with
 * SYNCDRAW), so they can go at once. They're re-uploaded if drawn again. */
static bool gpu_evict(size_t need)
{
	int n = 0;
	size_t want = need + 512 * 1024, freed = 0;
	while (freed < want)
	{
		BitmapTile* best = NULL;
		long best_key = 0;
		for (Bitmap* b = all_bitmaps; b; b = b->next)
		{
			if (!b->tiles) continue;
			long penalty = b->px || b->packed || b->big ? 0 : 30;
			for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
			{
				BitmapTile* t = &b->tiles[i];
				if (!t->created || t->last_draw == draw_frame) continue;
				long key = (long)t->last_draw + penalty;
				if (!best || key < best_key) { best = t; best_key = key; }
			}
		}
		if (!best) break;
		freed += best->tex.size;
		C3D_TexDelete(&best->tex);
		best->created = false;
		tile_changed(best, 0, 0, best->w, best->h);
		n++;
	}
	if (n) log_printf("Freed %d off-screen tile textures, %u KB (linear free %lu KB)\n",
		n, (unsigned)(freed / 1024), (unsigned long)(linearSpaceFree() / 1024));
	return n > 0;
}

/* The smallest texture format that shows the tile's pixels unchanged: RGB565 when it's fully
 * opaque (and has no padding, which must stay transparent), RGBA5551 when every pixel is fully
 * opaque or fully transparent, RGBA8 otherwise. Colours lose their low bits in the 16-bit
 * formats, which the 3DS screens' own depth hides. */
static GPU_TEXCOLOR tile_format(const uint8_t* px, int stride, const BitmapTile* t, int x0, int y0, int x1, int y1)
{
	bool opaque = true;
	for (int y = y0; y < y1; y++)
	{
		const uint8_t* row = px + (size_t)y * stride * 4 + 3;
		for (int x = x0; x < x1; x++)
		{
			uint8_t a = row[x * 4];
			if (a == 255) continue;
			if (a != 0) return GPU_RGBA8;
			opaque = false;
		}
	}
	if (opaque && t->w == pow2(t->w) && t->h == pow2(t->h)) return GPU_RGB565;
	return GPU_RGBA5551;
}

static size_t tex_bytes(int w, int h, GPU_TEXCOLOR fmt)
{
	return (size_t)pow2(w) * pow2(h) * (fmt == GPU_RGBA8 ? 4 : 2);
}

/* px: the tile's first pixel; its rows are stride pixels apart. */
typedef struct { const uint8_t* px; int stride; BitmapTile* t; GPU_TEXCOLOR fmt; int x0, x1, top; } SwizzleJob;

/* Converts rows [top + y0, top + y1) of a tile's columns [x0, x1) into its texture. The GPU reads 8x8
 * tiles with pixels in Morton (Z) order; top, y0 and x0 are multiples of 8, so each call has its own span
 * of the texture, which it flushes itself (cache maintenance doesn't reach across cores). */
static void swizzle_rows(void* ctx, int y0, int y1)
{
	const SwizzleJob* j = ctx;
	y0 += j->top;
	y1 += j->top;
	const BitmapTile* t = j->t;
	const GPU_TEXCOLOR fmt = j->fmt;
	const u32 tw = t->tex.width;
	u32* dst32 = t->tex.data;
	u16* dst16 = t->tex.data;
	for (int y = y0; y < y1; y++)
	{
		const uint8_t* row = j->px + (size_t)y * j->stride * 4;
		const u32 base = ((y >> 3) * (tw >> 3)) << 6;
		const u32 ybits = ((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3);
		for (int x = j->x0; x < j->x1; x++)
		{
			const uint8_t* s = row + x * 4;
			u32 off = base + ((x >> 3) << 6) + ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2) | ybits);
			switch (fmt)
			{
			case GPU_RGB565:
				dst16[off] = (u16)(((s[0] >> 3) << 11) | ((s[1] >> 2) << 5) | (s[2] >> 3));
				break;
			case GPU_RGBA5551:
				dst16[off] = (u16)(((s[0] >> 3) << 11) | ((s[1] >> 3) << 6) | ((s[2] >> 3) << 1) | (s[3] >> 7));
				break;
			default:
				dst32[off] = ((u32)s[0] << 24) | ((u32)s[1] << 16) | ((u32)s[2] << 8) | s[3];
				break;
			}
		}
	}
	{
		const size_t bpp = fmt == GPU_RGBA8 ? 4 : 2;
		const size_t row_bytes = (size_t)tw * 8 * bpp;   /* one row of 8x8 tiles */
		size_t start = (size_t)(y0 >> 3) * row_bytes, end = (size_t)((y1 + 7) >> 3) * row_bytes;
		if (end > t->tex.size) end = t->tex.size;
		if (end > start) svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)t->tex.data + start, end - start);
	}
}

static void upload_tile(Bitmap* b, BitmapTile* t)
{
	const bool from_square = b->big && !b->px;
	if (from_square) bigpic_unpack(b->big, (int)(t - b->tiles), (uint8_t*)big_square, BITMAP_TILE);
	else if (!restore_px(b))
	{
		static int said;
		if (said++ < 20) log_printf("Couldn't bring back a %dx%d picture (%s, %s): %s\n", b->width, b->height, b->src ? b->src : "drawn by the game", b->packed ? "packed" : "not packed", bitmap_mem_report());
		rgss_warn_once("couldn't reload an evicted image (shown magenta)");
		t->failed_at = draw_frame;
		return;
	}
	const uint8_t* px = from_square ? (const uint8_t*)big_square : b->px + ((size_t)t->y * b->width + t->x) * 4;
	const int stride = from_square ? BITMAP_TILE : b->width;
	/* Only what changed, as long as the texture's format can still hold it. */
	int x0 = t->dx0 & ~7, y0 = t->dy0 & ~7, x1 = t->dx1, y1 = t->dy1;
	GPU_TEXCOLOR fmt = t->created && t->tex.fmt == GPU_RGBA8 ? GPU_RGBA8 : tile_format(px, stride, t, x0, y0, x1, y1);
	if (t->created && t->tex.fmt == GPU_RGBA5551 && fmt == GPU_RGB565) fmt = GPU_RGBA5551;
	if (!t->created || t->tex.fmt != fmt || (x0 == 0 && y0 == 0 && x1 == t->w && y1 == t->h))
	{
		x0 = y0 = 0;
		x1 = t->w;
		y1 = t->h;
		fmt = tile_format(px, stride, t, x0, y0, x1, y1);
	}
	if (t->created && t->tex.fmt != fmt)
	{
		defer_tex_delete(&t->tex);
		t->created = false;
	}
	if (!t->created)
	{
		bool ok = C3D_TexInit(&t->tex, pow2(t->w), pow2(t->h), fmt);
		while (!ok && gpu_evict(tex_bytes(t->w, t->h, fmt)))
			ok = C3D_TexInit(&t->tex, pow2(t->w), pow2(t->h), fmt);
		if (!ok)
		{
			rgss_warn_once("texture allocation failed (out of linear memory; shown magenta)");
			t->failed_at = draw_frame;
			return;
		}
		C3D_TexSetFilter(&t->tex, GPU_NEAREST, GPU_NEAREST);
		C3D_TexSetWrap(&t->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
		memset(t->tex.data, 0, t->tex.size);
		t->created = true;
	}

	SwizzleJob job = { px, stride, t, fmt, x0, x1, y0 };
	worker_rows(swizzle_rows, &job, y1 - y0, x1 - x0);
	t->dirty = false;
	t->failed_at = 0;
}

void bitmap_sync_rect(Bitmap* b, int x, int y, int w, int h)
{
	b->last_draw = draw_frame;
	if (w <= 0 || h <= 0) return;
	int tx0 = x / BITMAP_TILE, tx1 = (x + w - 1) / BITMAP_TILE;
	int ty0 = y / BITMAP_TILE, ty1 = (y + h - 1) / BITMAP_TILE;
	if (tx0 < 0) tx0 = 0;
	if (ty0 < 0) ty0 = 0;
	if (tx1 >= b->tiles_x) tx1 = b->tiles_x - 1;
	if (ty1 >= b->tiles_y) ty1 = b->tiles_y - 1;
	for (int ty = ty0; ty <= ty1; ty++)
		for (int tx = tx0; tx <= tx1; tx++)
		{
			BitmapTile* t = &b->tiles[ty * b->tiles_x + tx];
			/* Stamp first, so making room for this tile can't evict it or its neighbours. */
			t->last_draw = draw_frame;
			t->blank = tile_blank(b, t);
			if (t->blank) continue;
			/* After a failed upload, retry only every 30 frames: a failing image reload costs a file decode. */
			if (t->dirty && (!t->failed_at || draw_frame - t->failed_at >= 30)) upload_tile(b, t);
		}
}

void bitmap_sync(Bitmap* b)
{
	bitmap_sync_rect(b, 0, 0, b->width, b->height);
}

static void tiles_changed(Bitmap* b, int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	for (int ty = y / BITMAP_TILE; ty <= (y + h - 1) / BITMAP_TILE && ty < b->tiles_y; ty++)
		for (int tx = x / BITMAP_TILE; tx <= (x + w - 1) / BITMAP_TILE && tx < b->tiles_x; tx++)
		{
			BitmapTile* t = &b->tiles[ty * b->tiles_x + tx];
			int x0 = x - t->x, y0 = y - t->y, x1 = x0 + w, y1 = y0 + h;
			tile_changed(t, x0 > 0 ? x0 : 0, y0 > 0 ? y0 : 0, x1 < t->w ? x1 : t->w, y1 < t->h ? y1 : t->h);
		}
}

void bitmap_mark_dirty(Bitmap* b, int x, int y, int w, int h)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > b->width) w = b->width - x;
	if (y + h > b->height) h = b->height - y;
	if (w <= 0 || h <= 0) return;
	tiles_changed(b, x, y, w, h);
	if (b->ink_x0 >= b->ink_x1)
	{
		b->ink_x0 = x; b->ink_y0 = y; b->ink_x1 = x + w; b->ink_y1 = y + h;
		return;
	}
	if (x < b->ink_x0) b->ink_x0 = x;
	if (y < b->ink_y0) b->ink_y0 = y;
	if (x + w > b->ink_x1) b->ink_x1 = x + w;
	if (y + h > b->ink_y1) b->ink_y1 = y + h;
}

/* ---------------------------------------------------------------- helpers */

/* Clips (x, y, w, h) to the bitmap. Returns false if nothing is left. */
static bool clip(const Bitmap* b, int* x, int* y, int* w, int* h)
{
	if (*x < 0) { *w += *x; *x = 0; }
	if (*y < 0) { *h += *y; *y = 0; }
	if (*x + *w > b->width) *w = b->width - *x;
	if (*y + *h > b->height) *h = b->height - *y;
	return *w > 0 && *h > 0;
}

static inline uint8_t to_u8(double v) { return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)(v + 0.5); }

/* Reads (x, y, w, h) or (rect) followed by `rest` more arguments into argv_rest. */
void bitmap_get_rect_args(mrb_state* mrb, int* x, int* y, int* w, int* h, const mrb_value** rest, mrb_int* nrest)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	if (argc >= 1 && mrb_obj_is_kind_of(mrb, argv[0], rgss_rect_class))
	{
		RgssRect* r = rgss_rect_get(mrb, argv[0]);
		*x = r->x; *y = r->y; *w = r->width; *h = r->height;
		*rest = argv + 1;
		*nrest = argc - 1;
	}
	else if (argc >= 4)
	{
		*x = (int)rgss_num(mrb, argv[0]); *y = (int)rgss_num(mrb, argv[1]);
		*w = (int)rgss_num(mrb, argv[2]); *h = (int)rgss_num(mrb, argv[3]);
		*rest = argv + 4;
		*nrest = argc - 4;
	}
	else mrb_raise(mrb, E_ARGUMENT_ERROR, "expected a Rect or x, y, width, height");
}

typedef struct { uint8_t* px; int stride, x, y, w; uint8_t rgba[4]; } FillJob;

/* Pixels are 4-byte aligned RGBA, so a fill stores whole words: one run when the rows are full width. */
static void fill_words(uint32_t* d, size_t n, uint32_t v)
{
	if (v == 0) { memset(d, 0, n * 4); return; }
	for (; n >= 8; n -= 8, d += 8) { d[0] = v; d[1] = v; d[2] = v; d[3] = v; d[4] = v; d[5] = v; d[6] = v; d[7] = v; }
	while (n--) *d++ = v;
}

static void fill_rows(void* ctx, int r0, int r1)
{
	const FillJob* j = ctx;
	uint32_t v;
	memcpy(&v, j->rgba, 4);
	if (j->x == 0 && j->w == j->stride)
	{
		fill_words((uint32_t*)(j->px + (size_t)(j->y + r0) * j->stride * 4), (size_t)(r1 - r0) * j->w, v);
		return;
	}
	for (int yy = j->y + r0; yy < j->y + r1; yy++)
		fill_words((uint32_t*)(j->px + ((size_t)yy * j->stride + j->x) * 4), (size_t)j->w, v);
}

/* Source-over composite of src (sx, sy, sw, sh) scaled into dst (dx, dy, dw, dh). */
static void composite(mrb_state* mrb, Bitmap* dst, int dx, int dy, int dw, int dh,
                      Bitmap* src, int sx, int sy, int sw, int sh, int opacity)
{
	if (opacity <= 0 || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
	if (opacity > 255) opacity = 255;

	int x0 = dx < 0 ? 0 : dx, y0 = dy < 0 ? 0 : dy;
	int x1 = dx + dw > dst->width ? dst->width : dx + dw;
	int y1 = dy + dh > dst->height ? dst->height : dy + dh;
	if (x0 >= x1 || y0 >= y1) return;
	/* Destination first: writing pins it, so loading the source can't evict it. */
	uint8_t* dpx = bitmap_pixels_w(mrb, dst);
	CompositeJob job = { dpx, NULL, NULL, dst->width, src->width, src->height, x0, x1, y0,
	                     dx, dy, dw, dh, sx, sy, sw, sh, opacity };
	/* Straight from the packed copy, if there is one. Every call reads it from the start, so small pieces (an
	 * icon from a sheet) are drawn from the pixels instead. */
	if (src->packed && src != dst && sw == dw && sh == dh && (long long)(x1 - x0) * (y1 - y0) * 4 >= (long long)src->width * src->height)
	{
		src->last_use = ++use_tick;
		job.packed = src->packed;
		worker_rows(blit_packed_rows, &job, y1 - y0, x1 - x0);
		bitmap_mark_dirty(dst, x0, y0, x1 - x0, y1 - y0);
		return;
	}
	/* From a big picture, square by square. */
	if (src->big && !src->px && sw == dw && sh == dh)
	{
		src->last_use = ++use_tick;
		for (int i = 0; i < src->tiles_x * src->tiles_y; i++)
		{
			const BitmapTile* t = &src->tiles[i];
			int px0 = sx > t->x ? sx : t->x, px1 = sx + sw < t->x + t->w ? sx + sw : t->x + t->w;
			int py0 = sy > t->y ? sy : t->y, py1 = sy + sh < t->y + t->h ? sy + sh : t->y + t->h;
			if (px0 >= px1 || py0 >= py1 || !bigpic_has(src->big, i)) continue;
			int ox = dx + px0 - sx, oy = dy + py0 - sy, w = px1 - px0, h = py1 - py0;
			int cx0 = ox > x0 ? ox : x0, cx1 = ox + w < x1 ? ox + w : x1, cy0 = oy > y0 ? oy : y0, cy1 = oy + h < y1 ? oy + h : y1;
			if (cx0 >= cx1 || cy0 >= cy1) continue;
			bigpic_unpack(src->big, i, (uint8_t*)big_square, BITMAP_TILE);
			CompositeJob part = { dpx, (const uint8_t*)big_square, NULL, dst->width, BITMAP_TILE, BITMAP_TILE, cx0, cx1, cy0,
			                      ox, oy, w, h, px0 - t->x, py0 - t->y, w, h, opacity };
			worker_rows(blit_rows, &part, cy1 - cy0, cx1 - cx0);
		}
		bitmap_mark_dirty(dst, x0, y0, x1 - x0, y1 - y0);
		return;
	}
	job.spx = bitmap_pixels(mrb, src);
	/* Blitting a bitmap onto itself could read rows the other core has already written. */
	if (src == dst) blit_rows(&job, 0, y1 - y0);
	else worker_rows(blit_rows, &job, y1 - y0, x1 - x0);
	bitmap_mark_dirty(dst, x0, y0, x1 - x0, y1 - y0);
}

static void fill(mrb_state* mrb, Bitmap* b, int x, int y, int w, int h, const uint8_t rgba[4])
{
	if (!clip(b, &x, &y, &w, &h)) return;
	FillJob job = { bitmap_pixels_w(mrb, b), b->width, x, y, w, { rgba[0], rgba[1], rgba[2], rgba[3] } };
	worker_rows(fill_rows, &job, h, w);
	bitmap_mark_dirty(b, x, y, w, h);
}

static void color_bytes(const RgssColor* c, uint8_t out[4])
{
	out[0] = to_u8(c->red); out[1] = to_u8(c->green); out[2] = to_u8(c->blue); out[3] = to_u8(c->alpha);
}

/* ---------------------------------------------------------------- Ruby methods */

static mrb_value bm_init(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);

	Bitmap* b;
	if (argc == 1 && mrb_string_p(argv[0]))
	{
		const char* name = mrb_string_cstr(mrb, argv[0]);
		char path[512];
		if (!rgss_find_file(name, rgss_image_exts, path, sizeof(path)))
			mrb_raisef(mrb, E_RUNTIME_ERROR, "Unable to find file %s", name);
		int w, h, big_oom;
		b = bitmap_create_big(path, &big_oom);
		if (!b && big_oom)
		{
			log_printf("Out of memory for the big picture %s (%s); collecting garbage\n", name, bitmap_mem_report());
			mrb_full_gc(mrb);
			b = bitmap_create_big(path, &big_oom);
		}
		uint8_t* px = b ? NULL : load_image(path, &w, &h);
		if (!b && !px && image_maybe_oom())
		{
			log_printf("Out of memory loading %s (%s); collecting garbage\n", name, bitmap_mem_report());
			mrb_full_gc(mrb);
			log_printf("After GC: %s\n", bitmap_mem_report());
			px = load_image(path, &w, &h);
		}
		if (!b && !px) mrb_raisef(mrb, E_RUNTIME_ERROR, "Couldn't read image %s (%s; %s)", path, stbi_failure_reason(), bitmap_mem_report());
		char* src = strdup(path);
		if (!b) b = bitmap_create(mrb, w, h, px);
		b->src = src;
	}
	else if (argc == 2)
	{
		int w = (int)rgss_num(mrb, argv[0]), h = (int)rgss_num(mrb, argv[1]);
		if (w <= 0 || h <= 0 || w > 8192 || h > 8192) mrb_raisef(mrb, E_ARGUMENT_ERROR, "invalid bitmap size %dx%d", w, h);
		b = bitmap_create(mrb, w, h, NULL);
	}
	else mrb_raise(mrb, E_ARGUMENT_ERROR, "Bitmap.new(filename) or Bitmap.new(width, height)");

	if (DATA_PTR(self)) bitmap_free(mrb, DATA_PTR(self));
	mrb_data_init(self, b, &rgss_bitmap_type);
	return self;
}

/* dup/clone: mruby allocates the copy without a C struct and calls initialize_copy(original). */
static mrb_value bm_copy(mrb_state* mrb, mrb_value self)
{
	mrb_value src_v;
	mrb_get_args(mrb, "o", &src_v);
	if (mrb_obj_equal(mrb, self, src_v)) return self;
	Bitmap* src = bitmap_get(mrb, src_v);
	size_t bytes = (size_t)src->width * src->height * 4;
	uint8_t* px = px_alloc(mrb, bytes, false);
	if (!px) mrb_raisef(mrb, E_RUNTIME_ERROR, "out of memory for a %dx%d bitmap (%s)", src->width, src->height, bitmap_mem_report());
	memcpy(px, bitmap_pixels(mrb, src), bytes);
	Bitmap* b = bitmap_create(mrb, src->width, src->height, px);
	if (src->src) b->src = strdup(src->src);
	if (DATA_PTR(self)) bitmap_free(mrb, DATA_PTR(self));
	mrb_data_init(self, b, &rgss_bitmap_type);
	return self;
}

static mrb_value bm_dispose(mrb_state* mrb, mrb_value self)
{
	Bitmap* b = DATA_PTR(self);
	if (b && !b->disposed) { release(b); b->disposed = true; }
	return mrb_nil_value();
}

static mrb_value bm_disposed(mrb_state* mrb, mrb_value self)
{
	Bitmap* b = DATA_PTR(self);
	return mrb_bool_value(!b || b->disposed);
}

static mrb_value bm_width(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(bitmap_get(mrb, self)->width); }
static mrb_value bm_height(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(bitmap_get(mrb, self)->height); }

static mrb_value bm_rect(mrb_state* mrb, mrb_value self)
{
	Bitmap* b = bitmap_get(mrb, self);
	return rgss_rect_new(mrb, 0, 0, b->width, b->height);
}

/* blt(x, y, src_bitmap, src_rect, opacity = 255) */
static mrb_value bm_blt(mrb_state* mrb, mrb_value self)
{
	mrb_int x, y, opacity = 255;
	mrb_value src_v, rect_v;
	mrb_get_args(mrb, "iioo|i", &x, &y, &src_v, &rect_v, &opacity);
	Bitmap* d = bitmap_get(mrb, self);
	Bitmap* s = bitmap_get(mrb, src_v);
	RgssRect r = *rgss_rect_get(mrb, rect_v);
	composite(mrb, d, (int)x, (int)y, r.width, r.height, s, r.x, r.y, r.width, r.height, (int)opacity);
	return self;
}

/* stretch_blt(dest_rect, src_bitmap, src_rect, opacity = 255) */
static mrb_value bm_stretch_blt(mrb_state* mrb, mrb_value self)
{
	mrb_value drect_v, src_v, srect_v;
	mrb_int opacity = 255;
	mrb_get_args(mrb, "ooo|i", &drect_v, &src_v, &srect_v, &opacity);
	Bitmap* d = bitmap_get(mrb, self);
	Bitmap* s = bitmap_get(mrb, src_v);
	RgssRect dr = *rgss_rect_get(mrb, drect_v), sr = *rgss_rect_get(mrb, srect_v);
	composite(mrb, d, dr.x, dr.y, dr.width, dr.height, s, sr.x, sr.y, sr.width, sr.height, (int)opacity);
	return self;
}

/* fill_rect(x, y, w, h, color) / fill_rect(rect, color) */
static mrb_value bm_fill_rect(mrb_state* mrb, mrb_value self)
{
	int x, y, w, h;
	const mrb_value* rest;
	mrb_int nrest;
	bitmap_get_rect_args(mrb, &x, &y, &w, &h, &rest, &nrest);
	if (nrest < 1) mrb_raise(mrb, E_ARGUMENT_ERROR, "fill_rect needs a color");
	uint8_t c[4];
	color_bytes(rgss_color_get(mrb, rest[0]), c);
	fill(mrb, bitmap_get(mrb, self), x, y, w, h, c);
	return self;
}

/* gradient_fill_rect(x, y, w, h, color1, color2, vertical = false) / (rect, color1, color2, vertical) */
static mrb_value bm_gradient_fill_rect(mrb_state* mrb, mrb_value self)
{
	int x, y, w, h;
	const mrb_value* rest;
	mrb_int nrest;
	bitmap_get_rect_args(mrb, &x, &y, &w, &h, &rest, &nrest);
	if (nrest < 2) mrb_raise(mrb, E_ARGUMENT_ERROR, "gradient_fill_rect needs two colors");
	RgssColor c1 = *rgss_color_get(mrb, rest[0]), c2 = *rgss_color_get(mrb, rest[1]);
	bool vertical = nrest >= 3 && mrb_test(rest[2]);

	Bitmap* b = bitmap_get(mrb, self);
	int ox = x, oy = y, ow = w, oh = h;
	if (!clip(b, &x, &y, &w, &h)) return self;
	int span = vertical ? oh : ow;
	uint8_t* px = bitmap_pixels_w(mrb, b);
	for (int yy = y; yy < y + h; yy++)
	{
		uint8_t* d = px + ((size_t)yy * b->width + x) * 4;
		for (int xx = x; xx < x + w; xx++, d += 4)
		{
			double t = span > 1 ? (double)(vertical ? yy - oy : xx - ox) / (span - 1) : 0;
			d[0] = to_u8(c1.red + (c2.red - c1.red) * t);
			d[1] = to_u8(c1.green + (c2.green - c1.green) * t);
			d[2] = to_u8(c1.blue + (c2.blue - c1.blue) * t);
			d[3] = to_u8(c1.alpha + (c2.alpha - c1.alpha) * t);
		}
	}
	bitmap_mark_dirty(b, x, y, w, h);
	return self;
}

static mrb_value bm_clear(mrb_state* mrb, mrb_value self)
{
	Bitmap* b = bitmap_get(mrb, self);
	/* Games clear whole-screen bitmaps every frame to redraw one gauge on them: only touch what's drawn. */
	uint8_t* px = bitmap_pixels_w(mrb, b);
	int w = b->ink_x1 - b->ink_x0, h = b->ink_y1 - b->ink_y0;
	if (w > 0 && h > 0)
	{
		if (w == b->width) memset(px + (size_t)b->ink_y0 * w * 4, 0, (size_t)w * h * 4);
		else for (int y = b->ink_y0; y < b->ink_y1; y++) memset(px + ((size_t)y * b->width + b->ink_x0) * 4, 0, (size_t)w * 4);
		tiles_changed(b, b->ink_x0, b->ink_y0, w, h);
	}
	b->ink_x0 = b->ink_y0 = b->ink_x1 = b->ink_y1 = 0;
	return self;
}

static mrb_value bm_clear_rect(mrb_state* mrb, mrb_value self)
{
	int x, y, w, h;
	const mrb_value* rest;
	mrb_int nrest;
	bitmap_get_rect_args(mrb, &x, &y, &w, &h, &rest, &nrest);
	static const uint8_t zero[4] = { 0 };
	fill(mrb, bitmap_get(mrb, self), x, y, w, h, zero);
	return self;
}

static mrb_value bm_get_pixel(mrb_state* mrb, mrb_value self)
{
	mrb_int x, y;
	mrb_get_args(mrb, "ii", &x, &y);
	Bitmap* b = bitmap_get(mrb, self);
	if (x < 0 || y < 0 || x >= b->width || y >= b->height) return rgss_color_new(mrb, 0, 0, 0, 0);
	const uint8_t* p;
	if (b->big && !b->px)
	{
		bigpic_unpack(b->big, y / BITMAP_TILE * b->tiles_x + x / BITMAP_TILE, (uint8_t*)big_square, BITMAP_TILE);
		p = (const uint8_t*)&big_square[y % BITMAP_TILE * BITMAP_TILE + x % BITMAP_TILE];
	}
	else p = bitmap_pixels(mrb, b) + ((size_t)y * b->width + x) * 4;
	uint8_t r = p[0], g = p[1], bl = p[2], a = p[3];
	return rgss_color_new(mrb, r, g, bl, a);
}

static mrb_value bm_set_pixel(mrb_state* mrb, mrb_value self)
{
	mrb_int x, y;
	mrb_value c;
	mrb_get_args(mrb, "iio", &x, &y, &c);
	Bitmap* b = bitmap_get(mrb, self);
	if (x < 0 || y < 0 || x >= b->width || y >= b->height) return self;
	uint8_t rgba[4];
	color_bytes(rgss_color_get(mrb, c), rgba);
	memcpy(bitmap_pixels_w(mrb, b) + ((size_t)y * b->width + x) * 4, rgba, 4);
	bitmap_mark_dirty(b, (int)x, (int)y, 1, 1);
	return self;
}

/* hue_change(degrees): rotate hue around the gray axis, keeping alpha. */
static mrb_value bm_hue_change(mrb_state* mrb, mrb_value self)
{
	mrb_int hue;
	mrb_get_args(mrb, "i", &hue);
	Bitmap* b = bitmap_get(mrb, self);
	if (hue % 360 == 0) return self;

	double a = hue * M_PI / 180.0, c = cos(a), s = sin(a);
	const double k = 1.0 / 3.0, sq = sqrt(k);
	double m[3][3] = {
		{ c + (1 - c) * k, k * (1 - c) - sq * s, k * (1 - c) + sq * s },
		{ k * (1 - c) + sq * s, c + k * (1 - c), k * (1 - c) - sq * s },
		{ k * (1 - c) - sq * s, k * (1 - c) + sq * s, c + k * (1 - c) },
	};
	size_t n = (size_t)b->width * b->height;
	for (uint8_t* p = bitmap_pixels_w(mrb, b); n--; p += 4)
	{
		if (p[3] == 0) continue;
		double r = p[0], g = p[1], bl = p[2];
		p[0] = to_u8(m[0][0] * r + m[0][1] * g + m[0][2] * bl);
		p[1] = to_u8(m[1][0] * r + m[1][1] * g + m[1][2] * bl);
		p[2] = to_u8(m[2][0] * r + m[2][1] * g + m[2][2] * bl);
	}
	bitmap_mark_dirty(b, 0, 0, b->width, b->height);
	return self;
}

typedef struct { const uint32_t* src; uint32_t* out; int w, h, n; const int *cos, *sin; } BlurJob;

/* Each pixel becomes the average of the 3x3 around it; past the edge, the edge repeats. */
static void blur_rows(void* ctx, int y0, int y1)
{
	const BlurJob* j = ctx;
	const int w = j->w;
	for (int y = y0; y < y1; y++)
	{
		const uint32_t* b = j->src + (size_t)y * w;
		const uint32_t* a = y > 0 ? b - w : b;
		const uint32_t* c = y < j->h - 1 ? b + w : b;
		uint32_t* out = j->out + (size_t)y * w;
		/* Column sums, two channels at a time in 16-bit halves. */
#define COL_RB(x) ((a[x] & 0xFF00FF) + (b[x] & 0xFF00FF) + (c[x] & 0xFF00FF))
#define COL_GA(x) ((a[x] >> 8 & 0xFF00FF) + (b[x] >> 8 & 0xFF00FF) + (c[x] >> 8 & 0xFF00FF))
		uint32_t l0 = COL_RB(0), l1 = COL_GA(0), m0 = l0, m1 = l1;
		for (int x = 0; x < w; x++)
		{
			int right = x < w - 1 ? x + 1 : x;
			uint32_t r0 = COL_RB(right), r1 = COL_GA(right);
			uint32_t rb = l0 + m0 + r0, ga = l1 + m1 + r1;
			/* * 7282 >> 16 is / 9 for sums of nine bytes */
			out[x] = ((rb & 0xFFFF) * 7282 >> 16) | ((ga & 0xFFFF) * 7282 >> 16) << 8
			       | ((rb >> 16) * 7282 >> 16) << 16 | ((ga >> 16) * 7282 >> 16) << 24;
			l0 = m0; l1 = m1; m0 = r0; m1 = r1;
		}
#undef COL_RB
#undef COL_GA
	}
}

/* Past the edge, the picture continues mirrored. */
static inline int mirrored(int v, int n)
{
	if (v < 0) v = -v - 1;
	v %= 2 * n;
	return v >= n ? 2 * n - 1 - v : v;
}

#define RADIAL_MAX 100

/* Each pixel becomes the average of n copies of the picture turned around its middle. */
static void radial_rows(void* ctx, int y0, int y1)
{
	const BlurJob* j = ctx;
	const int w = j->w, h = j->h, n = j->n;
	const uint32_t inverse = (1u << 20) / n + 1;
	int sx[RADIAL_MAX], sy[RADIAL_MAX];   /* where each copy is read, 16.16 */
	for (int y = y0; y < y1; y++)
	{
		uint32_t* out = j->out + (size_t)y * w;
		for (int i = 0; i < n; i++)
		{
			/* From the middle, (w-1)/2 and (h-1)/2; halves are kept by doubling. */
			int dx = -(w - 1), dy = 2 * y - (h - 1);
			sx[i] = (int)(((long long)dx * j->cos[i] - (long long)dy * j->sin[i]) / 2) + (w - 1) * 32768 + 32768;
			sy[i] = (int)(((long long)dx * j->sin[i] + (long long)dy * j->cos[i]) / 2) + (h - 1) * 32768 + 32768;
		}
		for (int x = 0; x < w; x++)
		{
			uint32_t rb = 0, ga = 0;
			for (int i = 0; i < n; i++)
			{
				int px = sx[i] >> 16, py = sy[i] >> 16;
				sx[i] += j->cos[i];
				sy[i] += j->sin[i];
				if ((unsigned)px >= (unsigned)w) px = mirrored(px, w);
				if ((unsigned)py >= (unsigned)h) py = mirrored(py, h);
				uint32_t p = j->src[(size_t)py * w + px];
				rb += p & 0xFF00FF;
				ga += p >> 8 & 0xFF00FF;
			}
			out[x] = ((rb & 0xFFFF) * inverse >> 20) | ((ga & 0xFFFF) * inverse >> 20) << 8
			       | ((rb >> 16) * inverse >> 20) << 16 | ((ga >> 16) * inverse >> 20) << 24;
		}
	}
}

/* Runs a blur into a new pixel buffer. */
static void blur_with(mrb_state* mrb, Bitmap* b, worker_fn fn, BlurJob* job)
{
	job->w = b->width;
	job->h = b->height;
	job->src = (const uint32_t*)bitmap_pixels_w(mrb, b);
	job->out = px_alloc(mrb, (size_t)job->w * job->h * 4, false);
	if (!job->out) { rgss_warn_once("blur skipped (out of memory)"); return; }
	worker_rows(fn, job, job->h, job->w);
	free(b->px);
	b->px = (uint8_t*)job->out;
	bitmap_mark_dirty(b, 0, 0, job->w, job->h);
}

static mrb_value bm_blur(mrb_state* mrb, mrb_value self)
{
	BlurJob job = { 0 };
	blur_with(mrb, bitmap_get(mrb, self), blur_rows, &job);
	return self;
}

/* radial_blur(angle, division): `division` copies spread evenly over `angle` degrees. */
static mrb_value bm_radial_blur(mrb_state* mrb, mrb_value self)
{
	mrb_int angle, n;
	mrb_get_args(mrb, "ii", &angle, &n);
	Bitmap* b = bitmap_get(mrb, self);
	if (n < 2) n = 2;
	if (n > RADIAL_MAX) n = RADIAL_MAX;
	int c[RADIAL_MAX], s[RADIAL_MAX];
	for (int i = 0; i < n; i++)
	{
		double a = (-angle / 2.0 + (double)i * angle / (n - 1)) * M_PI / 180.0;
		c[i] = (int)lround(cos(a) * 65536);
		s[i] = (int)lround(sin(a) * 65536);
	}
	BlurJob job = { .n = (int)n, .cos = c, .sin = s };
	blur_with(mrb, b, radial_rows, &job);
	return self;
}

/* The pixels as a string. order 0: as Windows keeps them in memory (BGRA, bottom row first), for scripts
 * that read them through RtlMoveMemory. order 1: PNG rows (a zero filter byte, then RGBA, top row first). */
static mrb_value bm_bytes(mrb_state* mrb, mrb_value self)
{
	mrb_int order;
	mrb_get_args(mrb, "i", &order);
	Bitmap* b = bitmap_get(mrb, self);
	size_t row = (size_t)b->width * 4, head = order == 1 ? 1 : 0;
	mrb_value s = mrb_str_new(mrb, NULL, (row + head) * b->height);
	const uint8_t* px = bitmap_pixels(mrb, b);
	uint8_t* o = (uint8_t*)RSTRING_PTR(s);
	for (int y = 0; y < b->height; y++)
	{
		const uint8_t* p = px + row * (order == 1 ? y : b->height - 1 - y);
		if (order == 1)
		{
			*o++ = 0;
			memcpy(o, p, row);
			o += row;
			continue;
		}
		for (int x = 0; x < b->width; x++, p += 4, o += 4) { o[0] = p[2]; o[1] = p[1]; o[2] = p[0]; o[3] = p[3]; }
	}
	return s;
}

/* Sets the pixels from a string in Windows' order (see bm_bytes). A short string sets the rows it covers. */
static mrb_value bm_set_bytes(mrb_state* mrb, mrb_value self)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	Bitmap* b = bitmap_get(mrb, self);
	size_t row = (size_t)b->width * 4, rows = RSTRING_LEN(s) / row;
	if (rows > (size_t)b->height) rows = b->height;
	uint8_t* px = bitmap_pixels_w(mrb, b);
	const uint8_t* p = (const uint8_t*)RSTRING_PTR(s);
	for (size_t y = 0; y < rows; y++)
	{
		uint8_t* o = px + row * (b->height - 1 - y);
		for (int x = 0; x < b->width; x++, p += 4, o += 4) { o[0] = p[2]; o[1] = p[1]; o[2] = p[0]; o[3] = p[3]; }
	}
	bitmap_mark_dirty(b, 0, 0, b->width, b->height);
	return self;
}

void rgss_init_bitmap(mrb_state* mrb)
{
	struct RClass* c = rgss_bitmap_class = mrb_define_class(mrb, "Bitmap", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", bm_init, MRB_ARGS_ARG(1, 1));
	mrb_define_method(mrb, c, "initialize_copy", bm_copy, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "dispose", bm_dispose, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "disposed?", bm_disposed, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "width", bm_width, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "height", bm_height, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "rect", bm_rect, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "blt", bm_blt, MRB_ARGS_ARG(4, 1));
	mrb_define_method(mrb, c, "stretch_blt", bm_stretch_blt, MRB_ARGS_ARG(3, 1));
	mrb_define_method(mrb, c, "fill_rect", bm_fill_rect, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "gradient_fill_rect", bm_gradient_fill_rect, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "clear", bm_clear, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "clear_rect", bm_clear_rect, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "get_pixel", bm_get_pixel, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "set_pixel", bm_set_pixel, MRB_ARGS_REQ(3));
	mrb_define_method(mrb, c, "hue_change", bm_hue_change, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "blur", bm_blur, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "radial_blur", bm_radial_blur, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "__bytes", bm_bytes, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "__set_bytes", bm_set_bytes, MRB_ARGS_REQ(1));
	/* draw_text / text_size / font come with the font renderer (text.c). */
}

#endif
