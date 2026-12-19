/* Tilemap: draws a VX Ace map from map_data, the nine tileset bitmaps and the tileset flags.
 *
 * Two Drawables: the ground (z 0) has every tile without the star flag plus shadows; the upper
 * layer (z 200) has the star tiles, which go over characters. Only the cells inside the clip are
 * drawn each frame, so the map size doesn't matter. The map wraps around like RGSS's.
 *
 * Autotile layouts are the standard VX Ace ones: each 32x32 tile is put together from four 16x16
 * quarters of its autotile block. */
#ifdef HAVE_MRUBY

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "rgss/binding.h"
#include "rgss/bitmap.h"
#include "rgss/graphics.h"

#define TILE 32
#define HALF 16

typedef struct
{
	Drawable ground, upper;
	Bitmap* bitmaps[9];
	RgssTable *map_data, *flags, *flash_data;
	int ox, oy;
	bool visible, disposed;
	unsigned anim;   /* update calls */
} Tilemap;

/* [shape][quarter: TL, TR, BL, BR] = {column, row} in 16px units inside the autotile block. */
static const unsigned char FLOOR[48][4][2] = {
	{{2,4},{1,4},{2,3},{1,3}},{{2,0},{1,4},{2,3},{1,3}},{{2,4},{3,0},{2,3},{1,3}},{{2,0},{3,0},{2,3},{1,3}},
	{{2,4},{1,4},{2,3},{3,1}},{{2,0},{1,4},{2,3},{3,1}},{{2,4},{3,0},{2,3},{3,1}},{{2,0},{3,0},{2,3},{3,1}},
	{{2,4},{1,4},{2,1},{1,3}},{{2,0},{1,4},{2,1},{1,3}},{{2,4},{3,0},{2,1},{1,3}},{{2,0},{3,0},{2,1},{1,3}},
	{{2,4},{1,4},{2,1},{3,1}},{{2,0},{1,4},{2,1},{3,1}},{{2,4},{3,0},{2,1},{3,1}},{{2,0},{3,0},{2,1},{3,1}},
	{{0,4},{1,4},{0,3},{1,3}},{{0,4},{3,0},{0,3},{1,3}},{{0,4},{1,4},{0,3},{3,1}},{{0,4},{3,0},{0,3},{3,1}},
	{{2,2},{1,2},{2,3},{1,3}},{{2,2},{1,2},{2,3},{3,1}},{{2,2},{1,2},{2,1},{1,3}},{{2,2},{1,2},{2,1},{3,1}},
	{{2,4},{3,4},{2,3},{3,3}},{{2,4},{3,4},{2,1},{3,3}},{{2,0},{3,4},{2,3},{3,3}},{{2,0},{3,4},{2,1},{3,3}},
	{{2,4},{1,4},{2,5},{1,5}},{{2,0},{1,4},{2,5},{1,5}},{{2,4},{3,0},{2,5},{1,5}},{{2,0},{3,0},{2,5},{1,5}},
	{{0,4},{3,4},{0,3},{3,3}},{{2,2},{1,2},{2,5},{1,5}},{{0,2},{1,2},{0,3},{1,3}},{{0,2},{1,2},{0,3},{3,1}},
	{{2,2},{3,2},{2,3},{3,3}},{{2,2},{3,2},{2,1},{3,3}},{{2,4},{3,4},{2,5},{3,5}},{{2,0},{3,4},{2,5},{3,5}},
	{{0,4},{1,4},{0,5},{1,5}},{{0,4},{3,0},{0,5},{1,5}},{{0,2},{3,2},{0,3},{3,3}},{{0,2},{1,2},{0,5},{1,5}},
	{{0,4},{3,4},{0,5},{3,5}},{{2,2},{3,2},{2,5},{3,5}},{{0,2},{3,2},{0,5},{3,5}},{{0,0},{1,0},{0,1},{1,1}},
};
static const unsigned char WALL[16][4][2] = {
	{{2,2},{1,2},{2,1},{1,1}},{{0,2},{1,2},{0,1},{1,1}},{{2,0},{1,0},{2,1},{1,1}},{{0,0},{1,0},{0,1},{1,1}},
	{{2,2},{3,2},{2,1},{3,1}},{{0,2},{3,2},{0,1},{3,1}},{{2,0},{3,0},{2,1},{3,1}},{{0,0},{3,0},{0,1},{3,1}},
	{{2,2},{1,2},{2,3},{1,3}},{{0,2},{1,2},{0,3},{1,3}},{{2,0},{1,0},{2,3},{1,3}},{{0,0},{1,0},{0,3},{1,3}},
	{{2,2},{3,2},{2,3},{3,3}},{{0,2},{3,2},{0,3},{3,3}},{{2,0},{3,0},{2,3},{3,3}},{{0,0},{3,0},{0,3},{3,3}},
};
static const unsigned char WATERFALL[4][4][2] = {
	{{2,0},{1,0},{2,1},{1,1}},{{0,0},{1,0},{0,1},{1,1}},{{2,0},{3,0},{2,1},{3,1}},{{0,0},{3,0},{0,1},{3,1}},
};

