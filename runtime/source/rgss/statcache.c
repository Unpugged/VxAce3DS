/* Answers "does this path exist, and is it a file or a folder?" from cached folder listings.
 *
 * Games probe for files a lot (LonaRPG calls File.exists? several times per character part, and
 * each miss costs a stat in the save folder and another in the game folder). A stat on the 3DS SD
 * card is slow, so each folder is read once with readdir and later questions are answered from
 * memory. Writes through io.c call rgss_path_invalidate so new files are seen.
 *
 * sdmc: is FAT and case-insensitive, so names there compare without ASCII case; romfs: is exact
 * (callers lowercase romfs: paths with rgss_path_fix_case, matching how the builder stores them).
 * Paths the cache can't reason about ("a//b", "a/./b", "a/../b", "sdmc:/x") go to stat. */
#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rgss/files.h"

typedef struct
{
	uint32_t hash;   /* 0 = empty slot */
	uint8_t kind;
	char* name;
} Entry;

typedef struct Listing
{
	struct Listing* next;
	uint32_t hash;
	char* path;      /* folded the same way as names */
	uint32_t cap;    /* power of two, or 0 if the folder doesn't exist / is empty */
	Entry* slots;
} Listing;

#define BUCKETS 1024
static Listing* buckets[BUCKETS];

static bool fold_case(const char* path) { return strncmp(path, "romfs:", 6) != 0; }

static uint32_t hash_n(const char* s, size_t n, bool fold)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (fold) c = (unsigned char)tolower(c);
		h = (h ^ c) * 16777619u;
	}
	return h ? h : 1;
}

static bool eq_n(const char* a, const char* b, size_t n, bool fold)
{
	if (!fold) return strncmp(a, b, n) == 0 && a[n] == 0;
	for (size_t i = 0; i < n; i++)
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
	return a[n] == 0;
}

static int stat_kind(const char* path)
{
	struct stat st;
	if (stat(path, &st) != 0) return RGSS_PATH_NONE;
	if (S_ISDIR(st.st_mode)) return RGSS_PATH_DIR;
	if (S_ISREG(st.st_mode)) return RGSS_PATH_FILE;
	return RGSS_PATH_NONE;
}

/* Takes ownership of `name` (a malloc'd string). */
static void add_entry(Listing* l, char* name, int kind, bool fold)
{
	size_t n = strlen(name);
	uint32_t h = hash_n(name, n, fold);
	uint32_t mask = l->cap - 1;
	for (uint32_t i = h & mask;; i = (i + 1) & mask)
	{
		if (!l->slots[i].hash)
		{
			l->slots[i].hash = h;
			l->slots[i].kind = (uint8_t)kind;
			l->slots[i].name = name;
			return;
		}
	}
}

static void free_listing(Listing* l)
{
	for (uint32_t i = 0; i < l->cap; i++) free(l->slots[i].name);
	free(l->slots);
	free(l->path);
	free(l);
}

/* Reads a folder into a new listing. Returns NULL if memory runs out: a partial listing would
 * report files as missing, so the caller falls back to stat() instead. */
