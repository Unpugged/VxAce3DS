/*
 * Files for game scripts: File, Dir, load_data/save_data and Zlib. mruby-io isn't in the 3DS
 * build, so this is a small File of our own.
 *
 * Paths: the game sees its own folder. Reads look in the save folder first (so files the game
 * wrote can be read back), then in romfs:/. Writes always go to the save folder, which is what
 * keeps Save01.rvdata2 and friends on the SD card.
 */
#ifdef HAVE_MRUBY

#include <3ds.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mruby.h>
#include <mruby/array.h>
#include <mruby/class.h>
#include <mruby/data.h>
#include <mruby/error.h>
#include <mruby/hash.h>
#include <mruby/string.h>
#include <mruby/variable.h>

#include "log.h"
#include "prof.h"
#include "savepath.h"
#include "rgss/binding.h"
#include "rgss/files.h"

#include "stb_image.h"

static char save_dir[256] = "sdmc:/rpgcia/saves";

const char* rgss_save_dir(void) { return save_dir; }
void rgss_set_save_dir(const char* dir) { snprintf(save_dir, sizeof(save_dir), "%s", dir); }

static struct RClass *io_error, *eof_error, *enoent_class, *eacces_class;

static bool is_file(const char* p) { return rgss_path_kind(p) == RGSS_PATH_FILE; }
static bool is_dir(const char* p) { return rgss_path_kind(p) == RGSS_PATH_DIR; }

static bool device_path(const char* p) { return strchr(p, ':') != NULL; }

/* Game-relative path with forward slashes and no leading "./". In a pattern, a backslash before a special character
 * stays: it makes that character an ordinary one. */
static size_t clean_glob(const char* in, char* out, size_t size, bool pattern)
{
	size_t n = 0;
	if (strncmp(in, "./", 2) == 0 || strncmp(in, ".\\", 2) == 0) in += 2;
	for (; *in && n + 1 < size; in++) out[n++] = *in == '\\' && !(pattern && in[1] && strchr("*?[]{}\\", in[1])) ? '/' : *in;
	out[n] = 0;
	return n;
}

/* Same, minus trailing slashes: "dir/" means "dir", and the SD card's stat says a path ending in
 * '/' doesn't exist. (Glob patterns keep theirs: one ending in a slash matches only folders.) */
static void clean_rel(const char* in, char* out, size_t size)
{
	size_t n = clean_glob(in, out, size, false);
	while (n > 1 && out[n - 1] == '/') out[--n] = 0;
}

/* Where to read `path` from; false (with out set to the romfs guess) if it doesn't exist. */
static bool resolve_read(const char* path, char* out, size_t size, bool want_dir)
{
	char rel[512];
	clean_rel(path, rel, sizeof(rel));
	if (device_path(rel))
	{
		snprintf(out, size, "%s", rel);
		rgss_path_fix_case(out);
		return want_dir ? is_dir(out) : is_file(out);
	}
	snprintf(out, size, "%s/%s", save_dir, rel);
	if (want_dir ? is_dir(out) : is_file(out)) return true;
	snprintf(out, size, "%s/%s", rgss_game_root, rel);
	rgss_path_fix_case(out);
	return want_dir ? is_dir(out) : is_file(out);
}

/* Where resolve_write would put path, without creating anything. */
static void write_path(const char* path, char* out, size_t size)
{
	char rel[512];
	clean_rel(path, rel, sizeof(rel));
	if (device_path(rel)) snprintf(out, size, "%s", rel);
	else snprintf(out, size, "%s/%s", save_dir, rel);
}

static void resolve_write(mrb_state* mrb, const char* path, char* out, size_t size)
{
	char rel[512];
	clean_rel(path, rel, sizeof(rel));
	if (strncmp(rel, "romfs:", 6) == 0) mrb_raisef(mrb, eacces_class, "Permission denied - %s", path);
	if (device_path(rel)) snprintf(out, size, "%s", rel);
	else snprintf(out, size, "%s/%s", save_dir, rel);
	rgss_path_invalidate(out);
	/* Create the parent folders. */
	char* slash = strrchr(out, '/');
	if (slash && slash > out + 6)
	{
		*slash = 0;
		savepath_make_dirs(out);
		*slash = '/';
	}
}

static void raise_errno(mrb_state* mrb, const char* path)
{
	if (errno == ENOENT) mrb_raisef(mrb, enoent_class, "No such file or directory - %s", path);
	if (errno == EACCES) mrb_raisef(mrb, eacces_class, "Permission denied - %s", path);
	mrb_raisef(mrb, io_error, "%s - %s", strerror(errno), path);
}

/* Reads want bytes from f (at offset start) into dst, in pieces, through a small static buffer.
 * Under memory pressure a big read straight into a heap buffer came back with 0 bytes
 * (Map087: "marshal data too short"). The FS service always reads into this one fixed
 * buffer instead, and we copy each piece out. Retries a piece that comes back empty. */
static char read_bounce[64 * 1024] __attribute__((aligned(64)));

static size_t read_chunked(FILE* f, long start, char* dst, size_t want, const char* path)
{
	size_t got = 0;
	int tries = 0;
	while (got < want)
	{
		size_t piece = want - got;
		if (piece > sizeof(read_bounce)) piece = sizeof(read_bounce);
		size_t r = fread(read_bounce, 1, piece, f);
		if (r > 0)
		{
			memcpy(dst + got, read_bounce, r);
			got += r;
			tries = 0;
			continue;
		}
		log_printf("read piece empty: %s at %u of %u (eof %d err %d errno %d try %d)\n", path,
			(unsigned)got, (unsigned)want, feof(f), ferror(f), errno, tries);
		if (++tries > 3) break;
		clearerr(f);
		if (fseek(f, start + (long)got, SEEK_SET) != 0) break;
	}
	return got;
}

