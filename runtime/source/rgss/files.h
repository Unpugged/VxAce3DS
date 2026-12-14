#pragma once
#include <stdbool.h>
#include <stddef.h>

/* Image extensions RGSS3 tries when a name has none. */
extern const char* const rgss_image_exts[];

/*
 * Finds a game file the way RGSS does: "Graphics/Titles1/Book" -> romfs:/Graphics/Titles1/Book.png.
 * Backslashes are accepted. `exts` is a NULL-terminated list tried after the exact name.
 * Files the game wrote (save screenshots, for example) come first, as with File and load_data.
 */
bool rgss_find_file(const char* name, const char* const* exts, char* out, size_t size);

/*
 * Folder the game's relative paths resolve to: "romfs:" for a packed CIA, or e.g.
 * "sdmc:/rpgcia/vxace3ds/lona" (GameRoot= in rpgcia.ini) to run a game straight off the SD card while
 * developing. No trailing slash.
 */
extern char rgss_game_root[256];
const char* rgss_save_dir(void);   /* where the game's own writes go (io.c) */
void rgss_set_game_root(const char* root);

/*
 * Cached existence checks (statcache.c): RGSS_PATH_NONE, _FILE or _DIR for a full device path.
 * Each folder is listed once; call rgss_path_invalidate before creating, removing or renaming
 * anything under it.
 */
/*
 * RomFS lookups are case-exact but RPG Maker games (written for Windows) often spell names in a
 * different case than the files. RpgPug therefore stores every name under romfs: in ASCII
 * lowercase, and this lowercases a romfs: path in place to match. Other devices are left alone.
 */
void rgss_path_fix_case(char* path);

enum { RGSS_PATH_NONE = 0, RGSS_PATH_FILE = 1, RGSS_PATH_DIR = 2 };
int rgss_path_kind(const char* path);
void rgss_path_invalidate(const char* path);
