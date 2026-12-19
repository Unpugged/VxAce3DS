/* A Ruby-to-ARM compiler for the methods and blocks a game runs most.
 *
 * mruby's interpreter counts how often each method, block and loop is entered (vm.c, L_JIT_FRAME)
 * and hands the busy ones to compile(), which translates their bytecode one instruction at a time.
 * The generated code works on the interpreter's own data: the same Ruby registers, the same call
 * frames. So it can stop before any instruction and let the interpreter run it ("bail"), and the
 * interpreter can go on in generated code at any instruction that has a place in irep->jit_map.
 * Instructions that are rare or complicated are never translated; they always bail.
 *
 *   - Plain work (moves, jumps, small-number arithmetic and comparisons) is done inline.
 *   - Calls, instance variables, constants and globals use the shared routines in jit_stubs.s. Each
 *     place in the code remembers what it found last time in a "site", with the class or shape it
 *     holds for, and mrb->method_epoch / mrb->const_epoch, which change when methods or constants do.
 *   - The rest is a C function per instruction (the op_ functions here), called through jit_s_op.
 *
 * Before anything that can raise, call back or look at the frames, ci->pc is set to the next
 * instruction, as the interpreter does; exceptions and backtraces depend on it. Code that has been
 * generated is never moved or freed. When the memory for it is full, compiling just stops. */
#ifdef HAVE_MRUBY

#include <3ds.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/dump.h>
#include <mruby/error.h>
#include <mruby/hash.h>
#include <mruby/irep.h>
#include <mruby/numeric.h>
#include <mruby/object.h>
#include <mruby/opcode.h>
#include <mruby/presym.h>
#include <mruby/proc.h>
#include <mruby/internal.h>
#include <mruby/range.h>
#include <mruby/string.h>
#include <mruby/variable.h>

#include "jit.h"
#include "jit_layout.h"
#include "log.h"

#define CODE_BYTES (2u * 1024 * 1024)
#define MAX_ILEN   30000       /* longer methods aren't compiled (bytes of bytecode) */

#define OFF_FILE   "sdmc:/rpgcia/vxace3ds/nojit"
#define TEST_FILE  "sdmc:/rpgcia/vxace3ds/jit_test"

/* ---------------------------------------------------------------- shared with jit_stubs.s */

enum { OP_OK = 0, OP_BAIL = 1, OP_RAISE = 2 };   /* what an op_ function returns */

typedef struct CallSite
{
	const struct RClass* cls;
	uint32_t epoch;
	void* handler;
	const mrb_code* retpc;      /* the instruction after the call */
	uint32_t w0;                /* the new frame's first word: argument count, flags. attr: shape */
	mrb_sym mid;                /* attr: value offset */
	const struct RProc* proc;
	const mrb_code* iseq;
	struct RClass* tc;          /* class the method was found in */
	union { const mrb_irep* irep; mrb_func_t func; } u;
	uint32_t argoff;            /* the receiver's register, in bytes */
	uint32_t niloff;            /* the block's register, in bytes from the receiver's */
	uint32_t room;              /* registers the method needs, in bytes */
	const mrb_code* oppc;       /* the call itself */
	struct CallSite* next;      /* the same for another class, or NULL */
	struct CallSite* extra;     /* all the sites add_site made for a method */
	mrb_sym name;
	uint8_t op, n;
} CallSite;

typedef struct { mrb_iv_shape* shape; uint32_t off; mrb_sym sym; uint32_t hash; } IvSite;
typedef struct { uint32_t epoch; mrb_value value; mrb_sym sym; const mrb_code* pc; } ConstSite;

typedef struct OpSite OpSite;
struct OpSite
{
	union { int (*op)(mrb_state*, OpSite*); void* (*jump)(mrb_state*, OpSite*); } fn;
	const mrb_code *nextpc, *oppc;
	uint32_t a;
	uint16_t b, c;
	uint32_t op;
	mrb_sym sym;
	/* for instructions that remember something */
	uint32_t epoch;
	mrb_value key, value;
};

typedef union { CallSite call; IvSite iv; ConstSite cst; OpSite op; } Site;

int jit_run(mrb_state* mrb, void* code, uint32_t* epochs);
void jit_exit_resume(void), jit_exit_raise(void), jit_exit_switch(void), jit_exit_at(void), jit_exit_bail(void);
void jit_s_getupvar(void), jit_s_setupvar(void), jit_s_getidx(void), jit_s_setidx(void), jit_h_aget(void);
void jit_s_send(void), jit_s_callx(void), jit_s_blkcall(void), jit_s_return(void);
void jit_s_getiv(void), jit_s_getconst(void), jit_s_getgv(void), jit_s_op(void), jit_s_opjump(void);
void jit_h_bail(void), jit_h_ruby(void), jit_h_call(void), jit_h_leaf(void), jit_h_not(void), jit_h_attr(void);
int jit_call_test(int x, void* code);
void jit_sync_luma(void), jit_sync_kernel(void);

/* Everything in jit_layout.h has to match the C structures. */
#define AT(type, field, off) _Static_assert(offsetof(type, field) == (off), #type "." #field)
AT(struct mrb_state, c, 4);
AT(struct mrb_state, integer_class, MRB_INTEGER_CLASS);
AT(struct mrb_state, true_class, MRB_TRUE_CLASS);
AT(struct mrb_state, false_class, MRB_FALSE_CLASS);
AT(struct mrb_state, nil_class, MRB_NIL_CLASS);
AT(struct mrb_state, symbol_class, MRB_SYMBOL_CLASS);
_Static_assert(offsetof(struct mrb_state, const_epoch) == offsetof(struct mrb_state, method_epoch) + 4, "epochs");
AT(struct mrb_context, stend, CTX_STEND);
AT(struct mrb_context, ci, CTX_CI);
AT(struct mrb_context, cibase, CTX_CIBASE);
AT(struct mrb_context, ciend, CTX_CIEND);
AT(struct mrb_context, svars, CTX_SVARS);
AT(mrb_callinfo, cci, 1);
AT(mrb_callinfo, mid, 4);
AT(mrb_callinfo, proc, 8);
AT(mrb_callinfo, blk, CI_BLK);
AT(mrb_callinfo, stack, CI_STACK);
AT(mrb_callinfo, pc, CI_PC);
AT(mrb_callinfo, u, CI_U);
AT(mrb_callinfo, native_ret, CI_NATIVE_RET);
_Static_assert(sizeof(mrb_callinfo) == CI_SIZE, "mrb_callinfo");
AT(CallSite, cls, 0);
AT(CallSite, epoch, SITE_EPOCH);
AT(CallSite, handler, SITE_HANDLER);
AT(CallSite, retpc, SITE_RETPC);
AT(CallSite, w0, SITE_RETPC + 4);
AT(CallSite, mid, SITE_RETPC + 8);
AT(CallSite, proc, SITE_RETPC + 12);
AT(CallSite, iseq, SITE_RETPC + 16);
AT(CallSite, tc, SITE_RETPC + 20);
AT(CallSite, w0, SITE_SHAPE);
AT(CallSite, mid, SITE_IVOFF);
AT(CallSite, u, SITE_IREP);
AT(CallSite, argoff, SITE_ARGOFF);
AT(CallSite, niloff, SITE_NILOFF);
AT(CallSite, room, SITE_ROOM);
AT(CallSite, oppc, SITE_OPPC);
AT(CallSite, next, SITE_NEXT);
AT(struct mrb_irep, iseq, IREP_ISEQ);
AT(struct mrb_irep, nregs, IREP_NREGS);
AT(struct RProc, body, PROC_BODY);
AT(struct RProc, e, PROC_ENV);
AT(struct RProc, upper, PROC_UPPER);
AT(mrb_callinfo, proc, CI_PROC);
AT(struct REnv, stack, ENV_STACK);
AT(struct REnv, mid, ENV_MID);
AT(struct RArray, as.heap.len, ARY_HEAP_LEN);
AT(struct RArray, as.heap.ptr, ARY_HEAP_PTR);
AT(struct RArray, as.ary, ARY_EMBEDDED);
AT(struct mrb_state, idx_class, MRB_IDX_CLASS);
_Static_assert(MRB_IDX_OP_ARY_AREF == 0 && (MRB_ARY_EMBED_MASK << 12) == FL_ARY_EMBED, "arrays");
_Static_assert(MRB_TT_PROC == TT_PROC && (MRB_PROC_ENVSET << 12) == FL_PROC_ENVSET &&
               ((MRB_PROC_CFUNC_FL | MRB_PROC_ALIAS) << 12) == FL_PROC_OTHER, "procs");
