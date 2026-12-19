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
/* The same, with the order given by a picture (RGBA, w x h): its dark parts change first. vague (1..256) is how
 * soft the edge between the old and new picture is. */
bool graphics_transition_map(int duration, const uint8_t* px, int w, int h, int vague);

unsigned graphics_frame_count(void);
void graphics_set_frame_count(unsigned n);

/* The game's logical screen size (Graphics.width/height, default 544x416). */
int graphics_width(void);
int graphics_height(void);
void graphics_resize_screen(int width, int height);
/* Where the game's picture goes on the 400x240 top screen for a ScreenSize (controls.h). */
void graphics_screen_rect(int size, int* x, int* y, int* w, int* h);
/* Presents the last frame again, e.g. after the screen size changed while the game is paused. */
void graphics_reshow(void);
/* Waits until the frame being drawn is finished and on the screen; nothing is drawn meanwhile. */
void graphics_wait_idle(void);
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
	/* How grey the viewport's tone makes everything drawn so far, 0..1. */
	float (*viewport_gray)(Drawable* self);

	/* For map zoom (zoom.c) */
	struct RObject* obj;         /* the Ruby object, or NULL */
	bool is_tilemap;
	bool fixed;                  /* part of a Window: never on the map */
	bool on_map;                 /* drawn zoomed, set every frame */
	bool follows_map;
	u8 looks;                    /* times zoom.c has asked Ruby about it */
	unsigned seen;
	bool (*covers_screen)(Drawable* self);   /* a blended picture over the whole screen */
	void (*describe)(Drawable* self, char* out, size_t size);
};

void graphics_add(Drawable* d);
void graphics_remove(Drawable* d);

/* RGSS blend_type: 0 normal, 1 add, 2 subtract. */
void graphics_set_blend(int type);

/* Tone of the quads that follow: colour change (-1..1) after turning them grey by `gray` (0..1). NULL: none.
 * The grey of the viewports they end up under is added to it (and to fills). Reset for every Drawable. */
typedef struct { float red, green, blue, gray; } Tint;
void graphics_set_tone(const Tint* tone);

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
/* Deletes textures that weren't drawn in the last frame until `need` bytes of linear memory are free; true if it
 * freed any. Main thread. They come back when drawn again. */
bool bitmap_free_linear(size_t need);
