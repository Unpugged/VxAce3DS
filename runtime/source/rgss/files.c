#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "rgss/files.h"

char rgss_game_root[256] = "romfs:";

void rgss_set_game_root(const char* root)
{
	size_t n = (size_t)snprintf(rgss_game_root, sizeof(rgss_game_root), "%s", root);
	while (n > 0 && rgss_game_root[n - 1] == '/') rgss_game_root[--n] = 0;
}

const char* const rgss_image_exts[] = { ".png", ".jpg", ".jpeg", ".bmp", NULL };

void rgss_path_fix_case(char* path)
{
	if (strncmp(path, "romfs:", 6) != 0) return;
	for (char* p = path + 6; *p; p++)
		if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
}

static bool is_file(char* path)
{
	rgss_path_fix_case(path);
	return rgss_path_kind(path) == RGSS_PATH_FILE;
}

bool rgss_find_file(const char* name, const char* const* exts, char* out, size_t size)
{
	char rel[512];
	size_t n = 0;
	const char* p = name;
	if (strncmp(p, "./", 2) == 0 || strncmp(p, ".\\", 2) == 0) p += 2;
	for (; *p && n < sizeof(rel) - 1; p++) rel[n++] = *p == '\\' ? '/' : *p;
	rel[n] = 0;

	/* Already an absolute device path (sdmc:/...)? */
	char prefix[260] = "";
	if (!strchr(rel, ':')) snprintf(prefix, sizeof(prefix), "%s/", rgss_game_root);

	/* The game's own files. Looking only where the path's first folder exists there keeps this to one
	 * cached check for nearly every picture and sound (SD card lookups are slow). */
	const char* slash = strchr(rel, '/');
	if (!strchr(rel, ':') && slash &&
	    (size_t)snprintf(out, size, "%s/%.*s", rgss_save_dir(), (int)(slash - rel), rel) < size &&
	    rgss_path_kind(out) == RGSS_PATH_DIR)
	{
		if ((size_t)snprintf(out, size, "%s/%s", rgss_save_dir(), rel) < size && is_file(out)) return true;
		for (int i = 0; exts && exts[i]; i++)
			if ((size_t)snprintf(out, size, "%s/%s%s", rgss_save_dir(), rel, exts[i]) < size && is_file(out)) return true;
	}

	if ((size_t)snprintf(out, size, "%s%s", prefix, rel) < size && is_file(out)) return true;
	for (int i = 0; exts && exts[i]; i++)
		if ((size_t)snprintf(out, size, "%s%s%s", prefix, rel, exts[i]) < size && is_file(out)) return true;
	return false;
}