AT(IvSite, off, 4);
AT(IvSite, sym, 8);
AT(IvSite, hash, 12);
AT(ConstSite, value, 4);
AT(OpSite, nextpc, 4);
AT(OpSite, oppc, 8);
AT(struct mrb_irep, jit_entry, IREP_JIT_ENTRY);
AT(struct RObject, iv, 8);
AT(mrb_iv_shape, index, 20);
AT(mrb_iv_shape_index, syms, 256);
AT(mrb_shaped_iv, values, 4);
AT(struct mrb_gv_cache_entry, slot, 4);
_Static_assert(MRB_TT_OBJECT == TT_OBJECT && MRB_TT_CDATA == TT_CDATA && MRB_TT_ENV == TT_ENV, "types");
_Static_assert(MRB_Qnil == 0 && MRB_Qfalse == 4 && MRB_Qtrue == 12 && MRB_Qundef == QUNDEF, "values");
_Static_assert((MRB_FL_OBJ_SHAPED << 12) == FL_SHAPED, "shape flag");
_Static_assert(MRB_METHOD_PUBLIC_FL == 0, "visibility");

#define regs (mrb->c->ci->stack)

/* ---------------------------------------------------------------- calls */

static void poll_prof(mrb_state* mrb) { if (mrb_vxace_prof_pending && mrb_vxace_prof_cb) mrb_vxace_prof_cb(mrb); }

/* Whether n plain arguments suit a C function, so that calling it can't need an error for that. */
static bool args_ok(mrb_aspec aspec, int n)
{
	int min = MRB_ASPEC_REQ(aspec) + MRB_ASPEC_POST(aspec);
	return n >= min && (MRB_ASPEC_REST(aspec) || n <= min + MRB_ASPEC_OPT(aspec));
}

static void* find_handler(mrb_state* mrb, CallSite* s, mrb_value recv);

static void fill_ruby(CallSite* s, const struct RProc* p, mrb_sym mid, struct RClass* tc)
{
	mrb_irep* irep = (mrb_irep*)p->body.irep;
	if (!irep->jit_entry) irep->jit_entry = (void*)jit_exit_resume;   /* not compiled (yet): the interpreter runs it */
	s->w0 = s->n;
	s->mid = mid;
	s->proc = p;
	s->iseq = irep->iseq;
	s->tc = tc;
	s->u.irep = irep;
	s->room = (irep->nregs < 4 ? 4 : irep->nregs) * 4;
	s->handler = (void*)jit_h_ruby;
}

/* mruby's few hand-made ireps are in read-only memory, so there's no place to note that they're compiled. */
static bool read_only(const mrb_irep* irep) { return (irep->flags & (MRB_IREP_NO_FREE | MRB_IREP_WRITABLE)) == MRB_IREP_NO_FREE; }

/* C functions that have a quicker way here, as they were before any of the game's scripts ran. */
static mrb_func_t aref_func, eqq_func;

static const mrb_irep* this_irep(mrb_state* mrb) { return mrb->c->ci->proc->body.irep; }

#define MAX_CLASSES 4   /* that one call remembers */

/* The site to use for a class that the sites from `s` on don't know: an outdated one, a new one, or the last. */
static CallSite* pick_site(mrb_state* mrb, CallSite* s)
{
	for (int i = 1;; i++, s = s->next)
	{
		if (!s->cls || s->epoch != mrb->method_epoch) return s;
		if (s->next) continue;
		CallSite* first = &((Site*)this_irep(mrb)->jit_sites)->call;   /* not a real site: it has the list of extra ones */
		CallSite* n = i < MAX_CLASSES ? malloc(sizeof(*n)) : NULL;
		if (!n) return s;
		*n = *s;
		n->cls = NULL;
		n->extra = first->extra;
		first->extra = n;
		s->next = n;
		return n;
	}
}

/* The sites of a call don't know the receiver's class: find the method and the way to call it. Returns the site to use. */
CallSite* jit_send_miss(mrb_state* mrb, CallSite* s, mrb_value recv)
{
	s = pick_site(mrb, s);
	s->handler = find_handler(mrb, s, recv);
	return s;
}

/* Also fills in what the handler needs. A handler that only fits this one call leaves s->cls NULL. */
static void* find_handler(mrb_state* mrb, CallSite* s, mrb_value recv)
{
	mrb->c->ci->pc = s->retpc;
	s->cls = NULL;
	poll_prof(mrb);
	struct RClass *cls = mrb_class(mrb, recv), *tc = cls;
	if (!cls) return (void*)jit_h_bail;
	mrb_method_t m = mrb_vm_find_method(mrb, cls, &tc, s->name);
	if (MRB_METHOD_UNDEF_P(m)) return (void*)jit_h_bail;
	if ((m.flags & MRB_METHOD_VISIBILITY_MASK) && (s->op == OP_SEND || s->op == OP_SEND0 || s->op == OP_GETIDX || s->op == OP_SETIDX)) return (void*)jit_h_bail;

	if (MRB_METHOD_FUNC_P(m))
	{
		if (!args_ok(MRB_MT_ASPEC(m.flags), s->n)) return (void*)jit_h_bail;
		s->u.func = MRB_METHOD_FUNC(m);
		s->tc = tc;
		s->proc = NULL;
		if (s->n == 0 && (m.flags & MRB_MT_LEAF)) s->handler = s->u.func == mrb_bob_not ? (void*)jit_h_not : (void*)jit_h_leaf;
		else if (s->u.func == aref_func && s->n == 1) s->handler = (void*)jit_h_aget;
		else s->handler = (void*)jit_h_call;
	}
	else
	{
		const struct RProc* p = MRB_METHOD_PROC(m);
		mrb_sym mid = s->name;
		if (MRB_PROC_ALIAS_P(p)) { mid = p->body.mid; p = p->upper; }
		if (MRB_PROC_CFUNC_P(p))
		{
			if (!MRB_PROC_ENV_P(p) || !mrb_symbol_p(MRB_PROC_ENV(p)->stack[0])) return (void*)jit_h_bail;
			s->proc = p;
			if (MRB_PROC_CFUNC(p) == mrb_attr_reader && s->n == 0 && !mrb_immediate_p(recv) && MRB_OBJ_SHAPED_P(mrb_obj_ptr(recv)))
			{
				s->w0 = 0;   /* no shape yet */
				s->handler = (void*)jit_h_attr;
			}
			else if (MRB_PROC_CFUNC(p) == mrb_attr_writer && s->n == 1) s->handler = (void*)jit_h_call;
			else return (void*)jit_h_bail;
		}
		else
		{
			const mrb_irep* irep = p->body.irep;
			if (!irep) return (void*)jit_h_bail;
			if (p == &mrb_neq_proc && s->n == 1) { s->proc = p; s->handler = (void*)jit_h_call; }
			else if (read_only(irep)) return (void*)jit_h_bail;
			else fill_ruby(s, p, mid, tc);
		}
	}
	s->epoch = mrb->method_epoch;
	s->cls = cls;
	return s->handler;
}

void jit_attr_slow(mrb_state* mrb, CallSite* s, mrb_value recv)
{
	mrb_sym name = mrb_symbol(MRB_PROC_ENV(s->proc)->stack[0]);
	mrb_value v = mrb_nil_value();
	struct RObject* o = mrb_obj_ptr(recv);
	if (!MRB_OBJ_SHAPED_P(o)) v = mrb_iv_get(mrb, recv, name);
	else if (o->iv)
	{
		mrb_shaped_iv* siv = (mrb_shaped_iv*)o->iv;
		int idx = mrb_shape_lookup(mrb, siv->shape, name);
		if (idx >= 0)
		{
			if (!mrb_undef_p(siv->values[idx])) v = siv->values[idx];
			s->w0 = (uint32_t)siv->shape;
			s->mid = (idx + 1) * 4;
		}
	}
	regs[s->argoff / 4] = v;
}

/* Pushes a frame like vm.c's cipush. False if the interpreter has to do it (the frames must be moved). */
static bool push(mrb_state* mrb, uint32_t a, int n, mrb_sym mid, const struct RProc* p, struct RProc* blk, struct RClass* tc, void* ret)
{
	mrb_callinfo *ci = mrb->c->ci, *nci = ci + 1;
	if (nci >= mrb->c->ciend) return false;
	nci->n = n;
	nci->kw = 0;
	nci->cci = 0;   /* CINFO_NONE */
	nci->vis = MRB_METHOD_PUBLIC_FL;
	nci->mid = mid;
	nci->proc = p;
	nci->blk = blk;
	nci->stack = ci->stack + a;
	nci->pc = p ? p->body.irep->iseq : NULL;
	nci->u.target_class = tc;
	nci->native_ret = ret;
	if (mrb->c->svars) mrb->c->svars[nci - mrb->c->cibase] = NULL;
	mrb->c->ci = nci;
	return true;
}

