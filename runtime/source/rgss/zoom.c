/* Map zoom: what belongs to the map, and where to look. graphics.c does the drawing.
 *
 * A game doesn't say which of its sprites are part of the map, so this goes by how RPG Maker games are built:
 *   - everything in a viewport that holds a Tilemap;
 *   - sprites that keep a map character in an instance variable (health bars, name tags);
 *   - sprites without a viewport that first show up on top of a character (damage numbers);
 *   - blended sprites over the whole screen (lights, fog).
 * The rest is fixed to the screen. source/ruby/35_zoom.rb has the parts that ask the game's own objects. */
#ifdef HAVE_MRUBY

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "controls.h"
#include "host.h"
#include "log.h"
#include "rgss/binding.h"
#include <mruby/error.h>
#include "rgss/bitmap.h"
#include "rgss/zoom.h"

#define PAN_FRAMES 30   /* to move between the player and the middle of the screen */
#define RECHECK    30   /* frames until a sprite's second and last look: it may not have had its character yet */

static mrb_state* vm;
static struct RClass* zoom_module;

typedef struct { const char* name; mrb_value args[2]; int argc; } Call;

static mrb_value call_body(mrb_state* mrb, void* p)
{
	Call* c = p;
	return mrb_funcall_argv(mrb, mrb_obj_value(zoom_module), mrb_intern_cstr(mrb, c->name), c->argc, c->args);
}

/* Calls VxZoom.<name>; nil if it raised. */
static mrb_value ask(Call* c)
{
	mrb_bool failed = FALSE;
	int arena = mrb_gc_arena_save(vm);
	mrb_value v = mrb_protect_error(vm, call_body, c, &failed);
	if (failed) { vm->exc = NULL; v = mrb_nil_value(); }
	mrb_gc_arena_restore(vm, arena);   /* the result is read before anything else is allocated */
	return v;
}

static void scene_dump(Drawable** list, int count, const ZoomView* v);

static float num(mrb_value ary, int i)
{
	mrb_value v = mrb_ary_entry(ary, i);
	return mrb_float_p(v) ? (float)mrb_float(v) : mrb_integer_p(v) ? (float)mrb_integer(v) : 0;
}

/* Where to look, in game pixels: at the player while the game's camera follows them (they leave the middle of
 * the screen near the map's edges), else at the middle of the screen (a cutscene moved the camera). */
static void find_focus(const Drawable* tilemap, float* fx, float* fy)
{
	static const Drawable* last_tilemap;
	static unsigned last_serial;
	static float away, last_map;
	float mx = graphics_width() / 2.0f, my = graphics_height() / 2.0f, px = mx, py = my, map = last_map;
	bool follows = false;
	mrb_value f = ask(&(Call){ .name = "focus" });
	if (mrb_array_p(f) && RARRAY_LEN(f) == 4)
	{
		px = num(f, 0);
		py = num(f, 1);
		map = num(f, 2);
		follows = mrb_test(mrb_ary_entry(f, 3));
	}
	float to = follows ? 0 : 1;
	if (tilemap != last_tilemap || tilemap->serial != last_serial || map != last_map) away = to;
	else if (away < to) away = fminf(away + 1.0f / PAN_FRAMES, to);
	else if (away > to) away = fmaxf(away - 1.0f / PAN_FRAMES, to);
	last_tilemap = tilemap;
	last_serial = tilemap->serial;
	last_map = map;
	float ease = away * away * (3 - 2 * away);
	*fx = px + (mx - px) * ease;
	*fy = py + (my - py) * ease;
}

/* Top screen pixels per game pixel, for the map. Without zoom it's the smaller of the picture's two, and each step
 * of the slider makes the map bigger by the same factor. */
static float map_scale(int zoom)
{
	int ox, oy, ow, oh;
	graphics_screen_rect(controls_screen_size(), &ox, &oy, &ow, &oh);
	float fit = fminf((float)ow / graphics_width(), (float)oh / graphics_height());
	return fit >= 1 ? fit : powf(fit, 1.0f - (float)zoom / ZOOM_MAX);
}

float host_zoom_factor(int zoom) { return map_scale(zoom) / map_scale(0); }