static void append_release(const char* real);

/* Reads a whole file into a Ruby string, or nil if it can't be opened. */
mrb_value rgss_read_file(mrb_state* mrb, const char* path)
{
	append_release(path);
	FILE* f = fopen(path, "rb");
	if (!f) return mrb_nil_value();
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	mrb_value s = mrb_str_new(mrb, NULL, n > 0 ? n : 0);
	size_t got = n > 0 ? read_chunked(f, 0, RSTRING_PTR(s), (size_t)n, path) : 0;
	if (n > 0 && got < (size_t)n)
		log_printf("read_file short: %s got %u of %ld (buf %p)\n", path, (unsigned)got, n,
			(void*)RSTRING_PTR(s));
	fclose(f);
	RSTR_SET_LEN(mrb_str_ptr(s), got);
	return s;
}

/* ================================================================ File */

typedef struct
{
	FILE* fp;
	bool readable, writable;
	int append;          /* 1 + its slot in appends[] when fp is shared from there, else 0 */
} RFile;

/* ---------------------------------------------------------------- files kept open for appending
 *
 * Some scripts log with File.open(path, "a") { ... } every frame, often after File.exist? and File.size.
 * Each of those is several SD card operations, which on a real 3DS take milliseconds to a second each
 * (more in a big folder). So a file opened for appending stays open: the next File.open(path, "a") gets
 * the same stream, File.exist?/size are answered from here, and the data goes to the card at most every
 * 2 seconds and when the game ends. Before the path is read, written another way, renamed or deleted,
 * the stream is closed, so everything else sees the file as it would be. */
#define APPEND_MAX 8
#define APPEND_FLUSH_MS 2000
typedef struct
{
	char real[400];
	FILE* fp;
	long size;       /* bytes in the file, written or not */
	int users;       /* File objects using fp now */
	u64 used, flushed;
} AppendFile;
static AppendFile appends[APPEND_MAX];

static int append_find(const char* real)
{
	for (int i = 0; i < APPEND_MAX; i++)
		if (appends[i].fp && strcmp(appends[i].real, real) == 0) return i;
	return -1;
}

static void append_close_slot(int i)
{
	if (!appends[i].fp) return;
	fclose(appends[i].fp);
	appends[i].fp = NULL;
	appends[i].users = 0;
}

/* Closes the kept stream of real, if there is one (its users get a closed stream). */
static void append_release(const char* real)
{
	int i = append_find(real);
	if (i >= 0) append_close_slot(i);
}

static void append_close_all(void)
{
	for (int i = 0; i < APPEND_MAX; i++) append_close_slot(i);
}

/* The kept append stream for a game path, or -1. */
static int append_for_path(const char* path)
{
	bool any = false;
	for (int i = 0; i < APPEND_MAX; i++) if (appends[i].fp) any = true;
	if (!any) return -1;
	char real[800];
	write_path(path, real, sizeof(real));
	return append_find(real);
}


static void file_free(mrb_state* mrb, void* p)
{
	RFile* f = p;
	if (f && f->fp)
	{
		if (f->append) { AppendFile* a = &appends[f->append - 1]; if (a->fp == f->fp) { a->size = ftell(f->fp); a->users--; } }
		else fclose(f->fp);
	}
	free(f);
}

static const mrb_data_type file_type = { "File", file_free };

static RFile* file_get(mrb_state* mrb, mrb_value self)
{
	RFile* f = DATA_GET_PTR(mrb, self, &file_type, RFile);
	if (!f || !f->fp) mrb_raise(mrb, io_error, "closed stream");
	return f;
}

static mrb_value file_init(mrb_state* mrb, mrb_value self)
{
	const char *path, *mode = "r";
	mrb_get_args(mrb, "z|z", &path, &mode);

	char real[800];
	char m[8];
	size_t mi = 0;
	for (const char* p = mode; *p && mi < sizeof(m) - 2; p++)
		if (*p != 'b' && *p != 't' && *p != ':') m[mi++] = *p;
		else if (*p == ':') break;   /* "r:utf-8" */
	m[mi++] = 'b';
	m[mi] = 0;

	bool write = strchr(m, 'w') || strchr(m, 'a');
	bool plus = strchr(m, '+') != NULL;
	bool append_only = strcmp(m, "ab") == 0;
	if (append_only)
	{
		int i = append_for_path(path);
		if (i >= 0)
		{
			AppendFile* a = &appends[i];
			u64 now = osGetTime();
			if (now - a->flushed >= APPEND_FLUSH_MS) { fflush(a->fp); a->flushed = now; }
			a->used = now;
			a->users++;
			RFile* f = mrb_calloc(mrb, 1, sizeof(RFile));
			f->fp = a->fp;
			f->writable = true;
			f->append = i + 1;
			mrb_data_init(self, f, &file_type);
			mrb_iv_set(mrb, self, mrb_intern_lit(mrb, "@path"), mrb_str_new_cstr(mrb, path));
			return self;
		}
	}
	if (write) resolve_write(mrb, path, real, sizeof(real));
	else if (!resolve_read(path, real, sizeof(real), false))
	{
		errno = ENOENT;
		raise_errno(mrb, path);
	}
	else if (plus && strncmp(real, "romfs:", 6) == 0)
		mrb_raisef(mrb, eacces_class, "Permission denied - %s", path);

	append_release(real);   /* any other access sees what was appended */
	RFile* f = mrb_calloc(mrb, 1, sizeof(RFile)); /* before fopen, so a raise leaks no FILE */
	FILE* fp = fopen(real, m);
	if (!fp) { free(f); raise_errno(mrb, path); }
	f->fp = fp;
	f->readable = !write || plus;
	f->writable = write || plus;
	if (append_only && strlen(real) < sizeof(appends[0].real))
	{
		/* keep it open for the next time: a free slot, else the one used longest ago with no users */
		int slot = -1;
		for (int i = 0; i < APPEND_MAX && slot < 0; i++) if (!appends[i].fp) slot = i;
		for (int i = 0; i < APPEND_MAX && slot < 0; i++)
			if (!appends[i].users && (slot < 0 || appends[i].used < appends[slot].used)) slot = i;
		if (slot >= 0)
		{
			append_close_slot(slot);
			AppendFile* a = &appends[slot];
			snprintf(a->real, sizeof(a->real), "%s", real);
			a->fp = fp;
			a->users = 1;
			a->used = a->flushed = osGetTime();
			f->append = slot + 1;
			static bool registered;
			if (!registered) { atexit(append_close_all); registered = true; }
		}
	}
	mrb_data_init(self, f, &file_type);
	mrb_iv_set(mrb, self, mrb_intern_lit(mrb, "@path"), mrb_str_new_cstr(mrb, path));
	return self;
}

