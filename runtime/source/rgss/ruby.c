#ifdef HAVE_MRUBY

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <3ds.h>
#include <mruby.h>
#include <mruby/array.h>
#include <mruby/compile.h>
#include <mruby/irep.h>
#include <mruby/string.h>
#include <mruby/variable.h>

#include "controls.h"
#include "heap.h"
#include "jit.h"
#include "log.h"
#include "pagealloc.h"
#include "perf.h"
#include "rgss/binding.h"
#include "rgss/bitmap.h"
#include "rgss/graphics.h"
#include "rgss/input.h"
#include "rgss/ruby.h"

/* Raised by Graphics.update when the app must close. Derives from Exception, not StandardError,
 * so a game's `rescue => e` doesn't swallow it (RGSS treats its reset exception the same way). */
static struct RClass* quit_class;

/* ---------------------------------------------------------------- Graphics */

static mrb_value g_update(mrb_state* mrb, mrb_value self)
{
	if (!graphics_update()) mrb_raise(mrb, quit_class, "application closing");
	/* Garbage left lying around makes the heap grow, and it never shrinks; between frames nothing is half-built. */
	if (heap_grew()) mrb_full_gc(mrb);
	return mrb_nil_value();
}

static mrb_value g_wait(mrb_state* mrb, mrb_value self)
{
	mrb_int frames;
	mrb_get_args(mrb, "i", &frames);
	for (mrb_int i = 0; i < frames; i++) g_update(mrb, self);
	return mrb_nil_value();
}

static mrb_value g_frame_count(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(graphics_frame_count()); }

/* Milliseconds since boot, for profiling from Ruby. */
static mrb_value g_ms(mrb_state* mrb, mrb_value self) { return mrb_float_value(mrb, svcGetSystemTick() * 1000.0 / SYSCLOCK_ARM11); }

static mrb_value g_set_frame_count(mrb_state* mrb, mrb_value self)
{
	mrb_int n;
	mrb_get_args(mrb, "i", &n);
	graphics_set_frame_count((unsigned)n);
	return mrb_fixnum_value(n);
}

static mrb_value g_frame_rate(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(60); }

static mrb_value g_set_frame_rate(mrb_state* mrb, mrb_value self)
{
	mrb_int n;
	mrb_get_args(mrb, "i", &n);
	if (n != 60) log_printf("Graphics.frame_rate = %d ignored (3DS runs at 60)\n", (int)n);
	return mrb_fixnum_value(n);
}

static mrb_value g_width(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(graphics_width()); }
static mrb_value g_height(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(graphics_height()); }

static mrb_value g_resize_screen(mrb_state* mrb, mrb_value self)
{
	mrb_int w, h;
	mrb_get_args(mrb, "ii", &w, &h);
	graphics_resize_screen((int)w, (int)h);
	return mrb_nil_value();
}

static mrb_value g_brightness(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(graphics_brightness()); }

static mrb_value g_set_brightness(mrb_state* mrb, mrb_value self)
{
	mrb_int n;
	mrb_get_args(mrb, "i", &n);
	graphics_set_brightness((int)n);
	return mrb_fixnum_value(n);
}

/* fadeout/fadein over n frames by stepping brightness. */
static mrb_value g_fade(mrb_state* mrb, mrb_value self, int target)
{
	mrb_int frames;
	mrb_get_args(mrb, "i", &frames);
	int start = graphics_brightness();
	for (mrb_int i = 1; i <= frames; i++)
	{
		graphics_set_brightness(start + (int)((target - start) * i / frames));
		g_update(mrb, self);
	}
	graphics_set_brightness(target);
	return mrb_nil_value();
}

static mrb_value g_fadeout(mrb_state* mrb, mrb_value self) { return g_fade(mrb, self, 0); }
static mrb_value g_fadein(mrb_state* mrb, mrb_value self) { return g_fade(mrb, self, 255); }

static mrb_value g_noop(mrb_state* mrb, mrb_value self) { return mrb_nil_value(); }

static mrb_value g_freeze(mrb_state* mrb, mrb_value self) { graphics_freeze(); return mrb_nil_value(); }