static void tilemap_free(mrb_state* mrb, void* p)
{
	Tilemap* t = p;
	if (t && !t->disposed)
	{
		graphics_remove(&t->ground);
		graphics_remove(&t->upper);
	}
	free(t);
}

static const mrb_data_type tilemap_type = { "Tilemap", tilemap_free };

static Tilemap* tilemap_get(mrb_state* mrb, mrb_value self)
{
	Tilemap* t = DATA_GET_PTR(mrb, self, &tilemap_type, Tilemap);
	if (!t || t->disposed) mrb_raise(mrb, rgss_error_class, "disposed tilemap");
	return t;
}

/* The pieces of one map layer, grouped by texture: cells don't overlap, so the order inside a layer doesn't
 * matter, and the GPU is much faster (and needs far fewer commands) without changing texture at every tile. */
typedef struct { Quad quad; int next; } Piece;
typedef struct
{
	Piece* pieces;
	int count, cap;
	struct { C3D_Tex* tex; int first, last; } groups[160];
	int ngroups;
} Layer;

static void layer_add(Layer* l, const Quad* q, const Clip* clip)
{
	if (q->x >= clip->x1 || q->y >= clip->y1 || q->x + q->w <= clip->x0 || q->y + q->h <= clip->y0) return;
	if (l->count == l->cap)
	{
		int cap = l->cap ? l->cap * 2 : 1024;
		Piece* grown = realloc(l->pieces, cap * sizeof(Piece));
		if (!grown) return;
		l->pieces = grown;
		l->cap = cap;
	}
	int g = l->ngroups - 1;   /* neighbours often share one, so look from the newest */
	while (g >= 0 && l->groups[g].tex != q->tex) g--;
	if (g < 0)
	{
		if (l->ngroups == (int)(sizeof(l->groups) / sizeof(l->groups[0]))) { graphics_draw_quad(q, clip); return; }
		g = l->ngroups++;
		l->groups[g].tex = q->tex;
		l->groups[g].first = -1;
	}
	int i = l->count++;
	l->pieces[i].quad = *q;
	l->pieces[i].next = -1;
	if (l->groups[g].first < 0) l->groups[g].first = i;
	else l->pieces[l->groups[g].last].next = i;
	l->groups[g].last = i;
}

static void layer_draw(Layer* l, const Clip* clip)
{
	for (int g = 0; g < l->ngroups; g++)
		for (int i = l->groups[g].first; i >= 0; i = l->pieces[i].next) graphics_draw_quad(&l->pieces[i].quad, clip);
	l->count = l->ngroups = 0;
}

static Layer layers[3];
static Layer* layer;   /* where blit puts its pieces */

/* Copies a w x h piece of b at (sx, sy) to screen (dx, dy). Pieces are 16 or 32 px and aligned,
 * so they never cross one of the bitmap's tile textures. Only the tiles actually drawn get
 * uploaded. */
