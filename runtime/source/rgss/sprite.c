/* Sprite and Viewport. */
#ifdef HAVE_MRUBY

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rgss/binding.h"
#include "rgss/bitmap.h"
#include "rgss/graphics.h"

/* Flash: a color (or hiding, when color is nil) that fades out over `duration` frames. */
typedef struct
{
	RgssColor color;
	bool hide;
	int duration, remaining;
} Flash;

static void flash_start(mrb_state* mrb, Flash* f, mrb_value color, mrb_int duration)
{
	f->hide = mrb_nil_p(color);
	if (!f->hide) f->color = *rgss_color_get(mrb, color);
	f->duration = f->remaining = duration > 0 ? (int)duration : 0;
}

static void flash_update(Flash* f) { if (f->remaining > 0) f->remaining--; }

/* Current flash strength 0..1 (color alpha times the fade). */
static float flash_alpha(const Flash* f)
{
	if (f->remaining <= 0 || f->hide || f->duration <= 0) return 0;
	return (float)(f->color.alpha / 255.0 * f->remaining / f->duration);
}

/* ================================================================ Viewport */

typedef struct
{
	Drawable d;
	RgssRect* rect;
	RgssColor* color;
	RgssTone* tone;
	int ox, oy;
	bool visible, disposed;
	Flash flash;
} Viewport;

static void viewport_free(mrb_state* mrb, void* p)
{
	Viewport* v = p;
	if (!v) return;
	if (!v->disposed) graphics_remove(&v->d);
	free(v);
}

static const mrb_data_type viewport_type = { "Viewport", viewport_free };
static struct RClass* viewport_class;

static Viewport* viewport_get(mrb_state* mrb, mrb_value self)
{
	Viewport* v = DATA_GET_PTR(mrb, self, &viewport_type, Viewport);
	if (!v || v->disposed) mrb_raise(mrb, rgss_error_class, "disposed viewport");
	return v;
}

static void vp_area(Drawable* d, Clip* area, float* ox, float* oy, bool* visible)
{
	Viewport* v = (Viewport*)d;
	area->x0 = (float)v->rect->x;
	area->y0 = (float)v->rect->y;
	area->x1 = (float)(v->rect->x + v->rect->width);
	area->y1 = (float)(v->rect->y + v->rect->height);
	*ox = (float)(v->rect->x - v->ox);
	*oy = (float)(v->rect->y - v->oy);
	*visible = v->visible && !(v->flash.hide && v->flash.remaining > 0);
}

static u32 rgba(double r, double g, double b, double a)
{
	return C2D_Color32((u8)r, (u8)g, (u8)b, (u8)(a < 0 ? 0 : a > 255 ? 255 : a));
}

/* A viewport's tone, as additive/subtractive color layers over the area. Its children have already been
 * drawn greyer (vp_gray), which comes to the same as doing it to the finished picture. */
static void apply_tone(const RgssTone* t, const Clip* area)
{
	double add_r = t->red > 0 ? t->red : 0, add_g = t->green > 0 ? t->green : 0, add_b = t->blue > 0 ? t->blue : 0;
	double sub_r = t->red < 0 ? -t->red : 0, sub_g = t->green < 0 ? -t->green : 0, sub_b = t->blue < 0 ? -t->blue : 0;
	if (add_r + add_g + add_b > 0) { graphics_set_blend(1); graphics_fill(area, rgba(add_r, add_g, add_b, 255)); }
	if (sub_r + sub_g + sub_b > 0) { graphics_set_blend(2); graphics_fill(area, rgba(sub_r, sub_g, sub_b, 255)); }
	graphics_set_blend(0);
}

static float vp_gray(Drawable* d) { return (float)(((Viewport*)d)->tone->gray / 255.0); }

