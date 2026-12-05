#include "log.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>

static FILE* log_file;
static u64 log_start, last_flush;
static bool at_line_start = true;

/* stderr goes to the log too: mruby's compiler prints its diagnostics there. */
static ssize_t stderr_write(struct _reent* r, void* fd, const char* ptr, size_t len)
{
	(void)r; (void)fd;
	log_printf("%.*s", (int)len, ptr);
	return len;
}

static const devoptab_t stderr_dev = { .name = "stderr", .write_r = stderr_write };

bool log_init(void)
{
	devoptab_list[STD_ERR] = &stderr_dev;
	setvbuf(stderr, NULL, _IONBF, 0);
	mkdir("sdmc:/rpgcia", 0777);
	mkdir("sdmc:/rpgcia/vxace3ds", 0777);
	log_file = fopen("sdmc:/rpgcia/vxace3ds/log.txt", "w");
	log_start = last_flush = osGetTime();
	return log_file != NULL;
}

void log_exit(void)
{
	if (log_file) fclose(log_file);
	log_file = NULL;
}

void log_flush(void)
{
	if (log_file) fflush(log_file);
	last_flush = osGetTime();
}

/* Each line in log.txt starts with the seconds since launch, to show where loading spends time.
 * The file is flushed at most four times a second (a flush per line is slow on SD); fatal
 * paths call log_flush before exiting. */
void log_printf(const char* fmt, ...)
{
	char buf[1024];
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, args);
	va_end(args);
	if (n < 0) return;
	if (n >= (int)sizeof buf) n = sizeof buf - 1;   /* longer messages are cut short */
	fputs(buf, stdout);

	if (!log_file) return;
	u64 now = osGetTime();
	for (const char* line = buf; *line;)
	{
		if (at_line_start)
		{
			u64 ms = now - log_start;
			fprintf(log_file, "[%4llu.%03llu] ", ms / 1000, ms % 1000);
		}
		const char* nl = strchr(line, '\n');
		size_t len = nl ? (size_t)(nl - line + 1) : strlen(line);
		fwrite(line, 1, len, log_file);
		at_line_start = nl != NULL;
		line += len;
	}
	if (now - last_flush >= 250) log_flush();
}
