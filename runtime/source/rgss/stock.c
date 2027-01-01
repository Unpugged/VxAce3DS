/* RPG Maker's own map methods, in C, for games that use them as they came.
 *
 * Looking up a tile goes through four small Ruby methods and two blocks, and busy scripts do it all the time (Princess
 * & Conquest's action system asks about every cell of a map a dozen times before showing it). When the game's main
 * loop starts, each method below is compared with the one RPG Maker VX Ace puts into every project, compiled here
 * from the same source: only if the bytecode is identical does the C version take its place. A method the game
 * changed stays, and so does every method that depends on it. Anything out of the ordinary is handed to the
 * original. */
#ifdef HAVE_MRUBY

#include <string.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/irep.h>
#include <mruby/proc.h>
#include <mruby/string.h>
#include <mruby/variable.h>

#include "host.h"
#include "log.h"
#include "rgss/binding.h"

static const char Source[] =
	"module VxStock\n"
	"class Game_Map\n"
	"  def tileset\n"
	"    $data_tilesets[@tileset_id]\n"
	"  end\n"
	"  def tile_id(x, y, z)\n"
	"    @map.data[x, y, z] || 0\n"
	"  end\n"
	"  def layered_tiles(x, y)\n"
	"    [2, 1, 0].collect {|z| tile_id(x, y, z) }\n"
	"  end\n"
	"  def layered_tiles_flag?(x, y, bit)\n"
	"    layered_tiles(x, y).any? {|tile_id| tileset.flags[tile_id] & bit != 0 }\n"
	"  end\n"
	"end\n"
	"end\n";

enum { TILESET, TILE_ID, LAYERED, FLAG, COUNT };
static const char* const names[COUNT] = { "tileset", "tile_id", "layered_tiles", "layered_tiles_flag?" };
static mrb_sym ids[COUNT], id_map, id_data, id_flags, id_tileset_id, id_tilesets;
static struct RProc* original[COUNT];   /* the game's own; NULL if it isn't the stock one */

static bool same_code(const mrb_irep* a, const mrb_irep* b)
{
	if (a->nlocals != b->nlocals || a->nregs != b->nregs || a->clen != b->clen || a->ilen != b->ilen ||
	    a->plen != b->plen || a->slen != b->slen || a->rlen != b->rlen) return false;
	if (memcmp(a->iseq, b->iseq, a->ilen + a->clen * sizeof(struct mrb_irep_catch_handler))) return false;
	if (a->slen && memcmp(a->syms, b->syms, a->slen * sizeof(mrb_sym))) return false;
	if (a->plen) return false;   /* none of these has literals in its pool */
	for (int i = 0; i < a->rlen; i++)
		if (!same_code(a->reps[i], b->reps[i])) return false;
	return true;
}

static struct RProc* ruby_method(mrb_state* mrb, struct RClass* c, mrb_sym id)
{
	mrb_method_t m = mrb_method_search_vm(mrb, &c, id);
	if (MRB_METHOD_UNDEF_P(m) || MRB_METHOD_CFUNC_P(m)) return NULL;
	return MRB_METHOD_PROC(m);
}

static bool is_c(mrb_state* mrb, struct RClass* c, mrb_sym id, mrb_func_t f)
{
	mrb_method_t m = mrb_method_search_vm(mrb, &c, id);
	return !MRB_METHOD_UNDEF_P(m) && MRB_METHOD_CFUNC_P(m) && (!f || MRB_METHOD_CFUNC(m) == f);
}

/* Whether `id` still is what it was at the start (a script may redefine a method later, or in a subclass). */
static bool still(mrb_state* mrb, struct RClass* c, int which, mrb_func_t f)
{
	if (f) return is_c(mrb, c, ids[which], f);
	return original[which] && ruby_method(mrb, c, ids[which]) == original[which];
}

static mrb_value by_game(mrb_state* mrb, mrb_value self, int which)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	struct RProc* p = original[which];
	return mrb_yield_with_class(mrb, mrb_obj_value(p), argc, argv, self, MRB_PROC_TARGET_CLASS(p));
}

