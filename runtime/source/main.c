#include <3ds.h>
#include <stdio.h>

#include "heap.h"
#include "loadscreen.h"
#include "log.h"
#include "prof.h"
#include "savepath.h"
#include "worker.h"
#include "rgss/files.h"
#include "rgss/graphics.h"
#include "rgss/input.h"
#include "rgss/ruby.h"
#ifdef HAVE_MRUBY
#include "rgss/audio.h"
#endif

/* libctru gives the linear (GPU) heap 32 MB by default and the rest to malloc. Only GPU textures,
 * vertex buffers and framebuffers live in linear memory, and games use far less of it than of the
 * main heap, which holds every bitmap's pixels and all Ruby objects. fix11 went back from 20 MB to
 * 12 MB: in the 64 MB memory mode the extra 8 MB starved the main heap (NoMemoryError in fix10),
 * and only ~6 MB of linear was in use. heap.c halves it if even this can't be had. */
u32 __ctru_linear_heap_size = 12 * 1024 * 1024;

/* The malloc heap is mapped on demand (heap.c); this is only its initial value. */
u32 __ctru_heap_size = 0;

/* libctru's default main-thread stack is 32 KB; mruby calls back into C (Marshal, _load,
 * nested method calls from C) and recurses on deep data, so give it room. */
u32 __stacksize__ = 1024 * 1024;

#ifdef HAVE_MRUBY
/* Compiled Ruby is kept here so later launches skip compiling (mruby_compat.c). */
#define BYTECODE_CACHE_PATH "sdmc:/rpgcia/vxace3ds/cache"
void mrb_compat_set_cache_dir(const char* dir);
void mrb_compat_set_clock(uint64_t (*ms_clock)(void));
static uint64_t ms_clock(void) { return osGetTime(); }
#endif

#ifndef HAVE_MRUBY
/* Without mruby: exercise graphics and input so the toolchain and hardware path can be checked. */
static void test_shell(void)
{
	log_printf("mruby isn't built yet: test shell.\n");
	log_printf("Buttons light up on the top screen.\nSTART quits.\n\n");
	while (graphics_update())
	{
		input_update();
		for (int k = 1; k < RGSS_KEY_MAX; k++)
			if (input_trigger(k)) log_printf("%s pressed (dir8 = %d)\n", input_key_name(k), input_dir8());
		if (hidKeysDown() & KEY_START) break;
	}
}
#endif

/* Leave errors readable on the bottom screen until the player presses a button. */
static void wait_for_button(void)
{
	log_printf("\nPress any button to exit.\n");
	log_flush();
	while (aptMainLoop())
	{
		hidScanInput();
		if (hidKeysDown()) break;
		gspWaitForVBlank();
	}
}

/* Fill the top screen with one colour (both buffers) and show it. Used only at start-up, before
 * graphics_init, so a console that never reaches the game still shows how far it got. */
static void boot_colour(u8 r, u8 g, u8 b)
{
	for (int pass = 0; pass < 2; pass++)
	{
		u16 w, h;
		u8* fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &w, &h);
		for (u32 i = 0; i < (u32)w * h; i++) { fb[i * 3] = b; fb[i * 3 + 1] = g; fb[i * 3 + 2] = r; }
		gfxFlushBuffers();
		gfxSwapBuffers();
		gspWaitForVBlank();
	}
}

/* Print a start-up step and put it on screen right away: the bottom console only shows once
 * buffers are swapped, and a stall before the first game frame would otherwise hide it. */
static void boot_step(const char* what)
{
	log_printf("%s\n", what);
	log_flush();
	gfxFlushBuffers();
	gfxSwapBuffers();
}

/* On a New 3DS, Luma's process manager starts apps that ask for the 124 MB mode (memory type 6)
 * in that kernel layout, but when Home Menu launches them with its "Old 3DS app memory" flag it
 * caps the application resource limit at 64 MB. The other 60 MB of the region then sit unused.
 * The app may set its own resource limit (SetResourceLimitValues is in the RSF's SVC list), the
 * same call pm makes: the low half of the value is the commit limit, the high half is what Luma
 * writes to the shared config's application memory size. The heap grows on demand (heap.c), so
 * nothing else needs to change for the extra memory to be used. */
