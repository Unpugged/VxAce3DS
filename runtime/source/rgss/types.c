/* Rect, Color, Tone and RGSSError. */
#ifdef HAVE_MRUBY

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "rgss/binding.h"

struct RClass *rgss_rect_class, *rgss_color_class, *rgss_tone_class, *rgss_error_class;

static void free_ptr(mrb_state* mrb, void* p) { mrb_free(mrb, p); }

const mrb_data_type rgss_rect_type = { "Rect", free_ptr };
const mrb_data_type rgss_color_type = { "Color", free_ptr };
const mrb_data_type rgss_tone_type = { "Tone", free_ptr };

double rgss_num(mrb_state* mrb, mrb_value v)
{
	if (mrb_integer_p(v)) return (double)mrb_integer(v);
	if (mrb_float_p(v)) return mrb_float(v);
	return mrb_as_float(mrb, v);
}

void rgss_keep(mrb_state* mrb, mrb_value self, const char* slot, mrb_value v)
{
	mrb_iv_set(mrb, self, mrb_intern_cstr(mrb, slot), v);
}

void rgss_warn_once(const char* what)
{
	static const char* seen[64];
	static int count;
	for (int i = 0; i < count; i++)
		if (seen[i] == what || strcmp(seen[i], what) == 0) return;
	if (count < 64) seen[count++] = what;
	log_printf("[not yet supported] %s\n", what);
}

static double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Allocates the C struct for a freshly created object (called from initialize). */
static void* init_data(mrb_state* mrb, mrb_value self, const mrb_data_type* type, size_t size)
{
	void* p = DATA_PTR(self);
	if (p) mrb_free(mrb, p);
	p = mrb_calloc(mrb, 1, size);
	mrb_data_init(self, p, type);
	return p;
}

static mrb_value new_object(mrb_state* mrb, struct RClass* cls, const mrb_data_type* type, void* data)
{
	return mrb_obj_value(mrb_data_object_alloc(mrb, cls, data, type));
}

/* ================================================================ Rect */

RgssRect* rgss_rect_get(mrb_state* mrb, mrb_value v) { return DATA_GET_PTR(mrb, v, &rgss_rect_type, RgssRect); }

mrb_value rgss_rect_new(mrb_state* mrb, int x, int y, int w, int h)
{
	RgssRect* r = mrb_malloc(mrb, sizeof(RgssRect));
	*r = (RgssRect){ x, y, w, h };
	return new_object(mrb, rgss_rect_class, &rgss_rect_type, r);
}

/* set(x, y, w, h) / set(rect) */
static void rect_assign(mrb_state* mrb, RgssRect* r)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	if (argc == 1) *r = *rgss_rect_get(mrb, argv[0]);
	else if (argc == 4)
		*r = (RgssRect){ (int)rgss_num(mrb, argv[0]), (int)rgss_num(mrb, argv[1]), (int)rgss_num(mrb, argv[2]), (int)rgss_num(mrb, argv[3]) };
	else if (argc != 0) mrb_raise(mrb, E_ARGUMENT_ERROR, "Rect takes 0, 1 or 4 arguments");
}

static mrb_value rect_init(mrb_state* mrb, mrb_value self)
{
	rect_assign(mrb, init_data(mrb, self, &rgss_rect_type, sizeof(RgssRect)));
	return self;
}

static mrb_value rect_set(mrb_state* mrb, mrb_value self) { rect_assign(mrb, rgss_rect_get(mrb, self)); return self; }
static mrb_value rect_empty(mrb_state* mrb, mrb_value self) { *rgss_rect_get(mrb, self) = (RgssRect){ 0 }; return self; }

#define RECT_FIELD(name)                                                                             \
	static mrb_value rect_get_##name(mrb_state* mrb, mrb_value self)                                 \
	{ return mrb_fixnum_value(rgss_rect_get(mrb, self)->name); }                                    \
	static mrb_value rect_set_##name(mrb_state* mrb, mrb_value self)                                 \
	{ mrb_value v = mrb_get_arg1(mrb); rgss_rect_get(mrb, self)->name = (int)rgss_num(mrb, v); return v; }
RECT_FIELD(x) RECT_FIELD(y) RECT_FIELD(width) RECT_FIELD(height)