static void blit(Bitmap* b, int sx, int sy, int w, int h, float dx, float dy, const Clip* clip)
{
	if (sx < 0 || sy < 0 || sx + w > b->width || sy + h > b->height) return;
	BitmapTile* t = &b->tiles[(sy / BITMAP_TILE) * b->tiles_x + sx / BITMAP_TILE];
	if (t->dirty || t->last_draw == 0) bitmap_sync_rect(b, sx, sy, w, h);
	else t->last_draw = b->last_draw;
	float tw, th;
	C3D_Tex* tex = bitmap_tile_tex(t, &tw, &th);
	if (!tex) return;
	Quad q = {
		.tex = tex,
		.u0 = (sx - t->x) / tw, .u1 = (sx + w - t->x) / tw,
		.v0 = 1.0f - (sy - t->y) / th, .v1 = 1.0f - (sy + h - t->y) / th,
		.x = dx, .y = dy, .w = (float)w, .h = (float)h,
		.tint_color = 0xFF000000,
	};
	layer_add(layer, &q, clip);
}

static Bitmap* usable(Tilemap* t, int set)
{
	Bitmap* b = t->bitmaps[set];
	return b && !b->disposed ? b : NULL;
}

static void draw_autotile(Tilemap* t, int id, float dx, float dy, const Clip* clip)
{
	int kind = (id - 2048) / 48, shape = (id - 2048) % 48;
	int tx = kind % 8, ty = kind / 8;
	int bx = 0, by = 0, set;
	const unsigned char (*table)[4][2] = FLOOR;
	int frame = (int)(t->anim / 30);
	int surface = (int[]){ 0, 1, 2, 1 }[frame % 4];

	if (id < 2816)   /* A1: water, with animated surfaces and waterfalls */
	{
		set = 0;
		if (kind == 0) { bx = surface * 2; by = 0; }
		else if (kind == 1) { bx = surface * 2; by = 3; }
		else if (kind == 2) { bx = 6; by = 0; }
		else if (kind == 3) { bx = 6; by = 3; }
		else
		{
			bx = tx / 4 * 8;
			by = ty * 6 + tx / 2 % 2 * 3;
			if (kind % 2 == 0) bx += surface * 2;
			else
			{
				bx += 6;
				table = WATERFALL;
				by += frame % 3;
				if (shape >= 4) return;
			}
		}
	}
	else if (id < 4352) { set = 1; bx = tx * 2; by = (ty - 2) * 3; }                      /* A2: ground */
	else if (id < 5888)                                                                    /* A3: buildings */
	{
		set = 2; bx = tx * 2; by = (ty - 6) * 2; table = WALL;
		if (shape >= 16) return;
	}
	else                                                                                    /* A4: walls */
	{
		set = 3; bx = tx * 2;
		by = (int)((ty - 10) * 2.5 + (ty % 2 == 1 ? 0.5 : 0));
		if (ty % 2 == 1) { table = WALL; if (shape >= 16) return; }
	}

	Bitmap* b = usable(t, set);
	if (!b) return;
	const unsigned char (*q)[2] = table[shape];
	for (int i = 0; i < 4; i++)
		blit(b, (bx * 2 + q[i][0]) * HALF, (by * 2 + q[i][1]) * HALF, HALF, HALF,
		     dx + (i % 2) * HALF, dy + (i / 2) * HALF, clip);
}

static void draw_tile(Tilemap* t, int id, float dx, float dy, const Clip* clip)
{
	if (id >= 2048) { draw_autotile(t, id, dx, dy, clip); return; }
	int set;
	if (id >= 1536 && id < 1664) set = 4;      /* A5 */
	else if (id > 0 && id < 1024) set = 5 + id / 256;   /* B..E; B's tile 0 is "nothing" */
	else return;
	Bitmap* b = usable(t, set);
	if (!b) return;
	int sx = ((id / 128) % 2 * 8 + id % 8) * TILE;
	int sy = ((id % 256) / 8 % 16) * TILE;
	blit(b, sx, sy, TILE, TILE, dx, dy, clip);
}