static mrb_value file_close(mrb_state* mrb, mrb_value self)
{
	RFile* f = DATA_PTR(self);
	if (f && f->fp)
	{
		if (f->append)
		{
			AppendFile* a = &appends[f->append - 1];
			if (a->fp == f->fp) { a->size = ftell(f->fp); a->users--; }   /* stays open */
		}
		else fclose(f->fp);
		f->fp = NULL;
	}
	return mrb_nil_value();
}

static mrb_value file_closed(mrb_state* mrb, mrb_value self)
{
	RFile* f = DATA_PTR(self);
	return mrb_bool_value(!f || !f->fp);
}

/* Path of the last File#read with no length; json.c names it when a decode comes back nil. */
static char last_read_path[256];
const char* rgss_last_read_path(void) { return last_read_path; }

/* read(length = nil): everything left (possibly ""), or up to length bytes (nil at EOF). */
static mrb_value file_read(mrb_state* mrb, mrb_value self)
{
	mrb_value len = mrb_nil_value();
	mrb_get_args(mrb, "|o", &len);
	RFile* f = file_get(mrb, self);
	if (!f->readable) mrb_raise(mrb, io_error, "not opened for reading");
	uint64_t pt = prof_enter();

	if (!mrb_nil_p(len))
	{
		mrb_int n = (mrb_int)rgss_num(mrb, len);
		if (n < 0) mrb_raise(mrb, E_ARGUMENT_ERROR, "negative length");
		mrb_value s = mrb_str_new(mrb, NULL, n);
		size_t got = fread(RSTRING_PTR(s), 1, (size_t)n, f->fp);
		prof_leave(PROF_FILE_READ, pt, NULL);
		if (got == 0 && n > 0) return mrb_nil_value();
		RSTR_SET_LEN(mrb_str_ptr(s), got);
		return s;
	}
	errno = 0;
	long pos = ftell(f->fp);
	if (pos < 0)
	{
		/* Seen in Azahar on files that had just been opened: libctru keeps a 64-bit position in a
		 * 4-byte-aligned record, and when those 8 bytes straddled a page only half was stored.
		 * Open the file again while this one still holds its record, so the new one lands elsewhere. */
		__handle* h = __get_handle(fileno(f->fp));
		mrb_value name = mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@path"));
		char real[800];
		FILE* again = NULL;
		log_printf("File#read: bad position %ld (errno %d, record %p) in %s; reopening\n", pos, errno, h ? h->fileStruct : NULL,
			mrb_string_p(name) ? mrb_string_cstr(mrb, name) : "?");
		if (!f->writable && mrb_string_p(name) && resolve_read(mrb_string_cstr(mrb, name), real, sizeof(real), false))
			again = fopen(real, "rb");
		if (again)
		{
			fclose(f->fp);
			f->fp = again;
			pos = ftell(again);
		}
	}
	int e1 = fseek(f->fp, 0, SEEK_END);
	long end = ftell(f->fp);
	int e2 = fseek(f->fp, pos, SEEK_SET);
	mrb_value s = mrb_str_new(mrb, NULL, end > pos ? end - pos : 0);
	size_t want = end > pos ? (size_t)(end - pos) : 0;
	mrb_value pv = mrb_iv_get(mrb, self, mrb_intern_lit(mrb, "@path"));
	snprintf(last_read_path, sizeof(last_read_path), "%.*s", mrb_string_p(pv) ? (int)RSTRING_LEN(pv) : 1,
		mrb_string_p(pv) ? RSTRING_PTR(pv) : "?");
	/* A short read cuts the text off (JSON.decode then gives nil); read_chunked logs and retries. */
	size_t got = want ? read_chunked(f->fp, pos, RSTRING_PTR(s), want, last_read_path) : 0;
	if (got < want)
		log_printf("File#read short: %s got %u of %u\n", last_read_path, (unsigned)got, (unsigned)want);
	RSTR_SET_LEN(mrb_str_ptr(s), got);
	prof_leave(PROF_FILE_READ, pt, NULL);

	/* Diagnostic: a failed seek or a short read used to come back as a silent "" or a cut-off string. */
	if (pos < 0 || end < 0 || e1 || e2 || (long)got != (end > pos ? end - pos : 0) || got == 0)
		log_printf("File#read problem: %s pos=%ld end=%ld seek=%d/%d got=%u errno=%d ferror=%d feof=%d\n",
			last_read_path, pos, end, e1, e2, (unsigned)got, errno, ferror(f->fp), feof(f->fp));
	return s;
}