/* transition(duration = 10, filename = "", vague = 40) */
static mrb_value g_transition(mrb_state* mrb, mrb_value self)
{
	mrb_int duration = 10, vague = 40;
	mrb_value filename = mrb_nil_value();
	mrb_get_args(mrb, "|ioi", &duration, &filename, &vague);
	bool ok;
	if (mrb_string_p(filename) && RSTRING_LEN(filename) > 0 && duration > 0)
	{
		mrb_value picture = mrb_obj_new(mrb, rgss_bitmap_class, 1, &filename);
		Bitmap* b = bitmap_get(mrb, picture);
		ok = graphics_transition_map((int)duration, bitmap_pixels(mrb, b), b->width, b->height, (int)vague);
		mrb_funcall(mrb, picture, "dispose", 0);
	}
	else ok = graphics_transition((int)duration);
	if (!ok) mrb_raise(mrb, quit_class, "application closing");
	return mrb_nil_value();
}

/* Reading the GPU frame back isn't done yet; give the game a blank bitmap it can still use. */
static mrb_value g_snap_to_bitmap(mrb_state* mrb, mrb_value self)
{
	mrb_value bmp = bitmap_new(mrb, graphics_width(), graphics_height());
	Bitmap* b = bitmap_get(mrb, bmp);
	graphics_snap(bitmap_pixels_w(mrb, b));
	bitmap_mark_dirty(b, 0, 0, b->width, b->height);
	return bmp;
}

/* ---------------------------------------------------------------- Input */

/* Accepts a Symbol (:C, RGSS3 style) or an Integer code. */
static int key_arg(mrb_state* mrb)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	if (mrb_symbol_p(v)) return input_key_from_name(mrb_sym_name(mrb, mrb_symbol(v)));
	if (mrb_integer_p(v)) return (int)mrb_integer(v);
	return 0;
}

static mrb_value i_update(mrb_state* mrb, mrb_value self) { input_update(); return mrb_nil_value(); }
static mrb_value i_press(mrb_state* mrb, mrb_value self) { return mrb_bool_value(input_press(key_arg(mrb))); }
static mrb_value i_trigger(mrb_state* mrb, mrb_value self) { return mrb_bool_value(input_trigger(key_arg(mrb))); }
static mrb_value i_repeat(mrb_state* mrb, mrb_value self) { return mrb_bool_value(input_repeat(key_arg(mrb))); }
static mrb_value i_dir4(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(input_dir4()); }
/* Overwrites the start of a String the game passed to Windows as a buffer. */
static void copy_out(mrb_state* mrb, mrb_value buf, const void* data, mrb_int size)
{
	mrb_str_modify(mrb, mrb_str_ptr(buf));
	memcpy(RSTRING_PTR(buf), data, (size_t)(RSTRING_LEN(buf) < size ? RSTRING_LEN(buf) : size));
}

/* Input.__keyboard_state(buf, scan): overwrite the start of a String with the 256 key states that
 * GetKeyboardState reports. scan also reads the buttons, for games that replace Input.update. */
static mrb_value i_keyboard_state(mrb_state* mrb, mrb_value self)
{
	mrb_value buf;
	mrb_bool scan = FALSE;
	mrb_get_args(mrb, "S|b", &buf, &scan);
	if (scan) input_scan();
	copy_out(mrb, buf, controls_vk_state(), 256);
	return buf;
}

/* Input.__vk_down?(code): is this Windows virtual key down? */
static mrb_value i_vk_down(mrb_state* mrb, mrb_value self)
{
	mrb_int vk;
	mrb_get_args(mrb, "i", &vk);
	return mrb_bool_value(controls_vk_state()[vk & 0xFF] != 0);
}


/* Win32API#call. Scripts make these calls all through every frame, so the answer's kind is settled once, in
 * Win32API#initialize (source/ruby/60_compat.rb, KINDS), and the frequent ones are answered here. The rest
 * of the known functions go to Win32API#__call_known. A function we don't have does nothing and returns 0. */