static mrb_value rect_eq(mrb_state* mrb, mrb_value self)
{
	mrb_value o = mrb_get_arg1(mrb);
	if (!mrb_obj_is_kind_of(mrb, o, rgss_rect_class)) return mrb_false_value();
	return mrb_bool_value(memcmp(rgss_rect_get(mrb, self), rgss_rect_get(mrb, o), sizeof(RgssRect)) == 0);
}

static mrb_value rect_to_s(mrb_state* mrb, mrb_value self)
{
	RgssRect* r = rgss_rect_get(mrb, self);
	return mrb_format(mrb, "(%d, %d, %d, %d)", r->x, r->y, r->width, r->height);
}

/* ================================================================ Color */

RgssColor* rgss_color_get(mrb_state* mrb, mrb_value v) { return DATA_GET_PTR(mrb, v, &rgss_color_type, RgssColor); }

static void color_put(RgssColor* c, double r, double g, double b, double a)
{
	c->red = clamp(r, 0, 255); c->green = clamp(g, 0, 255); c->blue = clamp(b, 0, 255); c->alpha = clamp(a, 0, 255);
}

mrb_value rgss_color_new(mrb_state* mrb, double r, double g, double b, double a)
{
	RgssColor* c = mrb_malloc(mrb, sizeof(RgssColor));
	color_put(c, r, g, b, a);
	return new_object(mrb, rgss_color_class, &rgss_color_type, c);
}

static void color_assign(mrb_state* mrb, RgssColor* c)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	if (argc == 1) *c = *rgss_color_get(mrb, argv[0]);
	else if (argc == 3 || argc == 4)
		color_put(c, rgss_num(mrb, argv[0]), rgss_num(mrb, argv[1]), rgss_num(mrb, argv[2]), argc == 4 ? rgss_num(mrb, argv[3]) : 255);
	else if (argc != 0) mrb_raise(mrb, E_ARGUMENT_ERROR, "Color takes 0, 1, 3 or 4 arguments");
}

static mrb_value color_init(mrb_state* mrb, mrb_value self)
{
	color_assign(mrb, init_data(mrb, self, &rgss_color_type, sizeof(RgssColor)));
	return self;
}

static mrb_value color_set(mrb_state* mrb, mrb_value self) { color_assign(mrb, rgss_color_get(mrb, self)); return self; }

#define COLOR_FIELD(name)                                                                            \
	static mrb_value color_get_##name(mrb_state* mrb, mrb_value self)                                \
	{ return mrb_float_value(mrb, rgss_color_get(mrb, self)->name); }                               \
	static mrb_value color_set_##name(mrb_state* mrb, mrb_value self)                                \
	{ mrb_value v = mrb_get_arg1(mrb); rgss_color_get(mrb, self)->name = clamp(rgss_num(mrb, v), 0, 255); return v; }
COLOR_FIELD(red) COLOR_FIELD(green) COLOR_FIELD(blue) COLOR_FIELD(alpha)

static mrb_value color_eq(mrb_state* mrb, mrb_value self)
{
	mrb_value o = mrb_get_arg1(mrb);
	if (!mrb_obj_is_kind_of(mrb, o, rgss_color_class)) return mrb_false_value();
	return mrb_bool_value(memcmp(rgss_color_get(mrb, self), rgss_color_get(mrb, o), sizeof(RgssColor)) == 0);
}

static mrb_value color_to_s(mrb_state* mrb, mrb_value self)
{
	RgssColor* c = rgss_color_get(mrb, self);
	char buf[96];
	snprintf(buf, sizeof(buf), "(%f, %f, %f, %f)", c->red, c->green, c->blue, c->alpha);
	return mrb_str_new_cstr(mrb, buf);
}

/* ================================================================ Tone */

RgssTone* rgss_tone_get(mrb_state* mrb, mrb_value v) { return DATA_GET_PTR(mrb, v, &rgss_tone_type, RgssTone); }

static void tone_put(RgssTone* t, double r, double g, double b, double gray)
{
	t->red = clamp(r, -255, 255); t->green = clamp(g, -255, 255); t->blue = clamp(b, -255, 255); t->gray = clamp(gray, 0, 255);
}