static mrb_value file_gets(mrb_state* mrb, mrb_value self)
{
	RFile* f = file_get(mrb, self);
	mrb_value s = mrb_str_new(mrb, NULL, 0);
	char buf[256];
	while (fgets(buf, sizeof(buf), f->fp))
	{
		mrb_str_cat_cstr(mrb, s, buf);
		if (strchr(buf, '\n')) break;
	}
	return RSTRING_LEN(s) ? s : mrb_nil_value();
}

static mrb_value file_write(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	RFile* f = file_get(mrb, self);
	if (!f->writable) mrb_raise(mrb, io_error, "not opened for writing");
	mrb_int total = 0;
	uint64_t t0 = svcGetSystemTick();
	for (mrb_int i = 0; i < argc; i++)
	{
		mrb_value s = mrb_obj_as_string(mrb, argv[i]);
		if (fwrite(RSTRING_PTR(s), 1, RSTRING_LEN(s), f->fp) != (size_t)RSTRING_LEN(s))
			mrb_raise(mrb, io_error, "write failed (SD card full?)");
		total += RSTRING_LEN(s);
	}
	unsigned ms = (unsigned)((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000));
	if (ms >= 500) log_printf("File#write: %u KB took %u ms\n", (unsigned)(total / 1024), ms);
	return mrb_int_value(mrb, total);
}

static mrb_value file_pos(mrb_state* mrb, mrb_value self) { return mrb_int_value(mrb, ftell(file_get(mrb, self)->fp)); }

static mrb_value file_set_pos(mrb_state* mrb, mrb_value self)
{
	mrb_int pos;
	mrb_get_args(mrb, "i", &pos);
	fseek(file_get(mrb, self)->fp, (long)pos, SEEK_SET);
	return mrb_int_value(mrb, pos);
}

static mrb_value file_seek(mrb_state* mrb, mrb_value self)
{
	mrb_int off, whence = 0;
	mrb_get_args(mrb, "i|i", &off, &whence);
	fseek(file_get(mrb, self)->fp, (long)off, whence == 1 ? SEEK_CUR : whence == 2 ? SEEK_END : SEEK_SET);
	return mrb_fixnum_value(0);
}

static mrb_value file_eof(mrb_state* mrb, mrb_value self)
{
	FILE* fp = file_get(mrb, self)->fp;
	int c = fgetc(fp);
	if (c == EOF) return mrb_true_value();
	ungetc(c, fp);
	return mrb_false_value();
}

static mrb_value file_size(mrb_state* mrb, mrb_value self)
{
	FILE* fp = file_get(mrb, self)->fp;
	long pos = ftell(fp);
	fseek(fp, 0, SEEK_END);
	long end = ftell(fp);
	fseek(fp, pos, SEEK_SET);
	return mrb_int_value(mrb, end);
}

static mrb_value file_flush(mrb_state* mrb, mrb_value self) { fflush(file_get(mrb, self)->fp); return self; }
static mrb_value file_self(mrb_state* mrb, mrb_value self) { return self; }

/* ---------------------------------------------------------------- File class methods */

static mrb_value f_exist(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	if (append_for_path(path) >= 0) return mrb_true_value();
	char real[800];
	uint64_t pt = prof_enter();
	bool r = resolve_read(path, real, sizeof(real), false) || resolve_read(path, real, sizeof(real), true);
	prof_leave(PROF_FILE_STAT, pt, path);
	return mrb_bool_value(r);
}

static mrb_value f_file_p(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	if (append_for_path(path) >= 0) return mrb_true_value();
	char real[800];
	uint64_t pt = prof_enter();
	bool r = resolve_read(path, real, sizeof(real), false);
	prof_leave(PROF_FILE_STAT, pt, path);
	return mrb_bool_value(r);
}

static mrb_value f_directory_p(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	char real[800];
	uint64_t pt = prof_enter();
	bool r = resolve_read(path, real, sizeof(real), true);
	prof_leave(PROF_FILE_STAT, pt, path);
	return mrb_bool_value(r);
}

static mrb_value f_size(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	int a = append_for_path(path);
	if (a >= 0) return mrb_int_value(mrb, (mrb_int)(appends[a].users ? ftell(appends[a].fp) : appends[a].size));
	char real[800];
	struct stat st;
	if (!resolve_read(path, real, sizeof(real), false) || stat(real, &st) != 0) { errno = ENOENT; raise_errno(mrb, path); }
	return mrb_int_value(mrb, (mrb_int)st.st_size);
}

static mrb_value f_mtime(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	char real[800];
	struct stat st;
	write_path(path, real, sizeof(real));
	append_release(real);
	if (!resolve_read(path, real, sizeof(real), false) || stat(real, &st) != 0) { errno = ENOENT; raise_errno(mrb, path); }
	/* libctru's stat() leaves timestamps at 0 on the SD card; ask the archive instead.
	 * (VX Ace picks the newest save by mtime.) */
	u64 t = 0;
	/* RomFS has no dates: libctru gives the time the game was started. Saves packed with the game would
	 * then always look newer than the ones made since, so call them older than any file on the SD card. */
	if (strncmp(real, "romfs:", 6) == 0) st.st_mtime = 946684799;   /* 1999-12-31 23:59:59 */
	if (st.st_mtime == 0 && R_SUCCEEDED(archive_getmtime(real, &t)))
	{
		if (t > 100000000000ull) t /= 1000;   /* milliseconds on some systems */
		st.st_mtime = (time_t)t;
	}
	return mrb_funcall(mrb, mrb_obj_value(mrb_class_get(mrb, "Time")), "at", 1, mrb_float_value(mrb, (double)st.st_mtime));
}