static mrb_value w32_call(mrb_state* mrb, mrb_value self)
{
	enum { UNKNOWN, KNOWN, KEY_STATE, KEYBOARD_STATE, XINPUT_GET, XINPUT_SET };
	const mrb_value* argv;
	mrb_int argc;
	mrb_value kind = mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@kind"));
	mrb_get_args(mrb, "*", &argv, &argc);
	switch (mrb_integer_p(kind) ? mrb_integer(kind) : KNOWN)
	{
	case UNKNOWN:
	case XINPUT_SET:   /* vibration */
		return mrb_fixnum_value(0);
	case KEY_STATE:
		if (argc < 1 || !mrb_integer_p(argv[0])) break;
		/* 0x8080 as a signed SHORT: passes &0x8000, &0x80 and <0 checks */
		return mrb_fixnum_value(controls_vk_state()[mrb_integer(argv[0]) & 0xFF] ? -32640 : 0);
	case KEYBOARD_STATE:
		if (argc < 1 || !mrb_string_p(argv[0])) break;
		input_scan();
		copy_out(mrb, argv[0], controls_vk_state(), 256);
		return mrb_fixnum_value(1);
	case XINPUT_GET:   /* (pad number, XINPUT_STATE): 0, or 1167, "not connected", unless the player chose a controller */
	{
		u8 state[16];
		if (argc < 2 || !mrb_integer_p(argv[0]) || mrb_integer(argv[0]) != 0 || !mrb_string_p(argv[1]) ||
			!controls_xinput_state(state)) return mrb_fixnum_value(1167);
		copy_out(mrb, argv[1], state, sizeof(state));
		return mrb_fixnum_value(0);
	}
	}
	return mrb_funcall_argv(mrb, self, mrb_intern_lit(mrb, "__call_known"), argc, argv);
}
static mrb_value i_dir8(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(input_dir8()); }

/* ---------------------------------------------------------------- Kernel */

/* RGSS3's msgbox / msgbox_p: no dialog yet, so log instead. */
static mrb_value k_msgbox(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	for (mrb_int i = 0; i < argc; i++)
	{
		mrb_value s = mrb_string_p(argv[i]) ? argv[i] : mrb_inspect(mrb, argv[i]);
		log_printf("[msgbox] %s\n", mrb_string_cstr(mrb, s));
	}
	return mrb_nil_value();
}

/* Kernel#__vxace_write(str): the one primitive puts/print/p are built on (source/ruby/prelude.rb). */
static mrb_value k_write(mrb_state* mrb, mrb_value self)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	log_printf("%.*s", (int)RSTRING_LEN(s), RSTRING_PTR(s));
	return mrb_nil_value();
}

/* Kernel#__vxace_warn_once(what): log an unsupported feature the first time it's used. */
static mrb_value k_warn_once(mrb_state* mrb, mrb_value self)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	/* rgss_warn_once keeps the pointer, so intern the text for a stable copy. */
	rgss_warn_once(mrb_sym_name(mrb, mrb_intern_str(mrb, s)));
	return mrb_nil_value();
}

/* The compiled source/ruby files (generated by the Makefile with mrbc). */
extern const uint8_t rgss_prelude[];
extern size_t (*mrb_vxace_live_bytes)(void);   /* mruby src/gc.c */

static mrb_state* the_mrb;

bool rgss_can_collect(void)
{
	return the_mrb && !the_mrb->gc.collecting && !the_mrb->gc.disabled && !the_mrb->gc.iterating;
}

/* Array#include?, which mruby only has in Enumerable: a block call and a temporary array per element. */
static mrb_value ary_include(mrb_state* mrb, mrb_value self)
{
	mrb_value what = mrb_get_arg1(mrb);
	int ai = mrb_gc_arena_save(mrb);
	for (mrb_int i = 0; i < RARRAY_LEN(self); i++)   /* an == of the game's may change the array */
	{
		if (mrb_equal(mrb, RARRAY_PTR(self)[i], what)) return mrb_true_value();
		mrb_gc_arena_restore(mrb, ai);
	}
	return mrb_false_value();
}

