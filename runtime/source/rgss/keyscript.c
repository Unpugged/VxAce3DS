/* Fast paths for keyboard scripts.
 *
 * Many RGSS3 games replace Input with a script that asks Windows for all 256 key states every frame
 * and updates four 256-entry arrays in a Ruby loop. On the 3DS that loop, plus our Win32API
 * stand-in, took a fifth of every LonaRPG frame. source/ruby/60_compat.rb swaps in the C version
 * below, but only when the game's method compiles to exactly the same code as a reference copy
 * (__same_code), so an edited script keeps its own behaviour. */
#include <string.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/irep.h>
#include <mruby/opcode.h>
#include <mruby/proc.h>
#include <mruby/string.h>

#include "rgss/binding.h"

static bool same_pool(const mrb_irep_pool* a, const mrb_irep_pool* b)
{
	bool str = !(a->tt & IREP_TT_NFLAG);
	if (str != !(b->tt & IREP_TT_NFLAG)) return false;
	if (str)   /* the static flag may differ: one copy is in the program, the other was compiled now */
		return (a->tt >> 2) == (b->tt >> 2) && memcmp(a->u.str, b->u.str, a->tt >> 2) == 0;
	if (a->tt != b->tt) return false;
	if (a->tt == IREP_TT_INT32) return a->u.i32 == b->u.i32;
	if (a->tt == IREP_TT_INT64) return a->u.i64 == b->u.i64;
	if (a->tt == IREP_TT_FLOAT) return memcmp(&a->u.f, &b->u.f, sizeof(a->u.f)) == 0;
	return false;
}

static bool same_irep(const mrb_irep* a, const mrb_irep* b)
{
	if (a->nlocals != b->nlocals || a->nregs != b->nregs || a->clen != b->clen || a->ilen != b->ilen ||
		a->plen != b->plen || a->slen != b->slen || a->rlen != b->rlen) return false;
	/* The catch handler table follows the instructions. */
	if (memcmp(a->iseq, b->iseq, a->ilen + a->clen * sizeof(struct mrb_irep_catch_handler)) != 0) return false;
	for (int i = 0; i < a->slen; i++) if (a->syms[i] != b->syms[i]) return false;
	for (int i = 0; i < a->plen; i++) if (!same_pool(&a->pool[i], &b->pool[i])) return false;
	for (int i = 0; i < a->rlen; i++) if (!same_irep(a->reps[i], b->reps[i])) return false;
	return true;
}

static const mrb_irep* method_irep(mrb_state* mrb, mrb_value obj, mrb_sym mid)
{
	struct RClass* c = mrb_class(mrb, obj);
	mrb_method_t m = mrb_method_search_vm(mrb, &c, mid);
	if (MRB_METHOD_UNDEF_P(m) || !MRB_METHOD_PROC_P(m)) return NULL;
	const struct RProc* p = MRB_METHOD_PROC(m);
	return MRB_PROC_CFUNC_P(p) || MRB_PROC_ALIAS_P(p) ? NULL : p->body.irep;
}

/* VxAce3DS.__same_code(obj1, :name1, obj2, :name2): do the two methods compile to the same code? */
static mrb_value k_same_code(mrb_state* mrb, mrb_value self)
{
	mrb_value o1, o2;
	mrb_sym m1, m2;
	mrb_get_args(mrb, "onon", &o1, &m1, &o2, &m2);
	const mrb_irep *a = method_irep(mrb, o1, m1), *b = method_irep(mrb, o2, m2);
	return mrb_bool_value(a && b && same_irep(a, b));
}

/* VxAce3DS.__copy_bytes(dst, src): overwrite the start of dst with src, without resizing dst. */
static mrb_value k_copy_bytes(mrb_state* mrb, mrb_value self)
{
	mrb_value dst, src;
	mrb_get_args(mrb, "SS", &dst, &src);
	mrb_str_modify(mrb, mrb_str_ptr(dst));
	mrb_int n = RSTRING_LEN(dst) < RSTRING_LEN(src) ? RSTRING_LEN(dst) : RSTRING_LEN(src);
	memcpy(RSTRING_PTR(dst), RSTRING_PTR(src), (size_t)n);
	return dst;
}

/* VxAce3DS.__key_edges(state, triggered, pressed, released, repeated): the loop of the reference
 * Input.update in 60_compat.rb. False, with nothing changed, if the arrays aren't as expected. */
static mrb_value k_key_edges(mrb_state* mrb, mrb_value self)
{
	mrb_value state, arr[4];
	mrb_get_args(mrb, "oAAAA", &state, &arr[0], &arr[1], &arr[2], &arr[3]);
	if (!mrb_string_p(state) || RSTRING_LEN(state) < 256) return mrb_false_value();
	for (int i = 0; i < 4; i++) if (RARRAY_LEN(arr[i]) < 256) return mrb_false_value();
	for (int k = 0; k < 256; k++) if (!mrb_integer_p(RARRAY_PTR(arr[3])[k])) return mrb_false_value();
	for (int i = 0; i < 4; i++) mrb_ary_modify(mrb, mrb_ary_ptr(arr[i]));

	const uint8_t* down = (const uint8_t*)RSTRING_PTR(state);
	mrb_value *triggered = RARRAY_PTR(arr[0]), *pressed = RARRAY_PTR(arr[1]);
	mrb_value *released = RARRAY_PTR(arr[2]), *repeated = RARRAY_PTR(arr[3]);
	const mrb_value yes = mrb_true_value(), no = mrb_false_value();
	for (int k = 0; k < 256; k++)
	{
		if (down[k] & 0x80)
		{
			released[k] = no;
			bool first = !mrb_test(pressed[k]);
			triggered[k] = mrb_bool_value(first);
			if (first) pressed[k] = yes;
			mrb_int n = mrb_integer(repeated[k]);
			repeated[k] = mrb_fixnum_value(n < 17 ? n + 1 : 15);
		}
		else if (!mrb_test(released[k]) && mrb_test(pressed[k]))
		{
			triggered[k] = no;
			pressed[k] = no;
			repeated[k] = mrb_fixnum_value(0);
			released[k] = yes;
		}
		else released[k] = no;
	}
	return yes;
}

void rgss_init_keyscript(mrb_state* mrb)
{
	struct RClass* m = mrb_define_module(mrb, "VxAce3DS");
	mrb_define_module_function(mrb, m, "__same_code", k_same_code, MRB_ARGS_REQ(4));
	mrb_define_module_function(mrb, m, "__copy_bytes", k_copy_bytes, MRB_ARGS_REQ(2));
	mrb_define_module_function(mrb, m, "__key_edges", k_key_edges, MRB_ARGS_REQ(5));
}