static int cell(const RgssTable* m, int x, int y, int z)
{
	if (z >= m->zsize) return 0;
	x %= m->xsize; if (x < 0) x += m->xsize;
	y %= m->ysize; if (y < 0) y += m->ysize;
	return (uint16_t)m->data[x + m->xsize * (y + m->ysize * z)];
}

static bool star(Tilemap* t, int id)
{
	const RgssTable* f = t->flags;
	return f && id >= 0 && id < f->xsize * (f->ysize ? f->ysize : 1) && (f->data[id] & 0x10);
}

/* Fills the part of r inside clip. */
static void fill_clipped(Clip r, const Clip* clip, u32 color)
{
	if (r.x0 < clip->x0) r.x0 = clip->x0;
	if (r.y0 < clip->y0) r.y0 = clip->y0;
	if (r.x1 > clip->x1) r.x1 = clip->x1;
	if (r.y1 > clip->y1) r.y1 = clip->y1;
	if (r.x0 < r.x1 && r.y0 < r.y1) graphics_fill(&r, color);
}

static void tilemap_draw_layer(Tilemap* t, bool upper, float ox, float oy, const Clip* clip)
{
	const RgssTable* m = t->map_data;
	if (!t->visible || !m || m->xsize <= 0 || m->ysize <= 0) return;
	for (int i = 0; i < 9; i++)
		if (usable(t, i)) bitmap_sync_rect(t->bitmaps[i], 0, 0, 0, 0);   /* stamps the frame; tiles sync in blit */
	graphics_set_blend(0);

	/* Screen x of map pixel px is px - t->ox + ox. */
	float bx = ox - t->ox, by = oy - t->oy;
	int cx0 = (int)((clip->x0 - bx) / TILE) - 1, cx1 = (int)((clip->x1 - bx) / TILE) + 1;
	int cy0 = (int)((clip->y0 - by) / TILE) - 1, cy1 = (int)((clip->y1 - by) / TILE) + 1;
	for (int cy = cy0; cy <= cy1; cy++)
		for (int cx = cx0; cx <= cx1; cx++)
		{
			float dx = bx + cx * TILE, dy = by + cy * TILE;
			if (dx >= clip->x1 || dy >= clip->y1 || dx + TILE <= clip->x0 || dy + TILE <= clip->y0) continue;
			for (int z = 0; z < 3; z++)
			{
				int id = cell(m, cx, cy, z);
				layer = &layers[z];
				if (id && star(t, id) == upper) draw_tile(t, id, dx, dy, clip);
			}
		}
	layer_draw(&layers[0], clip);
	layer_draw(&layers[1], clip);
	if (!upper)   /* Shadows (layer 3, bits 0-3 = quarters) go between the A layers and B-E. */
		for (int cy = cy0; cy <= cy1; cy++)
			for (int cx = cx0; cx <= cx1; cx++)
			{
				int sh = cell(m, cx, cy, 3) & 0x0F;
				if (!sh) continue;
				float dx = bx + cx * TILE, dy = by + cy * TILE;
				if ((sh & 5) == 5 || (sh & 10) == 10 || sh == 3 || sh == 12)   /* usual shapes in one or two pieces */
				{
					if (sh == 15) fill_clipped((Clip){ dx, dy, dx + TILE, dy + TILE }, clip, 0x80000000);
					else if (sh == 5) fill_clipped((Clip){ dx, dy, dx + HALF, dy + TILE }, clip, 0x80000000);
					else if (sh == 10) fill_clipped((Clip){ dx + HALF, dy, dx + TILE, dy + TILE }, clip, 0x80000000);
					else if (sh == 3) fill_clipped((Clip){ dx, dy, dx + TILE, dy + HALF }, clip, 0x80000000);
					else if (sh == 12) fill_clipped((Clip){ dx, dy + HALF, dx + TILE, dy + TILE }, clip, 0x80000000);
					else goto quarters;
					continue;
				}
			quarters:
				for (int q = 0; q < 4; q++)
					if (sh & (1 << q))
					{
						float qx = dx + (q % 2) * HALF, qy = dy + (q / 2) * HALF;
						fill_clipped((Clip){ qx, qy, qx + HALF, qy + HALF }, clip, 0x80000000);
					}
			}
	layer_draw(&layers[2], clip);

	/* Flashing cells (Tilemap#flash_data, 0xRGB) pulse in their colour. */
	if (!upper && t->flash_data)
	{
		int beat = (int)(t->anim % 32);
		u32 strength = (u32)(90 + (beat < 16 ? beat : 32 - beat) * 5);
		graphics_set_blend(1);
		for (int cy = cy0; cy <= cy1; cy++)
			for (int cx = cx0; cx <= cx1; cx++)
			{
				int c = cell(t->flash_data, cx, cy, 0);
				if (!c) continue;
				float dx = bx + cx * TILE, dy = by + cy * TILE;
				fill_clipped((Clip){ dx, dy, dx + TILE, dy + TILE }, clip,
					C2D_Color32((u8)((c >> 8 & 15) * 17), (u8)((c >> 4 & 15) * 17), (u8)((c & 15) * 17), (u8)strength));
			}
		graphics_set_blend(0);
	}
}

