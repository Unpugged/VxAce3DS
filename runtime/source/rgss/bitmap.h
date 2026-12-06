#pragma once
#ifdef HAVE_MRUBY

#include <3ds.h>
#include <citro3d.h>

#include "rgss/binding.h"

/* Largest texture a bitmap is split into. Power of two, at most 1024 (the GPU limit), and a
 * multiple of 32 (tilemap pieces must not cross tiles). Small tiles mean only what's on screen
 * gets uploaded, little padding, and fine-grained eviction when linear memory runs short. */
#define BITMAP_TILE 128

typedef struct
{
	C3D_Tex tex;
	int x, y, w, h;      /* area of the bitmap this tile covers */
	bool created, dirty;
	unsigned last_draw;  /* draw frame it was last synced for drawing in; 0 = never */
} BitmapTile;

typedef struct Bitmap
{
	int width, height;
	uint8_t* px;         /* RGBA, straight alpha, row-major; NULL while evicted (see bitmap_pixels) */
	BitmapTile* tiles;
	int tiles_x, tiles_y;
	bool disposed;
	bool no_pack;        /* packing didn't pay off; cleared when the pixels change */
	char* src;           /* file the pixels came from, while they are unmodified (they can be reloaded) */
	uint32_t* packed;    /* run-length-encoded pixels of an evicted bitmap with no file to reload */
	size_t packed_size;  /* bytes */
	struct Bitmap *prev, *next;   /* all bitmaps holding resources */
	unsigned last_use;   /* when the CPU pixels were last needed (eviction drops the oldest first) */
	unsigned last_draw;  /* draw frame it was last drawn in (on-screen bitmaps keep their textures) */
} Bitmap;

extern const mrb_data_type rgss_bitmap_type;
extern struct RClass* rgss_bitmap_class;

/* The Bitmap behind a Ruby value; raises RGSSError if it's disposed. */
Bitmap* bitmap_get(mrb_state* mrb, mrb_value v);
/* Like bitmap_get but nil or disposed gives NULL (what a Sprite draws). */
Bitmap* bitmap_get_drawable(mrb_state* mrb, mrb_value v);
/* Uploads changed pixels to the GPU. Call before drawing. */
void bitmap_sync(Bitmap* b);
/* Like bitmap_sync, but only for the tiles covering (x, y, w, h) (already clipped to the bitmap). */
void bitmap_sync_rect(Bitmap* b, int x, int y, int w, int h);
void bitmap_mark_dirty(Bitmap* b, int x, int y, int w, int h);
/* The pixels for reading / for changing (which makes them unevictable). Reload evicted pixels;
 * raise if that fails. Fetch them right before use: any allocation can evict them again. */
uint8_t* bitmap_pixels(mrb_state* mrb, Bitmap* b);
uint8_t* bitmap_pixels_w(mrb_state* mrb, Bitmap* b);
/* Drops the CPU copy of unmodified file-loaded bitmaps until about `need` bytes are freed
 * (all of them if need is 0). Returns whether anything was freed. */
bool bitmap_reclaim(size_t need);
/* Reads (x, y, w, h) or (rect) from the method's arguments; the rest are returned in rest/nrest. */
void bitmap_get_rect_args(mrb_state* mrb, int* x, int* y, int* w, int* h, const mrb_value** rest, mrb_int* nrest);
/* A new Ruby Bitmap of the given size, transparent. */
mrb_value bitmap_new(mrb_state* mrb, int w, int h);

#endif
