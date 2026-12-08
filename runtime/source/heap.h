#pragma once
#include <stddef.h>
#include <3ds/types.h>

/* Address space reserved for the malloc heap; pagealloc.c uses what comes after it. */
#define HEAP_RESERVE (56u * 1024 * 1024)

/* Bytes of the heap mapped right now, and how far sbrk has handed out. */
size_t heap_mapped(void);
size_t heap_used(void);

/* The linear heap size main.c asked for; __ctru_linear_heap_size is smaller if boot had to settle for less. */
extern u32 heap_linear_wanted;

/* The New 3DS memory raise done at boot (heap.c), for main.c to log once logging is up. */
typedef struct
{
	bool tried;           /* New 3DS memory type 6 with a capped region: the raise was attempted */
	Result rc;
	u32 old_limit, new_limit;   /* commit resource limit, bytes */
	u32 region_before, region_after;
} HeapRaise;
extern HeapRaise heap_raise;
