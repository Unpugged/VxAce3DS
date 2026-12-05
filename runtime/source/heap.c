/* A malloc heap that grows on demand.
 *
 * libctru maps the whole malloc heap at boot, so its size has to be fixed up front, and so does
 * what is left for pagealloc.c's big blocks. Neither split works for a VX Ace game: preloading maps
 * needs lots of small Ruby objects, while drawing characters needs lots of big pixel buffers, and
 * a fixed split runs out on one side while the other side has memory to spare.
 *
 * So the heap only reserves address space (HEAP_RESERVE bytes from OS_HEAP_AREA_BEGIN) and maps
 * physical pages as sbrk grows into it; pagealloc uses the address space after the reservation.
 * Both draw on the same physical memory, and whichever needs it gets it. When sbrk can't map more,
 * malloc fails and the caller can evict cached bitmaps and retry. */

#include <3ds.h>
#include <errno.h>
#include <reent.h>
#include <stdint.h>

#include "heap.h"

#define CHUNK (512u * 1024)        /* grow in steps this size when possible */
#define INITIAL (4u * 1024 * 1024) /* covers the main thread's stack and argv, carved out at boot */
#define KEEP (1u * 1024 * 1024)    /* mapped-but-unused slack kept when the heap shrinks */
#define PAGE 0x1000u

extern char* fake_heap_start;
extern char* fake_heap_end;
extern u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap, __ctru_linear_heap_size;

void mappableInit(u32 addrMin, u32 addrMax);

u32 heap_linear_wanted;

static u32 mapped_end;   /* first unmapped address after the heap */
static char* brk;

static u32 round_page(u32 n) { return (n + PAGE - 1) & ~(PAGE - 1); }

void __system_allocateHeaps(void)
{
	u32 tmp;
	__ctru_heap = OS_HEAP_AREA_BEGIN;
	if (R_FAILED(svcControlMemory(&tmp, __ctru_heap, 0, INITIAL, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE)))
		svcBreak(USERBREAK_PANIC);
	mapped_end = __ctru_heap + INITIAL;
	/* __ctru_heap_size is what libctru frees at exit, so it always says how much is mapped. */
	__ctru_heap_size = INITIAL;

	/* If the linear heap can't be had at full size, take less and say so on screen (main.c)
	 * instead of stopping here, where a failure leaves nothing but a black screen. */
	u32 want = __ctru_linear_heap_size;
	while (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size,
			MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE)))
	{
		if (__ctru_linear_heap_size <= 4u * 1024 * 1024) svcBreak(USERBREAK_PANIC);
		__ctru_linear_heap_size /= 2;
	}
	heap_linear_wanted = want;

	mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);

	fake_heap_start = (char*)__ctru_heap;
	fake_heap_end = (char*)(__ctru_heap + HEAP_RESERVE);
}

static bool grow_to(u32 end)
{
	u32 tmp;
	u32 want = round_page(end);
	u32 chunked = (end + CHUNK - 1) & ~(CHUNK - 1);
	u32 limit = (u32)(uintptr_t)fake_heap_end;
	if (chunked > limit) chunked = limit;
	if (chunked > want &&
		R_SUCCEEDED(svcControlMemory(&tmp, mapped_end, 0, chunked - mapped_end, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE)))
		want = chunked;
	else if (R_FAILED(svcControlMemory(&tmp, mapped_end, 0, want - mapped_end, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE)))
		return false;
	mapped_end = want;
	__ctru_heap_size = mapped_end - __ctru_heap;
	return true;
}

static void shrink_to(u32 end)
{
	u32 tmp;
	u32 keep = round_page(end + KEEP);
	if (keep >= mapped_end) return;
	svcControlMemory(&tmp, keep, 0, mapped_end - keep, MEMOP_FREE, 0);
	mapped_end = keep;
	__ctru_heap_size = mapped_end - __ctru_heap;
}

void* _sbrk_r(struct _reent* r, ptrdiff_t incr)
{
	/* fake_heap_start has moved past the stack and argv by now. */
	if (!brk) brk = fake_heap_start;
	char* old = brk;
	char* next = brk + incr;
	if (next > fake_heap_end || next < fake_heap_start)
	{
		r->_errno = ENOMEM;
		return (void*)-1;
	}
	u32 end = (u32)(uintptr_t)next;
	if (end > mapped_end && !grow_to(end))
	{
		r->_errno = ENOMEM;
		return (void*)-1;
	}
	if (incr < 0) shrink_to(end);
	brk = next;
	return old;
}

size_t heap_mapped(void) { return mapped_end - __ctru_heap; }
size_t heap_used(void) { return (u32)(uintptr_t)(brk ? brk : fake_heap_start) - __ctru_heap; }