/* Only files in the save folder can be deleted or renamed. */
static mrb_value f_delete(mrb_state* mrb, mrb_value self)
{
	const mrb_value* argv;
	mrb_int argc;
	mrb_get_args(mrb, "*", &argv, &argc);
	for (mrb_int i = 0; i < argc; i++)
	{
		const char* path = mrb_string_cstr(mrb, argv[i]);
		char rel[512], real[800];
		clean_rel(path, rel, sizeof(rel));
		if (device_path(rel)) snprintf(real, sizeof(real), "%s", rel);
		else snprintf(real, sizeof(real), "%s/%s", save_dir, rel);
		append_release(real);
		rgss_path_invalidate(real);
		if (strncmp(real, "romfs:", 6) == 0 || remove(real) != 0) raise_errno(mrb, path);
	}
	return mrb_int_value(mrb, argc);
}

static mrb_value f_rename(mrb_state* mrb, mrb_value self)
{
	const char *from, *to;
	mrb_get_args(mrb, "zz", &from, &to);
	char a[800], b[800];
	write_path(from, a, sizeof(a));
	append_release(a);
	write_path(to, b, sizeof(b));
	append_release(b);
	if (!resolve_read(from, a, sizeof(a), false)) { errno = ENOENT; raise_errno(mrb, from); }
	resolve_write(mrb, to, b, sizeof(b));
	rgss_path_invalidate(a);
	if (rename(a, b) != 0) raise_errno(mrb, from);
	return mrb_fixnum_value(0);
}

/* ================================================================ Dir */

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c | 0x20 : c; }

/* Glob match for one path component: *, ?, [abc], [a-z], [^a] and \ before a character that is meant literally.
 * Case-insensitive like Windows. */
static bool glob_match(const char* pat, const char* s)
{
	for (; *pat; pat++, s++)
	{
		if (*pat == '*')
		{
			while (pat[1] == '*') pat++;
			if (!pat[1]) return true;
			for (; *s; s++)
				if (glob_match(pat + 1, s)) return true;
			return false;
		}
		if (!*s) return false;
		if (*pat == '?') continue;
		const char* end = *pat == '[' && pat[1] ? strchr(pat + 2, ']') : NULL;
		if (end)
		{
			bool no = pat[1] == '^' || pat[1] == '!', in = false;
			char c = lower(*s);
			for (const char* p = pat + 1 + no; p < end; p++)
			{
				if (*p == '\\' && p + 1 < end) p++;
				char from = lower(*p), to = from;
				if (p[1] == '-' && p + 2 < end) { to = lower(p[2]); p += 2; }
				if (c >= from && c <= to) in = true;
			}
			if (in == no) return false;
			pat = end;
			continue;
		}
		if (*pat == '\\' && pat[1]) pat++;
		if (lower(*pat) != lower(*s)) return false;
	}
	return !*s;
}

/* Adds names in `dir` (a real folder) matching `pat` to `out`, prefixed with `prefix`. */
static void glob_dir(mrb_state* mrb, const char* dir, const char* prefix, const char* pat, mrb_value out, mrb_value seen)
{
	DIR* d = opendir(dir);
	if (!d) return;
	struct dirent* e;
	while ((e = readdir(d)))
	{
		if (e->d_name[0] == '.' && pat[0] != '.') continue;
		if (!glob_match(pat, e->d_name)) continue;
		mrb_value name = mrb_format(mrb, "%s%s", prefix, e->d_name);
		if (mrb_test(mrb_funcall(mrb, seen, "key?", 1, name))) continue;
		mrb_funcall(mrb, seen, "[]=", 2, name, mrb_true_value());
		mrb_ary_push(mrb, out, name);
	}
	closedir(d);
}

/* Matches pattern components `pat` (a '/'-separated tail) under the real folder `real`; matched
 * names are reported as `prefix` + the path below `real`. Wildcards may be in any component, and
 * a "**" component matches zero or more folders, as in Ruby. */
static void glob_walk(mrb_state* mrb, const char* real, const char* prefix, const char* pat, mrb_value out, mrb_value seen, int depth)
{
	if (depth > 16) return;
	const char* slash = strchr(pat, '/');
	if (!slash) { glob_dir(mrb, real, prefix, pat, out, seen); return; }

	char comp[256];
	snprintf(comp, sizeof(comp), "%.*s", (int)(slash - pat), pat);
	const char* rest = slash + 1;
	char sub_real[800], sub_prefix[512];

	if (!comp[0]) { glob_walk(mrb, real, prefix, rest, out, seen, depth); return; }   /* "a//b" */
	bool globstar = strcmp(comp, "**") == 0;
	if (globstar) glob_walk(mrb, real, prefix, rest, out, seen, depth + 1);   /* zero folders */

	if (!globstar && !strpbrk(comp, "*?["))
	{
		snprintf(sub_real, sizeof(sub_real), "%s/%s", real, comp);
		rgss_path_fix_case(sub_real);
		snprintf(sub_prefix, sizeof(sub_prefix), "%s%s/", prefix, comp);
		glob_walk(mrb, sub_real, sub_prefix, rest, out, seen, depth + 1);
		return;
	}

	DIR* d = opendir(real);
	if (!d) return;
	struct dirent* e;
	while ((e = readdir(d)))
	{
		if (e->d_name[0] == '.') continue;
		if (!globstar && !glob_match(comp, e->d_name)) continue;
		snprintf(sub_real, sizeof(sub_real), "%s/%s", real, e->d_name);
		if (!is_dir(sub_real)) continue;
		snprintf(sub_prefix, sizeof(sub_prefix), "%s%s/", prefix, e->d_name);
		/* "**" stays in the pattern so it can descend further. */
		glob_walk(mrb, sub_real, sub_prefix, globstar ? pat : rest, out, seen, depth + 1);
	}
	closedir(d);
}