static Listing* read_listing(const char* dir, size_t dlen, uint32_t h, bool fold)
{
	Listing* l = calloc(1, sizeof(Listing));
	if (!l) return NULL;
	l->hash = h;
	l->path = strndup(dir, dlen);
	if (!l->path) { free(l); return NULL; }

	bool ok = true;
	char full[1024];
	DIR* d = opendir(l->path);
	if (d)
	{
		/* Collect names first so the table can be sized to a load factor under one half. */
		size_t count = 0, capn = 64;
		char** names = malloc(capn * sizeof(char*));
		uint8_t* kinds = malloc(capn);
		ok = names && kinds;
		struct dirent* e;
		while (ok && (e = readdir(d)))
		{
			if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
			if (count == capn)
			{
				char** nn = realloc(names, capn * 2 * sizeof(char*));
				if (nn) names = nn;
				uint8_t* nk = nn ? realloc(kinds, capn * 2) : NULL;
				if (nk) kinds = nk;
				if (!nn || !nk) { ok = false; break; }
				capn *= 2;
			}
			int kind;
			if (e->d_type == DT_DIR) kind = RGSS_PATH_DIR;
			else if (e->d_type == DT_REG) kind = RGSS_PATH_FILE;
			else
			{
				snprintf(full, sizeof(full), "%s/%s", l->path, e->d_name);
				kind = stat_kind(full);
			}
			if (!kind) continue;
			names[count] = strdup(e->d_name);
			if (!names[count]) { ok = false; break; }
			kinds[count] = (uint8_t)kind;
			count++;
		}
		closedir(d);
		if (ok && count)
		{
			uint32_t cap = 8;
			while (cap < count * 2) cap *= 2;
			l->slots = calloc(cap, sizeof(Entry));
			if (l->slots) l->cap = cap;
			else ok = false;
		}
		for (size_t i = 0; i < count; i++)
		{
			if (ok) add_entry(l, names[i], kinds[i], fold);
			else free(names[i]);
		}
		free(names);
		free(kinds);
	}
	if (!ok)
	{
		free_listing(l);
		return NULL;
	}
	l->next = buckets[h % BUCKETS];
	buckets[h % BUCKETS] = l;
	return l;
}

static Listing* find_listing(const char* dir, size_t dlen, uint32_t h, bool fold)
{
	for (Listing* l = buckets[h % BUCKETS]; l; l = l->next)
		if (l->hash == h && eq_n(l->path, dir, dlen, fold)) return l;
	return NULL;
}

/* Paths with empty, "." or ".." components, or a trailing slash, aren't cached. */
static bool plain_path(const char* p)
{
	const char* colon = strchr(p, ':');
	const char* s = colon ? colon + 1 : p;
	if (*s == '/') s++;
	if (!*s) return false;
	for (;;)
	{
		const char* e = strchr(s, '/');
		size_t n = e ? (size_t)(e - s) : strlen(s);
		if (n == 0) return false;
		if (s[0] == '.' && (n == 1 || (n == 2 && s[1] == '.'))) return false;
		if (!e) return true;
		s = e + 1;
	}
}

int rgss_path_kind(const char* path)
{
	const char* slash = strrchr(path, '/');
	const char* colon = strchr(path, ':');
	/* Needs a parent folder below the device root: "sdmc:/a/b" is cached, "sdmc:/a" isn't. */
	if (!slash || !colon || slash <= colon + 1 || !plain_path(path)) return stat_kind(path);

	bool fold = fold_case(path);
	size_t dlen = (size_t)(slash - path);
	uint32_t dh = hash_n(path, dlen, fold);
	Listing* l = find_listing(path, dlen, dh, fold);
	if (!l) l = read_listing(path, dlen, dh, fold);
	if (!l) return stat_kind(path);
	if (!l->cap) return RGSS_PATH_NONE;

	const char* name = slash + 1;
	size_t n = strlen(name);
	uint32_t h = hash_n(name, n, fold);
	uint32_t mask = l->cap - 1;
	for (uint32_t i = h & mask; l->slots[i].hash; i = (i + 1) & mask)
		if (l->slots[i].hash == h && eq_n(l->slots[i].name, name, n, fold)) return l->slots[i].kind;
	return RGSS_PATH_NONE;
}

static void drop(const char* dir, size_t dlen, bool fold)
{
	uint32_t h = hash_n(dir, dlen, fold);
	for (Listing** pl = &buckets[h % BUCKETS]; *pl; pl = &(*pl)->next)
	{
		Listing* l = *pl;
		if (l->hash == h && eq_n(l->path, dir, dlen, fold))
		{
			*pl = l->next;
			free_listing(l);
			return;
		}
	}
}

/* Something at `path` is about to be created, removed or renamed: forget the listings of the
 * folder it's in and of every folder above (mkdir -p may create those), and its own if it's a folder. */
void rgss_path_invalidate(const char* path)
{
	bool fold = fold_case(path);
	for (const char* s = strchr(path, '/'); s; s = strchr(s + 1, '/')) drop(path, (size_t)(s - path), fold);
	drop(path, strlen(path), fold);
}
