/*
 * Renderer. The scene is drawn at the game's own resolution into an off-screen texture
 * (game_tex), which is then scaled onto the 400x240 top screen. Freeze/transition keep a
 * copy (frozen_tex) and crossfade from it.
 *
 * Drawing is split between two CPU cores. The main one walks the game's sprites and tilemaps and
 * writes down the rectangles to draw (graphics_draw_quad and friends only record); then it goes
 * back to the game's scripts while the helper thread (worker.h) hands that list to the GPU. Only
 * one side uses citro2d/citro3d at a time: anything here that touches them, or what the list
 * points at, calls worker_wait first.
 */
#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ctlpanel.h"
#include "loadscreen.h"
#include "jit.h"
#include "log.h"
#include "pgo.h"
#include "prof.h"
#include "worker.h"
#include "rgss/bitmap.h"
#include "rgss/graphics.h"
#include "rgss/input.h"

#define TOP_W 400
#define TOP_H 240
#define BLACK C2D_Color32(0, 0, 0, 0xFF)

static C3D_RenderTarget* top;
static C3D_Tex game_tex, frozen_tex;
static C3D_RenderTarget* game_target;
static int tex_w, tex_h;
static bool targets_ready, frozen;

static unsigned frame_count;
static int screen_w = 544, screen_h = 416;
static int brightness = 255;

/* On-screen notice (graphics_notice), drawn with the system font. */
static C2D_TextBuf notice_buf;
static C2D_Text notice_text;
static u64 notice_ms, notice_start;
static bool notice_active;

static Drawable** list;
static int list_count, list_cap;

/* What to draw this frame, in order. */
typedef struct
{
	enum { CMD_QUAD, CMD_RECT, CMD_CLIP, CMD_BLEND } op;
	union
	{
		Quad quad;
		struct { Clip area; u32 color; } rect;
		Clip clip;   /* for the quads that follow */
		int blend;
	};
} Cmd;
static Cmd* cmds;
static int cmd_count, cmd_cap;
static int list_blend;   /* the state at the end of the list so far */
static Clip list_clip;
static unsigned next_serial;

/* Without mruby there are no bitmaps; bitmap.c overrides this when linked. */
__attribute__((weak)) void bitmap_free_pending(void) {}

static int pow2(int v)
{
	int p = 8;
	while (p < v) p <<= 1;
	return p;
}

/* ---------------------------------------------------------------- targets */

static void destroy_targets(void)
{
	if (!targets_ready) return;
	C3D_RenderTargetDelete(game_target);
	C3D_TexDelete(&game_tex);
	C3D_TexDelete(&frozen_tex);
	targets_ready = false;
}

static bool create_targets(void)
{
	tex_w = pow2(screen_w);
	tex_h = pow2(screen_h);
	/* Render targets must live in VRAM. The frozen copy is only sampled, so ordinary memory
	 * does (VRAM is just 6 MB); freeze fills it with a straight copy of the finished frame. */
	if (!C3D_TexInitVRAM(&game_tex, tex_w, tex_h, GPU_RGBA8))
	{
		log_printf("No VRAM for a %dx%d frame texture\n", tex_w, tex_h);
		return false;
	}
	if (!C3D_TexInit(&frozen_tex, tex_w, tex_h, GPU_RGBA8))
	{
		log_printf("No memory for the frozen-frame texture\n");
		C3D_TexDelete(&game_tex);
		return false;
	}
	C3D_TexSetFilter(&game_tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetFilter(&frozen_tex, GPU_LINEAR, GPU_LINEAR);
	game_target = C3D_RenderTargetCreateFromTex(&game_tex, GPU_TEXFACE_2D, 0, -1);
	if (!game_target)
	{
		log_printf("Couldn't make the frame texture a render target\n");
		C3D_TexDelete(&game_tex);
		C3D_TexDelete(&frozen_tex);
		return false;
	}
	targets_ready = true;
	return true;
}

static void gpu_blend(int type);

static C3D_Tex missing_tex;

bool graphics_init(void)
{
	if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) { log_printf("C3D_Init failed\n"); return false; }
	if (!C2D_Init(16384)) { log_printf("C2D_Init failed\n"); return false; }
	C2D_Prepare();
	top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	if (!top) { log_printf("Couldn't create the top-screen target\n"); return false; }
	if (!C3D_TexInit(&missing_tex, 8, 8, GPU_RGBA8)) { log_printf("No memory for the missing-texture texture\n"); return false; }
	/* RGBA8 texels are stored as 0xRRGGBBAA words; a solid colour needs no swizzling. */
	u32* texels = (u32*)missing_tex.data;
	for (int i = 0; i < 64; i++) texels[i] = 0xFF00FFFF;
	C3D_TexFlush(&missing_tex);
	C3D_TexSetFilter(&missing_tex, GPU_NEAREST, GPU_NEAREST);
	C3D_TexSetWrap(&missing_tex, GPU_REPEAT, GPU_REPEAT);
	return create_targets();
}

