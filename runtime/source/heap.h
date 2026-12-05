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
