/* VxAce3DS's part of starting and closing; main() is in PugRpgRuntime's start.c. */
#include <3ds.h>

#include "host.h"
#include "loadscreen.h"
#include "log.h"
#include "prof.h"
#include "savepath.h"
#include "start.h"
#include "worker.h"
#include "rgss/files.h"
#include "rgss/graphics.h"
#include "rgss/input.h"
#include "rgss/ruby.h"

#ifdef HAVE_MRUBY
#include "rgss/audio.h"
void mrb_compat_set_clock(uint64_t (*ms_clock)(void));
void mrb_compat_cache_stats(unsigned* hits, unsigned* misses, uint64_t* compile_ms, uint64_t* load_ms);
static uint64_t ms_clock(void) { return osGetTime(); }

void host_loading_done(void)
{
	ruby_loading_done();
	prof_loading_done();
	uint64_t compile_ms = 0;
	mrb_compat_cache_stats(NULL, NULL, &compile_ms, NULL);
	log_printf("Compiling scripts took %.1f s\n", compile_ms / 1000.0);
}

static void run_game(bool is_new3ds)
{
	rgss_set_save_dir(save_dir);
	char root[256];
	if (manifest_get("GameRoot", root, sizeof(root)))
	{
		rgss_set_game_root(root);
		log_printf("Game: %s\n", rgss_game_root);
	}
	mrb_compat_set_clock(ms_clock);
	/* Scripts are compiled on every launch, without mruby's bytecode cache on the SD card
	 * (mrb_compat_set_cache_dir). On a real 3DS, compiling costs about 3 ms per KB of source,
	 * but each cache file costs 0.3 s to 1.6 s to look up and create, more as the folder fills. */
	worker_init(is_new3ds);
	loadscreen_start();
	prof_init();
	ruby_run();
	log_closing("profiler");
	prof_exit();
	log_closing("loading screen");
	loadscreen_stop();
	log_closing("helper threads");
	worker_exit();
	log_closing("sound");
	audio_shutdown();
	if (aptMainLoop()) wait_for_button();
}
#else
void host_loading_done(void) {}

/* Without mruby: exercise graphics and input so the toolchain and hardware path can be checked. */
static void run_game(bool is_new3ds)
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

void engine_run(bool is_new3ds)
{
	boot_step("Starting graphics...");
	if (!graphics_init())
	{
		log_printf("Graphics init failed.\n");
		wait_for_button();
		return;
	}
	run_game(is_new3ds);
	log_closing("graphics");
	graphics_exit();
}