C3D_Tex* graphics_missing_tex(void) { return &missing_tex; }

void graphics_notice(const char* text, float seconds)
{
	worker_wait();
	if (!notice_buf && !(notice_buf = C2D_TextBufNew(256))) return;
	C2D_TextBufClear(notice_buf);
	if (!C2D_TextParse(&notice_text, notice_buf, text)) return;
	C2D_TextOptimize(&notice_text);
	notice_ms = (u64)(seconds * 1000);
	notice_start = 0;
	notice_active = true;
}

/* A dark box along the bottom of the top screen with the text centred; fades out over the last second. */
static void draw_notice(void)
{
	if (!notice_active) return;
	u64 now = osGetTime();
	if (!notice_start) notice_start = now;
	u64 shown = now - notice_start;
	if (shown >= notice_ms) { notice_active = false; return; }
	u64 left = notice_ms - shown;
	float a = left < 1000 ? left / 1000.0f : 1.0f;

	const float scale = 0.5f, pad = 6;
	float w, h;
	C2D_TextGetDimensions(&notice_text, scale, scale, &w, &h);
	float bw = w + pad * 2, bh = h + pad * 2;
	float bx = (TOP_W - bw) / 2, by = TOP_H - bh - 8;
	gpu_blend(0);
	C2D_DrawRectSolid(bx, by, 0.9f, bw, bh, C2D_Color32(0, 0, 0, (u8)(200 * a)));
	C2D_DrawText(&notice_text, C2D_WithColor | C2D_AlignCenter, TOP_W / 2.0f, by + pad, 1.0f, scale, scale,
	             C2D_Color32(0xFF, 0xE0, 0x60, (u8)(255 * a)));
}

void graphics_exit(void)
{
	worker_wait();
	destroy_targets();
	C3D_TexDelete(&missing_tex);
	if (notice_buf) { C2D_TextBufDelete(notice_buf); notice_buf = NULL; }
	notice_active = false;
	free(cmds);
	cmds = NULL;
	cmd_count = cmd_cap = 0;
	free(list);
	list = NULL;
	list_count = list_cap = 0;
	C2D_Fini();
	C3D_Fini();
}

/* ---------------------------------------------------------------- draw list */

/* realloc that evicts cached bitmaps and retries when the heap is full. The old block is kept on failure. */
static void* grow_block(void* p, size_t size)
{
	void* r = realloc(p, size);
	if (!r && bitmap_reclaim(size)) r = realloc(p, size);
	if (!r && bitmap_reclaim(0)) r = realloc(p, size);
	return r;
}

static Drawable** scratch;
static int scratch_cap;

void graphics_add(Drawable* d)
{
	if (list_count == list_cap)
	{
		int cap = list_cap ? list_cap * 2 : 256;
		Drawable** grown = grow_block(list, cap * sizeof(Drawable*));
		if (!grown)
		{
			log_printf("Out of memory: a drawable won't be shown\n");
			return;
		}
		list = grown;
		list_cap = cap;
	}
	/* Reserve the frame's sort space now, so drawing never has to allocate. */
	int need = list_cap * 2 + 1;
	if (need > scratch_cap)
	{
		Drawable** grown = grow_block(scratch, need * sizeof(Drawable*));
		if (grown) { scratch = grown; scratch_cap = need; }
	}
	d->serial = next_serial++;
	list[list_count++] = d;
}

void graphics_remove(Drawable* d)
{
	for (int i = 0; i < list_count; i++)
		if (list[i] == d)
		{
			list[i] = list[--list_count];
			return;
		}
}

