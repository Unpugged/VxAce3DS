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

#include "controls.h"
#include "ctlpanel.h"
#include "heapcheck.h"
#include "perf.h"
#include "loadscreen.h"
#include "jit.h"
#include "log.h"
#include "pgo.h"
#include "prof.h"
#include "worker.h"
#include "rgss/bitmap.h"
#include "rgss/graphics.h"
#include "rgss/input.h"
#include "rgss/zoom.h"

/* GPU commands of one frame. Each switch to another texture takes about 200 bytes. */
#define GPU_COMMAND_BYTES (1024 * 1024)

#define TOP_W 400
#define TOP_H 240
#define BLACK C2D_Color32(0, 0, 0, 0xFF)

static C3D_RenderTarget* top;
static C3D_Tex game_tex, frozen_tex;
static GPU_TEXCOLOR frame_fmt = GPU_RGBA8;   /* GPU_RGB565 when a 32-bit frame doesn't fit in VRAM */
static C3D_RenderTarget* game_target;
static int tex_w, tex_h;
static int target_h;   /* rows of the frame textures that exist and are drawn to; tex_h is only how the GPU counts */
static bool targets_ready, frozen;
static C3D_Tex map_tex;   /* a running transition's picture, as alpha, at half the screen's size */
static float map_vague;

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
	enum { CMD_QUAD, CMD_RECT, CMD_CLIP, CMD_BLEND, CMD_TONE, CMD_ZOOM } op;
	union
	{
		Quad quad;
		struct { Clip area; u32 color; } rect;
		Clip clip;   /* for the quads that follow */
		int blend;
		Tint tone;
		bool zoom;   /* whether what follows is on the zoomed map (job.view) */
	};
} Cmd;
static Cmd* cmds;
static int cmd_count, cmd_cap;
static int list_blend;   /* the state at the end of the list so far */
static Clip list_clip;
static Tint list_tone;
static float list_gray;   /* from the viewports over what is being listed */
static unsigned next_serial;
static ZoomView view;     /* of the list so far; the helper thread reads it too */
static bool list_zoom;

/* Without mruby there are no bitmaps; bitmap.c overrides this when linked. */
__attribute__((weak)) void zoom_frame(Drawable** l, int n, ZoomView* v) { (void)l; (void)n; v->on = false; }
__attribute__((weak)) void bitmap_free_pending(void) {}
__attribute__((weak)) bool bitmap_free_linear(size_t need) { (void)need; return false; }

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

/* A texture of which only the first target_h rows have memory. Nothing may sample below them. */
static bool frame_tex_init(C3D_Tex* tex, GPU_TEXCOLOR fmt, bool vram)
{
	size_t size = (size_t)tex_w * target_h * (fmt == GPU_RGBA8 ? 4 : 2);
	void* data = vram ? vramAlloc(size) : linearAlloc(size);
	if (!data) return false;
	memset(tex, 0, sizeof(*tex));
	tex->data = data;
	tex->fmt = fmt;
	tex->size = size;
	tex->width = (u16)tex_w;
	tex->height = (u16)tex_h;
	C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
	return true;
}

static bool create_targets(void)
{
	tex_w = pow2(screen_w);
	tex_h = pow2(screen_h);
	/* Only as tall as the game, plus a few rows for the filter at the edge. This saves memory, and a New 3DS
	 * drew nothing in the top 128 rows of an 800x608 game when its target was the whole 1024x1024 texture. */
	target_h = (screen_h + 15) & ~7;
	if (target_h > tex_h) target_h = tex_h;
	/* Render targets must live in VRAM. The frozen copy is only sampled, so ordinary memory
	 * does (VRAM is just 6 MB); freeze fills it with a straight copy of the finished frame. */
	frame_fmt = GPU_RGBA8;
	if (!frame_tex_init(&game_tex, GPU_RGBA8, true))
	{
		/* VRAM is two banks of 3 MB, so a screen above about 1024x700 doesn't fit at 32 bits. The frame is
		 * shown scaled down on the 400x240 top screen, where the colour depth lost at 16 barely shows. */
		if (!frame_tex_init(&game_tex, GPU_RGB565, true))
		{
			log_printf("No VRAM for a %dx%d frame texture\n", tex_w, target_h);
			return false;
		}
		frame_fmt = GPU_RGB565;
	}
	log_printf("Screen %dx%d: %d-bit frame texture, %dx%d at %p\n", screen_w, screen_h, frame_fmt == GPU_RGBA8 ? 32 : 16, tex_w, target_h, game_tex.data);
	if (!frame_tex_init(&frozen_tex, frame_fmt, false))
	{
		log_printf("No memory for the frozen-frame texture\n");
		C3D_TexDelete(&game_tex);
		return false;
	}
	game_target = C3D_RenderTargetCreateFromTex(&game_tex, GPU_TEXFACE_2D, 0, -1);
	if (!game_target)
	{
		log_printf("Couldn't make the frame texture a render target\n");
		C3D_TexDelete(&game_tex);
		C3D_TexDelete(&frozen_tex);
		return false;
	}
	game_target->frameBuf.height = (u16)target_h;
	targets_ready = true;
	return true;
}