static void* bail_at(mrb_state* mrb, const mrb_code* pc)
{
	mrb->c->ci->pc = pc;
	return (void*)jit_exit_bail;
}

/* Calls a C function with a frame of its own. Returns where to go on. */
static void* call_func(mrb_state* mrb, CallSite* s, mrb_sym name, struct RClass* tc, mrb_func_t func, struct RProc* blk, void* lr)
{
	uint32_t a = s->argoff / 4;
	struct mrb_context* c = mrb->c;
	ptrdiff_t frame = c->ci - c->cibase;
	mrb_value recv = regs[a];
	if (!push(mrb, a, s->n, name, NULL, blk, tc, NULL)) return bail_at(mrb, s->oppc);
	int ai = mrb_gc_arena_save(mrb);
	mrb_value v = func(mrb, recv);
	mrb_gc_arena_restore(mrb, ai);
	if (mrb->exc) return (void*)jit_exit_raise;
	mrb_callinfo* ci = mrb->c->ci;
	if (mrb->c != c || !ci->u.keep_context) { mrb->jit_ret = v; return (void*)jit_exit_switch; }
	ci->stack[0] = v;
	if (!ci->blk && ci->u.env->tt != MRB_TT_ENV) c->ci--;
	else mrb_vxace_cipop(mrb);
	/* instance_eval, send and others leave a Ruby frame to run instead of a result. */
	return c->ci - c->cibase == frame ? lr : (void*)jit_exit_resume;
}

/* x == y where that doesn't take a call to the game's own code: 1 or 0, or -1 if it may. */
static int simple_eq(mrb_state* mrb, mrb_value x, mrb_value y)
{
	if (mrb_symbol_p(x)) return mrb_obj_eq(mrb, x, y);
	if (mrb_float_p(x) || mrb_integer_p(x)) return mrb_integer_p(x) && mrb_integer_p(y) ? mrb_integer(x) == mrb_integer(y) : -1;
	const mrb_sym eq = MRB_OPSYM(eq);
	if (mrb_string_p(x) && mrb_string_p(y) && mrb_func_basic_p(mrb, x, eq, mrb_str_equal_m)) return mrb_str_equal(mrb, x, y);
	return mrb_func_basic_p(mrb, x, eq, mrb_obj_equal_m) ? mrb_obj_eq(mrb, x, y) : -1;
}

/* jit_h_call: C functions, attr_writer, != */
void* jit_call(mrb_state* mrb, CallSite* s, void* lr)
{
	uint32_t a = s->argoff / 4;
	const struct RProc* p = s->proc;
	mrb->c->ci->pc = s->retpc;
	regs[a + s->n + 1] = mrb_nil_value();
	if (!p)
	{
		if (s->u.func == mrb_obj_equal_m && s->n == 1)
		{
			regs[a] = mrb_bool_value(mrb_obj_equal(mrb, regs[a], regs[a + 1]));
			return lr;
		}
		if (s->u.func == eqq_func && s->n == 1)   /* case/when with numbers, symbols, strings...: === is == */
		{
			int eq = simple_eq(mrb, regs[a], regs[a + 1]);
			if (eq >= 0) { regs[a] = mrb_bool_value(eq); return lr; }
		}
		poll_prof(mrb);
		return call_func(mrb, s, s->name, s->tc, s->u.func, NULL, lr);
	}
	mrb_value recv = regs[a], arg = regs[a + 1];
	if (p == &mrb_neq_proc)
	{
		int eq = simple_eq(mrb, recv, arg);
		if (eq < 0) return bail_at(mrb, s->oppc);
		regs[a] = mrb_bool_value(!eq);
		return lr;
	}
	if (mrb_immediate_p(recv) || !MRB_OBJ_SHAPED_P(mrb_obj_ptr(recv)) || mrb_obj_ptr(recv)->frozen) return bail_at(mrb, s->oppc);
	mrb_obj_iv_set_force(mrb, mrb_obj_ptr(recv), mrb_symbol(MRB_PROC_ENV(p)->stack[0]), arg);
	regs[a] = arg;
	return lr;
}

/* Where a Ruby method or block that just got its frame starts. */
static void* code_of(const mrb_irep* irep) { return irep->jit_map ? irep->jit_entry : (void*)jit_exit_resume; }

/* Calls that pass a block, and super. */
void* jit_callx(mrb_state* mrb, CallSite* s, void* lr)
{
	uint32_t a = s->argoff / 4;
	if (s->op == OP_ARGARY)   /* super without a list: pass on this method's own arguments and block */
	{
		mrb_stack_extend(mrb, a + s->n + 2);   /* they may reach past this method's registers */
		for (int i = 1; i <= s->n + 1; i++) regs[a + i] = regs[i];
	}
	mrb_callinfo* ci = mrb->c->ci;
	ci->pc = s->retpc;
	poll_prof(mrb);
	struct RClass *cls, *tc;
	mrb_sym name = s->name;
	const bool super = s->op == OP_SUPER || s->op == OP_ARGARY;
	if (super)
	{
		tc = ci->u.env && ci->u.env->tt == MRB_TT_ENV ? ci->u.env->c : ci->u.target_class;
		name = ci->mid;
		if (!name || !tc || (tc->flags & MRB_FL_CLASS_IS_PREPENDED) || tc->tt == MRB_TT_MODULE || !mrb_obj_is_kind_of(mrb, regs[0], tc))
			return bail_at(mrb, s->oppc);
		cls = tc->super;
	}
	else cls = mrb_class(mrb, s->op == OP_SSENDB ? regs[0] : regs[a]);
	mrb_value bv = regs[a + s->n + 1];
	if (!cls || !(mrb_nil_p(bv) || mrb_proc_p(bv))) return bail_at(mrb, s->oppc);
	struct RProc* blk = mrb_nil_p(bv) ? NULL : mrb_proc_ptr(bv);

	tc = cls;
	mrb_method_t m = mrb_vm_find_method(mrb, cls, &tc, name);
	if (MRB_METHOD_UNDEF_P(m) || ((m.flags & MRB_METHOD_VISIBILITY_MASK) && s->op == OP_SENDB)) return bail_at(mrb, s->oppc);
	if (MRB_METHOD_FUNC_P(m))
	{
		if (!args_ok(MRB_MT_ASPEC(m.flags), s->n)) return bail_at(mrb, s->oppc);
		if (s->op != OP_SENDB) regs[a] = regs[0];
		return call_func(mrb, s, name, tc, MRB_METHOD_FUNC(m), blk, lr);
	}
	const struct RProc* p = MRB_METHOD_PROC(m);
	if (MRB_PROC_ALIAS_P(p)) { name = p->body.mid; p = p->upper; }
	if (MRB_PROC_CFUNC_P(p) || !p->body.irep) return bail_at(mrb, s->oppc);
	if (s->op != OP_SENDB) regs[a] = regs[0];
	if (!push(mrb, a, s->n, name, p, blk, tc, lr)) return bail_at(mrb, s->oppc);
	const mrb_irep* irep = p->body.irep;
	mrb_stack_extend(mrb, irep->nregs < 4 ? 4 : irep->nregs);
	return code_of(irep);
}

/* yield to an ordinary block: OP_BLKCALL's first case in vm.c */
void* jit_blkcall(mrb_state* mrb, CallSite* s, void* lr)
{
	uint32_t a = s->argoff / 4;
	mrb->c->ci->pc = s->retpc;
	mrb_value v = regs[a];
	if (!mrb_proc_p(v)) return bail_at(mrb, s->oppc);
	const struct RProc* p = mrb_proc_ptr(v);
	const mrb_irep* irep = p->body.irep;
	if ((p->flags & (MRB_PROC_CFUNC_FL | MRB_PROC_ALIAS)) || !MRB_PROC_ENV_P(p) || !irep) return bail_at(mrb, s->oppc);
	const struct REnv* e = MRB_PROC_ENV(p);
	if (!push(mrb, a, s->n, e->mid, p, NULL, MRB_PROC_TARGET_CLASS(p), lr)) return bail_at(mrb, s->oppc);
	if (s->n + 1 < irep->nregs)
	{
		mrb_stack_extend(mrb, irep->nregs);
		mrb_value *r = regs + s->n + 1, *end = regs + irep->nregs;
		do *r++ = mrb_nil_value(); while (r < end);
	}
	regs[0] = e->stack[0];
	return code_of(irep);
}