static void draw_ground(Drawable* d, float ox, float oy, const Clip* clip)
{
	tilemap_draw_layer((Tilemap*)((char*)d - offsetof(Tilemap, ground)), false, ox, oy, clip);
}

static void draw_upper(Drawable* d, float ox, float oy, const Clip* clip)
{
	tilemap_draw_layer((Tilemap*)((char*)d - offsetof(Tilemap, upper)), true, ox, oy, clip);
}

/* ---------------------------------------------------------------- Ruby methods */

static mrb_value tm_init(mrb_state* mrb, mrb_value self)
{
	mrb_value viewport = mrb_nil_value();
	mrb_get_args(mrb, "|o", &viewport);
	Drawable* vp = rgss_viewport_drawable(mrb, viewport);
	rgss_keep(mrb, self, "@__viewport", viewport);
	rgss_keep(mrb, self, "@__bitmaps", mrb_ary_new_capa(mrb, 9));
	Tilemap* t = mrb_calloc(mrb, 1, sizeof(Tilemap));
	t->visible = true;
	t->ground.viewport = t->upper.viewport = vp;
	t->ground.z = 0;
	t->upper.z = 200;
	t->ground.draw = draw_ground;
	t->upper.draw = draw_upper;
	t->ground.is_tilemap = t->upper.is_tilemap = true;
	mrb_data_init(self, t, &tilemap_type);
	graphics_add(&t->ground);
	graphics_add(&t->upper);
	return self;
}

static mrb_value tm_dispose(mrb_state* mrb, mrb_value self)
{
	Tilemap* t = DATA_GET_PTR(mrb, self, &tilemap_type, Tilemap);
	if (t && !t->disposed)
	{
		graphics_remove(&t->ground);
		graphics_remove(&t->upper);
		t->disposed = true;
	}
	return mrb_nil_value();
}

static mrb_value tm_disposed(mrb_state* mrb, mrb_value self)
{
	Tilemap* t = DATA_GET_PTR(mrb, self, &tilemap_type, Tilemap);
	return mrb_bool_value(!t || t->disposed);
}

static mrb_value tm_update(mrb_state* mrb, mrb_value self)
{
	tilemap_get(mrb, self)->anim++;
	return mrb_nil_value();
}

/* __set_bitmap(i, bitmap): what Tilemap#bitmaps[i] = bitmap does. */
static mrb_value tm_set_bitmap(mrb_state* mrb, mrb_value self)
{
	mrb_int i;
	mrb_value v;
	mrb_get_args(mrb, "io", &i, &v);
	Tilemap* t = tilemap_get(mrb, self);
	if (i < 0 || i >= 9) return v;
	t->bitmaps[i] = mrb_nil_p(v) ? NULL : bitmap_get(mrb, v);
	mrb_value keep = mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__bitmaps"));
	mrb_ary_set(mrb, keep, i, v);
	return v;
}