mrb_value rgss_tone_new(mrb_state* mrb, double r, double g, double b, double gray)
{
	RgssTone* t = mrb_malloc(mrb, sizeof(RgssTone));
	tone_put(t, r, g, b, gray);
	return new_object(mrb, rgss_tone_class, &rgss_tone_type, t);
}

static void tone_assign(mrb_state* mrb, RgssTone* t)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	if (argc == 1) *t = *rgss_tone_get(mrb, argv[0]);
	else if (argc == 3 || argc == 4)
		tone_put(t, rgss_num(mrb, argv[0]), rgss_num(mrb, argv[1]), rgss_num(mrb, argv[2]), argc == 4 ? rgss_num(mrb, argv[3]) : 0);
	else if (argc != 0) mrb_raise(mrb, E_ARGUMENT_ERROR, "Tone takes 0, 1, 3 or 4 arguments");
}

static mrb_value tone_init(mrb_state* mrb, mrb_value self)
{
	tone_assign(mrb, init_data(mrb, self, &rgss_tone_type, sizeof(RgssTone)));
	return self;
}

static mrb_value tone_set(mrb_state* mrb, mrb_value self) { tone_assign(mrb, rgss_tone_get(mrb, self)); return self; }

static mrb_value tone_get_red(mrb_state* mrb, mrb_value self) { return mrb_float_value(mrb, rgss_tone_get(mrb, self)->red); }
static mrb_value tone_get_green(mrb_state* mrb, mrb_value self) { return mrb_float_value(mrb, rgss_tone_get(mrb, self)->green); }
static mrb_value tone_get_blue(mrb_state* mrb, mrb_value self) { return mrb_float_value(mrb, rgss_tone_get(mrb, self)->blue); }
static mrb_value tone_get_gray(mrb_state* mrb, mrb_value self) { return mrb_float_value(mrb, rgss_tone_get(mrb, self)->gray); }
static mrb_value tone_set_red(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); rgss_tone_get(mrb, self)->red = clamp(rgss_num(mrb, v), -255, 255); return v; }
static mrb_value tone_set_green(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); rgss_tone_get(mrb, self)->green = clamp(rgss_num(mrb, v), -255, 255); return v; }
static mrb_value tone_set_blue(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); rgss_tone_get(mrb, self)->blue = clamp(rgss_num(mrb, v), -255, 255); return v; }
static mrb_value tone_set_gray(mrb_state* mrb, mrb_value self) { mrb_value v = mrb_get_arg1(mrb); rgss_tone_get(mrb, self)->gray = clamp(rgss_num(mrb, v), 0, 255); return v; }

static mrb_value tone_eq(mrb_state* mrb, mrb_value self)
{
	mrb_value o = mrb_get_arg1(mrb);
	if (!mrb_obj_is_kind_of(mrb, o, rgss_tone_class)) return mrb_false_value();
	return mrb_bool_value(memcmp(rgss_tone_get(mrb, self), rgss_tone_get(mrb, o), sizeof(RgssTone)) == 0);
}

/* ================================================================ Marshal support
 * RGSS3 dumps Color and Tone as 4 little-endian doubles via _dump/_load (Marshal type 'u'). */

static mrb_value dump_doubles(mrb_state* mrb, const double* d)
{
	return mrb_str_new(mrb, (const char*)d, 4 * sizeof(double));   /* ARM is little-endian */
}

static void load_doubles(mrb_state* mrb, mrb_value str, double* d)
{
	if (RSTRING_LEN(str) < (mrb_int)(4 * sizeof(double))) mrb_raise(mrb, E_ARGUMENT_ERROR, "bad dump data");
	memcpy(d, RSTRING_PTR(str), 4 * sizeof(double));
}

static mrb_value color_dump(mrb_state* mrb, mrb_value self) { return dump_doubles(mrb, &rgss_color_get(mrb, self)->red); }
static mrb_value tone_dump(mrb_state* mrb, mrb_value self) { return dump_doubles(mrb, &rgss_tone_get(mrb, self)->red); }

static mrb_value color_load(mrb_state* mrb, mrb_value cls)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	double d[4];
	load_doubles(mrb, s, d);
	return rgss_color_new(mrb, d[0], d[1], d[2], d[3]);
}

