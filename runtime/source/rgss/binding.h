#pragma once
/* Shared declarations for the RGSS classes implemented in C. Only built with mruby. */
#ifdef HAVE_MRUBY

#include <stdbool.h>
#include <stdint.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/data.h>
#include <mruby/string.h>
#include <mruby/variable.h>

/* ---- value types (types.c) ---- */
typedef struct { int x, y, width, height; } RgssRect;
typedef struct { double red, green, blue, alpha; } RgssColor;   /* 0..255 each */
typedef struct { double red, green, blue, gray; } RgssTone;     /* -255..255, gray 0..255 */

extern const mrb_data_type rgss_rect_type, rgss_color_type, rgss_tone_type;
extern struct RClass *rgss_rect_class, *rgss_color_class, *rgss_tone_class;
/* RGSSError (raised when using a disposed object), a StandardError like in RGSS3. */
extern struct RClass *rgss_error_class;

RgssRect* rgss_rect_get(mrb_state* mrb, mrb_value v);     /* raises TypeError if not a Rect */
RgssColor* rgss_color_get(mrb_state* mrb, mrb_value v);
RgssTone* rgss_tone_get(mrb_state* mrb, mrb_value v);
mrb_value rgss_rect_new(mrb_state* mrb, int x, int y, int w, int h);
mrb_value rgss_color_new(mrb_state* mrb, double r, double g, double b, double a);
mrb_value rgss_tone_new(mrb_state* mrb, double r, double g, double b, double gray);

/* Accepts Integer or Float. */
double rgss_num(mrb_state* mrb, mrb_value v);

/* Stores a Ruby object on `self` under a hidden name so the GC keeps it alive while C holds a pointer. */
void rgss_keep(mrb_state* mrb, mrb_value self, const char* slot, mrb_value v);

/* The draw-list entry of a Viewport value (sprite.c), or NULL for nil. */
struct Drawable* rgss_viewport_drawable(mrb_state* mrb, mrb_value v);

/* Marshal (marshal.c). */
mrb_value rgss_marshal_load(mrb_state* mrb, mrb_value str);
/* load_data of a big file: RPG::CommonEvent lists stay in the file until used (marshal.c). */
mrb_value rgss_marshal_load_lazy(mrb_state* mrb, const char* path);
mrb_value rgss_marshal_dump(mrb_state* mrb, mrb_value obj);

/* Files (io.c): a whole file as a string (nil if unreadable); where writes go. */
mrb_value rgss_read_file(mrb_state* mrb, const char* path);
void rgss_set_save_dir(const char* dir);

void rgss_init_types(mrb_state* mrb);
void rgss_init_table(mrb_state* mrb);
void rgss_init_tilemap(mrb_state* mrb);
void rgss_init_zoom(mrb_state* mrb);

/* Table's storage: element (x, y, z) is data[x + xsize * (y + ysize * z)]. */
typedef struct { int dim, xsize, ysize, zsize; int16_t* data; } RgssTable;
/* nil gives NULL; anything but a Table raises. */
RgssTable* rgss_table_get(mrb_state* mrb, mrb_value v);
void rgss_init_marshal(mrb_state* mrb);
void rgss_init_crypt(mrb_state* mrb);
void rgss_init_stock(mrb_state* mrb);
void rgss_init_json(mrb_state* mrb);
void rgss_init_keyscript(mrb_state* mrb);
void rgss_init_io(mrb_state* mrb);
void rgss_init_bitmap(mrb_state* mrb);
void rgss_init_sprite(mrb_state* mrb);   /* Sprite and Viewport */
void rgss_init_text(mrb_state* mrb);     /* Font lookup, Bitmap#draw_text and #text_size */
void rgss_init_audio(mrb_state* mrb);    /* Audio (ndsp) */
void rgss_init_movie(mrb_state* mrb);    /* Movie (VXM decoder) */

/* Logs a message only the first time it's seen (for unimplemented features). */
void rgss_warn_once(const char* what);

/* Whether a failed allocation would make mruby collect garbage now (ruby.c). */
bool rgss_can_collect(void);

#endif