/* An attribute of one of RPG Maker's data objects, if it holds a Table of `dim` dimensions. */
static RgssTable* table_of(mrb_state* mrb, mrb_value obj, mrb_sym iv, int dim)
{
	if (!mrb_object_p(obj)) return NULL;
	mrb_value v = mrb_iv_get(mrb, obj, iv);
	if (!mrb_data_p(v)) return NULL;
	RgssTable* t = rgss_table_get(mrb, v);
	return t->dim == dim && t->data ? t : NULL;
}

static RgssTable* map_data(mrb_state* mrb, mrb_value self) { return table_of(mrb, mrb_iv_get(mrb, self, id_map), id_data, 3); }

static inline bool number(mrb_value v) { return mrb_integer_p(v) || mrb_float_p(v); }

/* As Table#[] does it: numbers lose their fraction, and outside the table there is nothing (tile 0). */
static inline int tile_at(const RgssTable* t, mrb_int x, mrb_int y, mrb_int z)
{
	if (x < 0 || x >= t->xsize || y < 0 || y >= t->ysize || z < 0 || z >= t->zsize) return 0;
	return t->data[x + (mrb_int)t->xsize * (y + (mrb_int)t->ysize * z)];
}

static mrb_value tile_id(mrb_state* mrb, mrb_value self)
{
	mrb_value x, y, z;
	mrb_get_args(mrb, "ooo", &x, &y, &z);
	RgssTable* t = map_data(mrb, self);
	if (!t || !number(x) || !number(y) || !number(z)) return by_game(mrb, self, TILE_ID);
	return mrb_fixnum_value(tile_at(t, (mrb_int)rgss_num(mrb, x), (mrb_int)rgss_num(mrb, y), (mrb_int)rgss_num(mrb, z)));
}

static mrb_value layered_tiles(mrb_state* mrb, mrb_value self)
{
	mrb_value x, y;
	mrb_get_args(mrb, "oo", &x, &y);
	RgssTable* t = map_data(mrb, self);
	if (!t || !number(x) || !number(y) || !still(mrb, mrb_class(mrb, self), TILE_ID, tile_id)) return by_game(mrb, self, LAYERED);
	mrb_int tx = (mrb_int)rgss_num(mrb, x), ty = (mrb_int)rgss_num(mrb, y);
	mrb_value v[3];
	for (int i = 0; i < 3; i++) v[i] = mrb_fixnum_value(tile_at(t, tx, ty, 2 - i));
	return mrb_ary_new_from_values(mrb, 3, v);
}

static mrb_value layered_tiles_flag(mrb_state* mrb, mrb_value self)
{
	mrb_value x, y, bit;
	mrb_get_args(mrb, "ooo", &x, &y, &bit);
	RgssTable* t = map_data(mrb, self);
	struct RClass* c = mrb_class(mrb, self);
	mrb_value sets = mrb_gv_get(mrb, id_tilesets), set_id = mrb_iv_get(mrb, self, id_tileset_id);
	RgssTable* flags = NULL;
	if (mrb_array_p(sets) && mrb_integer_p(set_id)) flags = table_of(mrb, mrb_ary_ref(mrb, sets, mrb_integer(set_id)), id_flags, 1);
	if (!t || !flags || !number(x) || !number(y) || !mrb_integer_p(bit) || !still(mrb, c, TILE_ID, tile_id) ||
	    !still(mrb, c, LAYERED, layered_tiles) || !still(mrb, c, TILESET, NULL)) return by_game(mrb, self, FLAG);
	mrb_int tx = (mrb_int)rgss_num(mrb, x), ty = (mrb_int)rgss_num(mrb, y);
	for (int z = 2; z >= 0; z--)
	{
		int id = tile_at(t, tx, ty, z);
		if (id < 0 || id >= flags->xsize) return by_game(mrb, self, FLAG);
		if (flags->data[id] & mrb_integer(bit)) return mrb_true_value();
	}
	return mrb_false_value();
}

