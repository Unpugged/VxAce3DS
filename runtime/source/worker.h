/* A helper thread on the New 3DS's third CPU core, for splitting pixel loops in two.
 *
 * worker_rows(fn, ctx, rows, row_cost) calls fn(ctx, y0, y1) over row ranges that together cover
 * [0, rows): the helper does the second half while the calling thread does the first, and it
 * returns once both are done. The split falls on a multiple of 8 rows (the GPU's tile height).
 * row_cost is roughly the pixels per row; small jobs aren't worth the hand-off and run inline.
 *
 * fn must only touch memory it was given: no Ruby, no malloc. On an Old 3DS (whose second core
 * belongs to the system) or before worker_init, fn simply runs once over every row.
 *
 * worker_start(fn, ctx) runs fn(ctx) on the helper while the caller carries on, and worker_wait()
 * returns once it has finished. Without a helper, worker_start runs fn itself. Until worker_wait,
 * worker_rows does all of its rows on the calling thread. */
#pragma once

#include <stdbool.h>

typedef void (*worker_fn)(void* ctx, int y0, int y1);

void worker_init(bool is_new3ds);
void worker_exit(void);
void worker_start(void (*fn)(void* ctx), void* ctx);
void worker_wait(void);
void worker_rows(worker_fn fn, void* ctx, int rows, int row_cost);