static void vp_effects(Drawable* d, const Clip* area)
{
	Viewport* v = (Viewport*)d;
	apply_tone(v->tone, area);
	if (v->color->alpha > 0)
		graphics_fill(area, rgba(v->color->red, v->color->green, v->color->blue, v->color->alpha));
	float fa = flash_alpha(&v->flash);
	if (fa > 0)
		graphics_fill(area, rgba(v->flash.color.red, v->flash.color.green, v->flash.color.blue, fa * 255));
}

static void viewport_describe(Drawable* d, char* out, size_t size);

static mrb_value vp_init(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);

	mrb_value rect;
	if (argc == 0) rect = rgss_rect_new(mrb, 0, 0, graphics_width(), graphics_height());
	else if (argc == 1) { RgssRect* r = rgss_rect_get(mrb, argv[0]); rect = rgss_rect_new(mrb, r->x, r->y, r->width, r->height); }
	else if (argc == 4) rect = rgss_rect_new(mrb, (int)rgss_num(mrb, argv[0]), (int)rgss_num(mrb, argv[1]), (int)rgss_num(mrb, argv[2]), (int)rgss_num(mrb, argv[3]));
	else mrb_raise(mrb, E_ARGUMENT_ERROR, "Viewport.new, Viewport.new(rect) or Viewport.new(x, y, w, h)");

	mrb_value color = rgss_color_new(mrb, 0, 0, 0, 0);
	mrb_value tone = rgss_tone_new(mrb, 0, 0, 0, 0);
	rgss_keep(mrb, self, "@__rect", rect);
	rgss_keep(mrb, self, "@__color", color);
	rgss_keep(mrb, self, "@__tone", tone);

	Viewport* v = mrb_calloc(mrb, 1, sizeof(Viewport));
	v->rect = rgss_rect_get(mrb, rect);
	v->color = rgss_color_get(mrb, color);
	v->tone = rgss_tone_get(mrb, tone);
	v->visible = true;
	v->d.is_viewport = true;
	v->d.viewport_area = vp_area;
	v->d.viewport_effects = vp_effects;
	v->d.viewport_gray = vp_gray;
	v->d.describe = viewport_describe;
	mrb_data_init(self, v, &viewport_type);
	graphics_add(&v->d);
	return self;
}

static mrb_value vp_dispose(mrb_state* mrb, mrb_value self)
{
	Viewport* v = DATA_PTR(self);
	if (v && !v->disposed) { graphics_remove(&v->d); v->disposed = true; }
	return mrb_nil_value();
}

static mrb_value vp_disposed(mrb_state* mrb, mrb_value self)
{
	Viewport* v = DATA_PTR(self);
	return mrb_bool_value(!v || v->disposed);
}

static mrb_value vp_flash(mrb_state* mrb, mrb_value self)
{
	mrb_value color;
	mrb_int duration;
	mrb_get_args(mrb, "oi", &color, &duration);
	flash_start(mrb, &viewport_get(mrb, self)->flash, color, duration);
	return mrb_nil_value();
}

static mrb_value vp_update(mrb_state* mrb, mrb_value self) { flash_update(&viewport_get(mrb, self)->flash); return mrb_nil_value(); }

static mrb_value vp_rect(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__rect")); }
static mrb_value vp_color(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__color")); }
static mrb_value vp_tone(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__tone")); }
static mrb_value vp_set_rect(mrb_state* mrb, mrb_value self) { mrb_value r = mrb_get_arg1(mrb); *viewport_get(mrb, self)->rect = *rgss_rect_get(mrb, r); return r; }
static mrb_value vp_set_color(mrb_state* mrb, mrb_value self) { mrb_value c = mrb_get_arg1(mrb); *viewport_get(mrb, self)->color = *rgss_color_get(mrb, c); return c; }
static mrb_value vp_set_tone(mrb_state* mrb, mrb_value self) { mrb_value t = mrb_get_arg1(mrb); *viewport_get(mrb, self)->tone = *rgss_tone_get(mrb, t); return t; }

static mrb_value vp_visible(mrb_state* mrb, mrb_value self) { return mrb_bool_value(viewport_get(mrb, self)->visible); }
static mrb_value vp_set_visible(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); viewport_get(mrb, self)->visible = mrb_test(v); return v; }
static mrb_value vp_z(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(viewport_get(mrb, self)->d.z); }
static mrb_value vp_set_z(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); viewport_get(mrb, self)->d.z = (int)rgss_num(mrb, v); return v; }
static mrb_value vp_ox(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(viewport_get(mrb, self)->ox); }
static mrb_value vp_set_ox(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); viewport_get(mrb, self)->ox = (int)rgss_num(mrb, v); return v; }
static mrb_value vp_oy(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(viewport_get(mrb, self)->oy); }
static mrb_value vp_set_oy(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); viewport_get(mrb, self)->oy = (int)rgss_num(mrb, v); return v; }