void zoom_frame(Drawable** list, int count, ZoomView* v)
{
	static unsigned map_frames, last_frame;
	const float W = (float)graphics_width(), H = (float)graphics_height();
	*v = (ZoomView){ false, 0, 0, W, H, 1, 1 };
	const Drawable* tilemap = NULL;
	for (int i = 0; i < count && !tilemap; i++) if (list[i]->is_tilemap) tilemap = list[i];
	if (graphics_frame_count() != last_frame) map_frames = tilemap ? map_frames + 1 : 0;
	last_frame = graphics_frame_count();
	if (controls_map_zoom() == 0 || !tilemap || !vm || !zoom_module)
	{
		scene_dump(list, count, v);
		return;
	}

	int ox, oy, ow, oh;
	graphics_screen_rect(controls_screen_size(), &ox, &oy, &ow, &oh);
	float s = map_scale(controls_map_zoom());
	v->w = fminf(ow / s, W);
	v->h = fminf(oh / s, H);
	v->scale_x = W / v->w;
	v->scale_y = H / v->h;
	float fx, fy;
	find_focus(tilemap, &fx, &fy);
	/* Whole top screen pixels, or the map would shimmer against itself while it moves. */
	float sx = ow / v->w, sy = oh / v->h;
	v->x = roundf(fminf(fmaxf(fx - v->w / 2, 0), W - v->w) * sx) / sx;
	v->y = roundf(fminf(fmaxf(fy - v->h / 2, 0), H - v->h) * sy) / sy;
	v->on = v->scale_x > 1.001f || v->scale_y > 1.001f;

	for (int i = 0; i < count; i++) if (list[i]->is_viewport) list[i]->on_map = false;
	for (int i = 0; i < count; i++)
		if (list[i]->is_tilemap)
		{
			list[i]->on_map = true;
			if (list[i]->viewport) list[i]->viewport->on_map = true;
		}
	for (int i = 0; i < count; i++)
	{
		Drawable* d = list[i];
		if (d->is_viewport || d->is_tilemap) continue;
		if (d->viewport && d->viewport->on_map) { d->on_map = true; continue; }
		if (d->fixed) { d->on_map = false; continue; }
		if (d->looks < 2 && d->obj && (d->looks == 0 || map_frames - d->seen >= RECHECK))
		{
			bool fresh = d->looks == 0 && !d->viewport && map_frames > RECHECK;
			Call c = { .name = "on_map?", .args = { mrb_obj_value(d->obj), mrb_bool_value(fresh) }, .argc = 2 };
			d->follows_map |= mrb_test(ask(&c));
			d->looks = d->follows_map ? 2 : d->looks + 1;
			d->seen = map_frames;
		}
		d->on_map = d->follows_map || (d->covers_screen && d->covers_screen(d));
	}
	scene_dump(list, count, v);
}

/* A test hook: with a file scenedump in HOST_DIR, everything on the screen is logged now and then. */
static void scene_dump(Drawable** list, int count, const ZoomView* v)
{
	static int want = -1;
	if (want < 0)
	{
		FILE* f = fopen(HOST_DIR "/scenedump", "r");
		want = f != NULL;
		if (f) fclose(f);
	}
	static u64 last;
	u64 now = osGetTime();
	if (!want || !vm || now - last < 15000) return;
	last = now;
	log_printf("Scene: %d things, zoom %d, view %.1f,%.1f %.1fx%.1f\n", count, v->on, v->x, v->y, v->w, v->h);
	for (int i = 0; i < count; i++)
	{
		Drawable* d = list[i];
		char what[96] = "";
		if (d->describe) d->describe(d, what, sizeof(what));
		log_printf("  %s%s #%u z %d in #%d %s%s\n", d->is_viewport ? "Viewport" : d->is_tilemap ? "Tilemap" : d->obj ? mrb_obj_classname(vm, mrb_obj_value(d->obj)) : "?",
		           d->fixed ? " (window)" : "", d->serial, d->z, d->viewport ? (int)d->viewport->serial : -1, what, d->on_map ? " MAP" : "");
	}
}

void rgss_init_zoom(mrb_state* mrb)
{
	vm = mrb;
	zoom_module = mrb_define_module(mrb, "VxZoom");
}

#endif
