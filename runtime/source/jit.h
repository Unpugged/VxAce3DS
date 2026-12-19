#pragma once
#include <stdbool.h>

/* Compiles hot Ruby methods and blocks to ARM code (jit.c). */

/* Sets up the memory for generated code and checks that it can be run. Without it, or if the file
 * sdmc:/rpgcia/vxace3ds/nojit exists, everything is interpreted as before. */
struct mrb_state;
void jit_init(struct mrb_state* mrb);
/* Stops or resumes the use of generated code (for tests). */
void jit_enable(bool on);
/* For the log: methods compiled, bytes of code, and of other data about them. */
void jit_stats(unsigned* methods, unsigned* code, unsigned* data);