/* For other classes: the Drawable of a Viewport value, or NULL for nil. */
Drawable* rgss_viewport_drawable(mrb_state* mrb, mrb_value v)
{
	if (mrb_nil_p(v)) return NULL;
	return &viewport_get(mrb, v)->d;
}

/* ================================================================ Sprite */

typedef struct
{
	Drawable d;
	Bitmap* bitmap;
	RgssRect* src_rect;
	RgssColor* color;
	RgssTone* tone;
	int x, y, ox, oy;
	double zoom_x, zoom_y, angle;
	int opacity, blend_type, bush_depth, bush_opacity;
	int wave_amp, wave_length, wave_speed;
	double wave_phase;
	bool repeat;   /* a Plane's */
	bool mirror, visible, disposed;
	Flash flash;
} Sprite;

static void sprite_free(mrb_state* mrb, void* p)
{
	Sprite* s = p;
	if (!s) return;
	if (!s->disposed) graphics_remove(&s->d);
	free(s);
}

static const mrb_data_type sprite_type = { "Sprite", sprite_free };

static Sprite* sprite_get(mrb_state* mrb, mrb_value self)
{
	Sprite* s = DATA_GET_PTR(mrb, self, &sprite_type, Sprite);
	if (!s || s->disposed) mrb_raise(mrb, rgss_error_class, "disposed sprite");
	return s;
}

/* Draws rows [ry0, ry1) of the visible source rect (bitmap coords) with the given alpha. */
static void sprite_draw_rows(Sprite* s, const RgssRect* sr, int ry0, int ry1, float alpha,
                             float ox, float oy, const Clip* clip, u32 tint_rgb, float tint_blend)
{
	Bitmap* b = s->bitmap;
	float zx = (float)fabs(s->zoom_x), zy = (float)fabs(s->zoom_y);
	bool mirror = s->mirror != (s->zoom_x < 0);
	bool flip = s->zoom_y < 0;
	float angle = (float)(-s->angle * M_PI / 180.0);
	/* Screen position of the sprite's origin (ox, oy). */
	float px = s->x + ox, py = s->y + oy;

	for (int i = 0; i < b->tiles_x * b->tiles_y; i++)
	{
		BitmapTile* t = &b->tiles[i];
		float tw, th;
		C3D_Tex* tex = bitmap_tile_tex(t, &tw, &th);
		if (!tex) continue;
		int x0 = sr->x > t->x ? sr->x : t->x, x1 = sr->x + sr->width < t->x + t->w ? sr->x + sr->width : t->x + t->w;
		int y0 = ry0 > t->y ? ry0 : t->y, y1 = ry1 < t->y + t->h ? ry1 : t->y + t->h;
		if (x0 >= x1 || y0 >= y1) continue;

		/* Piece position inside the (possibly mirrored) source rect. */
		int lx = mirror ? sr->width - (x1 - sr->x) : x0 - sr->x;
		int ly = flip ? sr->height - (y1 - sr->y) : y0 - sr->y;
		float ul = (x0 - t->x) / tw, ur = (x1 - t->x) / tw;
		float vt = 1.0f - (y0 - t->y) / th, vb = 1.0f - (y1 - t->y) / th;

		Quad q = {
			.tex = tex,
			.u0 = mirror ? ur : ul, .u1 = mirror ? ul : ur,
			.v0 = flip ? vb : vt, .v1 = flip ? vt : vb,
			.x = px + (lx - s->ox) * zx, .y = py + (ly - s->oy) * zy,
			.w = (x1 - x0) * zx, .h = (y1 - y0) * zy,
			.angle = angle, .px = px, .py = py,
			.tint_color = tint_rgb | ((u32)(alpha * 255.0f + 0.5f) << 24),
			.tint_blend = tint_blend,
		};
		graphics_draw_quad(&q, clip);
	}
}

