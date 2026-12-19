#pragma once
/* What the bottom-screen code needs from the engine it runs in.
 *
 * controls, ctlpanel, loadscreen, bootpug, screenshot, heap and pagealloc (.c and .h) and data/padart.bin are the same files in
 * VxAce3DS and RpgMV3DS; RpgPug's package-test.sh refuses to package a game if they differ. Only this
 * header (and host.c in RpgMV3DS) is each engine's own. Change a shared file in both. */
#include <3ds.h>
#include <stdbool.h>

#include "rgss/graphics.h"   /* graphics_width, _height, _screen_rect, _reshow, _notice, _wait_idle */
#include "rgss/input.h"
#include "vlgothic_bin.h"
#include "worker.h"

#define HOST_DIR "sdmc:/rpgcia/vxace3ds"   /* loading times, autoinput.txt */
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
