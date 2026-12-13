#pragma once
#include <stddef.h>

/* Bytes currently mapped for big allocations, and the most ever mapped at once. */
size_t pagealloc_mapped(void);
size_t pagealloc_peak(void);

/* Bytes in all live allocations, big and small. Cheap: a running count. */
size_t pagealloc_live(void);