static void define_bindings(mrb_state* mrb)
{
	mrb_define_method(mrb, mrb->array_class, "include?", ary_include, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, mrb->array_class, "member?", ary_include, MRB_ARGS_REQ(1));

	rgss_init_types(mrb);
	rgss_init_bitmap(mrb);
	rgss_init_sprite(mrb);
	rgss_init_text(mrb);
	rgss_init_table(mrb);
	rgss_init_tilemap(mrb);
	rgss_init_zoom(mrb);
	rgss_init_io(mrb);
	rgss_init_marshal(mrb);
	rgss_init_crypt(mrb);
	rgss_init_stock(mrb);
	rgss_init_json(mrb);
	rgss_init_keyscript(mrb);
	rgss_init_audio(mrb);
	rgss_init_movie(mrb);

	mrb_define_method(mrb, mrb->kernel_module, "__vxace_write", k_write, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, mrb->kernel_module, "__vxace_warn_once", k_warn_once, MRB_ARGS_REQ(1));

	quit_class = mrb_define_class(mrb, "VxAce3DSQuit", E_EXCEPTION);

	struct RClass* g = mrb_define_module(mrb, "Graphics");
	mrb_define_module_function(mrb, g, "update", g_update, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "wait", g_wait, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "frame_count", g_frame_count, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "__ms", g_ms, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "frame_count=", g_set_frame_count, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "frame_rate", g_frame_rate, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "frame_rate=", g_set_frame_rate, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "width", g_width, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "height", g_height, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "resize_screen", g_resize_screen, MRB_ARGS_REQ(2));
	mrb_define_module_function(mrb, g, "brightness", g_brightness, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "brightness=", g_set_brightness, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "fadeout", g_fadeout, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "fadein", g_fadein, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, g, "freeze", g_freeze, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "transition", g_transition, MRB_ARGS_OPT(3));
	mrb_define_module_function(mrb, g, "snap_to_bitmap", g_snap_to_bitmap, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, g, "frame_reset", g_noop, MRB_ARGS_NONE());

	struct RClass* in = mrb_define_module(mrb, "Input");
	mrb_define_module_function(mrb, in, "update", i_update, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, in, "press?", i_press, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, in, "trigger?", i_trigger, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, in, "repeat?", i_repeat, MRB_ARGS_REQ(1));
	mrb_define_module_function(mrb, in, "dir4", i_dir4, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, in, "dir8", i_dir8, MRB_ARGS_NONE());
	mrb_define_module_function(mrb, in, "__keyboard_state", i_keyboard_state, MRB_ARGS_ARG(1, 1));
	mrb_define_module_function(mrb, in, "__vk_down?", i_vk_down, MRB_ARGS_REQ(1));
	struct RClass* w = mrb_define_class(mrb, "Win32API", mrb->object_class);
	mrb_define_method(mrb, w, "call", w32_call, MRB_ARGS_ANY());
	mrb_define_method(mrb, w, "Call", w32_call, MRB_ARGS_ANY());
	/* In RGSS3 the key constants are Symbols: Input::C == :C. */
	for (int k = 1; k < RGSS_KEY_MAX; k++)
	{
		const char* name = input_key_name(k);
		if (strcmp(name, "?") != 0) mrb_define_const(mrb, in, name, mrb_symbol_value(mrb_intern_cstr(mrb, name)));
	}

	mrb_define_method(mrb, mrb->kernel_module, "msgbox", k_msgbox, MRB_ARGS_ANY());
	mrb_define_method(mrb, mrb->kernel_module, "msgbox_p", k_msgbox, MRB_ARGS_ANY());
}

/* ---------------------------------------------------------------- running */

/* What Game.exe does: run Data/Scripts.rvdata2 section by section. With no game data (the runtime
 * on its own) it runs a button self-test instead. romfs:/main.mrb or main.rb replace this. */
