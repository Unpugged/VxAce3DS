#pragma once
/* What the shared code (the PugRpgRuntime repo, PUG_DIR in the Makefile) needs from the engine it runs in. */
#include <3ds.h>
#include <stdbool.h>

#include "rgss/graphics.h"   /* graphics_width, _height, _screen_rect, _reshow, _notice, _wait_idle */
#include "rgss/input.h"
#include "vlgothic_bin.h"
#include "worker.h"

#define HOST_NAME "VxAce3DS"
#define HOST_GAMES "VX Ace"
#define HOST_DIR "sdmc:/rpgcia/vxace3ds"   /* loading times, autoinput.txt */
#define HOST_SECOND_LOG "profile"   /* kept from earlier launches like log.txt */
/* Linear (GPU) memory (start.c): textures, vertex buffers and the screens; bitmaps' pixels and Ruby objects are in the main
 * heap. In the 64 MB memory mode, 20 MB here starved the main heap (NoMemoryError), and only ~6 MB was in use. */
#define HOST_LINEAR     (12 * 1024 * 1024)   /* 64 MB memory mode */
#define HOST_LINEAR_BIG (32 * 1024 * 1024)   /* 124 MB */
#define HOST_ZOOM 1                        /* the map can be zoomed (rgss/zoom.c) */
float host_zoom_factor(int zoom);          /* how many times bigger a zoom setting (controls.h) makes it */
#define HOST_RGSS 1                        /* controls.c also works out RGSS3's own keys */
#define host_font vlgothic_bin             /* for the panels' text */

/* 3DS buttons down this frame (hidKeysHeld bits). */
static inline u32 host_keys(void) { return hidKeysHeld(); }

/* Whether the bottom screen is touched, and where. */
static inline bool host_touch(int* x, int* y)
{
	if (!(hidKeysHeld() & KEY_TOUCH)) return false;
	touchPosition t;
	hidTouchRead(&t);
	*x = t.px;
	*y = t.py;
	return true;
}

/* A panel opens (it then scans the buttons itself) or closes. */
static inline void host_pause(bool on) { if (on) worker_wait(); /* aptMainLoop may hand the GPU to the HOME Menu */ }

/* The loading screen is over. */
void host_loading_done(void);