static void gpu_blend(int type);

static C3D_Tex missing_tex;

bool graphics_init(void)
{
	if (!C3D_Init(GPU_COMMAND_BYTES)) { log_printf("C3D_Init failed\n"); return false; }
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

void graphics_set_tone(const Tint* tone)
{
	Tint t = tone ? *tone : (Tint){ 0, 0, 0, 0 };
	t.gray = 1.0f - (1.0f - t.gray) * (1.0f - list_gray);
	if (memcmp(&t, &list_tone, sizeof(Tint)) == 0) return;
	Cmd* c = add_cmd(CMD_TONE);
	if (c) c->tone = list_tone = t;
}

/* Whether the things that follow are on the zoomed map. Their coordinates stay the game's own. */
static void set_zoom(bool on)
{
	if (on == list_zoom) return;
	Cmd* c = add_cmd(CMD_ZOOM);
	if (c) list_zoom = c->zoom = on;
}

/* An area of the screen, in the coordinates of the zoomed map, and the other way around. */
static Clip to_map(const Clip* a)
{
	return (Clip){ view.x + a->x0 / view.scale_x, view.y + a->y0 / view.scale_y, view.x + a->x1 / view.scale_x, view.y + a->y1 / view.scale_y };
}
static Clip to_screen(const Clip* a)
{
	return (Clip){ (a->x0 - view.x) * view.scale_x, (a->y0 - view.y) * view.scale_y, (a->x1 - view.x) * view.scale_x, (a->y1 - view.y) * view.scale_y };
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
	if (list_gray > 0)
	{
		float r = color & 255, g = color >> 8 & 255, b = color >> 16 & 255, y = r * 0.299f + g * 0.587f + b * 0.114f;
		color = C2D_Color32((u8)(r + (y - r) * list_gray + 0.5f), (u8)(g + (y - g) * list_gray + 0.5f), (u8)(b + (y - b) * list_gray + 0.5f), color >> 24);
	}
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

/* Tones, done in the GPU's colour combiner. citro2d only sets stages 0-3, and only when it changes between
 * pictures and plain shapes, so for a toned picture all six stages are replaced once it has queued the
 * picture (gpu_quad), and put back before anything that isn't toned. */
static Tint tone_now;
static bool tone_stale;   /* citro2d's own stages are set, or an older tone's */

static u32 unit_color(float r, float g, float b, float a)
{
	return C2D_Color32((u8)(r * 255.0f + 0.5f), (u8)(g * 255.0f + 0.5f), (u8)(b * 255.0f + 0.5f), (u8)(a * 255.0f + 0.5f));
}

static bool toned(void) { return tone_now.red != 0 || tone_now.green != 0 || tone_now.blue != 0 || tone_now.gray != 0; }

static void set_stages(void)
{
	const Tint* t = &tone_now;
	C3D_TexEnv* env[6];
	for (int i = 0; i < 6; i++) C3D_TexEnvInit(env[i] = C3D_GetTexEnv(i));
	C3D_TexEnvSrc(env[0], C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
	C3D_TexEnvFunc(env[0], C3D_Alpha, GPU_MODULATE);
	if (!toned())   /* as citro2d has it: the picture, mixed with the tint colour */
	{
		C3D_TexEnvSrc(env[0], C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_TEXTURE3);
		C3D_TexEnvOpRgb(env[0], GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_ONE_MINUS_SRC_ALPHA);
		C3D_TexEnvFunc(env[0], C3D_RGB, GPU_INTERPOLATE);
		return;
	}
	if (t->gray > 0)
	{
		/* Brightness as a dot product, which the GPU takes of colours moved to 0.5..1. Then the mix. */
		C3D_TexEnvSrc(env[0], C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, GPU_CONSTANT);
		C3D_TexEnvFunc(env[0], C3D_RGB, GPU_MULTIPLY_ADD);
		C3D_TexEnvColor(env[0], 0x808080);
		C3D_TexEnvSrc(env[1], C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
		C3D_TexEnvFunc(env[1], C3D_RGB, GPU_DOT3_RGB);
		C3D_TexEnvColor(env[1], 0x8ecaa6);
		C3D_TexEnvSrc(env[2], C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE0, GPU_CONSTANT);
		C3D_TexEnvOpRgb(env[2], GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
		C3D_TexEnvFunc(env[2], C3D_RGB, GPU_INTERPOLATE);
		C3D_TexEnvColor(env[2], unit_color(0, 0, 0, t->gray));
	}
	else C3D_TexEnvSrc(env[0], C3D_RGB, GPU_TEXTURE0, 0, 0);
	if (t->red > 0 || t->green > 0 || t->blue > 0)
	{
		C3D_TexEnvSrc(env[3], C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
		C3D_TexEnvFunc(env[3], C3D_RGB, GPU_ADD);
		C3D_TexEnvColor(env[3], unit_color(fmaxf(t->red, 0), fmaxf(t->green, 0), fmaxf(t->blue, 0), 0));
	}
	if (t->red < 0 || t->green < 0 || t->blue < 0)
	{
		C3D_TexEnvSrc(env[4], C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
		C3D_TexEnvFunc(env[4], C3D_RGB, GPU_SUBTRACT);
		C3D_TexEnvColor(env[4], unit_color(fmaxf(-t->red, 0), fmaxf(-t->green, 0), fmaxf(-t->blue, 0), 0));
	}
	C3D_TexEnvSrc(env[5], C3D_RGB, GPU_PREVIOUS, GPU_PRIMARY_COLOR, GPU_TEXTURE3);
	C3D_TexEnvOpRgb(env[5], GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_ONE_MINUS_SRC_ALPHA);
	C3D_TexEnvFunc(env[5], C3D_RGB, GPU_INTERPOLATE);
}

static void gpu_tone(const Tint* tone)
{
	C2D_Flush();
	bool was = toned();
	tone_now = *tone;
	tone_stale = toned();
	if (was && !tone_stale) set_stages();
}

static bool gpu_zoomed;

static void gpu_zoom(bool on)
{
	C2D_Flush();
	C2D_ViewReset();
	if (on)
	{
		C2D_ViewTranslate(-view.x * view.scale_x, -view.y * view.scale_y);
		C2D_ViewScale(view.scale_x, view.scale_y);
	}
	gpu_zoomed = on;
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
	/* Turned pictures can't be cut to the clip area beforehand, so the GPU does it. */
	Clip c = q->angle != 0 && gpu_zoomed ? to_screen(clip) : *clip;
	bool cut = q->angle != 0 && (c.x0 > 0.5f || c.y0 > 0.5f || c.x1 < screen_w - 0.5f || c.y1 < screen_h - 0.5f);
	if (cut)
	{
		c = (Clip){ fmaxf(c.x0, 0), fmaxf(c.y0, 0), fminf(c.x1, screen_w), fminf(c.y1, screen_h) };
		if (c.x0 >= c.x1 || c.y0 >= c.y1) return;
		C2D_Flush();
		C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)c.x0, (u32)(target_h - c.y1), (u32)c.x1, (u32)(target_h - c.y0));
	}
	C2D_DrawImage(img, &p, &tint);
	if (tone_stale)
	{
		set_stages();
		tone_stale = false;
	}
	if (cut)
	{
		C2D_Flush();
		C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
	}
}

/* Whether the GPU command list has room for one more piece; running out stops the program. */
static bool commands_full;   /* logged by the main thread */
static bool gpu_has_room(void)
{
	u32 *buffer, size, used;
	GPUCMD_GetBuffer(&buffer, &size, &used);
	if (used + 4096 < size) return true;
	commands_full = true;
	return false;
}

static void gpu_list(void)
{
	/* citro2d puts the colour in RGBA8's order whatever the target's format; BLACK would be blue in RGB565. */
	C2D_TargetClear(game_target, frame_fmt == GPU_RGBA8 ? BLACK : 0);
	C2D_SceneBegin(game_target);
	gpu_blend(0);
	Clip clip = { 0, 0, 0, 0 };
	tone_now = (Tint){ 0, 0, 0, 0 };
	tone_stale = false;
	for (const Cmd *c = cmds, *end = cmds + cmd_count; c < end && gpu_has_room(); c++)
		switch (c->op)
		{
		case CMD_QUAD: gpu_quad(&c->quad, &clip); break;
		case CMD_CLIP: clip = c->clip; break;
		case CMD_BLEND: gpu_blend(c->blend); break;
		case CMD_TONE: gpu_tone(&c->tone); break;
		case CMD_ZOOM: gpu_zoom(c->zoom); break;
		case CMD_RECT:
		{
			const Clip* a = &c->rect.area;
			if (toned())   /* shapes aren't */
			{
				Tint keep = tone_now;
				gpu_tone(&(Tint){ 0, 0, 0, 0 });
				tone_now = keep;
				tone_stale = true;
			}
			C2D_DrawRectSolid(a->x0, a->y0, 0.5f, a->x1 - a->x0, a->y1 - a->y0, c->rect.color);
			break;
		}
		}
	gpu_tone(&(Tint){ 0, 0, 0, 0 });
	if (gpu_zoomed) gpu_zoom(false);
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

/* A viewport's grey applies to the finished picture below it, whatever that belongs to. Here it's given to the
 * things drawn before it instead, which comes to the same: each is drawn greyer where that viewport covers it. */
#define MAX_GRAYS 16
static struct { Clip area; float gray; } grays[MAX_GRAYS];   /* bottom to top; areas of the screen, after zooming */
static int ngrays;

/* Draws d (or, if effects, its viewport effects) inside clip, under grays[from..]. */
static void draw_under(Drawable* d, bool effects, float ox, float oy, const Clip* clip, int from, float gray)
{
	if (clip->x0 >= clip->x1 || clip->y0 >= clip->y1) return;
	for (int i = from; i < ngrays; i++)
	{
		Clip there = list_zoom ? to_map(&grays[i].area) : grays[i].area;
		const Clip* a = &there;
		Clip in = { fmaxf(clip->x0, a->x0), fmaxf(clip->y0, a->y0), fminf(clip->x1, a->x1), fminf(clip->y1, a->y1) };
		if (in.x0 >= in.x1 || in.y0 >= in.y1) continue;
		draw_under(d, effects, ox, oy, &(Clip){ clip->x0, clip->y0, clip->x1, in.y0 }, i + 1, gray);
		draw_under(d, effects, ox, oy, &(Clip){ clip->x0, in.y1, clip->x1, clip->y1 }, i + 1, gray);
		draw_under(d, effects, ox, oy, &(Clip){ clip->x0, in.y0, in.x0, in.y1 }, i + 1, gray);
		draw_under(d, effects, ox, oy, &(Clip){ in.x1, in.y0, clip->x1, in.y1 }, i + 1, gray);
		draw_under(d, effects, ox, oy, &in, i + 1, 1.0f - (1.0f - gray) * (1.0f - grays[i].gray));
		return;
	}
	list_gray = gray;
	graphics_set_tone(NULL);
	if (effects)
	{
		graphics_set_blend(0);
		d->viewport_effects(d, clip);
		graphics_set_blend(0);
	}
	else d->draw(d, ox, oy, clip);
	list_gray = 0;
}

/* The viewport's area on the screen and the offset of its contents; false if none of it shows. */
static bool viewport_shown(Drawable* vp, const Clip* screen, Clip* area, float* ox, float* oy)
{
	bool visible;
	vp->viewport_area(vp, area, ox, oy, &visible);
	if (!visible) return false;
	if (area->x0 < screen->x0) area->x0 = screen->x0;
	if (area->y0 < screen->y0) area->y0 = screen->y0;
	if (area->x1 > screen->x1) area->x1 = screen->x1;
	if (area->y1 > screen->y1) area->y1 = screen->y1;
	return area->x0 < area->x1 && area->y0 < area->y1;
}

static Clip full_screen, map_screen;   /* the limits for things on the screen and on the zoomed map */
static const Clip* limits_of(const Drawable* d) { return view.on && d->on_map ? &map_screen : &full_screen; }

/* first_gray: the first of grays[] that isn't below this viewport. */
static void render_viewport(Drawable* vp, const Clip* screen, Drawable** children, int nchildren, int first_gray)
{
	Clip area;
	float ox, oy;
	if (!viewport_shown(vp, screen, &area, &ox, &oy)) return;
	for (int i = 0; i < nchildren; i++)
	{
		/* Something on the map in a viewport that isn't, or the other way around: only the limits differ. */
		Clip limits = area;
		bool on_map = view.on && children[i]->on_map;
		set_zoom(on_map);
		if (on_map != (view.on && vp->on_map) && !viewport_shown(vp, on_map ? &map_screen : &full_screen, &limits, &ox, &oy)) continue;
		draw_under(children[i], false, ox, oy, &limits, first_gray, 0);
	}
	set_zoom(view.on && vp->on_map);
	if (vp->viewport_gray && vp->viewport_gray(vp) > 0) first_gray++;   /* its own colours go on after its grey */
	if (vp->viewport_effects) draw_under(vp, true, 0, 0, &area, first_gray, 0);
}

/* Fills in the draw list. */
static void record_scene(void)
{
	cmd_count = 0;
	list_blend = 0;
	list_clip = (Clip){ 0, 0, 0, 0 };
	list_tone = (Tint){ 0, 0, 0, 0 };
	list_gray = 0;
	zoom_frame(list, list_count, &view);
	list_zoom = false;
	full_screen = (Clip){ 0, 0, (float)screen_w, (float)screen_h };
	map_screen = view.on ? (Clip){ view.x, view.y, view.x + view.w, view.y + view.h } : full_screen;

	/* Top level: viewports and viewport-less drawables, by z. Children are grouped after them. */
	Drawable** all = take_scratch(list_count * 2 + 1);
	if (!all) return; /* out of memory: leave the frame black rather than crash */
	int ntop = 0;
	for (int i = 0; i < list_count; i++)
		if (!list[i]->viewport) all[ntop++] = list[i];
	qsort(all, ntop, sizeof(Drawable*), by_z);

	ngrays = 0;
	int first_gray = 0;
	for (int t = 0; t < ntop && ngrays < MAX_GRAYS; t++)
	{
		float ox, oy, gray = all[t]->is_viewport && all[t]->viewport_gray ? all[t]->viewport_gray(all[t]) : 0;
		if (gray <= 0 || !viewport_shown(all[t], limits_of(all[t]), &grays[ngrays].area, &ox, &oy)) continue;
		if (view.on && all[t]->on_map) grays[ngrays].area = to_screen(&grays[ngrays].area);
		grays[ngrays++].gray = gray;
	}

	Drawable** kids = all + ntop;
	for (int t = 0; t < ntop; t++)
	{
		Drawable* d = all[t];
		if (!d->is_viewport)
		{
			set_zoom(view.on && d->on_map);
			draw_under(d, false, 0, 0, limits_of(d), first_gray, 0);
			continue;
		}
		int nk = 0;
		for (int i = 0; i < list_count; i++)
			if (list[i]->viewport == d) kids[nk++] = list[i];
		qsort(kids, nk, sizeof(Drawable*), by_z);
		render_viewport(d, limits_of(d), kids, nk, first_gray);
		Clip area;
		float ox, oy;
		if (first_gray < ngrays && d->viewport_gray && d->viewport_gray(d) > 0 && viewport_shown(d, limits_of(d), &area, &ox, &oy)) first_gray++;
	}
	graphics_set_tone(NULL);
	graphics_set_blend(0);
	set_zoom(false);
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

/* Where the game's screen lands on the top screen, centred: scaled to fit, stretched to fill, or half
 * way between (controls_screen_size). Whole pixels, so the picture isn't blurred by a half-pixel shift. */
void graphics_screen_rect(int size, int* x, int* y, int* w, int* h)
{
	float scale = (float)TOP_W / screen_w;
	if ((float)TOP_H / screen_h < scale) scale = (float)TOP_H / screen_h;
	float fw = screen_w * scale, fh = screen_h * scale;
	if (size == SCREEN_STRETCH) { fw = TOP_W; fh = TOP_H; }
	else if (size == SCREEN_WIDER) { fw = (fw + TOP_W) / 2; fh = (fh + TOP_H) / 2; }
	*w = (int)(fw + 0.5f);
	*h = (int)(fh + 0.5f);
	*x = (TOP_W - *w) / 2;
	*y = (TOP_H - *h) / 2;
}

static void game_rect(C2D_DrawParams* p)
{
	int x, y, w, h;
	graphics_screen_rect(controls_screen_size(), &x, &y, &w, &h);
	memset(p, 0, sizeof(*p));
	p->pos.x = x;
	p->pos.y = y;
	p->pos.w = w;
	p->pos.h = h;
	p->depth = 0.5f;
}

/* One frame for the helper thread: draw the list to game_tex if `scene`, show `base` with `overlay`
 * on top at overlay_alpha (0..1), in the order map_tex gives if `map`, then apply brightness. */
static struct
{
	bool scene, map, hold;
	C3D_Tex *base, *overlay;
	float overlay_alpha;
	int brightness;
	u64 ticks;   /* time it took */
} job;

static void present(C3D_Tex* base, C3D_Tex* overlay, float overlay_alpha, bool map, int brightness)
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

	if (overlay && overlay_alpha > 0 && map)
	{
		/* How much of the old picture is left goes into the screen's alpha, then the old picture is mixed in by
		 * that: alpha = (map - edge) / vague, where the edge moves from -vague to 1. */
		float edge = (1.0f - overlay_alpha) * (1.0f + map_vague) - map_vague, scale = 1.0f / map_vague;
		C2D_Flush();
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
		C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALPHA);
		Tex3DS_SubTexture whole = { (u16)(screen_w / 2), (u16)(screen_h / 2), 0, 1.0f, (float)(screen_w / 2) / map_tex.width, 1.0f - (float)(screen_h / 2) / map_tex.height };
		C2D_DrawImage((C2D_Image){ &map_tex, &whole }, &p, NULL);
		for (int i = 0; i < 6; i++)
		{
			C3D_TexEnv* env = C3D_GetTexEnv(i);
			C3D_TexEnvInit(env);
			if (i == 0)
			{
				C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_CONSTANT, 0);
				C3D_TexEnvFunc(env, C3D_Alpha, edge > 0 ? GPU_SUBTRACT : GPU_ADD);
				C3D_TexEnvColor(env, unit_color(0, 0, 0, fminf(fabsf(edge), 1.0f)));
			}
			else if (scale > 1.001f && i < 5)
			{
				float k = fminf(scale, 4.0f);
				C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, GPU_CONSTANT, 0);
				C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
				C3D_TexEnvScale(env, C3D_Alpha, GPU_TEVSCALE_4);
				C3D_TexEnvColor(env, unit_color(0, 0, 0, k / 4));
				scale /= k;
			}
		}
		C2D_Flush();
		tone_now = (Tint){ 0, 0, 0, 0 };
		set_stages();
		C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
		C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_DST_ALPHA, GPU_ONE_MINUS_DST_ALPHA, GPU_ZERO, GPU_ONE);
		game_image(overlay, &sub, &img);
		C2D_DrawImage(img, &p, NULL);
		current_blend = -1;
		gpu_blend(0);
	}
	else if (overlay && overlay_alpha > 0)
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
	if (!job.hold) present(job.base, job.overlay, job.overlay_alpha, job.map, job.brightness);
	C3D_FrameEnd(0);   /* shows nothing new if the top screen wasn't drawn to */
	job.ticks = svcGetSystemTick() - t;
}

/* Shows the last frame again (after the screen size changed while the game is paused). */
static void begin_frame(void);
static void submit_frame(bool scene, C3D_Tex* base, C3D_Tex* overlay, float overlay_alpha, bool map);

void graphics_reshow(void)
{
	worker_wait();
	if (!job.base || job.hold) return;
	if (job.scene && !frozen)   /* draw it again: the size and the zoom decide what shows of the map */
	{
		begin_frame();
		record_scene();
		submit_frame(true, &game_tex, job.overlay, job.overlay_alpha, job.map);
		worker_wait();
		return;
	}
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	current_blend = -1;
	present(job.base, job.overlay, job.overlay_alpha, job.map, job.brightness);
	C3D_FrameEnd(0);
}

/* Sends off the frame begin_frame started. */
static void submit_frame(bool scene, C3D_Tex* base, C3D_Tex* overlay, float overlay_alpha, bool map)
{
	/* Until the game has something to draw, the pug stays (bootpug.h). */
	static bool shown;
	job.hold = !shown && (!scene || cmd_count == 0);
	shown = !job.hold;
	job.map = map;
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
	static bool told;
	if (commands_full && !told)
	{
		log_printf("More pieces in one frame than the GPU command list holds: the rest wasn't drawn\n");
		told = true;
	}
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
	perf_where = "(waiting for the last frame: helper thread, GPU, screen)";
	worker_wait();   /* aptMainLoop may hand the GPU to the HOME Menu */
	heapcheck("after the scripts, before the HOME Menu");
	t_helper += job.ticks;
	PerfFrame pf = { .script = t_last_end ? t0 - t_last_end : 0, .helper = job.ticks, .gpu_ms = C3D_GetDrawingTime() };
	job.ticks = 0;
	if (!aptMainLoop()) return false;
	if (t_last_end) t_script += t0 - t_last_end;
	loadscreen_frame(t_last_end ? (double)(t0 - t_last_end) * 1000.0 / SYSCLOCK_ARM11 : 1e9);
	begin_frame();
	u64 t1 = svcGetSystemTick();
	perf_where = "(listing what to draw)";
	if (!frozen) record_scene();
	submit_frame(!frozen, frozen ? &frozen_tex : &game_tex, NULL, 0, false);
	t_last_end = svcGetSystemTick();
	t_wait += t1 - t0;
	t_build += t_last_end - t1;
	perf_where = NULL;
	pf.wait = t1 - t0;
	pf.draw = t_last_end - t1;
	perf_frame(&pf);
	timing_log();
	prof_frame();
	frame_count++;
	log_screen_update();
	input_poll();
	heapcheck("at the end of a frame");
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

void graphics_wait_idle(void)
{
	finish_frame();
	/* The screen takes the new buffer at the next VBlank. */
	gspWaitForVBlank();
	gspWaitForVBlank();
}

void graphics_snap(uint8_t* px)
{
	if (!frozen) finish_frame();
	/* 8x8 tiles with pixels in Morton order, as in bitmap.c's swizzle_rows */
	const void* data = frozen ? frozen_tex.data : game_tex.data;
	for (int y = 0; y < screen_h; y++)
	{
		const u32 base = ((y >> 3) * (tex_w >> 3)) << 6;
		const u32 ybits = ((y & 1) << 1) | ((y & 2) << 2) | ((y & 4) << 3);
		for (int x = 0; x < screen_w; x++, px += 4)
		{
			u32 i = base + ((x >> 3) << 6) + ((x & 1) | ((x & 2) << 1) | ((x & 4) << 2) | ybits);
			if (frame_fmt == GPU_RGB565)
			{
				u32 c = ((const u16*)data)[i];
				u32 r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
				px[0] = (r << 3) | (r >> 2);
				px[1] = (g << 2) | (g >> 4);
				px[2] = (b << 3) | (b >> 2);
			}
			else
			{
				u32 c = ((const u32*)data)[i];
				px[0] = c >> 24;
				px[1] = c >> 16;
				px[2] = c >> 8;
			}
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

static bool crossfade(int duration, bool map)
{
	if (!frozen) return true;
	frozen = false;
	for (int i = 1; i <= duration; i++)
	{
		worker_wait();
		if (!aptMainLoop()) return false;
		begin_frame();
		record_scene();
		submit_frame(true, &game_tex, &frozen_tex, 1.0f - (float)i / duration, map);
		frame_count++;
	}
	return true;
}

bool graphics_transition(int duration) { return crossfade(duration, false); }

bool graphics_transition_map(int duration, const uint8_t* px, int w, int h, int vague)
{
	int mw = screen_w / 2, mh = screen_h / 2;
	/* the mask goes in the frame's alpha, which a 16-bit frame hasn't got: crossfade instead */
	if (!frozen || duration < 1 || frame_fmt != GPU_RGBA8 || !C3D_TexInit(&map_tex, pow2(mw), pow2(mh), GPU_A8)) return crossfade(duration, false);
	u8* out = map_tex.data;
	for (int y = 0; y < mh; y++)
		for (int x = 0; x < mw; x++)
		{
			const uint8_t* s = px + ((size_t)(y * h / mh) * w + x * w / mw) * 4;
			u32 at = ((y >> 3) * (map_tex.width >> 3) + (x >> 3)) << 6;
			at += (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
			out[at] = (u8)((s[0] * 77 + s[1] * 150 + s[2] * 29) >> 8);
		}
	C3D_TexFlush(&map_tex);
	C3D_TexSetFilter(&map_tex, GPU_LINEAR, GPU_LINEAR);
	map_vague = (vague < 1 ? 1 : vague > 256 ? 256 : vague) / 256.0f;
	bool ok = crossfade(duration, true);
	finish_frame();   /* the GPU may still be reading it */
	C3D_TexDelete(&map_tex);
	return ok;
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