/* Dir.glob(pattern), case-insensitive, with *, ?, [] and ** ({} is done in 60_compat.rb). */
static void glob_one(mrb_state* mrb, const char* pattern, mrb_value out, mrb_value seen)
{
	char rel[512];
	clean_glob(pattern, rel, sizeof(rel), true);

	/* Literal leading folders are resolved directly; the walk starts at the first wildcard. */
	char base[512] = "", prefix[512] = "";
	const char* pat = rel;
	const char* wild = strpbrk(rel, "*?[");
	const char* cut = NULL;
	for (const char* p = rel; *p && (!wild || p < wild); p++) if (*p == '/') cut = p;
	if (cut)
	{
		snprintf(base, sizeof(base), "%.*s", (int)(cut - rel), rel);
		snprintf(prefix, sizeof(prefix), "%s/", base);
		pat = cut + 1;
	}

	char real[800];
	if (device_path(rel))
	{
		snprintf(real, sizeof(real), "%s", base);
		rgss_path_fix_case(real);
		glob_walk(mrb, real, prefix, pat, out, seen, 0);
		return;
	}
	snprintf(real, sizeof(real), "%s/%s", save_dir, base);
	glob_walk(mrb, real, prefix, pat, out, seen, 0);
	snprintf(real, sizeof(real), "%s/%s", rgss_game_root, base);
	rgss_path_fix_case(real);
	glob_walk(mrb, real, prefix, pat, out, seen, 0);
}

static mrb_value d_glob(mrb_state* mrb, mrb_value self)
{
	mrb_value pats, blk = mrb_nil_value();
	mrb_int flags = 0;
	mrb_get_args(mrb, "o|i&", &pats, &flags, &blk);
	mrb_value out = mrb_ary_new(mrb), seen = mrb_hash_new(mrb);
	uint64_t pt = prof_enter();
	if (mrb_array_p(pats))
		for (mrb_int i = 0; i < RARRAY_LEN(pats); i++) glob_one(mrb, mrb_string_cstr(mrb, RARRAY_PTR(pats)[i]), out, seen);
	else
		glob_one(mrb, mrb_string_cstr(mrb, pats), out, seen);
	prof_leave(PROF_DIR_SCAN, pt, mrb_array_p(pats) ? "(several patterns)" : mrb_string_cstr(mrb, pats));
	if (mrb_nil_p(blk)) return out;
	for (mrb_int i = 0; i < RARRAY_LEN(out); i++) mrb_yield(mrb, blk, RARRAY_PTR(out)[i]);
	return mrb_nil_value();
}

static mrb_value d_exist(mrb_state* mrb, mrb_value self) { return f_directory_p(mrb, self); }

static mrb_value d_mkdir(mrb_state* mrb, mrb_value self)
{
	const char* path;
	const mrb_value* rest;   /* the permissions argument, ignored; mrb_get_args writes here */
	mrb_int nrest;
	mrb_get_args(mrb, "z|*", &path, &rest, &nrest);
	char real[800];
	resolve_write(mrb, path, real, sizeof(real));
	if (mkdir(real, 0777) != 0) raise_errno(mrb, path);
	return mrb_fixnum_value(0);
}

static mrb_value d_entries(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	char pattern[800];
	snprintf(pattern, sizeof(pattern), "%s/*", path);
	mrb_value out = mrb_ary_new(mrb), seen = mrb_hash_new(mrb);
	mrb_ary_push(mrb, out, mrb_str_new_lit(mrb, "."));
	mrb_ary_push(mrb, out, mrb_str_new_lit(mrb, ".."));
	uint64_t pt = prof_enter();
	glob_one(mrb, pattern, out, seen);
	prof_leave(PROF_DIR_SCAN, pt, path);
	/* glob_one returns "folder/name"; entries wants bare names. The folder isn't spelled as given
	 * ("./Patches" comes back as "Patches/..."), so cut at the last slash, not at strlen(path). */
	for (mrb_int i = 2; i < RARRAY_LEN(out); i++)
	{
		mrb_value s = RARRAY_PTR(out)[i];
		const char* p = RSTRING_PTR(s);
		mrb_int n = RSTRING_LEN(s), cut = 0;
		for (mrb_int k = 0; k < n; k++) if (p[k] == '/') cut = k + 1;
		mrb_ary_set(mrb, out, i, mrb_str_substr(mrb, s, cut, n - cut));
	}
	return out;
}

/* ================================================================ load_data / save_data */

/* Data files bigger than this keep their common event lists on disk until they're used. */
#define LAZY_LOAD_SIZE (4 * 1024 * 1024)

static mrb_value lazy_load_body(mrb_state* mrb, void* ud) { return rgss_marshal_load_lazy(mrb, (const char*)ud); }