/* A return to compiled code from a frame with a block, or whose variables a block still refers to. */
void* jit_return(mrb_state* mrb, mrb_value v)
{
	void* ret = mrb->c->ci->native_ret;
	int ai = mrb_gc_arena_save(mrb);
	if (!mrb_immediate_p(v)) mrb_gc_protect(mrb, v);
	mrb_callinfo* ci = mrb_vxace_cipop(mrb);
	ci[1].stack[0] = v;
	mrb_gc_arena_restore(mrb, ai);
	return ret;
}

/* ---------------------------------------------------------------- variables and constants */

mrb_value jit_getiv_slow(mrb_state* mrb, IvSite* s)
{
	mrb_value self = regs[0];
	if (!mrb_immediate_p(self) && MRB_OBJ_SHAPED_P(mrb_obj_ptr(self)))
	{
		mrb_shaped_iv* siv = (mrb_shaped_iv*)mrb_obj_ptr(self)->iv;
		if (!siv) return mrb_nil_value();
		int idx = mrb_shape_lookup(mrb, siv->shape, s->sym);
		if (idx < 0) return mrb_nil_value();
		s->shape = siv->shape;
		s->off = (idx + 1) * 4;
		return mrb_undef_p(siv->values[idx]) ? mrb_nil_value() : siv->values[idx];
	}
	return mrb_iv_get(mrb, self, s->sym);
}

mrb_value jit_getconst_slow(mrb_state* mrb, ConstSite* s)
{
	/* A value that const_missing makes up isn't kept: nothing else may refer to it. */
	mrb_value v = mrb_vm_const_get_noraise(mrb, mrb->c->ci->proc, s->sym);
	if (!mrb_undef_p(v))
	{
		s->value = v;
		s->epoch = mrb->const_epoch;
		return v;
	}
	mrb->c->ci->pc = s->pc;
	int ai = mrb_gc_arena_save(mrb);
	v = mrb_vm_const_get(mrb, s->sym);
	mrb_gc_arena_restore(mrb, ai);
	return v;   /* stored in a Ruby register before anything can be collected */
}

static int op_getmcnst(mrb_state* mrb, OpSite* s)
{
	mrb_value cls = regs[s->a];
	if (s->epoch == mrb->const_epoch && s->key.w == cls.w) { regs[s->a] = s->value; return OP_OK; }
	int ai = mrb_gc_arena_save(mrb);
	mrb_value v = mrb_const_get(mrb, cls, s->sym);
	mrb_gc_arena_restore(mrb, ai);
	if (mrb_const_defined(mrb, cls, s->sym))
	{
		s->key = cls;
		s->value = v;
		s->epoch = mrb->const_epoch;
	}
	regs[s->a] = v;
	return OP_OK;
}

static int op_setiv(mrb_state* mrb, OpSite* s)
{
	mrb_value self = regs[0], v = regs[s->a];
	if (!mrb_immediate_p(self))
	{
		struct RObject* o = mrb_obj_ptr(self);
		if (MRB_OBJ_SHAPED_P(o) && o->iv && !mrb_frozen_p(o))
		{
			mrb_shaped_iv* siv = (mrb_shaped_iv*)o->iv;
			int idx = mrb_shape_lookup(mrb, siv->shape, s->sym);
			if (idx >= 0 && !mrb_undef_p(siv->values[idx]))
			{
				siv->values[idx] = v;
				mrb_field_write_barrier_value(mrb, (struct RBasic*)o, v);
				return OP_OK;
			}
		}
	}
	mrb_iv_set(mrb, self, s->sym, v);
	return OP_OK;
}

static int op_setgv(mrb_state* mrb, OpSite* s) { mrb_gv_set(mrb, s->sym, regs[s->a]); return OP_OK; }
static int op_getcv(mrb_state* mrb, OpSite* s) { mrb_value v = mrb_vm_cv_get(mrb, s->sym); regs[s->a] = v; return OP_OK; }
static int op_setcv(mrb_state* mrb, OpSite* s) { mrb_vm_cv_set(mrb, s->sym, regs[s->a]); return OP_OK; }

/* ---------------------------------------------------------------- values */

static int op_vm(mrb_state* mrb, OpSite* s)   /* the interpreter's own function for the instruction */
{
	int ai = mrb_gc_arena_save(mrb);
	int r = mrb_vxace_op(mrb, s->op, s->a, s->b);
	mrb_gc_arena_restore(mrb, ai);
	return r == 0 ? OP_OK : r == 1 ? OP_RAISE : OP_BAIL;   /* VM_NEXT, VM_RAISE, or it takes a method call */
}

/* [] and []= of anything but an array's element: where to go on, or NULL if it's a method to call. */
void* jit_index(mrb_state* mrb, CallSite* s, void* lr)
{
	uint32_t a = s->argoff / 4;
	mrb->c->ci->pc = s->retpc;
	int ai = mrb_gc_arena_save(mrb);
	int r = mrb_vxace_op(mrb, s->op, a, 0);
	mrb_gc_arena_restore(mrb, ai);
	return r == 0 ? lr : r == 1 ? (void*)jit_exit_raise : NULL;
}

/* x[0] */
static int op_getidx0(mrb_state* mrb, OpSite* s)
{
	mrb_value v = regs[s->b];
	if (mrb_array_p(v) && mrb_obj_ptr(v)->c == mrb->idx_class[MRB_IDX_OP_ARY_AREF] && RARRAY_LEN(v) > 0)
	{
		regs[s->a] = RARRAY_PTR(v)[0];
		return OP_OK;
	}
	return op_vm(mrb, s);
}

static int op_loadl(mrb_state* mrb, OpSite* s)
{
	int ai = mrb_gc_arena_save(mrb);
	regs[s->a] = mrb_float_value(mrb, this_irep(mrb)->pool[s->b].u.f);
	mrb_gc_arena_restore(mrb, ai);
	return OP_OK;
}

static int op_string(mrb_state* mrb, OpSite* s)
{
	const mrb_irep_pool* p = &this_irep(mrb)->pool[s->b];
	int ai = mrb_gc_arena_save(mrb);
	regs[s->a] = (p->tt & IREP_TT_SFLAG) ? mrb_str_new_static(mrb, p->u.str, p->tt >> 2) : mrb_str_new(mrb, p->u.str, p->tt >> 2);
	mrb_gc_arena_restore(mrb, ai);
	return OP_OK;
}

/* "text".freeze: two instructions, nextpc is after both */
static int op_frozen(mrb_state* mrb, OpSite* s)
{
	mrb_value v = mrb_vxace_frozen_literal(mrb, this_irep(mrb), s->b);
	if (mrb_undef_p(v)) return OP_BAIL;
	regs[s->a] = v;
	return OP_OK;
}

static int op_array(mrb_state* mrb, OpSite* s)
{
	int ai = mrb_gc_arena_save(mrb);
	regs[s->a] = mrb_ary_new_from_values(mrb, s->c, &regs[s->b]);
	mrb_gc_arena_restore(mrb, ai);
	return OP_OK;
}

static int op_lambda(mrb_state* mrb, OpSite* s)
{
	int ai = mrb_gc_arena_save(mrb);
	struct RProc* p = mrb_closure_new(mrb, this_irep(mrb)->reps[s->b]);
	if (s->op == OP_LAMBDA) p->flags |= MRB_PROC_STRICT;
	regs[s->a] = mrb_obj_value(p);
	mrb_gc_arena_restore(mrb, ai);
	return OP_OK;
}

/* Arithmetic the inline code doesn't cover, when it's still simple: floats, joining strings. Anything
 * else (a bignum, a method call) is left to the interpreter. */
static int op_math(mrb_state* mrb, OpSite* s)
{
	mrb_value *r = &regs[s->a], x = r[0], y, v;
	uint32_t op = s->op;
	if (op == OP_ADD || op == OP_SUB || op == OP_MUL) y = r[1];
	else y = mrb_fixnum_value(op == OP_ADDI || op == OP_SUBI ? s->b : s->c);
	bool add = op == OP_ADD || op == OP_ADDI || op == OP_ADDILV, sub = op == OP_SUB || op == OP_SUBI || op == OP_SUBILV;

	int ai = mrb_gc_arena_save(mrb);
	if ((mrb_float_p(x) && (mrb_float_p(y) || mrb_integer_p(y))) || (mrb_integer_p(x) && mrb_float_p(y)))
	{
		mrb_float a = mrb_float_p(x) ? mrb_float(x) : (mrb_float)mrb_integer(x);
		mrb_float b = mrb_float_p(y) ? mrb_float(y) : (mrb_float)mrb_integer(y);
		v = mrb_float_value(mrb, add ? a + b : sub ? a - b : a * b);
	}
	else if (op == OP_ADD && mrb_string_p(x) && mrb_string_p(y)) v = mrb_str_plus(mrb, x, y);
	else return OP_BAIL;
	regs[s->a] = v;
	mrb_gc_arena_restore(mrb, ai);
	return OP_OK;
}

