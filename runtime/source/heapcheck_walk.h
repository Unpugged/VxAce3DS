#pragma once
/* The part of heapcheck.c that reads the kernel's list of free memory, kept apart so that it can be tried on a PC
 * (tools/heapcheck_test.c). Every address is checked before it is read: inside the region and at a page's start.
 *
 * From system version 11.0 on, each free block starts with six words: its size in pages, the next and the previous
 * block, its own address, a number, and a signature over the rest. The kernel stops the console when a signature is
 * wrong. Its key isn't known here, but a block that was written over no longer holds its own address and links. */

#include <stdbool.h>
#include <stdint.h>

#define HC_PAGE 0x1000u
#define HC_MAX_NODES 16384

typedef struct
{
	uint32_t lo, hi;          /* the region, as the kernel addresses it */
	uint32_t known;           /* a block that was fine last time, or 0 */
	uint32_t scan_at;         /* where the search for a first block goes on */
	uint32_t bad, from, why;  /* out: the damaged block, the one that led to it, HC_BAD_... */
	uint32_t count, pages;    /* out: blocks and free pages */
	uint32_t words[64];       /* out: what the damaged block holds */
} HcWalk;

enum { HC_OK, HC_SCAN, HC_BAD };
enum { HC_BAD_ADDRESS = 1, HC_BAD_SELF, HC_BAD_LINK, HC_BAD_SIZE, HC_BAD_LOOP };

#ifndef HC_READ
#define HC_READ(a) (*(const volatile uint32_t*)(a))
#endif

static inline bool hc_addr_ok(const HcWalk* w, uint32_t a) { return a >= w->lo && a < w->hi && !(a & (HC_PAGE - 1)); }

static inline int hc_fail(HcWalk* w, uint32_t bad, uint32_t from, uint32_t why)
{
	w->bad = bad;
	w->from = from;
	w->why = why;
	if (hc_addr_ok(w, bad))
		for (uint32_t i = 0; i < 64; i++) w->words[i] = HC_READ(bad + i * 4);
	w->known = 0;
	return HC_BAD;
}

static inline uint32_t hc_node_wrong(const HcWalk* w, uint32_t n)
{
	if (!hc_addr_ok(w, n)) return HC_BAD_ADDRESS;
	if (HC_READ(n + 12) != n) return HC_BAD_SELF;
	uint32_t size = HC_READ(n);
	if (!size || size > (w->hi - n) / HC_PAGE) return HC_BAD_SIZE;
	return 0;
}

/* Walks the whole list from the known block. HC_SCAN: there is none (any more), call hc_scan first. */
static inline int hc_walk(HcWalk* w)
{
	uint32_t n = w->known, why;
	w->bad = w->from = w->why = w->count = w->pages = 0;
	if (!n || hc_node_wrong(w, n)) { w->known = 0; return HC_SCAN; }   /* handed out or merged since */
	int guard = 0;
	for (uint32_t p; (p = HC_READ(n + 8)) != 0; n = p)
	{
		if ((why = hc_node_wrong(w, p))) return hc_fail(w, p, n, why);
		if (HC_READ(p + 4) != n || p >= n) return hc_fail(w, p, n, HC_BAD_LINK);
		if (++guard > HC_MAX_NODES) return hc_fail(w, p, n, HC_BAD_LOOP);
	}
	w->known = n;
	guard = 0;
	for (;;)
	{
		uint32_t size = HC_READ(n), next = HC_READ(n + 4);
		w->count++;
		w->pages += size;
		if (!next) return HC_OK;
		if ((why = hc_node_wrong(w, next))) return hc_fail(w, next, n, why);
		if (HC_READ(next + 8) != n || next < n + size * HC_PAGE) return hc_fail(w, next, n, HC_BAD_LINK);
		if (++guard > HC_MAX_NODES) return hc_fail(w, next, n, HC_BAD_LOOP);
		n = next;
	}
}

/* Looks at `pages` more pages for a block of the list: one that names itself, and that a neighbour names too
 * (or that has none). True once found. Starts over at the region's end. */
static inline bool hc_scan(HcWalk* w, uint32_t pages)
{
	if (!hc_addr_ok(w, w->scan_at)) w->scan_at = w->lo;
	for (; pages && w->scan_at < w->hi; pages--, w->scan_at += HC_PAGE)
	{
		uint32_t n = w->scan_at;
		if (hc_node_wrong(w, n)) continue;
		uint32_t next = HC_READ(n + 4), prev = HC_READ(n + 8);
		if ((next && !hc_addr_ok(w, next)) || (prev && !hc_addr_ok(w, prev))) continue;
		bool linked = (next && HC_READ(next + 8) == n) || (prev && HC_READ(prev + 4) == n);
		if (linked || (!next && !prev)) { w->known = n; return true; }
	}
	return false;
}