static mrb_value k_load_data(mrb_state* mrb, mrb_value self)
{
	const char* path;
	mrb_get_args(mrb, "z", &path);
	char real[800];
	if (!resolve_read(path, real, sizeof(real), false)) { errno = ENOENT; raise_errno(mrb, path); }
	u64 t0 = osGetTime();
	uint64_t pt;
	struct stat st;
	if (stat(real, &st) == 0 && st.st_size > LAZY_LOAD_SIZE)
	{
		/* Too big to unpack whole: common event lists are read when used (marshal.c, lazy lists). */
		mrb_bool failed;
		pt = prof_enter();
		mrb_value v = mrb_protect_error(mrb, lazy_load_body, real, &failed);
		prof_leave(PROF_UNMARSHAL, pt, path);
		if (!failed && !mrb_nil_p(v))
		{
			log_printf("load_data %s: %ld bytes, lazy lists, %llu ms\n", path, (long)st.st_size, osGetTime() - t0);
			return v;
		}
		if (failed) log_printf("load_data %s: lazy load failed (%s), loading it whole\n", path,
			RSTRING_PTR(mrb_inspect(mrb, v)));
		mrb->exc = NULL;
	}
	pt = prof_enter();
	mrb_value data = rgss_read_file(mrb, real);
	if (mrb_nil_p(data)) raise_errno(mrb, path);
	prof_leave(PROF_LOAD_READ, pt, path);
	u64 t1 = osGetTime();
	pt = prof_enter();
	mrb_value v = rgss_marshal_load(mrb, data);
	prof_leave(PROF_UNMARSHAL, pt, path);
	u64 t2 = osGetTime();
	if (t2 - t0 >= 300)
		log_printf("load_data %s: read %llu ms, unmarshal %llu ms (%ld bytes)\n", path,
			t1 - t0, t2 - t1, (long)RSTRING_LEN(data));
	return v;
}

static mrb_value k_save_data(mrb_state* mrb, mrb_value self)
{
	mrb_value obj;
	const char* path;
	mrb_get_args(mrb, "oz", &obj, &path);
	mrb_value data = rgss_marshal_dump(mrb, obj);
	char real[800];
	resolve_write(mrb, path, real, sizeof(real));
	FILE* f = fopen(real, "wb");
	if (!f) raise_errno(mrb, path);
	size_t ok = fwrite(RSTRING_PTR(data), 1, RSTRING_LEN(data), f);
	fclose(f);
	if (ok != (size_t)RSTRING_LEN(data)) mrb_raise(mrb, io_error, "write failed (SD card full?)");
	return mrb_nil_value();
}

/* ================================================================ Zlib */