/* The part of the source rect that shows inside clip, so that only that much of a huge picture is uploaded. */
static RgssRect sprite_shown(const Sprite* s, const RgssRect* sr, float ox, float oy, const Clip* clip)
{
	if (s->angle != 0) return *sr;
	float zx = (float)fabs(s->zoom_x), zy = (float)fabs(s->zoom_y), wave = (float)abs(s->wave_amp) + 1;
	int x0 = (int)floorf((clip->x0 - wave - s->x - ox) / zx + s->ox), x1 = (int)ceilf((clip->x1 + wave - s->x - ox) / zx + s->ox);
	int y0 = (int)floorf((clip->y0 - 1 - s->y - oy) / zy + s->oy), y1 = (int)ceilf((clip->y1 + 1 - s->y - oy) / zy + s->oy);
	if (s->mirror != (s->zoom_x < 0)) { int t = x0; x0 = sr->width - x1; x1 = sr->width - t; }
	if (s->zoom_y < 0) { int t = y0; y0 = sr->height - y1; y1 = sr->height - t; }
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > sr->width) x1 = sr->width;
	if (y1 > sr->height) y1 = sr->height;
	return (RgssRect){ sr->x + x0, sr->y + y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0 };
}

static void sprite_draw_one(Sprite* s, float ox, float oy, const Clip* clip)
{
	if (!s->visible || s->opacity <= 0 || !s->bitmap || s->bitmap->disposed) return;
	if (s->flash.hide && s->flash.remaining > 0) return;
	if (s->zoom_x <= 0 || s->zoom_y <= 0) return;   /* RGSS draws nothing for a negative zoom */

	/* Visible part of the source rect. */
	Bitmap* b = s->bitmap;
	RgssRect sr = *s->src_rect;
	if (sr.x < 0) { sr.width += sr.x; sr.x = 0; }
	if (sr.y < 0) { sr.height += sr.y; sr.y = 0; }
	if (sr.x + sr.width > b->width) sr.width = b->width - sr.x;
	if (sr.y + sr.height > b->height) sr.height = b->height - sr.y;
	if (sr.width <= 0 || sr.height <= 0) return;

	RgssRect shown = sprite_shown(s, &sr, ox, oy, clip);
	if (shown.width <= 0 || shown.height <= 0) return;
	bitmap_sync_rect(b, shown.x, shown.y, shown.width, shown.height);
	if (s->tone->red != 0 || s->tone->green != 0 || s->tone->blue != 0 || s->tone->gray != 0)
		graphics_set_tone(&(Tint){ (float)(s->tone->red / 255), (float)(s->tone->green / 255),
		                           (float)(s->tone->blue / 255), (float)(s->tone->gray / 255) });

	/* Sprite#color and a running flash both lerp toward a color; use the stronger one. */
	const RgssColor* c = s->color;
	float blend = (float)(c->alpha / 255.0);
	float fa = flash_alpha(&s->flash);
	if (fa > blend) { c = &s->flash.color; blend = fa; }
	u32 tint_rgb = (u32)c->red | ((u32)c->green << 8) | ((u32)c->blue << 16);

	graphics_set_blend(s->blend_type);
	float alpha = s->opacity / 255.0f;
	int bush = s->bush_depth > 0 ? (int)(s->bush_depth / s->zoom_y + 0.5) : 0;   /* it counts screen pixels */
	if (bush > sr.height) bush = sr.height;
	int split = sr.y + sr.height - bush;
	if (s->wave_amp != 0 && s->angle == 0)
	{
		/* Strips between every 8th line of the screen, each shifted sideways along a sine wave. */
		float zy = (float)s->zoom_y, length = s->wave_length ? (float)s->wave_length : 1.0f;
		float top = s->y + oy - s->oy * zy, height = sr.height * zy;
		for (float y = 0; y < height; )
		{
			float end = (floorf((top + y) / 8) + 1) * 8 - top;
			if (end > height) end = height;
			float shift = s->wave_amp < 0 ? -s->wave_amp
				: floorf(sinf((float)(s->wave_phase * M_PI / 180.0) + y / length * (float)(M_PI * 2)) * s->wave_amp + 0.5f);
			int r0 = sr.y + (int)(y / zy + 0.5f), r1 = sr.y + (int)(end / zy + 0.5f), cut = split < r0 ? r0 : split > r1 ? r1 : split;
			if (r0 < cut) sprite_draw_rows(s, &sr, r0, cut, alpha, ox + shift, oy, clip, tint_rgb, blend);
			if (cut < r1) sprite_draw_rows(s, &sr, cut, r1, alpha * s->bush_opacity / 255.0f, ox + shift, oy, clip, tint_rgb, blend);
			y = end;
		}
		return;
	}
	sprite_draw_rows(s, &sr, sr.y, split, alpha, ox, oy, clip, tint_rgb, blend);
	if (bush > 0)
		sprite_draw_rows(s, &sr, split, sr.y + sr.height, alpha * s->bush_opacity / 255.0f, ox, oy, clip, tint_rgb, blend);
}