static mrb_value tm_get_bitmap(mrb_state* mrb, mrb_value self)
{
	mrb_int i;
	mrb_get_args(mrb, "i", &i);
	mrb_value keep = mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__bitmaps"));
	return mrb_ary_entry(keep, i);
}

static mrb_value tm_set_map_data(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	Tilemap* t = tilemap_get(mrb, self);
	t->map_data = rgss_table_get(mrb, v);
	rgss_keep(mrb, self, "@map_data", v);
	return v;
}

static mrb_value tm_set_flags(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	Tilemap* t = tilemap_get(mrb, self);
	t->flags = rgss_table_get(mrb, v);
	rgss_keep(mrb, self, "@flags", v);
	return v;
}

static mrb_value tm_set_flash_data(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	tilemap_get(mrb, self)->flash_data = mrb_nil_p(v) ? NULL : rgss_table_get(mrb, v);
	rgss_keep(mrb, self, "@flash_data", v);
	return v;
}

static mrb_value tm_set_viewport(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	Tilemap* t = tilemap_get(mrb, self);
	Drawable* vp = rgss_viewport_drawable(mrb, v);
	graphics_remove(&t->ground);
	graphics_remove(&t->upper);
	t->ground.viewport = t->upper.viewport = vp;
	graphics_add(&t->ground);
	graphics_add(&t->upper);
	rgss_keep(mrb, self, "@__viewport", v);
	return v;
}

static mrb_value tm_ivar(mrb_state* mrb, mrb_value self, const char* name)
{
	return mrb_iv_get(mrb, self, mrb_intern_cstr(mrb, name));
}
static mrb_value tm_map_data(mrb_state* mrb, mrb_value self) { return tm_ivar(mrb, self, "@map_data"); }
static mrb_value tm_flags(mrb_state* mrb, mrb_value self) { return tm_ivar(mrb, self, "@flags"); }
static mrb_value tm_flash_data(mrb_state* mrb, mrb_value self) { return tm_ivar(mrb, self, "@flash_data"); }
static mrb_value tm_viewport(mrb_state* mrb, mrb_value self) { return tm_ivar(mrb, self, "@__viewport"); }

static mrb_value tm_ox(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(tilemap_get(mrb, self)->ox); }
static mrb_value tm_oy(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(tilemap_get(mrb, self)->oy); }
static mrb_value tm_visible(mrb_state* mrb, mrb_value self) { return mrb_bool_value(tilemap_get(mrb, self)->visible); }

static mrb_value tm_set_ox(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	tilemap_get(mrb, self)->ox = (int)rgss_num(mrb, v);
	return v;
}
static mrb_value tm_set_oy(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	tilemap_get(mrb, self)->oy = (int)rgss_num(mrb, v);
	return v;
}
static mrb_value tm_set_visible(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	tilemap_get(mrb, self)->visible = mrb_test(v);
	return v;
}

void rgss_init_tilemap(mrb_state* mrb)
{
	struct RClass* c = mrb_define_class(mrb, "Tilemap", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", tm_init, MRB_ARGS_OPT(1));
	mrb_define_method(mrb, c, "dispose", tm_dispose, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "disposed?", tm_disposed, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "update", tm_update, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "__set_bitmap", tm_set_bitmap, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "__get_bitmap", tm_get_bitmap, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "map_data", tm_map_data, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "map_data=", tm_set_map_data, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "flags", tm_flags, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "flags=", tm_set_flags, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "passages", tm_flags, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "passages=", tm_set_flags, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "flash_data", tm_flash_data, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "flash_data=", tm_set_flash_data, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "viewport", tm_viewport, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "viewport=", tm_set_viewport, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "ox", tm_ox, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "ox=", tm_set_ox, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "oy", tm_oy, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "oy=", tm_set_oy, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "visible", tm_visible, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "visible=", tm_set_visible, MRB_ARGS_REQ(1));
}

#endif