static uint32_t adler32(uint32_t a, const uint8_t* p, size_t n)
{
	uint32_t s1 = a & 0xffff, s2 = a >> 16;
	while (n)
	{
		size_t k = n < 5552 ? n : 5552;
		n -= k;
		while (k--) { s1 += *p++; s2 += s1; }
		s1 %= 65521;
		s2 %= 65521;
	}
	return s2 << 16 | s1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n)
{
	static uint32_t table[256];
	if (!table[1])
		for (uint32_t i = 0; i < 256; i++)
		{
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	crc = ~crc;
	while (n--) crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return ~crc;
}

/* Zlib::Inflate.inflate(str): zlib-wrapped deflate data (Scripts.rvdata2 entries and the like). */
static mrb_value z_inflate(mrb_state* mrb, mrb_value self)
{
	mrb_value s;
	mrb_get_args(mrb, "S", &s);
	int out_len = 0;
	char* out = stbi_zlib_decode_malloc_guesssize_headerflag(RSTRING_PTR(s), (int)RSTRING_LEN(s),
	                                                         (int)RSTRING_LEN(s) * 4 + 64, &out_len, 1);
	if (!out)
	{
		mrb_value zlib = mrb_obj_value(mrb_module_get(mrb, "Zlib"));
		struct RClass* err = mrb_class_get_under(mrb, mrb_class_ptr(zlib), "DataError");
		mrb_raise(mrb, err, "invalid compressed data");
	}
	mrb_value r = mrb_str_new(mrb, out, out_len);
	free(out);
	return r;
}

/* Zlib::Deflate.deflate(str, level): a valid zlib stream of stored (uncompressed) blocks.
 * Only used by a few save scripts; any zlib reader, including PC RGSS, accepts it. */
static mrb_value z_deflate(mrb_state* mrb, mrb_value self)
{
	mrb_value s;
	mrb_int level = -1;
	mrb_get_args(mrb, "S|i", &s, &level);
	const uint8_t* p = (const uint8_t*)RSTRING_PTR(s);
	size_t n = RSTRING_LEN(s);
	size_t blocks = n / 65535 + 1;
	mrb_value out = mrb_str_new(mrb, NULL, 2 + blocks * 5 + n + 4);
	uint8_t* o = (uint8_t*)RSTRING_PTR(out);
	*o++ = 0x78;
	*o++ = 0x01;
	size_t left = n;
	do
	{
		size_t k = left < 65535 ? left : 65535;
		*o++ = left == k ? 1 : 0;
		*o++ = k & 0xff; *o++ = k >> 8;
		*o++ = ~k & 0xff; *o++ = (~k >> 8) & 0xff;
		memcpy(o, p, k);
		o += k; p += k; left -= k;
	} while (left);
	uint32_t a = adler32(1, (const uint8_t*)RSTRING_PTR(s), n);
	*o++ = a >> 24; *o++ = a >> 16; *o++ = a >> 8; *o++ = a;
	RSTR_SET_LEN(mrb_str_ptr(out), o - (uint8_t*)RSTRING_PTR(out));
	return out;
}

/* An unsigned 32-bit value as a (non-negative) Integer; mrb_int is 32-bit signed here. */
static mrb_value u32_value(mrb_state* mrb, uint32_t v)
{
	if (v <= 0x7fffffffu) return mrb_int_value(mrb, (mrb_int)v);
	mrb_value half = mrb_funcall(mrb, mrb_int_value(mrb, (mrb_int)(v >> 1)), "*", 1, mrb_fixnum_value(2));
	return mrb_funcall(mrb, half, "+", 1, mrb_fixnum_value(v & 1));
}

/* Integer argument that may be above 2^31 (a previous crc32 result). */
static uint32_t u32_arg(mrb_state* mrb, mrb_value v)
{
	if (mrb_integer_p(v)) return (uint32_t)mrb_integer(v);
	return (uint32_t)(int64_t)rgss_num(mrb, v);
}

static mrb_value z_crc32(mrb_state* mrb, mrb_value self)
{
	mrb_value s = mrb_nil_value(), start = mrb_fixnum_value(0);
	mrb_get_args(mrb, "|So", &s, &start);
	if (mrb_nil_p(s)) return mrb_fixnum_value(0);
	return u32_value(mrb, crc32_update(u32_arg(mrb, start), (const uint8_t*)RSTRING_PTR(s), RSTRING_LEN(s)));
}

static mrb_value z_adler32(mrb_state* mrb, mrb_value self)
{
	mrb_value s = mrb_nil_value(), start = mrb_fixnum_value(1);
	mrb_get_args(mrb, "|So", &s, &start);
	if (mrb_nil_p(s)) return mrb_fixnum_value(1);
	return u32_value(mrb, adler32(u32_arg(mrb, start), (const uint8_t*)RSTRING_PTR(s), RSTRING_LEN(s)));
}

/* ================================================================ init */

void rgss_init_io(mrb_state* mrb)
{
	struct RClass* std = mrb->eStandardError_class;
	io_error = mrb_class_defined(mrb, "IOError") ? mrb_class_get(mrb, "IOError") : mrb_define_class(mrb, "IOError", std);
	eof_error = mrb_class_defined(mrb, "EOFError") ? mrb_class_get(mrb, "EOFError") : mrb_define_class(mrb, "EOFError", io_error);
	struct RClass* syscall = mrb_class_defined(mrb, "SystemCallError") ? mrb_class_get(mrb, "SystemCallError")
	                                                                  : mrb_define_class(mrb, "SystemCallError", std);
	struct RClass* errno_mod = mrb_define_module(mrb, "Errno");
	enoent_class = mrb_define_class_under(mrb, errno_mod, "ENOENT", syscall);
	eacces_class = mrb_define_class_under(mrb, errno_mod, "EACCES", syscall);

	struct RClass* io = mrb_define_class(mrb, "IO", mrb->object_class);
	struct RClass* c = mrb_define_class(mrb, "File", io);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_define_method(mrb, c, "initialize", file_init, MRB_ARGS_ARG(1, 2));
	mrb_define_method(mrb, c, "close", file_close, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "closed?", file_closed, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "read", file_read, MRB_ARGS_OPT(1));
	mrb_define_method(mrb, c, "gets", file_gets, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "write", file_write, MRB_ARGS_ANY());
	mrb_define_method(mrb, c, "pos", file_pos, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "tell", file_pos, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "pos=", file_set_pos, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "seek", file_seek, MRB_ARGS_ARG(1, 1));
	mrb_define_method(mrb, c, "eof?", file_eof, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "eof", file_eof, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "size", file_size, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "flush", file_flush, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "binmode", file_self, MRB_ARGS_NONE());
	mrb_define_class_method(mrb, c, "exist?", f_exist, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "exists?", f_exist, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "file?", f_file_p, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "directory?", f_directory_p, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "size", f_size, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "mtime", f_mtime, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "delete", f_delete, MRB_ARGS_ANY());
	mrb_define_class_method(mrb, c, "unlink", f_delete, MRB_ARGS_ANY());
	mrb_define_class_method(mrb, c, "rename", f_rename, MRB_ARGS_REQ(2));

	c = mrb_define_class(mrb, "Dir", mrb->object_class);
	mrb_define_class_method(mrb, c, "glob", d_glob, MRB_ARGS_ARG(1, 1) | MRB_ARGS_BLOCK());
	mrb_define_class_method(mrb, c, "[]", d_glob, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "exist?", d_exist, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "exists?", d_exist, MRB_ARGS_REQ(1));
	mrb_define_class_method(mrb, c, "mkdir", d_mkdir, MRB_ARGS_ARG(1, 1));
	mrb_define_class_method(mrb, c, "entries", d_entries, MRB_ARGS_REQ(1));

	mrb_define_method(mrb, mrb->kernel_module, "load_data", k_load_data, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, mrb->kernel_module, "save_data", k_save_data, MRB_ARGS_REQ(2));

	struct RClass* z = mrb_define_module(mrb, "Zlib");
	struct RClass* zerr = mrb_define_class_under(mrb, z, "Error", std);
	mrb_define_class_under(mrb, z, "DataError", zerr);
	mrb_define_class_under(mrb, z, "BufError", zerr);
	struct RClass* inflate = mrb_define_class_under(mrb, z, "Inflate", mrb->object_class);
	mrb_define_class_method(mrb, inflate, "inflate", z_inflate, MRB_ARGS_REQ(1));
	struct RClass* deflate = mrb_define_class_under(mrb, z, "Deflate", mrb->object_class);
	mrb_define_class_method(mrb, deflate, "deflate", z_deflate, MRB_ARGS_ARG(1, 1));
	mrb_define_module_function(mrb, z, "crc32", z_crc32, MRB_ARGS_OPT(2));
	mrb_define_module_function(mrb, z, "adler32", z_adler32, MRB_ARGS_OPT(2));
}

#endif