static int by_z(const void* a, const void* b)
{
	const Drawable* x = *(Drawable* const*)a;
	const Drawable* y = *(Drawable* const*)b;
	if (x->z != y->z) return x->z < y->z ? -1 : 1;
	return x->serial < y->serial ? -1 : x->serial > y->serial;
}

/* ---------------------------------------------------------------- recording */

static Cmd* add_cmd(int op)
{
	if (cmd_count == cmd_cap)
	{
		/* Plain realloc: no eviction while the frame is being put together. */
		int cap = cmd_cap ? cmd_cap * 2 : 2048;
		Cmd* grown = realloc(cmds, cap * sizeof(Cmd));
		if (!grown)
		{
			static bool logged;
			if (!logged) log_printf("Out of memory for the draw list: parts of the picture are missing\n");
			logged = true;
			return NULL;
		}
		cmds = grown;
		cmd_cap = cap;
	}
	Cmd* c = &cmds[cmd_count++];
	c->op = op;
	return c;
}

void graphics_set_blend(int type)
{
	if (type == list_blend) return;
	Cmd* c = add_cmd(CMD_BLEND);
	if (c) list_blend = c->blend = type;
}

void graphics_draw_quad(const Quad* q, const Clip* clip)
{
	if (q->angle == 0 && (q->x >= clip->x1 || q->y >= clip->y1 || q->x + q->w <= clip->x0 || q->y + q->h <= clip->y0)) return;
	if (memcmp(clip, &list_clip, sizeof(Clip)) != 0)
	{
		Cmd* c = add_cmd(CMD_CLIP);
		if (!c) return;
		c->clip = list_clip = *clip;
	}
	Cmd* c = add_cmd(CMD_QUAD);
	if (c) c->quad = *q;
}

void graphics_fill(const Clip* a, u32 color)
{
	if (a->x1 <= a->x0 || a->y1 <= a->y0) return;
	Cmd* c = add_cmd(CMD_RECT);
	if (!c) return;
	c->rect.area = *a;
	c->rect.color = color;
}

/* ---------------------------------------------------------------- drawing (helper thread) */

static int current_blend = -1;

static void gpu_blend(int type)
{
	if (type == current_blend) return;
	C2D_Flush();
	switch (type)
	{
	case 1:   /* add */
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
		break;
	case 2:   /* subtract: dst - src */
		C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
		break;
	default:
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
		type = 0;
		break;
	}
	current_blend = type;
}

static void gpu_quad(const Quad* q, const Clip* clip)
{
	Tex3DS_SubTexture sub;
	C2D_DrawParams p;
	memset(&p, 0, sizeof(p));
	p.depth = 0.5f;

	if (q->angle == 0)
	{
		float x0 = q->x, y0 = q->y, x1 = q->x + q->w, y1 = q->y + q->h;
		float cx0 = x0 > clip->x0 ? x0 : clip->x0, cy0 = y0 > clip->y0 ? y0 : clip->y0;
		float cx1 = x1 < clip->x1 ? x1 : clip->x1, cy1 = y1 < clip->y1 ? y1 : clip->y1;
		if (cx0 >= cx1 || cy0 >= cy1) return;
		float fl = (cx0 - x0) / q->w, fr = (cx1 - x0) / q->w;
		float ft = (cy0 - y0) / q->h, fb = (cy1 - y0) / q->h;
		sub.left = q->u0 + (q->u1 - q->u0) * fl;
		sub.right = q->u0 + (q->u1 - q->u0) * fr;
		sub.top = q->v0 + (q->v1 - q->v0) * ft;
		sub.bottom = q->v0 + (q->v1 - q->v0) * fb;
		p.pos.x = cx0; p.pos.y = cy0; p.pos.w = cx1 - cx0; p.pos.h = cy1 - cy0;
	}
	else
	{
		sub.left = q->u0; sub.right = q->u1; sub.top = q->v0; sub.bottom = q->v1;
		p.pos.x = q->px; p.pos.y = q->py; p.pos.w = q->w; p.pos.h = q->h;
		p.center.x = q->px - q->x;
		p.center.y = q->py - q->y;
		p.angle = q->angle;
	}
	sub.width = (u16)fabsf(p.pos.w);
	sub.height = (u16)fabsf(p.pos.h);

	C2D_ImageTint tint;
	for (int i = 0; i < 4; i++) { tint.corners[i].color = q->tint_color; tint.corners[i].blend = q->tint_blend; }
	C2D_Image img = { q->tex, &sub };
	C2D_DrawImage(img, &p, &tint);
}