static const char BootGame[] =
	"scripts = begin\n"
	"  load_data('Data/Scripts.rvdata2')\n"
	"rescue => e\n"
	"  puts \"No game scripts (#{e.class}: #{e.message})\"\n"
	"  nil\n"
	"end\n"
	"if scripts\n"
	"  puts \"#{scripts.size} script sections\"\n"
	"  scripts.each do |id, name, code|\n"
	"    src = Zlib::Inflate.inflate(code)\n"
	"    next if src.empty?\n"
	"    eval(src, TOPLEVEL_BINDING, name.to_s.empty? ? \"Section#{id}\" : name)\n"
	"  end\n"
	"else\n"
	"  puts \"mruby #{MRUBY_VERSION} is running.\"\n"
	"  puts 'Press buttons; A/B/X/Y log here. Hold A+B+Y to quit.'\n"
	"  names = { Input::C => 'A (confirm)', Input::B => 'B (cancel)', Input::X => 'X', Input::A => 'Y (dash)' }\n"
	"  loop do\n"
	"    Graphics.update\n"
	"    Input.update\n"
	"    names.each { |key, label| puts \"#{label} at frame #{Graphics.frame_count}\" if Input.trigger?(key) }\n"
	"    break if Input.press?(:B) && Input.press?(:C) && Input.press?(:A)\n"
	"  end\n"
	"  puts 'Self-test finished.'\n"
	"end\n";

static void* read_file(const char* path, size_t* size)
{
	FILE* f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	char* buf = len >= 0 ? malloc((size_t)len + 1) : NULL;
	if (buf && fread(buf, 1, (size_t)len, f) != (size_t)len) { free(buf); buf = NULL; }
	fclose(f);
	if (buf) { buf[len] = 0; *size = (size_t)len; }
	return buf;
}

static void report_exception(mrb_state* mrb)
{
	mrb_value exc = mrb_obj_value(mrb->exc);
	mrb->exc = NULL;
	if (mrb_obj_is_kind_of(mrb, exc, quit_class)) return;

	mrb_value msg = mrb_inspect(mrb, exc);
	log_printf("\nScript error: %s\n", mrb_string_cstr(mrb, msg));

	mrb_value bt = mrb_funcall(mrb, exc, "backtrace", 0);
	if (mrb_array_p(bt))
		for (mrb_int i = 0; i < RARRAY_LEN(bt) && i < 12; i++)
		{
			mrb_value line = mrb_ary_ref(mrb, bt, i);
			if (mrb_string_p(line)) log_printf("  %s\n", mrb_string_cstr(mrb, line));
		}
}

/* GC pacing is left at mruby's default (fix11): the 3x-during-loading tuning let the heap grow
 * further before each collection, which a 64 MB memory mode can't afford. */
void ruby_loading_done(void)
{
}

void ruby_run(void)
{
	mrb_vxace_live_bytes = pagealloc_live;   /* lets big dead buffers trigger a major collection */
	mrb_state* mrb = mrb_open();
	if (!mrb) { log_printf("mruby: out of memory\n"); return; }
	the_mrb = mrb;
	jit_init(mrb);
	define_bindings(mrb);
	mrb_load_irep(mrb, rgss_prelude);
	if (mrb->exc)
	{
		log_printf("Runtime prelude failed:\n");
		report_exception(mrb);
		mrb_close(mrb);
		return;
	}

	size_t size;
	void* code;
	if ((code = read_file("romfs:/main.mrb", &size)))
	{
		log_printf("Running romfs:/main.mrb (%u bytes)\n", (unsigned)size);
		mrb_load_irep_buf(mrb, code, size);
	}
	else if ((code = read_file("romfs:/main.rb", &size)))
	{
		log_printf("Compiling romfs:/main.rb (%u bytes)\n", (unsigned)size);
		mrb_load_nstring(mrb, code, size);
	}
	else
	{
		log_printf("Starting the game\n");
		mrb_load_string(mrb, BootGame);
	}
	free(code);

	if (mrb->exc) report_exception(mrb);
	mrb_load_string(mrb, "while $__vx_at_exit && (b = $__vx_at_exit.pop); b.call; end");   /* Kernel#at_exit */
	if (mrb->exc) report_exception(mrb);
	perf_exit();   /* it reads mruby's stack */
	log_closing("Ruby");
	mrb_close(mrb);
}

mrb_state* rgss_mrb(void) { return the_mrb; }   /* perf_ruby.c */

#endif /* HAVE_MRUBY */
