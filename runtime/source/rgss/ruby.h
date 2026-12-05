#pragma once

/*
 * Runs the game's Ruby code under mruby, in this order:
 *   romfs:/main.mrb (bytecode from the converter), else romfs:/main.rb (compiled on the 3DS),
 *   else a built-in self-test script.
 * Returns when the script finishes, raises, or the system asks the app to close.
 * Only available when built with mruby (HAVE_MRUBY).
 */
void ruby_run(void);

/* The game has finished loading (loadscreen.c): put the garbage collector back to its normal pace. */
void ruby_loading_done(void);

/* Folder that game file writes (saves) go to; set before ruby_run. */
void rgss_set_save_dir(const char* dir);
