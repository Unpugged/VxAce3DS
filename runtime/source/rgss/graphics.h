#pragma once
#include <stdbool.h>

#include <3ds.h>
#include <citro2d.h>

/* ---------------------------------------------------------------- frame loop */
bool graphics_init(void);
void graphics_exit(void);

/* Renders the scene and presents one frame (vsynced, 60 fps). False when the app must close. */
bool graphics_update(void);
/* Graphics.freeze / transition(duration). transition returns false if the app must close. */
/* Copies the last drawn frame to px: RGBA, width * height pixels. */
void graphics_snap(uint8_t* px);
void graphics_freeze(void);
bool graphics_transition(int duration);

unsigned graphics_frame_count(void);
void graphics_set_frame_count(unsigned n);

/* The game's logical screen size (Graphics.width/height, default 544x416). */
int graphics_width(void);
int graphics_height(void);
void graphics_resize_screen(int width, int height);
int graphics_brightness(void);
void graphics_set_brightness(int value);

/* Shows a short message over the bottom of the top screen for `seconds`, counted from the first
 * frame presented after the call (so loading time doesn't eat it). Newer notices replace older. */
void graphics_notice(const char* text, float seconds);

/* ---------------------------------------------------------------- draw list
 * Everything visible (sprites now; planes, windows and tilemaps later) is a Drawable.
 * A Drawable with a viewport is drawn inside it; a Viewport is itself a top-level entry. */

typedef struct Clip { float x0, y0, x1, y1; } Clip;   /* drawing limits in game-screen pixels */

typedef struct Drawable Drawable;
struct Drawable
{
	int z;
	unsigned serial;             /* creation order, breaks z ties */
	struct Drawable* viewport;   /* the viewport's own Drawable, or NULL */
	bool is_viewport;
	/* Draws at offset (ox, oy), limited to clip. */
	void (*draw)(Drawable* self, float ox, float oy, const Clip* clip);
	/* Viewports only: the area children are clipped to and offset into, and post-effects. */
	void (*viewport_area)(Drawable* self, Clip* area, float* ox, float* oy, bool* visible);
	void (*viewport_effects)(Drawable* self, const Clip* area);
};

void graphics_add(Drawable* d);
void graphics_remove(Drawable* d);

/* RGSS blend_type: 0 normal, 1 add, 2 subtract. */
void graphics_set_blend(int type);

/* Draws a texture region. uv in texture coordinates (citro2d convention, v=1 at the top).
 * angle != 0 draws unclipped, rotated about (px, py). */
typedef struct
{
	C3D_Tex* tex;
	float u0, v0, u1, v1;          /* left/top, right/bottom; swap u for a mirror */
	float x, y, w, h;              /* destination, unrotated */
	float angle, px, py;           /* radians, clockwise; pivot in screen pixels */
	u32 tint_color;                /* C2D color; alpha = opacity */
	float tint_blend;              /* 0 = no color blend */
} Quad;
void graphics_draw_quad(const Quad* q, const Clip* clip);
void graphics_fill(const Clip* area, u32 color);

/* A small solid magenta texture, drawn in place of graphics that couldn't get memory. */
C3D_Tex* graphics_missing_tex(void);

/* Frees textures released during the previous frame (bitmap.c). */
void bitmap_free_pending(void);
