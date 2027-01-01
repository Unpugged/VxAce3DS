/* See heapcheck.h. Reads kernel memory, never writes it. */
#ifdef HEAPCHECK

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "heapcheck.h"
#include "heapcheck_walk.h"
#include "log.h"

#define KERNEL_FCRAM 0xE0000000u   /* where the kernel has physical 0x20000000, system version 8 and up */
#define FCRAM 0x20000000u
#define MAX_PAGES (124u * 256)
#define RING 2048
#define EVERY_MS 8

Result __real_svcControlMemory(u32* out, u32 addr0, u32 addr1, u32 size, MemOp op, MemPerm perm);

static bool on, closing, log_gone;
static const char* found_where;    /* damage was found, but not logged yet */
static u32 found_ms;
static HcWalk walk;
static u64 t_start, t_last;
static u32 checks, scans;
static char seen[4096];            /* what closing.txt gets: the log is closed by then */
static size_t seen_len;
static char closing_path[256];

/* The last use of each physical page: heap page (15 bits) and when it was given back (17 bits, 16 ms each). */
static u32 owner[MAX_PAGES];

typedef struct { u32 va, size, ms, op, pc[6]; } Event;
static Event ring[RING];
static u32 ring_n;
static LightLock lock;

static u32 ms_now(void) { return (u32)((svcGetSystemTick() - t_start) / (SYSCLOCK_ARM11 / 1000)); }

static void say(const char* fmt, ...)
{
	char buf[700];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	if (!log_gone) { log_printf("%s", buf); return; }
	size_t n = strlen(buf);
	if (n > sizeof(seen) - seen_len) n = sizeof(seen) - seen_len;
	memcpy(seen + seen_len, buf, n);
	seen_len += n;
}

/* ---- as the kernel, with interrupts off: short, and nothing but reads and our own variables */

static int k_result;
static u32 k_start, k_pages, k_time;

static s32 k_walk(void)
{
	__asm__ volatile("cpsid aif");
	k_result = hc_walk(&walk);
	return 0;
}

static s32 k_scan(void)
{
	__asm__ volatile("cpsid aif");
	k_result = hc_scan(&walk, 1024);
	return 0;
}

static s32 k_own(void)
{
	__asm__ volatile("cpsid aif");
	for (u32 i = 0; i < k_pages; i++)
	{
		u32 va = k_start + i * HC_PAGE, pa;
		__asm__ volatile("mcr p15, 0, %1, c7, c8, 0\n\tmcr p15, 0, %2, c7, c5, 4\n\tmrc p15, 0, %0, c7, c4, 0" : "=r"(pa) : "r"(va), "r"(0));
		if (pa & 1) continue;   /* not mapped */
		u32 page = (pa - FCRAM) / HC_PAGE;
		if (page < MAX_PAGES) owner[page] = k_time | ((va - OS_HEAP_AREA_BEGIN) / HC_PAGE & 0x7FFF);
	}
	return 0;
}

/* ---- */

static int check_now(void)
{
	if (HEAPCHECK_PRACTICE)
	{
		if (!closing) return HC_OK;
		if (HEAPCHECK == 3 && (!log_gone || ring[(ring_n - 1) % RING].va != OS_HEAP_AREA_BEGIN + 0x400000)) return HC_OK;
		walk.bad = KERNEL_FCRAM + 0x5672000;
		walk.from = walk.bad - 0x80000;
		walk.why = HC_BAD_SELF;
		owner[0x5672] = (100u << 15) | 0x10;
		return HC_BAD;
	}
	svcBackdoor(k_walk);
	if (k_result != HC_SCAN) return k_result;
	scans++;
	walk.scan_at = walk.lo;
	for (u32 i = 0; i <= MAX_PAGES / 1024; i++)
	{
		svcBackdoor(k_scan);
		if (k_result) { svcBackdoor(k_walk); return k_result; }
		if (walk.scan_at >= walk.hi) break;
	}
	return HC_SCAN;   /* no free block at all */
}

static void print_event(const Event* e)
{
	say("  %7lu ms %s %08lX-%08lX (%lu KB) from %lX %lX %lX %lX %lX %lX\n", e->ms,
	    (e->op & 0xFF) == MEMOP_FREE ? "freed" : "taken", e->va, e->va + e->size, e->size / 1024,
	    e->pc[0], e->pc[1], e->pc[2], e->pc[3], e->pc[4], e->pc[5]);
}

