/* Load-time profiler.
 *
 * Finds where a long load goes, for any game, without touching its scripts. Two sources:
 *
 *  - Ruby stack samples. A small thread wakes every 250 ms and raises a flag; mruby's VM (patched,
 *    see third_party/PATCHES.md) calls prof_sample() at its next method call, on the interpreter's
 *    own thread, where the call stack can be read safely. A sample is kept only while a frame is
 *    slow (no Graphics.update for SLOW_MS), so normal play costs one flag check per method call.
 *  - Timed C calls (load_data, Marshal.load, file reads, directory scans, file checks): totals per
 *    kind, and any single call of SLOW_CALL_MS or more is listed with its path.
 *
 * A "load period" is a run of slow frames. Once the game runs QUIET_FRAMES fast frames in a row,
 * the period's report goes to sdmc:/rpgcia/vxace3ds/profile.txt (hottest lines, C time per kind)
 * and a two-line summary to log.txt. */

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "prof.h"

#ifdef HAVE_MRUBY
#include <mruby.h>
#include <mruby/debug.h>
#include <mruby/irep.h>
#include <mruby/proc.h>

extern volatile int mrb_vxace_prof_pending;
extern void (*mrb_vxace_prof_cb)(mrb_state* mrb);
#endif

#define PROF_PATH     "sdmc:/rpgcia/vxace3ds/profile.txt"
#define TICK_MS       (SYSCLOCK_ARM11 / 1000.0)
#define SAMPLE_MS     250
#define SLOW_MS       200     /* a frame this long counts toward a load period */
#define SLOW_PLAY_MS  40      /* the same once the game runs, to profile low frame rates too */
#define SLOW_CALL_MS  20      /* single C calls this long are listed */
#define QUIET_FRAMES  120     /* fast frames in a row that end a load period */
#define MIN_REPORT_MS 1000    /* shorter load periods aren't reported */
#define MAX_DEPTH     24      /* frames written per sample line */
#define TABLE_SIZE    512
#define TOP_N         15

static const char* cat_names[PROF_CAT_COUNT] = {
	"load_data read", "load_data unmarshal", "Marshal.load", "file read", "dir scan", "file check",
};

typedef struct
{
	const void* irep;
	int32_t line;
	uint32_t self, total;
	char where[64];
} loc_t;

static FILE* out;
static int slow_ms = SLOW_MS;
static Thread thread;
static volatile bool running;
static uint64_t t_start, t_last_frame, t_flag;

/* C time inside the current frame, and inside the current load period. */
static uint64_t frame_ticks[PROF_CAT_COUNT], period_ticks[PROF_CAT_COUNT];
static uint32_t frame_calls[PROF_CAT_COUNT], period_calls[PROF_CAT_COUNT];

static uint64_t period_ms, period_start;
static uint32_t period_frames, period_samples, quiet;
static loc_t table[TABLE_SIZE];
static uint32_t table_used;

static double ms_since(uint64_t t) { return (svcGetSystemTick() - t) / TICK_MS; }

static void sampler(void* arg)
{
	(void)arg;
	while (running)
	{
		svcSleepThread(SAMPLE_MS * 1000000LL);
		t_flag = svcGetSystemTick();
#ifdef HAVE_MRUBY
		mrb_vxace_prof_pending = 1;
#endif
	}
}

/* ---------------------------------------------------------------- hot-line table */

static loc_t* loc_get(const void* irep, int32_t line, const char* where)
{
	uint32_t h = ((uint32_t)(uintptr_t)irep * 2654435761u) ^ ((uint32_t)line * 40503u);
	for (uint32_t n = 0; n < TABLE_SIZE; n++)
	{
		loc_t* l = &table[(h + n) % TABLE_SIZE];
		if (l->irep == irep && l->line == line) return l;
		if (!l->irep)
		{
			if (table_used >= TABLE_SIZE * 3 / 4) return NULL;
			table_used++;
			l->irep = irep;
			l->line = line;
			snprintf(l->where, sizeof(l->where), "%s", where);
			return l;
		}
	}
	return NULL;
}

