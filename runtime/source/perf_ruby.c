/* The performance recorder's view of mruby (PugRpgRuntime's perf.h). */
#include <3ds.h>
#include <stdio.h>

#include "perf.h"

#ifdef HAVE_MRUBY
#include <mruby.h>
#include <mruby/class.h>
#include <mruby/debug.h>
#include <mruby/irep.h>
#include <mruby/proc.h>
#include <mruby/variable.h>

extern mrb_state* rgss_mrb(void);

static const char gc_text[] = "(garbage collection)";

/* The game may be stopped half way through pushing a frame: then the newest frame can still hold what was there before,
 * so nothing in it is trusted. Compiled code (jit.c) keeps frames like the interpreter does, but notes the line only
 * before calls, so a line can be that of the method's last call. */
int host_perf_stack(PerfPlace* out, int max)
{
	mrb_state* mrb = rgss_mrb();
	if (!mrb || !mrb->c) return 0;
	int n = 0;
	if (mrb->gc.collecting) out[n++] = (PerfPlace){ (u32)gc_text, 0, 0, PERF_TEXT };
	const mrb_callinfo *ci = mrb->c->ci, *base = mrb->c->cibase;
	if (!perf_readable(ci, sizeof(*ci)) || !perf_readable(base, sizeof(*base)) || ci < base) return n;
	bool first = true;
	for (; ci >= base && n < max; ci--)
	{
		const struct RProc* p = ci->proc;
		if (p && !perf_readable(p, sizeof(*p))) continue;
		if (!p || MRB_PROC_CFUNC_P(p))
		{
			if (ci->mid) out[n++] = (PerfPlace){ ci->mid, (u32)ci->u.target_class, 0, PERF_NATIVE };
			first = false;
			continue;
		}
		const mrb_irep* irep = p->body.irep;
		if (p->tt != MRB_TT_PROC || !perf_readable(irep, sizeof(*irep))) continue;
		if (first && n + 1 < max && ci->pc > irep->iseq && ci->pc <= irep->iseq + irep->ilen)
			out[n++] = (PerfPlace){ (u32)ci->pc, (u32)irep, (u32)irep->iseq, PERF_LINE };
		first = false;
		out[n++] = (PerfPlace){ (u32)irep, ci->mid, (u32)irep->iseq, PERF_CODE };
	}
	return n;
}

static const char* sym_name(mrb_state* mrb, mrb_sym s, int* len)
{
	mrb_int n = 0;
	const char* name = s ? mrb_sym_name_len(mrb, s, &n) : NULL;
	*len = name ? (int)n : 5;
	return name ? name : "(top)";
}

void host_perf_name(const PerfPlace* p, char* out, size_t size)
{
	mrb_state* mrb = rgss_mrb();
	int len;
	if (!mrb) return;
	if (p->kind == PERF_NATIVE)
	{
		/* A module's methods run with a stand-in class that points at it. */
		struct RClass* c = (struct RClass*)p->b;
		if (c && perf_readable(c, sizeof(*c)) && c->tt == MRB_TT_ICLASS) c = c->c;
		const char* cls = NULL;
		bool own = false;   /* a module's own method: Graphics.update */
		if (c && perf_readable(c, sizeof(*c)) && c->tt == MRB_TT_SCLASS)
		{
			mrb_value of = mrb_obj_iv_get(mrb, (struct RObject*)c, mrb_intern_lit(mrb, "__attached__"));
			if (mrb_class_p(of) || mrb_module_p(of)) { c = mrb_class_ptr(of); own = true; }
		}
		int ai = mrb_gc_arena_save(mrb);
		if (c && perf_readable(c, sizeof(*c)) && (c->tt == MRB_TT_CLASS || c->tt == MRB_TT_MODULE || c->tt == MRB_TT_SCLASS)) cls = mrb_class_name(mrb, c);
		char head[96];
		snprintf(head, sizeof(head), "%s", cls ? cls : "");   /* sym_name may reuse the buffer */
		mrb_gc_arena_restore(mrb, ai);
		const char* mid = sym_name(mrb, p->a, &len);
		snprintf(out, size, "%s%s%.*s\t[built in]\t", head, !head[0] ? "" : own ? "." : "#", len, mid);
		return;
	}
	const mrb_irep* irep = (const mrb_irep*)(p->kind == PERF_LINE ? p->b : p->a);
	if (!perf_readable(irep, sizeof(*irep)) || (u32)irep->iseq != p->check) { snprintf(out, size, "(gone)\t\t"); return; }
	uint32_t pc = p->kind == PERF_LINE ? (uint32_t)((const mrb_code*)p->a - irep->iseq - 1) : 0;
	const char* file = mrb_debug_get_filename(mrb, irep, pc);
	long line = mrb_debug_get_line(mrb, irep, pc);
	if (!file || line < 0) { file = "[runtime]"; line = 0; }   /* the prelude has no line numbers */
	if (p->kind == PERF_LINE) { snprintf(out, size, "line %ld\t%s\t%ld", line, file, line); return; }
	const char* mid = sym_name(mrb, p->b, &len);
	snprintf(out, size, "%.*s\t%s\t%ld", len, mid, file, line);
}
#else
int host_perf_stack(PerfPlace* out, int max) { return 0; }
void host_perf_name(const PerfPlace* p, char* out, size_t size) {}
#endif

void host_perf_finish(u32 count, const char* (*name)(u32 i), void (*rename)(u32 i, const char* name)) {}