static void gpu_list(void)
{
	C2D_TargetClear(game_target, BLACK);
	C2D_SceneBegin(game_target);
	gpu_blend(0);
	Clip clip = { 0, 0, 0, 0 };
	for (const Cmd *c = cmds, *end = cmds + cmd_count; c < end; c++)
		switch (c->op)
		{
		case CMD_QUAD: gpu_quad(&c->quad, &clip); break;
		case CMD_CLIP: clip = c->clip; break;
		case CMD_BLEND: gpu_blend(c->blend); break;
		case CMD_RECT:
		{
			const Clip* a = &c->rect.area;
			C2D_DrawRectSolid(a->x0, a->y0, 0.5f, a->x1 - a->x0, a->y1 - a->y0, c->rect.color);
			break;
		}
		}
}

/* ---------------------------------------------------------------- scene */

static Drawable** take_scratch(int n)
{
	if (n > scratch_cap)
	{
		/* graphics_add reserves this up front; no eviction mid-frame. */
		Drawable** grown = realloc(scratch, n * 2 * sizeof(Drawable*));
		if (!grown) return NULL;
		scratch = grown;
		scratch_cap = n * 2;
	}
	return scratch;
}

static void render_viewport(Drawable* vp, const Clip* screen, Drawable** children, int nchildren)
{
	Clip area;
	float ox, oy;
	bool visible;
	vp->viewport_area(vp, &area, &ox, &oy, &visible);
	if (!visible) return;
	if (area.x0 < screen->x0) area.x0 = screen->x0;
	if (area.y0 < screen->y0) area.y0 = screen->y0;
	if (area.x1 > screen->x1) area.x1 = screen->x1;
	if (area.y1 > screen->y1) area.y1 = screen->y1;
	if (area.x0 >= area.x1 || area.y0 >= area.y1) return;

	for (int i = 0; i < nchildren; i++) children[i]->draw(children[i], ox, oy, &area);
	graphics_set_blend(0);
	if (vp->viewport_effects) vp->viewport_effects(vp, &area);
	graphics_set_blend(0);
}

/* Fills in the draw list. */
static void record_scene(void)
{
	cmd_count = 0;
	list_blend = 0;
	list_clip = (Clip){ 0, 0, 0, 0 };
	Clip screen = { 0, 0, (float)screen_w, (float)screen_h };

	/* Top level: viewports and viewport-less drawables, by z. Children are grouped after them. */
	Drawable** all = take_scratch(list_count * 2 + 1);
	if (!all) return; /* out of memory: leave the frame black rather than crash */
	int ntop = 0;
	for (int i = 0; i < list_count; i++)
		if (!list[i]->viewport) all[ntop++] = list[i];
	qsort(all, ntop, sizeof(Drawable*), by_z);

	Drawable** kids = all + ntop;
	for (int t = 0; t < ntop; t++)
	{
		Drawable* d = all[t];
		if (!d->is_viewport)
		{
			d->draw(d, 0, 0, &screen);
			continue;
		}
		int nk = 0;
		for (int i = 0; i < list_count; i++)
			if (list[i]->viewport == d) kids[nk++] = list[i];
		qsort(kids, nk, sizeof(Drawable*), by_z);
		render_viewport(d, &screen, kids, nk);
	}
	graphics_set_blend(0);
}

static void game_image(C3D_Tex* tex, Tex3DS_SubTexture* sub, C2D_Image* img)
{
	sub->width = screen_w;
	sub->height = screen_h;
	sub->left = 0;
	sub->right = (float)screen_w / tex_w;
	sub->top = 1.0f;
	sub->bottom = 1.0f - (float)screen_h / tex_h;
	img->tex = tex;
	img->subtex = sub;
}