/* RPG::Map#data and RPG::Tileset#flags must be plain attributes, and Table#[] ours. */
static bool data_is_stock(mrb_state* mrb)
{
	struct RClass* rpg = mrb_module_get(mrb, "RPG");
	return is_c(mrb, mrb_class_get_under(mrb, rpg, "Map"), mrb_intern_lit(mrb, "data"), NULL) &&
	       is_c(mrb, mrb_class_get_under(mrb, rpg, "Tileset"), mrb_intern_lit(mrb, "flags"), NULL) &&
	       is_c(mrb, mrb_class_get(mrb, "Table"), mrb_intern_lit(mrb, "[]"), NULL);
}

/* A test hook for emulator runs: test.rb in HOST_DIR runs once, when the game's scripts are loaded. It can measure
 * things or change methods while the game plays. Without the file nothing happens. */
static void run_test_script(mrb_state* mrb, mrb_value self)
{
	mrb_value code = rgss_read_file(mrb, HOST_DIR "/test.rb");
	if (!mrb_string_p(code)) return;
	log_printf("Test script: " HOST_DIR "/test.rb\n");
	mrb_value top = mrb_const_get(mrb, mrb_obj_value(mrb->object_class), mrb_intern_lit(mrb, "TOPLEVEL_BINDING"));
	mrb_funcall(mrb, self, "eval", 3, code, top, mrb_str_new_lit(mrb, "test.rb"));
}

/* __vxace_stock: called when the game's main loop starts, with every script loaded. */
static mrb_value stock_install(mrb_state* mrb, mrb_value self)
{
	static bool done;
	if (done || !mrb_class_defined(mrb, "Game_Map")) return mrb_nil_value();
	done = true;
	run_test_script(mrb, self);
	if (!data_is_stock(mrb)) return mrb_nil_value();
	/* Through eval, like the game's scripts, so that equal source means equal bytecode. */
	mrb_value top = mrb_const_get(mrb, mrb_obj_value(mrb->object_class), mrb_intern_lit(mrb, "TOPLEVEL_BINDING"));
	mrb_funcall(mrb, self, "eval", 2, mrb_str_new_static(mrb, Source, sizeof(Source) - 1), top);
	struct RClass* stock = mrb_class_get_under(mrb, mrb_module_get(mrb, "VxStock"), "Game_Map");
	struct RClass* game = mrb_class_get(mrb, "Game_Map");
	id_map = mrb_intern_lit(mrb, "@map");
	id_data = mrb_intern_lit(mrb, "@data");
	id_flags = mrb_intern_lit(mrb, "@flags");
	id_tileset_id = mrb_intern_lit(mrb, "@tileset_id");
	id_tilesets = mrb_intern_lit(mrb, "$data_tilesets");
	for (int i = 0; i < COUNT; i++)
	{
		ids[i] = mrb_intern_cstr(mrb, names[i]);
		struct RProc *a = ruby_method(mrb, game, ids[i]), *b = ruby_method(mrb, stock, ids[i]);
		if (!a || !b || !same_code(a->body.irep, b->body.irep)) continue;
		original[i] = a;
		mrb_gc_register(mrb, mrb_obj_value(a));
	}
	const bool tile = original[TILE_ID], layered = tile && original[LAYERED], flag = layered && original[FLAG] && original[TILESET];
	if (tile) mrb_define_method_id(mrb, game, ids[TILE_ID], tile_id, MRB_ARGS_REQ(3));
	if (layered) mrb_define_method_id(mrb, game, ids[LAYERED], layered_tiles, MRB_ARGS_REQ(2));
	if (flag) mrb_define_method_id(mrb, game, ids[FLAG], layered_tiles_flag, MRB_ARGS_REQ(3));
	log_printf("RPG Maker's own map methods run in C: tile_id %s, layered_tiles %s, layered_tiles_flag? %s\n",
	           tile ? "yes" : "no", layered ? "yes" : "no", flag ? "yes" : "no");
	return mrb_nil_value();
}

void rgss_init_stock(mrb_state* mrb)
{
	mrb_define_method(mrb, mrb->kernel_module, "__vxace_stock", stock_install, MRB_ARGS_NONE());
}

#endif