static bool compare(uint32_t op, mrb_float a, mrb_float b)
{
	switch (op)
	{
	case OP_EQ: return a == b;
	case OP_LT: return a < b;
	case OP_LE: return a <= b;
	case OP_GT: return a > b;
	default: return a >= b;
	}
}

static int op_cmp(mrb_state* mrb, OpSite* s)
{
	mrb_value *r = &regs[s->a], x = r[0], y = r[1];
	if (s->op == OP_EQ)
	{
		if (mrb_obj_eq(mrb, x, y) && !(mrb_float_p(x) && isnan(mrb_float(x)))) { r[0] = mrb_true_value(); return OP_OK; }
		int eq = simple_eq(mrb, x, y);
		if (eq >= 0) { r[0] = mrb_bool_value(eq); return OP_OK; }
	}
	if (!(mrb_float_p(x) || mrb_integer_p(x)) || !(mrb_float_p(y) || mrb_integer_p(y))) return OP_BAIL;
	/* 32-bit integers are exact as doubles */
	r[0] = mrb_bool_value(compare(s->op, mrb_float_p(x) ? mrb_float(x) : (mrb_float)mrb_integer(x),
	                              mrb_float_p(y) ? mrb_float(y) : (mrb_float)mrb_integer(y)));
	return OP_OK;
}

/* Arguments other than the plain required ones. Optional ones that were given skip over their default
 * values, so this decides where the method goes on. */
static void* op_enter(mrb_state* mrb, OpSite* s)
{
	if (op_vm(mrb, s) != OP_OK) return (void*)jit_exit_raise;
	const mrb_irep* irep = this_irep(mrb);
	uint32_t off = irep->jit_map[mrb->c->ci->pc - irep->iseq];
	return off ? (void*)(irep->jit_code + off) : (void*)jit_exit_resume;
}

/* The same for the usual case: some optional arguments, nothing else out of the ordinary. */
static void* op_enter_opt(mrb_state* mrb, OpSite* s)
{
	mrb_callinfo* ci = mrb->c->ci;
	const mrb_irep* irep = ci->proc->body.irep;
	const int req = MRB_ASPEC_REQ(s->a), len = req + MRB_ASPEC_OPT(s->a), n = ci->n;
	mrb_value* r = ci->stack;
	if (ci->kw || n < req || n > len || (!MRB_PROC_STRICT_P(ci->proc) && n == 1 && len > 1)) return op_enter(mrb, s);
	mrb_value blk = r[n + 1];
	for (int i = n + 1; i <= len; i++) r[i] = mrb_nil_value();
	r[len + 1] = blk;
	for (int i = len + 2; i < irep->nlocals; i++) r[i] = mrb_nil_value();
	ci->n = len;
	ci->pc = s->nextpc + (n - req) * 3;   /* past the default values of those given */
	uint32_t off = irep->jit_map[ci->pc - irep->iseq];
	return off ? (void*)(irep->jit_code + off) : (void*)jit_exit_resume;
}

/* ---------------------------------------------------------------- writing ARM code */

/* In the program's own memory: that can be made executable, and generated code reaches jit_stubs.s
 * with plain branches from there. */
static uint32_t code_mem[CODE_BYTES / 4] __attribute__((aligned(4096)));
static uint32_t* cp;
#define CODE_END (code_mem + CODE_BYTES / 4)
static unsigned methods, data_bytes;
static void (*sync_icache)(void);   /* makes the processor forget instructions it has already read */
static bool full;

#define MAX_FIX 4096
#define MAX_LIT 1200
#define MAX_COLD 2048

/* Branches to bytecode positions, loads waiting for their constant, and the slow sides of inline
 * instructions, which are written after the method's main code. */
static struct { uint32_t* at; uint32_t target; } fix[MAX_FIX];
static struct { uint32_t* at; uint32_t value; } lit[MAX_LIT];
static struct
{
	uint32_t *from[2], *back;
	Site* site;
	int jump;                      /* condition of the jump that was merged with a comparison, or -1 */
	uint32_t jump_op, target, reg;
} cold[MAX_COLD];
static int nfix, nlit, ncold;
static bool failed;
static uint8_t is_target[MAX_ILEN + 8], only_bails[MAX_ILEN + 8];

enum { C_EQ = 0, C_NE = 1, C_VS = 6, C_GE = 10, C_LT = 11, C_GT = 12, C_LE = 13, C_AL = 14 };   /* c ^ 1 is the opposite */
#define COND(c) ((uint32_t)(c) << 28)

static void emit(uint32_t w)
{
	if (cp >= CODE_END) { failed = true; return; }
	*cp++ = w;
}

static uint32_t branch_bits(const uint32_t* at, const void* to) { return (uint32_t)(((intptr_t)to - (intptr_t)at - 8) >> 2) & 0xFFFFFF; }
static void emit_b(const void* to) { emit(COND(C_AL) | 0x0A000000 | branch_bits(cp, to)); }
static void emit_bl(void (*to)(void)) { emit(0xEB000000 | branch_bits(cp, (void*)to)); }
static uint32_t* emit_hole(int cond) { uint32_t* at = cp; emit(COND(cond) | 0x0A000000); return at; }
static void patch(uint32_t* at, const uint32_t* to) { if (!failed) *at = (*at & 0xFF000000) | branch_bits(at, to); }

static void emit_jump(int cond, uint32_t target)
{
	if (nfix == MAX_FIX) { failed = true; return; }
	fix[nfix].at = cp;
	fix[nfix++].target = target;
	emit(COND(cond) | 0x0A000000);
}

static void ldreg(int rt, uint32_t r) { emit(0xE5960000 | rt << 12 | r * 4); }   /* ldr rt, [r6, #r*4] */
static void streg(int rt, uint32_t r) { emit(0xE5860000 | rt << 12 | r * 4); }

/* Writes out the constants that loads so far are waiting for. jump: the code before can run into them. */
static void flush_lits(bool jump)
{
	if (!nlit) return;
	uint32_t* over = jump ? emit_hole(C_AL) : NULL;
	for (int i = 0; i < nlit && !failed; i++)
	{
		if (!lit[i].at) continue;
		uint32_t *word = cp, value = lit[i].value;
		emit(value);
		for (int j = i; j < nlit; j++)
			if (lit[j].at && lit[j].value == value)
			{
				uint32_t off = (uint32_t)((word - lit[j].at) * 4 - 8);
				if (off > 4095) failed = true;
				else *lit[j].at |= off;
				lit[j].at = NULL;
			}
	}
	nlit = 0;
	if (over) patch(over, cp);
}

/* A load reaches 4 KB ahead: write the constants before the first one is out of reach. */
static void check_lits(bool jump)
{
	if (nlit && (cp - lit[0].at + nlit) * 4 > 3000) flush_lits(jump);
}

static void load_const(int rt, uint32_t v)
{
	for (uint32_t rot = 0; rot < 32; rot += 2)
	{
		uint32_t x = rot ? (v << rot) | (v >> (32 - rot)) : v, y = rot ? (~v << rot) | (~v >> (32 - rot)) : ~v;
		if (x < 256) { emit(0xE3A00000 | rt << 12 | (rot / 2) << 8 | x); return; }   /* mov */
		if (y < 256) { emit(0xE3E00000 | rt << 12 | (rot / 2) << 8 | y); return; }   /* mvn */
	}
	if (nlit == MAX_LIT) { failed = true; return; }
	lit[nlit].at = cp;
	lit[nlit++].value = v;
	emit(0xE59F0000 | rt << 12);   /* ldr rt, [pc, #...] */
}

/* Leave the instruction at pc to the interpreter. */
static void emit_bail(const mrb_code* pc)
{
	load_const(0, (uint32_t)pc);
	emit_b((void*)jit_exit_at);
}

static int add_cold(Site* site)
{
	if (ncold == MAX_COLD) { failed = true; return 0; }
	memset(&cold[ncold], 0, sizeof(cold[0]));
	cold[ncold].site = site;
	cold[ncold].jump = -1;
	return ncold++;
}

/* ---------------------------------------------------------------- bytecode layout */

enum { T_Z, T_B, T_BB, T_BBB, T_BS, T_BSS, T_S, T_W };
static const uint8_t type_len[] = { 1, 2, 3, 4, 4, 6, 3, 4 };   /* with the opcode */
static const uint8_t op_type[] = {
#define OPCODE(x, t) T_##t,
#include <mruby/ops.h>
#undef OPCODE
};