static void sprite_draw(Drawable* d, float ox, float oy, const Clip* clip)
{
	Sprite* s = (Sprite*)d;
	if (!s->repeat) { sprite_draw_one(s, ox, oy, clip); return; }

	/* A Plane: the picture over and over. Its ox and oy are in screen pixels. */
	if (!s->bitmap || s->bitmap->disposed || s->zoom_x <= 0 || s->zoom_y <= 0) return;
	float w = (float)(s->bitmap->width * s->zoom_x), h = (float)(s->bitmap->height * s->zoom_y);
	if (w < 1 || h < 1) return;
	int keep_ox = s->ox, keep_oy = s->oy;
	ox -= s->ox;
	oy -= s->oy;
	s->ox = s->oy = 0;
	ox += floorf((clip->x0 - ox) / w) * w;
	oy += floorf((clip->y0 - oy) / h) * h;
	for (int j = 0; oy + j * h < clip->y1; j++)
		for (int i = 0; ox + i * w < clip->x1; i++) sprite_draw_one(s, ox + i * w, oy + j * h, clip);
	s->ox = keep_ox;
	s->oy = keep_oy;
}

/* For map zoom: lights, fog and the like are blended over the whole screen. */
static bool sprite_covers_screen(Drawable* d)
{
	const Sprite* s = (const Sprite*)d;
	if (s->blend_type == 0 || s->angle != 0 || !s->bitmap || s->bitmap->disposed) return false;
	if (s->repeat) return true;
	double x = s->x - s->ox * s->zoom_x, y = s->y - s->oy * s->zoom_y;
	return x <= 0 && y <= 0 && x + s->src_rect->width * s->zoom_x >= graphics_width() && y + s->src_rect->height * s->zoom_y >= graphics_height();
}

static void sprite_describe(Drawable* d, char* out, size_t size)
{
	const Sprite* s = (const Sprite*)d;
	snprintf(out, size, "at %d,%d o %d,%d size %dx%d zoom %.2f blend %d opacity %d%s", s->x, s->y, s->ox, s->oy, s->src_rect->width, s->src_rect->height,
	         s->zoom_x, s->blend_type, s->opacity, !s->bitmap ? " empty" : s->visible ? "" : " hidden");
}