/* Where the game's screen lands on the top screen: scaled to fit, centred. */
static void game_rect(C2D_DrawParams* p)
{
	float scale = (float)TOP_W / screen_w;
	if ((float)TOP_H / screen_h < scale) scale = (float)TOP_H / screen_h;
	memset(p, 0, sizeof(*p));
	p->pos.w = screen_w * scale;
	p->pos.h = screen_h * scale;
	p->pos.x = (TOP_W - p->pos.w) / 2;
	p->pos.y = (TOP_H - p->pos.h) / 2;
	p->depth = 0.5f;
}

/* One frame for the helper thread: draw the list to game_tex if `scene`, show `base` with `overlay`
 * on top at overlay_alpha (0..1), then apply brightness. */
static struct
{
	bool scene;
	C3D_Tex *base, *overlay;
	float overlay_alpha;
	int brightness;
	u64 ticks;   /* time it took */
} job;

static void present(C3D_Tex* base, C3D_Tex* overlay, float overlay_alpha, int brightness)
{
	C2D_TargetClear(top, BLACK);
	C2D_SceneBegin(top);
	gpu_blend(0);

	C2D_DrawParams p;
	game_rect(&p);
	Tex3DS_SubTexture sub;
	C2D_Image img;
	game_image(base, &sub, &img);
	C2D_DrawImage(img, &p, NULL);

	if (overlay && overlay_alpha > 0)
	{
		C2D_ImageTint tint;
		C2D_AlphaImageTint(&tint, overlay_alpha);
		game_image(overlay, &sub, &img);
		C2D_DrawImage(img, &p, &tint);
	}
	if (brightness < 255)
		C2D_DrawRectSolid(p.pos.x, p.pos.y, 0.5f, p.pos.w, p.pos.h, C2D_Color32(0, 0, 0, 255 - brightness));
	draw_notice();
}

static void draw_frame(void* arg)
{
	(void)arg;
	u64 t = svcGetSystemTick();
	current_blend = -1;
	if (job.scene) gpu_list();
	present(job.base, job.overlay, job.overlay_alpha, job.brightness);
	C3D_FrameEnd(0);
	job.ticks = svcGetSystemTick() - t;
}

/* Sends off the frame begin_frame started. */
static void submit_frame(bool scene, C3D_Tex* base, C3D_Tex* overlay, float overlay_alpha)
{
	job.scene = scene;
	job.base = base;
	job.overlay = overlay;
	job.overlay_alpha = overlay_alpha;
	job.brightness = brightness;
	worker_start(draw_frame, NULL);
}

/* At most one frame per screen refresh, but a late frame doesn't wait for the next refresh on top:
 * C3D_FRAME_SYNCDRAW always does, which cost a slow game up to 16 ms a frame. The finished image
 * still only replaces the old one at a refresh. */
static void begin_frame(void)
{
	static u32 last_refresh;
	worker_wait();
	C3D_FrameBegin(C3D_FrameCounter(0) == last_refresh ? C3D_FRAME_SYNCDRAW : 0);
	last_refresh = C3D_FrameCounter(0);
	bitmap_free_pending();
}

#ifdef HAVE_MRUBY
void mrb_eval_cache_stats(unsigned* hits, unsigned* misses);   /* mruby-eval (patched) */
#endif

/* Frame timing, logged every 300 frames: time in game code (between updates), listing what to
 * draw, and waiting for the last frame (helper thread, GPU and vsync). "core2" is the helper
 * thread's time, which runs alongside the game code. */
static u64 t_last_end, t_script, t_build, t_wait, t_helper, t_log;
static int t_frames;

static void timing_log(void)
{
	u64 now = svcGetSystemTick();
	if (!t_log) t_log = now;
	if (++t_frames < 300 && now - t_log < 5ull * SYSCLOCK_ARM11) return;
	t_log = now;
	double ms = 1000.0 / SYSCLOCK_ARM11 / t_frames;
	/* Evals since the last line: from memory, and compiled or read from the SD card (slow). */
	unsigned hits = 0, misses = 0;
#ifdef HAVE_MRUBY
	static unsigned last_hits, last_misses;
	mrb_eval_cache_stats(&hits, &misses);
	unsigned h = hits, m = misses;
	hits -= last_hits; misses -= last_misses;
	last_hits = h; last_misses = m;
	static unsigned last_methods;
	unsigned methods, code, data;
	jit_stats(&methods, &code, &data);
	if (methods > last_methods + 20) log_printf("JIT: %u methods, %u KB code, %u KB data\n", last_methods = methods, code / 1024, data / 1024);
#endif
	log_printf("frames %d, ms each: script %.1f  draw %.1f  wait %.1f  (core2 %.1f gpu %.1f)  evals %u mem %u slow\n", t_frames,
	           t_script * ms, t_build * ms, t_wait * ms, t_helper * ms, C3D_GetDrawingTime(), hits, misses);
	t_frames = 0;
	t_script = t_build = t_wait = t_helper = 0;
}