static uint32_t insn_len(const mrb_code* pc)
{
	uint32_t op = *pc;
	if (op != OP_EXT1 && op != OP_EXT2 && op != OP_EXT3) return type_len[op_type[op]];
	/* a prefix makes the first operand, the second or both 16 bits wide */
	uint32_t t = op_type[pc[1]], len = 1 + type_len[t];
	if (op != OP_EXT2 && t >= T_B && t <= T_BSS) len++;
	if (op != OP_EXT1 && (t == T_BB || t == T_BBB)) len++;
	return len;
}

/* ---------------------------------------------------------------- the compiler */

/* Bytes an instruction's site takes; 0 if it hasn't one. */
static size_t site_bytes(uint32_t insn)
{
	switch (insn)
	{
	case OP_SEND: case OP_SEND0: case OP_SSEND: case OP_SSEND0: case OP_SENDB: case OP_SSENDB: case OP_SUPER: case OP_BLKCALL:
	case OP_GETIDX: case OP_SETIDX:
		return sizeof(CallSite);
	case OP_GETIV: return sizeof(IvSite);
	case OP_GETCONST: return sizeof(ConstSite);
	case OP_ENTER: case OP_LOADL: case OP_SETGV: case OP_SETIV: case OP_GETCV: case OP_SETCV: case OP_GETMCNST:
	case OP_GETIDX0: case OP_DIV: case OP_BLKPUSH: case OP_ARGARY: case OP_ARRAY:
	case OP_ARRAY2: case OP_BLOCK: case OP_LAMBDA: case OP_STRING: case OP_ADD: case OP_SUB: case OP_MUL: case OP_ADDI: case OP_SUBI:
	case OP_ADDILV: case OP_SUBILV: case OP_EQ: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
		return sizeof(OpSite);
	default: return 0;
	}
}

static uint8_t* next_site;

static Site* take_site(uint32_t insn)
{
	Site* s = (Site*)next_site;
	size_t n = site_bytes(insn);
	if (!n) failed = true;   /* an instruction is missing in site_bytes */
	next_site += n;
	return s;
}

static void fill_site(CallSite* s, uint32_t insn, const mrb_code* op, const mrb_code* next, uint32_t a, uint32_t n, mrb_sym name)
{
	s->retpc = next;
	s->oppc = op;
	s->argoff = a * 4;
	s->niloff = (n + 1) * 4;
	s->op = insn;
	s->n = n;
	s->w0 = n;   /* for a yield's frame; calls set it with the method they find */
	s->name = name;
}

