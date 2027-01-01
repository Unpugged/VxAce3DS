#pragma once
/* Looks for who writes over memory that was given back to the system (make HEAPCHECK=1, real consoles with Luma only).
 * The kernel keeps its list of free memory inside the free memory itself, and stops the console when it finds it
 * damaged, which may be long after it happened. This reads the list every frame, and after every freed block while
 * the game closes, and logs the first damage: when, what is there now, and what the memory was used for.
 * HEAPCHECK=2 and 3 are practice for an emulator, which has no such list: they make up one damaged block, at the
 * start of closing or halfway through giving back the heap. */

#if defined(HEAPCHECK) && HEAPCHECK >= 2
#define HEAPCHECK_PRACTICE 1
#else
#define HEAPCHECK_PRACTICE 0
#endif

#ifdef HEAPCHECK
void heapcheck_init(void);
void heapcheck(const char* where);          /* at most every few ms, unless closing */
void heapcheck_closing(const char* step);   /* from here on, after every block */
#else
#define heapcheck_init() ((void)0)
#define heapcheck(where) ((void)0)
#define heapcheck_closing(step) ((void)0)
#endif