#ifdef HAVE_MRUBY
/* Describe one call frame as "file:line in method". Returns the irep (NULL for a C method). */
static const mrb_irep* frame_info(mrb_state* mrb, const mrb_callinfo* ci, int32_t* line, char* buf, size_t size)
{
	mrb_int len = 0;
	const char* mid = ci->mid ? mrb_sym_name_len(mrb, ci->mid, &len) : NULL;
	if (!mid) { mid = "(top)"; len = 5; }
	const struct RProc* p = ci->proc;
	if (!p || MRB_PROC_CFUNC_P(p))
	{
		*line = -1;
		snprintf(buf, size, "[C] %.*s", (int)len, mid);
		return NULL;
	}
	const mrb_irep* irep = p->body.irep;
	uint32_t pc = 0;
	if (ci->pc && ci->pc > irep->iseq && ci->pc <= irep->iseq + irep->ilen) pc = (uint32_t)(ci->pc - irep->iseq - 1);
	const char* file = mrb_debug_get_filename(mrb, irep, pc);
	*line = mrb_debug_get_line(mrb, irep, pc);
	snprintf(buf, size, "%s:%ld in %.*s", file ? file : "?", (long)*line, (int)len, mid);
	return irep;
}

static void prof_sample(mrb_state* mrb)
{
	mrb_vxace_prof_pending = 0;
	if (!out) return;
	double stalled = ms_since(t_last_frame);
	if (stalled < slow_ms) return;
	double late = ms_since(t_flag);   /* long: the time went into C code before this call */

	period_samples++;
	fprintf(out, "%7.1fs stall %5.1fs", ms_since(t_start) / 1000.0, stalled / 1000.0);
	if (late >= 100) fprintf(out, " (+%.0fms in C)", late);
	fputs(":", out);

	/* Remember which (irep, line) pairs this sample already counted, so recursion counts once. */
	const void* seen[64];
	int32_t seen_line[64];
	int nseen = 0;
	bool first = true;
	int depth = 0;
	char buf[96];
	for (const mrb_callinfo* ci = mrb->c->ci; ci >= mrb->c->cibase; ci--)
	{
		int32_t line;
		const mrb_irep* irep = frame_info(mrb, ci, &line, buf, sizeof(buf));
		if (depth++ < MAX_DEPTH) fprintf(out, "%s%s", depth > 1 ? " < " : " ", buf);
		if (!irep) continue;
		bool dup = false;
		for (int i = 0; i < nseen; i++)
			if (seen[i] == irep && seen_line[i] == line) { dup = true; break; }
		if (dup) continue;
		if (nseen < 64) { seen[nseen] = irep; seen_line[nseen] = line; nseen++; }
		loc_t* l = loc_get(irep, line, buf);
		if (!l) continue;
		l->total++;
		if (first) l->self++;
		first = false;
	}
	if (depth > MAX_DEPTH) fprintf(out, " < ... (%d more)", depth - MAX_DEPTH);
	fputc('\n', out);
	if ((period_samples & 31) == 0) fflush(out);
}
#endif

/* ---------------------------------------------------------------- reports */

static int by_self(const void* a, const void* b) { return (int)((const loc_t*)b)->self - (int)((const loc_t*)a)->self; }
static int by_total(const void* a, const void* b) { return (int)((const loc_t*)b)->total - (int)((const loc_t*)a)->total; }

static void top_lines(const char* title, int (*cmp)(const void*, const void*), bool self)
{
	static loc_t sorted[TABLE_SIZE];
	uint32_t n = 0;
	for (uint32_t i = 0; i < TABLE_SIZE; i++)
		if (table[i].irep && (self ? table[i].self : table[i].total)) sorted[n++] = table[i];
	qsort(sorted, n, sizeof(loc_t), cmp);
	fprintf(out, "  %s:\n", title);
	for (uint32_t i = 0; i < n && i < TOP_N; i++)
	{
		uint32_t c = self ? sorted[i].self : sorted[i].total;
		fprintf(out, "    %5u  %3u%%  %s\n", (unsigned)c, (unsigned)(c * 100 / period_samples), sorted[i].where);
	}
}

