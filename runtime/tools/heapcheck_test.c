/* Tries heapcheck_walk.h on a PC, with a made-up kernel: gcc -O1 -Wall -o t heapcheck_test.c && ./t */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define LO 0xE0000000u
#define PAGES 4096u
static uint32_t mem[PAGES * 1024];
static int bad_reads;
static uint32_t rd(uint32_t a)
{
	if (a < LO || a >= LO + PAGES * 4096 || (a & 3)) { bad_reads++; return 0; }
	return mem[(a - LO) / 4];
}
#define HC_READ(a) rd(a)
#include "../source/heapcheck_walk.h"

static unsigned char used[PAGES];
static uint32_t rnd(void) { return ((uint32_t)rand() << 15) ^ (uint32_t)rand(); }
static uint32_t heads[PAGES]; static int nheads; static uint32_t npages;
static void rebuild(void)   /* the kernel's list for the pages in use now; headers of old blocks are cleared */
{
	nheads = 0; npages = 0;
	for (uint32_t i = 0; i < PAGES; i++) memset(&mem[i * 1024], 0, 24);
	for (uint32_t i = 0; i < PAGES; i++) if (!used[i] && (i == 0 || used[i - 1])) heads[nheads++] = i;
	for (int k = 0; k < nheads; k++)
	{
		uint32_t i = heads[k], n = 0, *m = &mem[i * 1024];
		while (i + n < PAGES && !used[i + n]) n++;
		npages += n;
		m[0] = n; m[1] = k + 1 < nheads ? LO + heads[k + 1] * 4096 : 0; m[2] = k ? LO + heads[k - 1] * 4096 : 0;
		m[3] = LO + i * 4096; m[4] = rnd(); m[5] = rnd();
	}
}
static int run(HcWalk* w)
{
	int r = hc_walk(w);
	if (r != HC_SCAN) return r;
	w->scan_at = w->lo;
	while (w->scan_at < w->hi) if (hc_scan(w, 100)) return hc_walk(w);
	return HC_SCAN;
}
int main(void)
{
	HcWalk w = { .lo = LO, .hi = LO + PAGES * 4096 };
	int fine = 0, found = 0, quiet = 0, full = 0;
	for (uint32_t i = 0; i < sizeof(mem) / 4; i++) mem[i] = rnd();
	for (int round = 0; round < 20000; round++)
	{
		uint32_t at = rnd() % PAGES, n = 1 + rnd() % (round % 50 == 0 ? PAGES : 300);
		memset(used + at, rnd() & 1, at + n > PAGES ? PAGES - at : n);
		rebuild();
		int r = run(&w);
		if (!nheads) { assert(r == HC_SCAN); full++; continue; }
		if (r != HC_OK || w.count != (uint32_t)nheads || w.pages != npages) { printf("round %d: %d %u/%d blocks why %u\n", round, r, w.count, nheads, w.why); return 1; }
		fine++;
		if (nheads < 3) continue;
		/* Damage one block: whole header, or a single one of the words that can be checked. */
		int k = rand() % nheads; uint32_t* m = &mem[heads[k] * 1024], save[6]; memcpy(save, m, 24);
		uint32_t keep = w.known;
		if (rand() & 1) for (int i = 0; i < 6; i++) m[i] = rand() % 3 ? rnd() : 0; else m[1 + rand() % 3] ^= 1u << (rand() % 32);
		w.known = rand() & 1 ? keep : 0;
		r = run(&w);
		uint32_t is = LO + heads[k] * 4096;
		if (r == HC_BAD && (w.bad == is || w.from == is)) found++;
		else if (r == HC_BAD) { printf("round %d: wrong block\n", round); return 1; }
		else quiet++;
		memcpy(m, save, 24);
		w.known = keep;
	}
	printf("fine %d, full %d; damage found %d, missed %d; reads outside the region %d\n", fine, full, found, quiet, bad_reads);
	return bad_reads != 0;
}