static void report(const char* where)
{
	static const char* const why[] = { "?", "its address is wrong", "it doesn't hold its own address", "its links are wrong", "its size is wrong", "the list never ends" };
	u32 phys = walk.bad - KERNEL_FCRAM + FCRAM, page = (phys - FCRAM) / HC_PAGE;
	say("HEAPCHECK: damaged free memory at %08lX (%s), found at %lu ms: %s; the last good check was at %lu ms; reached from %08lX\n",
	    phys, why[walk.why], found_ms, where, (u32)((t_last - t_start) / (SYSCLOCK_ARM11 / 1000)), walk.from - KERNEL_FCRAM + FCRAM);
	if (!hc_addr_ok(&walk, walk.bad)) return;
	for (int i = 0; i < 64; i += 8)
		say("  +%02X: %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX\n", i * 4, walk.words[i], walk.words[i + 1], walk.words[i + 2],
		    walk.words[i + 3], walk.words[i + 4], walk.words[i + 5], walk.words[i + 6], walk.words[i + 7]);
	if (!owner[page]) { say("  this memory was never part of our heap\n"); return; }
	u32 va = OS_HEAP_AREA_BEGIN + (owner[page] & 0x7FFF) * HC_PAGE;
	say("  it was at %08lX until %lu ms (page before it: %08lX)\n", va, (owner[page] >> 15) * 16,
	    page ? OS_HEAP_AREA_BEGIN + (owner[page - 1] & 0x7FFF) * HC_PAGE : 0);
	u32 first = ring_n > RING ? ring_n - RING : 0;
	int shown = 0;
	say("What happened at that address:\n");
	for (u32 i = ring_n; i-- > first && shown < 12;)
	{
		const Event* e = &ring[i % RING];
		if (va >= e->va && va < e->va + e->size) { print_event(e); shown++; }
	}
	if (log_gone) return;
	say("The last changes to the heap:\n");
	for (u32 i = ring_n; i-- > first && i + 40 > ring_n;) print_event(&ring[i % RING]);
}

static void check(const char* where)
{
	checks++;
	int r = check_now();
	for (int again = 0; r == HC_BAD && again < 3; again++)   /* the kernel may have been in the middle of a change */
	{
		svcSleepThread(1000000);
		r = check_now();
	}
	if (r == HC_BAD)
	{
		on = false;
		found_ms = ms_now();
		found_where = where;
		return;
	}
	t_last = svcGetSystemTick();
}

/* Not from inside malloc, whose locks the log may need. */
static void tell(void)
{
	if (!found_where) return;
	const char* where = found_where;
	found_where = NULL;
	report(where);
	if (!log_gone) log_flush();
}

static void poll(const char* where)
{
	if (!on) return;
	if (!closing && svcGetSystemTick() - t_last < (u64)EVERY_MS * (SYSCLOCK_ARM11 / 1000)) return;
	if (LightLock_TryLock(&lock)) return;   /* another thread is at it */
	check(where);
	LightLock_Unlock(&lock);
}

void heapcheck(const char* where)
{
	poll(where);
	tell();
}

void heapcheck_closing(const char* step)
{
	closing = true;
	heapcheck(step);
	if (on) log_printf("HEAPCHECK: fine, %lu free blocks, %lu KB; %lu checks, %lu searches\n", walk.count, walk.pages * 4, checks, scans);
}

static void on_apt(APT_HookType hook, void* param)
{
	static const char* const names[APTHOOK_COUNT] = { [APTHOOK_ONSUSPEND] = "HOME Menu opened", [APTHOOK_ONRESTORE] = "back from the HOME Menu",
		[APTHOOK_ONSLEEP] = "going to sleep", [APTHOOK_ONWAKEUP] = "woke up", [APTHOOK_ONEXIT] = "asked to close" };
	(void)param;
	if (hook >= APTHOOK_COUNT || !names[hook]) return;
	t_last = on ? 0 : t_last;   /* check now, however recent the last one */
	heapcheck(names[hook]);
	log_printf("HEAPCHECK: %s\n", names[hook]);
	log_flush();
}

void heapcheck_init(void)
{
	static aptHookCookie cookie;
	aptHook(&cookie, on_apt, NULL);
	s64 v = 0;
	t_start = svcGetSystemTick();
	log_path(closing_path, sizeof(closing_path), "closing.txt");
	if (HEAPCHECK_PRACTICE) log_printf("HEAPCHECK: practice\n");
	else if (R_SUCCEEDED(svcGetSystemInfo(&v, 0x20000, 0)) && v) { log_printf("HEAPCHECK: off, this is an emulator\n"); return; }
	else if (R_FAILED(svcGetSystemInfo(&v, 0x10000, 0))) { log_printf("HEAPCHECK: off, it needs Luma3DS\n"); return; }
	LightLock_Init(&lock);
	walk.lo = KERNEL_FCRAM;
	walk.hi = KERNEL_FCRAM + MAX_PAGES * HC_PAGE;
	log_printf("HEAPCHECK: starting\n");
	log_flush();
	int r = check_now();
	if (r != HC_OK) { log_printf("HEAPCHECK: off, the list of free memory isn't where it should be (%d, %lu at %08lX)\n", r, walk.why, walk.bad); return; }
	log_printf("HEAPCHECK: on, %lu free blocks, %lu KB\n", walk.count, walk.pages * 4);
	t_last = svcGetSystemTick();
	on = true;
}