static void report(void)
{
	if (period_ms >= MIN_REPORT_MS && out)
	{
		double c_ms = 0;
		for (int i = 0; i < PROF_CAT_COUNT; i++) c_ms += period_ticks[i] / TICK_MS;
		fprintf(out, "\n==== load period at %.1fs: %.1fs in %lu slow frames, %lu samples ====\n",
			period_start / TICK_MS / 1000.0, period_ms / 1000.0, (unsigned long)period_frames, (unsigned long)period_samples);
		fprintf(out, "  C time %.1fs:\n", c_ms / 1000.0);
		for (int i = 0; i < PROF_CAT_COUNT; i++)
			if (period_calls[i])
				fprintf(out, "    %-20s %8.1fs  %6lu calls\n", cat_names[i], period_ticks[i] / TICK_MS / 1000.0, (unsigned long)period_calls[i]);
		if (period_samples)
		{
			top_lines("Ruby, where it was running (self)", by_self, true);
			top_lines("Ruby, on the stack (inclusive)", by_total, false);
		}
		fputs("\n", out);
		fflush(out);

		/* Short form for log.txt: the slow part and the biggest C cost. */
		int big = 0;
		for (int i = 1; i < PROF_CAT_COUNT; i++) if (period_ticks[i] > period_ticks[big]) big = i;
		log_printf("Profile: %.1fs load, %.1fs in C (most: %s %.1fs); details in profile.txt\n",
			period_ms / 1000.0, c_ms / 1000.0, cat_names[big], period_ticks[big] / TICK_MS / 1000.0);
	}
	memset(period_ticks, 0, sizeof(period_ticks));
	memset(period_calls, 0, sizeof(period_calls));
	memset(table, 0, sizeof(table));
	table_used = 0;
	period_ms = 0;
	period_frames = period_samples = 0;
}

/* ---------------------------------------------------------------- API */

void prof_init(void)
{
	t_start = t_last_frame = svcGetSystemTick();
	out = fopen(PROF_PATH, "w");
	if (!out) { log_printf("Warning: can't write %s (no profile)\n", PROF_PATH); return; }
	static char buf[16 * 1024];
	setvbuf(out, buf, _IOFBF, sizeof(buf));
	fprintf(out, "VxAce3DS load profile. Samples every %d ms while a frame takes over %d ms (%d ms after loading);\n"
		"each line: time since start, time since the last frame, innermost frame first.\n\n", SAMPLE_MS, SLOW_MS, SLOW_PLAY_MS);
#ifdef HAVE_MRUBY
	mrb_vxace_prof_cb = prof_sample;
#endif
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	running = true;
	thread = threadCreate(sampler, NULL, 4 * 1024, prio > 0x18 ? prio - 1 : prio, -2, false);
	if (!thread) log_printf("Warning: no profiler thread\n");
}

void prof_loading_done(void) { slow_ms = SLOW_PLAY_MS; }

void prof_exit(void)
{
	if (thread)
	{
		running = false;
		threadJoin(thread, U64_MAX);
		threadFree(thread);
		thread = NULL;
	}
#ifdef HAVE_MRUBY
	mrb_vxace_prof_cb = NULL;
	mrb_vxace_prof_pending = 0;
#endif
	if (!out) return;
	prof_frame();
	report();
	fclose(out);
	out = NULL;
}

void prof_frame(void)
{
	uint64_t now = svcGetSystemTick();
	double ms = (now - t_last_frame) / TICK_MS;
	if (ms >= slow_ms)
	{
		if (!period_frames) period_start = t_last_frame - t_start;
		period_frames++;
		period_ms += (uint64_t)ms;
		quiet = 0;
		for (int i = 0; i < PROF_CAT_COUNT; i++)
		{
			period_ticks[i] += frame_ticks[i];
			period_calls[i] += frame_calls[i];
		}
	}
	else if (period_frames && ++quiet >= QUIET_FRAMES)
	{
		quiet = 0;
		report();
	}
	memset(frame_ticks, 0, sizeof(frame_ticks));
	memset(frame_calls, 0, sizeof(frame_calls));
	t_last_frame = svcGetSystemTick();
}

void prof_skip(void) { t_last_frame = svcGetSystemTick(); }

uint64_t prof_enter(void) { return svcGetSystemTick(); }

void prof_leave(prof_cat cat, uint64_t t0, const char* what)
{
	uint64_t d = svcGetSystemTick() - t0;
	frame_ticks[cat] += d;
	frame_calls[cat]++;
	if (out && d >= SLOW_CALL_MS * TICK_MS)
		fprintf(out, "%7.1fs   %s %.0fms%s%s\n", ms_since(t_start) / 1000.0, cat_names[cat], d / TICK_MS, what ? ": " : "", what ? what : "");
}
