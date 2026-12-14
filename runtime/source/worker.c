/* Core-2 helper thread (see worker.h).
 *
 * One thread, one job at a time: the main thread fills in the job, signals `start`, does its own
 * half (worker_rows) or something else (worker_start), then waits on `done`. Only the main thread
 * hands out jobs, so there is no queue.
 * The audio thread also lives on core 2; this one runs one step less urgent so audio always wins. */

#include <3ds.h>

#include "log.h"
#include "worker.h"

/* Below this many pixels the hand-off costs more than it saves. */
#define MIN_PIXELS 8192

static Thread thread;
static LightEvent ev_start, ev_done;
static volatile bool quit;

static worker_fn job_fn;
static void (*async_fn)(void* ctx);   /* set instead of job_fn for a worker_start job */
static bool busy;                     /* a worker_start job hasn't been waited for */
static void* job_ctx;
static int job_y0, job_y1;

static void thread_main(void* arg)
{
	(void)arg;
	for (;;)
	{
		LightEvent_Wait(&ev_start);
		if (quit) break;
		__sync_synchronize();
		if (async_fn) async_fn(job_ctx);
		else job_fn(job_ctx, job_y0, job_y1);
		__sync_synchronize();
		LightEvent_Signal(&ev_done);
	}
}

void worker_init(bool is_new3ds)
{
	if (!is_new3ds || thread) return;
	LightEvent_Init(&ev_start, RESET_ONESHOT);
	LightEvent_Init(&ev_done, RESET_ONESHOT);
	quit = false;

	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	thread = threadCreate(thread_main, NULL, 32 * 1024, prio < 0x3F ? prio + 1 : prio, 2, false);
	if (thread) log_printf("Worker thread on core 2\n");
	else log_printf("Warning: couldn't start the core-2 worker (pixel work stays on one core)\n");
}

void worker_exit(void)
{
	if (!thread) return;
	worker_wait();
	quit = true;
	__sync_synchronize();
	LightEvent_Signal(&ev_start);
	threadJoin(thread, U64_MAX);
	threadFree(thread);
	thread = NULL;
}

void worker_start(void (*fn)(void* ctx), void* ctx)
{
	if (!thread) { fn(ctx); return; }
	worker_wait();
	async_fn = fn;
	job_ctx = ctx;
	busy = true;
	__sync_synchronize();
	LightEvent_Signal(&ev_start);
}

void worker_wait(void)
{
	if (!busy) return;
	LightEvent_Wait(&ev_done);
	__sync_synchronize();
	async_fn = NULL;
	busy = false;
}

void worker_rows(worker_fn fn, void* ctx, int rows, int row_cost)
{
	if (rows <= 0) return;
	int mid = ((rows / 2) + 7) & ~7;
	if (!thread || busy || mid >= rows || (long long)rows * row_cost < MIN_PIXELS)
	{
		fn(ctx, 0, rows);
		return;
	}
	job_fn = fn;
	job_ctx = ctx;
	job_y0 = mid;
	job_y1 = rows;
	__sync_synchronize();
	LightEvent_Signal(&ev_start);
	fn(ctx, 0, mid);
	LightEvent_Wait(&ev_done);
	__sync_synchronize();
}