bool graphics_update(void)
{
	u64 t0 = svcGetSystemTick();
	worker_wait();   /* aptMainLoop may hand the GPU to the HOME Menu */
	t_helper += job.ticks;
	job.ticks = 0;
	if (!aptMainLoop()) return false;
	if (t_last_end) t_script += t0 - t_last_end;
	loadscreen_frame(t_last_end ? (double)(t0 - t_last_end) * 1000.0 / SYSCLOCK_ARM11 : 1e9);
	begin_frame();
	u64 t1 = svcGetSystemTick();
	if (!frozen) record_scene();
	submit_frame(!frozen, frozen ? &frozen_tex : &game_tex, NULL, 0);
	t_last_end = svcGetSystemTick();
	t_wait += t1 - t0;
	t_build += t_last_end - t1;
	timing_log();
	prof_frame();
	frame_count++;
	log_screen_update();
	input_poll();
	pgo_update();
	if (ctlpanel_update())   /* the game was paused: don't count that as a slow frame */
	{
		t_last_end = svcGetSystemTick();
		prof_skip();
	}
	return true;
}

static void finish_frame(void)   /* wait until the GPU has drawn the last frame */
{
	worker_wait();
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C3D_FrameEnd(0);
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C3D_FrameEnd(0);
}

void graphics_snap(uint8_t* px)
{
	if (!frozen) finish_frame();
	/* 8x8 tiles with pixels in Morton order, as in bitmap.c's swizzle_rows */
	const u32* src = frozen ? frozen_tex.data : game_tex.data;
	for (int y = 0; y < screen_h; y++)
	{
		const u32 base = ((y >> 3) * (tex_w >> 3)) << 6;
		const u32 ybits = ((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3);
		for (int x = 0; x < screen_w; x++, px += 4)
		{
			u32 c = src[base + ((x >> 3) << 6) + ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2) | ybits)];
			px[0] = c >> 24;
			px[1] = c >> 16;
			px[2] = c >> 8;
			px[3] = 255;
		}
	}
}

void graphics_freeze(void)
{
	if (frozen) return;
	finish_frame();
	/* same size, same tiled layout */
	memcpy(frozen_tex.data, game_tex.data, game_tex.size);
	C3D_TexFlush(&frozen_tex);
	frozen = true;
}

bool graphics_transition(int duration)
{
	if (!frozen) return true;
	frozen = false;
	for (int i = 1; i <= duration; i++)
	{
		worker_wait();
		if (!aptMainLoop()) return false;
		begin_frame();
		record_scene();
		submit_frame(true, &game_tex, &frozen_tex, 1.0f - (float)i / duration);
		frame_count++;
	}
	return true;
}

/* ---------------------------------------------------------------- properties */

unsigned graphics_frame_count(void) { return frame_count; }
void graphics_set_frame_count(unsigned n) { frame_count = n; }
int graphics_width(void) { return screen_w; }
int graphics_height(void) { return screen_h; }

void graphics_resize_screen(int width, int height)
{
	/* RGSS3 allows up to 640x480; games that patch the DLL go larger, so allow that too. */
	if (width < 1 || height < 1 || width > 1024 || height > 1024) return;
	if (width == screen_w && height == screen_h) return;
	/* Let the GPU finish with the old targets before deleting them. */
	begin_frame();
	C3D_FrameEnd(0);
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C3D_FrameEnd(0);
	destroy_targets();
	screen_w = width;
	screen_h = height;
	if (!create_targets()) log_printf("Couldn't allocate a %dx%d screen\n", width, height);
	frozen = false;
}

int graphics_brightness(void) { return brightness; }

void graphics_set_brightness(int value)
{
	brightness = value < 0 ? 0 : value > 255 ? 255 : value;
}
