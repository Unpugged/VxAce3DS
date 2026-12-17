#pragma once
#include <stdint.h>

/* Load-time profiler (see prof.c). Writes profile.txt next to log.txt (see log.h) and a short summary to
 * log.txt; costs nothing measurable while the game runs at speed. */

typedef enum
{
	PROF_LOAD_READ,     /* load_data: reading the file */
	PROF_UNMARSHAL,     /* load_data: Marshal decoding */
	PROF_MARSHAL_LOAD,  /* Marshal.load called by the game */
	PROF_FILE_READ,     /* File#read and friends */
	PROF_DIR_SCAN,      /* Dir.glob, Dir.entries */
	PROF_FILE_STAT,     /* File.exist?, File.file?, File.directory?, Dir.exist? */
	PROF_CAT_COUNT
} prof_cat;

void prof_init(void);
void prof_exit(void);

/* The load screen is over: sample any frame over 40 ms from now on, not just long stalls. */
void prof_loading_done(void);

/* Call once per Graphics.update, when the frame is done. */
void prof_frame(void);
/* The time since the last frame was a pause, not a slow frame. */
void prof_skip(void);

/* Time a C call: t0 = prof_enter(); ...; prof_leave(PROF_x, t0, path_or_NULL). */
uint64_t prof_enter(void);
void prof_leave(prof_cat cat, uint64_t t0, const char* what);