static mrb_bool compile(mrb_state* mrb, mrb_irep* irep)
{
	if (full || read_only(irep) || irep->jit_map) return FALSE;
	if (irep->ilen > MAX_ILEN) { log_printf("JIT: %lu bytes of bytecode are too many, left to the interpreter\n", (unsigned long)irep->ilen); return FALSE; }
	const mrb_code *iseq = irep->iseq, *end = iseq + irep->ilen;
	if (CODE_END - cp < 64 * 1024) { full = true; log_printf("JIT: code memory is full\n"); return FALSE; }

	/* Where jumps land, and how much room the sites take. */
	memset(is_target, 0, irep->ilen + 8);
	memset(only_bails, 0, irep->ilen + 8);
	size_t bytes = sizeof(CallSite);   /* pick_site needs one for itself */
	for (const mrb_code* pc = iseq; pc < end; pc += insn_len(pc))
	{
		bytes += site_bytes(*pc);
		int32_t to = -1, after = (int32_t)(pc - iseq) + type_len[op_type[*pc]];
		if (*pc == OP_JMP || *pc == OP_JMPUW) to = after + (int16_t)PEEK_S(pc + 1);
		else if (*pc == OP_JMPIF || *pc == OP_JMPNOT || *pc == OP_JMPNIL) to = after + (int16_t)PEEK_S(pc + 2);
		if (to >= 0 && to < (int32_t)irep->ilen) is_target[to] = 1;
	}
	const struct mrb_irep_catch_handler* ch = (const struct mrb_irep_catch_handler*)end;
	for (int i = 0; i < irep->clen; i++)
	{
		uint32_t to = mrb_irep_catch_handler_unpack(ch[i].target);
		if (to < irep->ilen) is_target[to] = 1;
	}

	uint16_t* map = calloc(irep->ilen + 1, sizeof(uint16_t));
	Site* sites = calloc(1, bytes);
	if (!map || !sites) { free(map); free(sites); return FALSE; }
	next_site = (uint8_t*)sites + sizeof(CallSite);

	uint32_t* base = cp;
	nfix = nlit = ncold = 0;
	failed = false;
	emit(0xE1A00000);   /* nop: offset 0 in the map means "not here" */
	int r0 = -1;        /* the Ruby register whose value is also in r0 */
	bool dead = false;  /* the code before doesn't run into this instruction */

	const mrb_code* pc = iseq;
	while (pc < end && !failed)
	{
		const mrb_code *op = pc, *next = pc + insn_len(pc);
		uint32_t at = (uint32_t)(op - iseq), insn = *op, a = 0, b = 0, c = 0;
		check_lits(!dead);
		if (is_target[at]) r0 = -1;
		if (r0 < 0) map[at] = (uint16_t)(cp - base);
		if (cp - base > 50000) { failed = true; break; }
		dead = false;
		switch (op_type[insn])
		{
		case T_B: a = op[1]; break;
		case T_BB: a = op[1]; b = op[2]; break;
		case T_BBB: a = op[1]; b = op[2]; c = op[3]; break;
		case T_BS: a = op[1]; b = PEEK_S(op + 2); break;
		case T_BSS: a = op[1]; b = PEEK_S(op + 2); c = PEEK_S(op + 4); break;
		case T_S: a = PEEK_S(op + 1); break;
		case T_W: a = PEEK_W(op + 1); break;
		}
		pc = next;
		OpSite* o = NULL;
		bool bailed = false;

#define LOAD(reg) do { if (r0 != (int)(reg)) ldreg(0, (reg)); } while (0)
#define STORE(reg) do { streg(0, (reg)); r0 = (int)(reg); } while (0)
#define SET(value) do { load_const(0, (uint32_t)(value)); STORE(a); } while (0)
#define INT(n) ((uint32_t)(n) * 2 + 1)
#define FITS(n) ((n) >= -0x40000000 && (n) <= 0x3FFFFFFF)
#define BAIL() do { emit_bail(op); r0 = -1; dead = bailed = true; } while (0)
#define SITE(func) do { o = &take_site(insn)->op; o->fn.op = (func); o->nextpc = next; o->oppc = op; \
		o->a = a; o->b = b; o->c = c; o->op = insn; } while (0)
#define C_OP(func) do { SITE(func); load_const(1, (uint32_t)o); emit_bl(jit_s_op); r0 = -1; } while (0)

		switch (insn)
		{
		case OP_NOP: break;
		case OP_MOVE: LOAD(b); STORE(a); break;
		case OP_LOADI8: SET(INT(b)); break;
		case OP_LOADINEG: SET(INT(-(int32_t)b)); break;
		case OP_LOADI__1: case OP_LOADI_0: case OP_LOADI_1: case OP_LOADI_2: case OP_LOADI_3: case OP_LOADI_4:
		case OP_LOADI_5: case OP_LOADI_6: case OP_LOADI_7:
			SET(INT((int32_t)insn - OP_LOADI_0));
			break;
		case OP_LOADI16: SET(INT((int16_t)b)); break;
		case OP_LOADI32:
		{
			int32_t v = (int32_t)((b << 16) + c);
			if (FITS(v)) SET(INT(v)); else BAIL();
			break;
		}
		case OP_LOADL:
			if (irep->pool[b].tt == IREP_TT_FLOAT) C_OP(op_loadl);
			else if (irep->pool[b].tt == IREP_TT_INT32 && FITS(irep->pool[b].u.i32)) SET(INT(irep->pool[b].u.i32));
			else BAIL();
			break;
		case OP_LOADSYM: SET(mrb_symbol_value(irep->syms[b]).w); break;
		case OP_LOADNIL: SET(MRB_Qnil); break;
		case OP_LOADTRUE: SET(MRB_Qtrue); break;
		case OP_LOADFALSE: SET(MRB_Qfalse); break;
		case OP_LOADSELF: LOAD(0); STORE(a); break;

		case OP_GETGV:
			load_const(1, (uint32_t)&mrb->gv_cache[irep->syms[b] & (MRB_GV_CACHE_SIZE - 1)]);
			load_const(2, irep->syms[b]);
			emit_bl(jit_s_getgv);
			STORE(a);
			break;
		case OP_GETIV:
		{
			IvSite* s = &take_site(insn)->iv;
			s->sym = irep->syms[b];
			s->hash = mrb_shape_hash(irep->syms[b]);
			load_const(1, (uint32_t)s);
			emit_bl(jit_s_getiv);
			STORE(a);
			break;
		}
		case OP_GETCONST:
		{
			ConstSite* s = &take_site(insn)->cst;
			s->sym = irep->syms[b];
			s->pc = next;
			load_const(1, (uint32_t)s);
			emit_bl(jit_s_getconst);
			STORE(a);
			break;
		}
		case OP_SETGV: C_OP(op_setgv); o->sym = irep->syms[b]; break;
		case OP_SETIV: C_OP(op_setiv); o->sym = irep->syms[b]; break;
		case OP_GETCV: C_OP(op_getcv); o->sym = irep->syms[b]; break;
		case OP_SETCV: C_OP(op_setcv); o->sym = irep->syms[b]; break;
		case OP_GETMCNST: C_OP(op_getmcnst); o->sym = irep->syms[b]; break;
		case OP_GETUPVAR: load_const(2, c); load_const(3, b); emit_bl(jit_s_getupvar); STORE(a); break;
		case OP_SETUPVAR: LOAD(a); load_const(2, c); load_const(3, b); emit_bl(jit_s_setupvar); r0 = -1; break;
		case OP_GETIDX: case OP_SETIDX:
		{
			CallSite* s = &take_site(insn)->call;
			fill_site(s, insn, op, next, a, insn == OP_GETIDX ? 1 : 2, insn == OP_GETIDX ? MRB_OPSYM(aref) : MRB_OPSYM(aset));
			LOAD(a);
			load_const(1, (uint32_t)s);
			emit_bl(insn == OP_GETIDX ? jit_s_getidx : jit_s_setidx);
			r0 = -1;
			break;
		}
		case OP_GETIDX0: C_OP(op_getidx0); break;
		case OP_DIV: C_OP(op_vm); break;
		case OP_BLKPUSH:
		{
			if (b & 0xf) { C_OP(op_vm); break; }   /* the block given to a method around this block */
			ldreg(0, (b >> 11 & 0x3f) + (b >> 10 & 1) + (b >> 5 & 0x1f) + (b >> 4 & 1) + 1);
			emit(0xE3500000);               /* cmp r0, #0 */
			uint32_t* given = emit_hole(C_NE);
			emit_bail(op);                  /* none: the interpreter raises */
			patch(given, cp);
			STORE(a);
			break;
		}
		case OP_ARGARY:
		{
			/* super without a list, in a method with only plain arguments: no need to pack them in an array */
			uint32_t n = b >> 11 & 0x3f;
			if ((b & 0x7ff) == 0 && n < 15 && next < end && next[0] == OP_SUPER && next[1] == a - 1 && next[2] == 15 && !is_target[next - iseq])
			{
				CallSite* s = &((Site*)next_site)->call;
				next_site += sizeof(CallSite);   /* the room OP_SUPER would have taken; ARGARY's own isn't used */
				next += type_len[T_BB];
				pc = next;
				fill_site(s, OP_ARGARY, op, next, a - 1, n, 0);
				load_const(1, (uint32_t)s);
				emit_bl(jit_s_callx);
				r0 = -1;
			}
			else C_OP(op_vm);
			break;
		}
		case OP_ARRAY: c = b; b = a; C_OP(op_array); break;
		case OP_ARRAY2: C_OP(op_array); break;
		case OP_BLOCK: case OP_LAMBDA: C_OP(op_lambda); break;
		case OP_STRING:
			if (next < end && next[0] == OP_SEND0 && next[1] == a && irep->syms[next[2]] == mrb_intern_lit(mrb, "freeze") && !is_target[next - iseq])
			{
				next += type_len[T_BB];
				pc = next;
				C_OP(op_frozen);
			}
			else C_OP(op_string);
			break;

		case OP_JMPUW:
			if (irep->clen) { BAIL(); break; }
			/* fall through */
		case OP_JMP: emit_jump(C_AL, (uint32_t)(next - iseq) + (int16_t)a); r0 = -1; dead = true; break;
		case OP_JMPIF: case OP_JMPNOT:
			LOAD(a);
			r0 = (int)a;
			emit(0xE3D01004);   /* bics r1, r0, #4: zero for nil and false */
			emit_jump(insn == OP_JMPIF ? C_NE : C_EQ, (uint32_t)(next - iseq) + (int16_t)b);
			break;
		case OP_JMPNIL:
			LOAD(a);
			r0 = (int)a;
			emit(0xE3500000);   /* cmp r0, #0 */
			emit_jump(C_EQ, (uint32_t)(next - iseq) + (int16_t)b);
			break;

		case OP_SSEND: case OP_SEND: case OP_SSEND0: case OP_SEND0: case OP_SENDB: case OP_SSENDB: case OP_SUPER: case OP_BLKCALL:
		{
			bool own_args = insn == OP_SUPER || insn == OP_BLKCALL;
			uint32_t n = insn == OP_SSEND0 || insn == OP_SEND0 ? 0 : own_args ? b : c;
			if (n >= 15) { BAIL(); break; }   /* packed or keyword arguments */
			CallSite* s = &take_site(insn)->call;
			fill_site(s, insn, op, next, a, n, own_args ? 0 : irep->syms[b]);
			if (insn == OP_SSEND || insn == OP_SSEND0) { LOAD(0); streg(0, a); }
			else if (insn == OP_SEND || insn == OP_SEND0) LOAD(a);
			load_const(1, (uint32_t)s);
			emit_bl(insn == OP_BLKCALL ? jit_s_blkcall : insn == OP_SENDB || insn == OP_SSENDB || insn == OP_SUPER ? jit_s_callx : jit_s_send);
			r0 = -1;
			break;
		}

		case OP_ENTER:
		{
			uint32_t req = MRB_ASPEC_REQ(a), first = req + 2, locals = irep->nlocals > first ? irep->nlocals - first : 0;
			r0 = -1;
			if ((a & ~0x7c0001u) != 0 || req >= 15)
			{
				SITE(NULL);
				const uint32_t plain = 0x1f << 18 | 0x1f << 13 | 1;   /* required, optional, block */
				o->fn.jump = (a & ~plain) == 0 && req + MRB_ASPEC_OPT(a) < 15 ? op_enter_opt : op_enter;
				load_const(1, (uint32_t)o);
				emit_bl(jit_s_opjump);
				dead = true;
				break;
			}
			emit(0xE5D50000);               /* ldrb r0, [r5]: argument count and keyword flag */
			emit(0xE3500000 | req);         /* cmp r0, #req */
			uint32_t* ok = emit_hole(C_EQ);
			emit_bail(op);
			patch(ok, cp);
			if (!locals) break;
			emit(0xE3A00000);               /* mov r0, #0 */
			if (locals <= 24) { for (uint32_t i = 0; i < locals; i++) streg(0, first + i); break; }
			load_const(1, first * 4);
			emit(0xE0861001);               /* add r1, r6, r1 */
			load_const(2, locals);
			uint32_t* loop = cp;
			emit(0xE4810004);               /* str r0, [r1], #4 */
			emit(0xE2522001);               /* subs r2, r2, #1 */
			patch(emit_hole(C_NE), loop);
			break;
		}

		case OP_RETURN: case OP_RETSELF: case OP_RETNIL: case OP_RETTRUE: case OP_RETFALSE:
			if (irep->clen) { BAIL(); break; }   /* there may be an ensure to run */
			if (insn == OP_RETURN) LOAD(a);
			else if (insn == OP_RETSELF) LOAD(0);
			else load_const(0, insn == OP_RETNIL ? MRB_Qnil : insn == OP_RETTRUE ? MRB_Qtrue : MRB_Qfalse);
			emit_bl(jit_s_return);
			emit((uint32_t)op);
			r0 = -1;
			dead = true;
			break;

		case OP_ADD: case OP_SUB: case OP_MUL: case OP_ADDI: case OP_SUBI: case OP_ADDILV: case OP_SUBILV:
		{
			SITE(op_math);
			int k = add_cold((Site*)o);
			LOAD(a);
			if (insn == OP_ADD || insn == OP_SUB || insn == OP_MUL)
			{
				ldreg(1, a + 1);
				emit(0xE0002001);           /* and r2, r0, r1 */
				emit(0xE3120001);           /* tst r2, #1: both small integers? */
				cold[k].from[0] = emit_hole(C_EQ);
				if (insn == OP_ADD)
				{
					emit(0xE2411001);       /* sub r1, r1, #1 */
					emit(0xE0900001);       /* adds r0, r0, r1 */
					cold[k].from[1] = emit_hole(C_VS);
				}
				else if (insn == OP_SUB)
				{
					emit(0xE0500001);       /* subs r0, r0, r1 */
					cold[k].from[1] = emit_hole(C_VS);
					emit(0xE2800001);       /* add r0, r0, #1 */
				}
				else
				{
					emit(0xE1A020C0);       /* mov r2, r0, asr #1 */
					emit(0xE2413001);       /* sub r3, r1, #1 */
					emit(0xE0C10392);       /* smull r0, r1, r2, r3 */
					emit(0xE1510FC0);       /* cmp r1, r0, asr #31 */
					cold[k].from[1] = emit_hole(C_NE);
					emit(0xE3800001);       /* orr r0, r0, #1 */
				}
			}
			else
			{
				bool plus = insn == OP_ADDI || insn == OP_ADDILV;
				emit(0xE3100001);           /* tst r0, #1 */
				cold[k].from[0] = emit_hole(C_EQ);
				emit(0xE3A01000 | (insn == OP_ADDI || insn == OP_SUBI ? b : c));   /* mov r1, #n */
				emit(plus ? 0xE0900081 : 0xE0500081);                              /* adds/subs r0, r0, r1, lsl #1 */
				cold[k].from[1] = emit_hole(C_VS);
			}
			streg(0, a);
			cold[k].back = cp;
			r0 = -1;   /* coming back from the slow side, r0 is something else */
			break;
		}

		case OP_EQ: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
		{
			int cond = insn == OP_EQ ? C_EQ : insn == OP_LT ? C_LT : insn == OP_LE ? C_LE : insn == OP_GT ? C_GT : C_GE;
			SITE(op_cmp);
			int k = add_cold((Site*)o);
			LOAD(a);
			ldreg(1, a + 1);
			emit(0xE0002001);                     /* and r2, r0, r1 */
			emit(0xE3120001);                     /* tst r2, #1 */
			cold[k].from[0] = emit_hole(C_EQ);
			emit(0xE1500001);                     /* cmp r0, r1 */
			emit(COND(cond) | 0x03A0000C);        /* mov<cond> r0, #true */
			emit(COND(cond ^ 1) | 0x03A00004);    /* mov<not cond> r0, #false */
			streg(0, a);
			/* usually followed by a jump that depends on it */
			if (next < end && (next[0] == OP_JMPNOT || next[0] == OP_JMPIF) && next[1] == a && !is_target[next - iseq])
			{
				pc = next + type_len[T_BS];
				cold[k].jump = next[0] == OP_JMPIF ? C_NE : C_EQ;
				cold[k].jump_op = (uint32_t)(next - iseq);
				cold[k].target = (uint32_t)(pc - iseq) + (int16_t)PEEK_S(next + 2);
				cold[k].reg = a;
				emit_jump(next[0] == OP_JMPIF ? cond : cond ^ 1, cold[k].target);
			}
			cold[k].back = cp;
			r0 = -1;
			break;
		}

		default: BAIL(); break;
		}
		only_bails[at] = bailed;
	}
	flush_lits(false);   /* bytecode always ends in a return or a jump */

	for (int i = 0; i < ncold && !failed; i++)
	{
		for (int j = 0; j < 2; j++) if (cold[i].from[j]) patch(cold[i].from[j], cp);
		load_const(1, (uint32_t)cold[i].site);
		emit_bl(jit_s_op);
		if (cold[i].jump >= 0)
		{
			map[cold[i].jump_op] = (uint16_t)(cp - base);   /* where to go on if the interpreter compared */
			ldreg(0, cold[i].reg);
			emit(0xE3D01004);
			emit_jump(cold[i].jump, cold[i].target);
		}
		emit_b(cold[i].back);
		check_lits(false);
	}
	flush_lits(false);
	if (cp - base > 65000) failed = true;

	for (int i = 0; i < nfix && !failed; i++)
	{
		uint32_t to = fix[i].target;
		if (to >= irep->ilen || !map[to]) { failed = true; break; }
		patch(fix[i].at, base + map[to]);
	}
	if (failed)
	{
		log_printf("JIT: couldn't compile %lu bytes of bytecode, left to the interpreter\n", (unsigned long)irep->ilen);
		cp = base;
		free(map);
		free(sites);
		return FALSE;
	}

	/* No use in going from the interpreter to an instruction that goes right back. */
	for (uint32_t i = 0; i < irep->ilen; i++) if (only_bails[i]) map[i] = 0;

	svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)base, (u32)((cp - base) * 4));
	sync_icache();
	irep->jit_map = map;
	irep->jit_code = base;
	irep->jit_sites = sites;
	irep->jit_entry = base + 1;
	methods++;
	data_bytes += bytes + (irep->ilen + 1) * sizeof(uint16_t);
	return TRUE;
}