static void viewport_describe(Drawable* d, char* out, size_t size)
{
	const Viewport* v = (const Viewport*)d;
	snprintf(out, size, "rect %d,%d %dx%d o %d,%d%s", v->rect->x, v->rect->y, v->rect->width, v->rect->height, v->ox, v->oy, v->visible ? "" : " hidden");
}

static mrb_value sp_set_window(mrb_state* mrb, mrb_value self)
{
	sprite_get(mrb, self)->d.fixed = mrb_test(mrb_get_arg1(mrb));
	return mrb_nil_value();
}

static mrb_value sp_init(mrb_state* mrb, mrb_value self)
{
	mrb_value viewport = mrb_nil_value();
	mrb_get_args(mrb, "|o", &viewport);

	mrb_value src_rect = rgss_rect_new(mrb, 0, 0, 0, 0);
	mrb_value color = rgss_color_new(mrb, 0, 0, 0, 0);
	mrb_value tone = rgss_tone_new(mrb, 0, 0, 0, 0);
	rgss_keep(mrb, self, "@__src_rect", src_rect);
	rgss_keep(mrb, self, "@__color", color);
	rgss_keep(mrb, self, "@__tone", tone);
	rgss_keep(mrb, self, "@__bitmap", mrb_nil_value());
	rgss_keep(mrb, self, "@__viewport", viewport);

	Sprite* s = mrb_calloc(mrb, 1, sizeof(Sprite));
	s->d.viewport = rgss_viewport_drawable(mrb, viewport);
	s->d.draw = sprite_draw;
	s->d.obj = mrb_obj_ptr(self);
	s->d.covers_screen = sprite_covers_screen;
	s->d.describe = sprite_describe;
	s->src_rect = rgss_rect_get(mrb, src_rect);
	s->color = rgss_color_get(mrb, color);
	s->tone = rgss_tone_get(mrb, tone);
	s->zoom_x = s->zoom_y = 1.0;
	s->opacity = 255;
	s->bush_opacity = 128;
	s->wave_length = 180;
	s->wave_speed = 360;
	s->visible = true;
	mrb_data_init(self, s, &sprite_type);
	graphics_add(&s->d);
	return self;
}

static mrb_value sp_dispose(mrb_state* mrb, mrb_value self)
{
	Sprite* s = DATA_PTR(self);
	if (s && !s->disposed) { graphics_remove(&s->d); s->disposed = true; }
	return mrb_nil_value();
}

static mrb_value sp_disposed(mrb_state* mrb, mrb_value self)
{
	Sprite* s = DATA_PTR(self);
	return mrb_bool_value(!s || s->disposed);
}