static void raise_app_memory(bool is_new)
{
	const u32 want = 124u * 1024 * 1024;
	if (!is_new || osGetApplicationMemType() != 6) return;
	u32 before = osGetMemRegionSize(MEMREGION_APPLICATION);
	if (before >= want) return;

	Handle limit;
	Result rc = svcGetResourceLimit(&limit, CUR_PROCESS_HANDLE);
	if (R_FAILED(rc))
	{
		log_printf("Memory raise: GetResourceLimit failed 0x%08lX\n", rc);
		return;
	}
	ResourceLimitType type = RESLIMIT_COMMIT;
	s64 old_limit = 0, value = (s64)(want | ((u64)want << 32));
	svcGetResourceLimitLimitValues(&old_limit, limit, &type, 1);
	rc = svcSetResourceLimitValues(limit, &type, &value, 1);
	s64 new_limit = 0;
	svcGetResourceLimitLimitValues(&new_limit, limit, &type, 1);
	svcCloseHandle(limit);
	log_printf("Memory raise: result 0x%08lX, commit limit %lu -> %lu KB, region %lu -> %lu KB\n", rc,
		(unsigned long)((u32)old_limit / 1024), (unsigned long)((u32)new_limit / 1024),
		(unsigned long)(before / 1024),
		(unsigned long)(osGetMemRegionSize(MEMREGION_APPLICATION) / 1024));
}

int main(int argc, char** argv)
{
	osSetSpeedupEnable(true);   /* 804 MHz + L2 cache on New 3DS */
	gfxInitDefault();
	boot_colour(0x20, 0x20, 0x60);   /* dark blue top screen: main() is running */
	consoleInit(GFX_BOTTOM, NULL);
	boot_step("VxAce3DS starting...");
	bool logging = log_init();

	log_printf("VxAce3DS runtime (built " __DATE__ " " __TIME__ ")\n");
	if (!logging) boot_step("Warning: can't write sdmc:/rpgcia/vxace3ds/log.txt");
	if (__ctru_linear_heap_size < heap_linear_wanted)
		log_printf("Warning: only %lu KB of linear memory (wanted %lu KB)\n",
			__ctru_linear_heap_size / 1024, heap_linear_wanted / 1024);

	bool is_new = false;
	APT_CheckNew3DS(&is_new);
	if (!is_new) log_printf("Warning: this is not a New 3DS. VX Ace games will run very slowly.\n");

	raise_app_memory(is_new);

	log_printf("Memory: heap %lu KB mapped (grows on demand), linear %lu KB, %lu KB free\n",
		(unsigned long)(heap_mapped() / 1024), __ctru_linear_heap_size / 1024,
		(unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
	/* libctru: memory types 0-5 are Old 3DS layouts, 6-8 New 3DS ones. Mode 6 has been measured
	 * at a 64 MB application region on hardware, while Azahar gives 124 MB; the region size is what counts. */
	log_printf("Memory mode %lu: application region %lu KB (system %lu KB, base %lu KB)\n",
		(unsigned long)osGetApplicationMemType(),
		(unsigned long)(osGetMemRegionSize(MEMREGION_APPLICATION) / 1024),
		(unsigned long)(osGetMemRegionSize(MEMREGION_SYSTEM) / 1024),
		(unsigned long)(osGetMemRegionSize(MEMREGION_BASE) / 1024));
	if (is_new && osGetMemRegionSize(MEMREGION_APPLICATION) < 100u * 1024 * 1024)
		log_printf("Warning: New 3DS but only the original 64 MB memory mode; big games may run out\n");

	boot_step("Opening game data...");
	Result rc = romfsInit();
	if (R_FAILED(rc)) log_printf("No RomFS (0x%08lX): running without game data.\n", rc);

	char saves[256];
	if (savepath_resolve(saves, sizeof(saves))) log_printf("Saves: %s\n", saves);
	else log_printf("Warning: couldn't create save folder %s\n", saves);

	boot_step("Starting graphics...");
	bool ok = graphics_init();
	if (!ok)
	{
		log_printf("Graphics init failed.\n");
		wait_for_button();
	}
	else
	{
#ifdef HAVE_MRUBY
		rgss_set_save_dir(saves);
		char root[256];
		if (manifest_get("GameRoot", root, sizeof(root)))
		{
			rgss_set_game_root(root);
			log_printf("Game: %s\n", rgss_game_root);
		}
		mrb_compat_set_clock(ms_clock);
		if (savepath_make_dirs(BYTECODE_CACHE_PATH)) mrb_compat_set_cache_dir(BYTECODE_CACHE_PATH);
		else log_printf("Warning: couldn't create %s (scripts will be compiled every launch)\n", BYTECODE_CACHE_PATH);
		worker_init(is_new);
		loadscreen_start();
		prof_init();
		ruby_run();
		prof_exit();
		loadscreen_stop();
		worker_exit();
		audio_shutdown();
		if (aptMainLoop()) wait_for_button();
#else
		test_shell();
#endif
		graphics_exit();
	}

	if (R_SUCCEEDED(rc)) romfsExit();
	log_exit();
	gfxExit();
	return 0;
}