static mrb_value tone_load(mrb_state* mrb, mrb_value cls)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	double d[4];
	load_doubles(mrb, s, d);
	return rgss_tone_new(mrb, d[0], d[1], d[2], d[3]);
}

/* ================================================================ dup / clone
 * mruby allocates the copy without a C struct and calls initialize_copy(original). */

static mrb_value copy_data(mrb_state* mrb, mrb_value self, const mrb_data_type* type, size_t size)
{
	mrb_value orig = mrb_get_arg1(mrb);
	void* src = mrb_data_get_ptr(mrb, orig, type);
	if (!src) mrb_raise(mrb, E_TYPE_ERROR, "initialize_copy: wrong argument type");
	memcpy(init_data(mrb, self, type, size), src, size);
	return self;
}

static mrb_value rect_copy(mrb_state* mrb, mrb_value self) { return copy_data(mrb, self, &rgss_rect_type, sizeof(RgssRect)); }
static mrb_value color_copy(mrb_state* mrb, mrb_value self) { return copy_data(mrb, self, &rgss_color_type, sizeof(RgssColor)); }
static mrb_value tone_copy(mrb_state* mrb, mrb_value self) { return copy_data(mrb, self, &rgss_tone_type, sizeof(RgssTone)); }

/* ================================================================ init */

/* Integer#[]: bit n of the number in two's complement (0 or 1). Missing from mruby. Games also reach it by
 * accident, when a function returns 0 for "nothing" where its callers expect an array. */
static mrb_value int_aref(mrb_state* mrb, mrb_value self)
{
	mrb_value nv = mrb_ensure_int_type(mrb, mrb_get_arg1(mrb));
	mrb_int n = mrb_integer(nv);
	if (n < 0) return mrb_fixnum_value(0);
	if (!mrb_integer_p(self))   /* Bignum */
		return mrb_funcall(mrb, mrb_funcall(mrb, self, ">>", 1, nv), "&", 1, mrb_fixnum_value(1));
	mrb_int v = mrb_integer(self);
	const mrb_int top = (mrb_int)sizeof(mrb_int) * 8 - 1;
	return mrb_fixnum_value((v >> (n < top ? n : top)) & 1);
}

void rgss_init_types(mrb_state* mrb)
{
	mrb_define_method(mrb, mrb->integer_class, "[]", int_aref, MRB_ARGS_REQ(1));
	rgss_error_class = mrb_define_class(mrb, "RGSSError", E_STANDARD_ERROR);

	struct RClass* c = rgss_rect_class = mrb_define_class(mrb, "Rect", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", rect_init, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "set", rect_set, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "empty", rect_empty, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "x", rect_get_x, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "y", rect_get_y, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "width", rect_get_width, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "height", rect_get_height, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "x=", rect_set_x, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "y=", rect_set_y, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "width=", rect_set_width, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "height=", rect_set_height, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "==", rect_eq, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "to_s", rect_to_s, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "inspect", rect_to_s, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "initialize_copy", rect_copy, MRB_ARGS_REQ(1));

	c = rgss_color_class = mrb_define_class(mrb, "Color", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", color_init, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "set", color_set, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "red", color_get_red, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "green", color_get_green, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "blue", color_get_blue, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "alpha", color_get_alpha, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "red=", color_set_red, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "green=", color_set_green, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "blue=", color_set_blue, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "alpha=", color_set_alpha, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "==", color_eq, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "to_s", color_to_s, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "inspect", color_to_s, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "initialize_copy", color_copy, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "_dump", color_dump, MRB_ARGS_OPT(1));
	mrb_define_class_method(mrb, c, "_load", color_load, MRB_ARGS_REQ(1));

	c = rgss_tone_class = mrb_define_class(mrb, "Tone", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", tone_init, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "set", tone_set, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "red", tone_get_red, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "green", tone_get_green, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "blue", tone_get_blue, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "gray", tone_get_gray, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "red=", tone_set_red, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "green=", tone_set_green, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "blue=", tone_set_blue, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "gray=", tone_set_gray, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "==", tone_eq, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "initialize_copy", tone_copy, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "_dump", tone_dump, MRB_ARGS_OPT(1));
	mrb_define_class_method(mrb, c, "_load", tone_load, MRB_ARGS_REQ(1));
}

#endif