static mrb_value sp_bitmap(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__bitmap")); }

/* Setting a bitmap also resets src_rect to cover it, as RGSS3 does. */
static mrb_value sp_set_bitmap(mrb_state* mrb, mrb_value self)
{
	mrb_value v = mrb_get_arg1(mrb);
	Sprite* s = sprite_get(mrb, self);
	if (!mrb_nil_p(v)) bitmap_get(mrb, v);   /* type check */
	s->bitmap = bitmap_get_drawable(mrb, v);
	rgss_keep(mrb, self, "@__bitmap", v);
	if (s->bitmap) *s->src_rect = (RgssRect){ 0, 0, s->bitmap->width, s->bitmap->height };
	return v;
}

static mrb_value sp_viewport(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__viewport")); }

static mrb_value sp_set_viewport(mrb_state* mrb, mrb_value self)
{
	mrb_value v = mrb_get_arg1(mrb);
	Sprite* s = sprite_get(mrb, self);
	s->d.viewport = rgss_viewport_drawable(mrb, v);
	rgss_keep(mrb, self, "@__viewport", v);
	return v;
}

static mrb_value sp_src_rect(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__src_rect")); }
static mrb_value sp_color(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__color")); }
static mrb_value sp_tone(mrb_state* mrb, mrb_value self) { return mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@__tone")); }
static mrb_value sp_set_src_rect(mrb_state* mrb, mrb_value self) { mrb_value r = mrb_get_arg1(mrb); *sprite_get(mrb, self)->src_rect = *rgss_rect_get(mrb, r); return r; }
static mrb_value sp_set_color(mrb_state* mrb, mrb_value self) { mrb_value c = mrb_get_arg1(mrb); *sprite_get(mrb, self)->color = *rgss_color_get(mrb, c); return c; }
static mrb_value sp_set_tone(mrb_state* mrb, mrb_value self) { mrb_value t = mrb_get_arg1(mrb); *sprite_get(mrb, self)->tone = *rgss_tone_get(mrb, t); return t; }

static mrb_value sp_width(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(sprite_get(mrb, self)->src_rect->width); }
static mrb_value sp_height(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(sprite_get(mrb, self)->src_rect->height); }

static mrb_value sp_flash(mrb_state* mrb, mrb_value self)
{
	mrb_value color;
	mrb_int duration;
	mrb_get_args(mrb, "oi", &color, &duration);
	flash_start(mrb, &sprite_get(mrb, self)->flash, color, duration);
	return mrb_nil_value();
}

static mrb_value sp_set_repeat(mrb_state* mrb, mrb_value self)
{
	sprite_get(mrb, self)->repeat = mrb_test(mrb_get_arg1(mrb));
	return mrb_nil_value();
}

static mrb_value sp_update(mrb_state* mrb, mrb_value self)
{
	Sprite* s = sprite_get(mrb, self);
	flash_update(&s->flash);
	if (s->wave_amp != 0 && s->wave_length != 0) s->wave_phase = fmod(s->wave_phase + (double)s->wave_speed / s->wave_length + 360.0, 360.0);
	return mrb_nil_value();
}

/* Plain fields. z is stored in the Drawable for sorting. */
#define SP_INT(name, field)                                                                          \
	static mrb_value sp_get_##name(mrb_state* mrb, mrb_value self)                                   \
	{ return mrb_fixnum_value(sprite_get(mrb, self)->field); }                                      \
	static mrb_value sp_set_##name(mrb_state* mrb, mrb_value self)                                   \
	{ mrb_value v = mrb_get_arg1(mrb); sprite_get(mrb, self)->field = (int)rgss_num(mrb, v); return v; }
#define SP_FLOAT(name)                                                                               \
	static mrb_value sp_get_##name(mrb_state* mrb, mrb_value self)                                   \
	{ return mrb_float_value(mrb, sprite_get(mrb, self)->name); }                                   \
	static mrb_value sp_set_##name(mrb_state* mrb, mrb_value self)                                   \
	{ mrb_value v = mrb_get_arg1(mrb); sprite_get(mrb, self)->name = rgss_num(mrb, v); return v; }
#define SP_BOOL(name)                                                                                \
	static mrb_value sp_get_##name(mrb_state* mrb, mrb_value self)                                   \
	{ return mrb_bool_value(sprite_get(mrb, self)->name); }                                         \
	static mrb_value sp_set_##name(mrb_state* mrb, mrb_value self)                                   \
	{ mrb_value v = mrb_get_arg1(mrb); sprite_get(mrb, self)->name = mrb_test(v); return v; }

SP_INT(x, x) SP_INT(y, y) SP_INT(z, d.z) SP_INT(ox, ox) SP_INT(oy, oy)
SP_INT(blend_type, blend_type) SP_INT(bush_depth, bush_depth)
SP_INT(wave_amp, wave_amp) SP_INT(wave_length, wave_length) SP_INT(wave_speed, wave_speed)
SP_FLOAT(zoom_x) SP_FLOAT(zoom_y) SP_FLOAT(angle) SP_FLOAT(wave_phase)
SP_BOOL(mirror) SP_BOOL(visible)

static int clamp255(mrb_state* mrb, mrb_value v)
{
	int n = (int)rgss_num(mrb, v);
	return n < 0 ? 0 : n > 255 ? 255 : n;
}

static mrb_value sp_get_opacity(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(sprite_get(mrb, self)->opacity); }
static mrb_value sp_set_opacity(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); sprite_get(mrb, self)->opacity = clamp255(mrb, v); return v; }
static mrb_value sp_get_bush_opacity(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(sprite_get(mrb, self)->bush_opacity); }
static mrb_value sp_set_bush_opacity(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); sprite_get(mrb, self)->bush_opacity = clamp255(mrb, v); return v; }

#define DEF_RW(cls, name, fget, fset)                                                                \
	do {                                                                                             \
		mrb_define_method(mrb, cls, name, fget, MRB_ARGS_NONE());                                    \
		mrb_define_method(mrb, cls, name "=", fset, MRB_ARGS_REQ(1));                                \
	} while (0)

void rgss_init_sprite(mrb_state* mrb)
{
	struct RClass* c = viewport_class = mrb_define_class(mrb, "Viewport", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", vp_init, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "dispose", vp_dispose, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "disposed?", vp_disposed, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "flash", vp_flash, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "update", vp_update, MRB_ARGS_NONE());
	DEF_RW(c, "rect", vp_rect, vp_set_rect);
	DEF_RW(c, "color", vp_color, vp_set_color);
	DEF_RW(c, "tone", vp_tone, vp_set_tone);
	DEF_RW(c, "visible", vp_visible, vp_set_visible);
	DEF_RW(c, "z", vp_z, vp_set_z);
	DEF_RW(c, "ox", vp_ox, vp_set_ox);
	DEF_RW(c, "oy", vp_oy, vp_set_oy);

	c = mrb_define_class(mrb, "Sprite", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", sp_init, MRB_ARGS_OPT(1));
	mrb_define_method(mrb, c, "dispose", sp_dispose, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "disposed?", sp_disposed, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "flash", sp_flash, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "update", sp_update, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "width", sp_width, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "height", sp_height, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "__repeat=", sp_set_repeat, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "__window=", sp_set_window, MRB_ARGS_REQ(1));
	DEF_RW(c, "bitmap", sp_bitmap, sp_set_bitmap);
	DEF_RW(c, "viewport", sp_viewport, sp_set_viewport);
	DEF_RW(c, "src_rect", sp_src_rect, sp_set_src_rect);
	DEF_RW(c, "color", sp_color, sp_set_color);
	DEF_RW(c, "tone", sp_tone, sp_set_tone);
	DEF_RW(c, "x", sp_get_x, sp_set_x);
	DEF_RW(c, "y", sp_get_y, sp_set_y);
	DEF_RW(c, "z", sp_get_z, sp_set_z);
	DEF_RW(c, "ox", sp_get_ox, sp_set_ox);
	DEF_RW(c, "oy", sp_get_oy, sp_set_oy);
	DEF_RW(c, "zoom_x", sp_get_zoom_x, sp_set_zoom_x);
	DEF_RW(c, "zoom_y", sp_get_zoom_y, sp_set_zoom_y);
	DEF_RW(c, "angle", sp_get_angle, sp_set_angle);
	DEF_RW(c, "mirror", sp_get_mirror, sp_set_mirror);
	DEF_RW(c, "visible", sp_get_visible, sp_set_visible);
	DEF_RW(c, "opacity", sp_get_opacity, sp_set_opacity);
	DEF_RW(c, "blend_type", sp_get_blend_type, sp_set_blend_type);
	DEF_RW(c, "bush_depth", sp_get_bush_depth, sp_set_bush_depth);
	DEF_RW(c, "bush_opacity", sp_get_bush_opacity, sp_set_bush_opacity);
	DEF_RW(c, "wave_amp", sp_get_wave_amp, sp_set_wave_amp);
	DEF_RW(c, "wave_length", sp_get_wave_length, sp_set_wave_length);
	DEF_RW(c, "wave_speed", sp_get_wave_speed, sp_set_wave_speed);
	DEF_RW(c, "wave_phase", sp_get_wave_phase, sp_set_wave_phase);
}

#endif
