#pragma once
#include <stdbool.h>

/* Log to the bottom-screen console (when shown) and to sdmc:/rpgcia/vxace3ds/log.txt. */
/* Returns false if log.txt couldn't be opened (the console still works). */
bool log_init(void);
void log_exit(void);
void log_flush(void);
void log_printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