static int run(mrb_state* mrb, uint32_t* code) { return jit_run(mrb, code, &mrb->method_epoch); }

static void forget(mrb_irep* irep)
{
	for (CallSite *s = ((Site*)irep->jit_sites)->call.extra, *next; s; s = next)
	{
		next = s->extra;
		free(s);
	}
	free(irep->jit_map);
	free(irep->jit_sites);
}

/* ---------------------------------------------------------------- setup */

static bool file_exists(const char* path)
{
	FILE* f = fopen(path, "rb");
	if (f) fclose(f);
	return f != NULL;
}

void jit_stats(unsigned* m, unsigned* bytes, unsigned* data)
{
	*data = data_bytes;
	*m = methods;
	*bytes = cp ? (unsigned)((cp - code_mem) * 4) : 0;
}

void jit_enable(bool on)
{
	mrb_vxace_jit_run = on && cp ? run : NULL;
}

/* Generated code must give the right answer, also after it has been replaced. */
static bool self_test(void)
{
	for (int i = 1; i <= 3; i++)
	{
		code_mem[0] = 0xE2800000 | i;   /* add r0, r0, #i */
		code_mem[1] = 0xE12FFF1E;       /* bx lr */
		svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)code_mem, 8);
		sync_icache();
		if (jit_call_test(40, code_mem) != 40 + i) return false;
	}
	return true;
}

static void write_test_file(const char* text)
{
	FILE* f = fopen(TEST_FILE, "wb");
	if (!f) return;
	fputs(text, f);
	fclose(f);
}

void jit_init(mrb_state* mrb)
{
	aref_func = mrb->idx_builtin[MRB_IDX_OP_ARY_AREF].as.func;
	struct RClass* c = mrb->integer_class;
	mrb_method_t m = mrb_vm_find_method(mrb, c, &c, MRB_OPSYM(eqq));
	if (!MRB_METHOD_UNDEF_P(m) && MRB_METHOD_FUNC_P(m)) eqq_func = MRB_METHOD_FUNC(m);

	if (file_exists(OFF_FILE)) { log_printf("JIT: off, because " OFF_FILE " exists\n"); return; }

	Handle process;
	Result rc = svcDuplicateHandle(&process, CUR_PROCESS_HANDLE);
	if (R_SUCCEEDED(rc))
	{
		rc = svcControlProcessMemory(process, (u32)code_mem, 0, CODE_BYTES, MEMOP_PROT, MEMPERM_READ | MEMPERM_WRITE | MEMPERM_EXECUTE);
		svcCloseHandle(process);
	}
	if (R_FAILED(rc)) { log_printf("JIT: off, the system doesn't allow it (0x%08lX)\n", rc); return; }

	/* There are two ways to have the processor reread instructions, and either may stop the program on
	 * some systems. TEST_FILE holds the number of the one being tried: if it's still there at the next
	 * start, that one is skipped. With "ok" after it, it's the one that works. */
	char note[8] = "";
	FILE* f = fopen(TEST_FILE, "rb");
	if (f)
	{
		size_t n = fread(note, 1, sizeof(note) - 1, f);
		note[n] = 0;
		fclose(f);
	}
	int way = note[0] >= '1' && note[0] <= '2' ? note[0] - '0' + (note[1] != 'o') : 1;
	bool ok = false;
	for (; way <= 2 && !ok; way++)
	{
		write_test_file(way == 1 ? "1" : "2");
		log_flush();
		sync_icache = way == 1 ? jit_sync_luma : jit_sync_kernel;
		ok = self_test();
		if (ok) { if (way == 1) remove(TEST_FILE); else write_test_file("2ok"); break; }
	}
	if (!ok)
	{
		log_printf("JIT: off, generated code doesn't run here. To try again, delete " TEST_FILE "\n");
		return;
	}
	cp = code_mem;
	mrb_vxace_jit_compile = compile;
	mrb_vxace_jit_forget = forget;
	jit_enable(true);
	log_printf("JIT: on, %u KB for code (way %d)\n", CODE_BYTES / 1024, way);
}

#endif