/* Every page the heap takes or gives back goes through here (the linker's --wrap). */
Result __wrap_svcControlMemory(u32* out, u32 addr0, u32 addr1, u32 size, MemOp op, MemPerm perm)
{
	extern char __end__[];
	u32 kind = op & 0xFF;
	if (!on) return __real_svcControlMemory(out, addr0, addr1, size, op, perm);
	if (addr0 >= OS_HEAP_AREA_BEGIN && addr0 < 0x10000000u && (kind == MEMOP_FREE || kind == MEMOP_ALLOC))
	{
		u32 here;
		const u32* sp = &here;
		LightLock_Lock(&lock);
		Event* e = &ring[ring_n++ % RING];
		memset(e, 0, sizeof(*e));
		e->va = addr0;
		e->size = size;
		e->ms = ms_now();
		e->op = op;
		/* Whatever on the stack looks like a place in the program: roughly the callers. */
		if (!log_gone)
			for (int i = 0, n = 0; i < 96 && n < 6 && ((u32)(sp + i) & 0xFFFFF) < 0xFFFF0; i++)
				if (sp[i] > 0x100000 && sp[i] < (u32)__end__ && !(sp[i] & 3) && (*(const u32*)(sp[i] - 4) & 0x0F000000) == 0x0B000000) e->pc[n++] = sp[i];
		if (kind == MEMOP_FREE)
		{
			k_start = addr0;
			k_pages = size / HC_PAGE;
			k_time = (e->ms / 16 & 0x1FFFF) << 15;
			if (k_pages <= 0x8000 && !HEAPCHECK_PRACTICE) svcBackdoor(k_own);
		}
		LightLock_Unlock(&lock);
	}
	Result rc = __real_svcControlMemory(out, addr0, addr1, size, op, perm);
	poll(kind == MEMOP_FREE ? "after giving memory back" : "after taking memory");
	return rc;
}

static void write_closing(void)
{
	Handle f;
	u32 n;
	if (R_FAILED(srvInit())) return;
	if (R_SUCCEEDED(fsInit()))
	{
		const char* path = strchr(closing_path, '/');
		if (path && R_SUCCEEDED(FSUSER_OpenFileDirectly(&f, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_WRITE | FS_OPEN_CREATE, 0)))
		{
			FSFILE_SetSize(f, seen_len);
			FSFILE_Write(f, &n, 0, seen, seen_len, FS_WRITE_FLUSH);
			FSFILE_Close(f);
		}
		fsExit();
	}
	srvExit();
}

extern u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap, __ctru_linear_heap_size;
extern void (*__system_retAddr)(void);
void envDestroyHandles(void);
void __sync_fini(void);

/* libctru's last function, with a check after every step. The heap goes back in small parts, so that a block damaged
 * on the way is seen before the kernel gets to it; from the linear heap on, nothing here may use malloc. */
void __attribute__((noreturn)) __libctru_exit(int rc)
{
	(void)rc;
	u32 tmp = 0;
	bool was_on = on;
	log_gone = true;
	if (was_on)
	{
		heapcheck("after the services were closed");
		say("before the graphics memory: %s\n", on ? "fine" : "DAMAGED");
		write_closing();
	}
	svcControlMemory(&tmp, __ctru_linear_heap, 0, __ctru_linear_heap_size, MEMOP_FREE, 0);
	if (was_on)
	{
		tell();
		say("after the graphics memory: %s\n", on ? "fine" : "DAMAGED");
		write_closing();
		const u32 step = 256 * 1024, end = __ctru_heap + __ctru_heap_size;
		for (u32 at = __ctru_heap; at < end && on; at += step)
			svcControlMemory(&tmp, at, 0, end - at < step ? end - at : step, MEMOP_FREE, 0);
		tell();
		say("after the heap (%08lX-%08lX): %s\n", __ctru_heap, end, on ? "fine, leaving" : "DAMAGED, leaving with the rest still taken");
		write_closing();
	}
	else svcControlMemory(&tmp, __ctru_heap, 0, __ctru_heap_size, MEMOP_FREE, 0);
	envDestroyHandles();
	__sync_fini();
	if (__system_retAddr) __system_retAddr();
	svcExitProcess();
	__builtin_unreachable();
}

#endif
