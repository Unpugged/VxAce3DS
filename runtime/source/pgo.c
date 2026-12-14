/*
 * Profile-guided optimization, the recording half. Only compiled in with PGO=gen (see tools/pgo.md):
 * gcc then counts how often every branch runs, and this writes the counters to the SD card every
 * half minute, as one file that tools/pgo_extract.py splits into the .gcda files of PGO=use.
 */
#include "pgo.h"

#ifdef VX_PGO_GEN
#include <3ds.h>
#include <gcov.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"

#define PGO_FILE "sdmc:/rpgcia/vxace3ds/pgo.bin"

/* -fprofile-info-section=vx_gcov_info puts a pointer to each object file's counters here. */
extern const struct gcov_info* const __start_vx_gcov_info[];
extern const struct gcov_info* const __stop_vx_gcov_info[];

static FILE* out;
static char* buf;
static size_t used, cap;

static void put(const void* data, unsigned n, void* arg)
{
	(void)arg;
	if (used + n > cap)
	{
		cap = (used + n) * 2;
		buf = realloc(buf, cap);
		if (!buf) svcBreak(USERBREAK_PANIC);
	}
	memcpy(buf + used, data, n);
	used += n;
}

static void name(const char* f, void* arg) { (void)arg; fwrite(f, 1, strlen(f) + 1, out); }
static void* alloc(unsigned n, void* arg) { (void)arg; return malloc(n); }

void pgo_update(void)
{
	static u64 last;
	u64 now = osGetTime();
	if (!last) last = now;
	if (now - last < 30000) return;
	out = fopen(PGO_FILE, "wb");
	if (!out) return;
	int files = 0;
	for (const struct gcov_info* const* i = __start_vx_gcov_info; i < __stop_vx_gcov_info; i++)
	{
		if (!*i) continue;
		used = 0;
		__gcov_info_to_gcda(*i, name, put, alloc, NULL);
		u32 n = used;
		fwrite(&n, 4, 1, out);
		fwrite(buf, 1, used, out);
		files++;
	}
	fclose(out);
	log_printf("PGO: counters of %d files written\n", files);
	last = osGetTime();
}
#endif
