/*
 * Movie: frames of a VXM file, the format RpgCiaBuilder converts a game's .ogv movies into
 * (the 3DS has no Theora decoder). The movie's sound is a separate .ogg that Audio streams.
 *
 * VXM layout, little-endian:
 *   "VXM1", u32 width, u32 height, u32 fps_num, u32 fps_den, u32 frame_count,
 *   frame_count x (u32 offset from file start, u32 size), then the frames as baseline JPEGs.
 *
 * Ruby side: Movie.open(name) -> Movie or nil; #width #height #fps #frame_count;
 * #decode(bitmap, index) -> true if the frame was drawn into the bitmap's top-left; #dispose.
 * Graphics.play_movie (source/ruby/50_movie.rb) is built on this.
 */
#ifdef HAVE_MRUBY

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "log.h"
#include "rgss/binding.h"
#include "rgss/bitmap.h"
#include "rgss/files.h"

/* Declarations only: the implementation is compiled in bitmap.c. */
#include "stb_image.h"

typedef struct
{
	FILE* f;
	int width, height;
	unsigned fps_num, fps_den, count;
	uint32_t* table;     /* offset, size per frame */
	uint8_t* buf;        /* one compressed frame */
	size_t buf_size;
} Movie;

static void movie_close(Movie* m)
{
	if (m->f) fclose(m->f);
	free(m->table);
	free(m->buf);
	memset(m, 0, sizeof(*m));
}

static void movie_free(mrb_state* mrb, void* p)
{
	(void)mrb;
	if (!p) return;
	movie_close(p);
	free(p);
}

static const mrb_data_type movie_type = { "Movie", movie_free };

static uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool movie_load(Movie* m, const char* path)
{
	m->f = fopen(path, "rb");
	if (!m->f) return false;
	uint8_t h[24];
	if (fread(h, 1, sizeof(h), m->f) != sizeof(h) || memcmp(h, "VXM1", 4) != 0)
	{
		log_printf("%s: not a VXM movie\n", path);
		return false;
	}
	m->width = (int)le32(h + 4);
	m->height = (int)le32(h + 8);
	m->fps_num = le32(h + 12);
	m->fps_den = le32(h + 16);
	m->count = le32(h + 20);
	if (m->width <= 0 || m->height <= 0 || m->width > 1024 || m->height > 1024 ||
	    !m->fps_num || !m->fps_den || !m->count || m->count > 1000000)
	{
		log_printf("%s: bad VXM header\n", path);
		return false;
	}
	m->table = malloc((size_t)m->count * 8);
	if (!m->table || fread(m->table, 8, m->count, m->f) != m->count)
	{
		log_printf("%s: truncated VXM frame table\n", path);
		return false;
	}
	for (unsigned i = 0; i < m->count * 2; i++) m->table[i] = le32((const uint8_t*)&m->table[i]);
	return true;
}

static Movie* movie_get(mrb_state* mrb, mrb_value self)
{
	Movie* m = mrb_data_get_ptr(mrb, self, &movie_type);
	if (!m || !m->f) mrb_raise(mrb, rgss_error_class, "disposed movie");
	return m;
}

/* Movie.open(name): tries name, then name.vxm. nil if there's no such movie. */
static mrb_value mv_open(mrb_state* mrb, mrb_value klass)
{
	const char* name;
	mrb_get_args(mrb, "z", &name);
	static const char* const exts[] = { ".vxm", NULL };
	char path[256];
	/* Games pass "Movies/Intro" or "Movies/Intro.ogv"; the converted file is Intro.vxm. */
	char base[256];
	snprintf(base, sizeof(base), "%s", name);
	char* dot = strrchr(base, '.');
	char* slash = strrchr(base, '/');
	char* bslash = strrchr(base, '\\');
	if (dot && dot > (slash ? slash : base) && dot > (bslash ? bslash : base) && strcasecmp(dot, ".vxm") != 0)
		*dot = '\0';
	if (!rgss_find_file(base, exts, path, sizeof(path))) return mrb_nil_value();

	Movie* m = calloc(1, sizeof(Movie));
	if (!m) mrb_raise(mrb, E_RUNTIME_ERROR, "out of memory");
	if (!movie_load(m, path))
	{
		movie_free(mrb, m);
		return mrb_nil_value();
	}
	struct RData* d = mrb_data_object_alloc(mrb, mrb_class_ptr(klass), m, &movie_type);
	return mrb_obj_value(d);
}

static mrb_value mv_width(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(movie_get(mrb, self)->width); }
static mrb_value mv_height(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(movie_get(mrb, self)->height); }
static mrb_value mv_count(mrb_state* mrb, mrb_value self) { return mrb_fixnum_value(movie_get(mrb, self)->count); }

static mrb_value mv_fps(mrb_state* mrb, mrb_value self)
{
	Movie* m = movie_get(mrb, self);
	return mrb_float_value(mrb, (double)m->fps_num / m->fps_den);
}

/* decode(bitmap, index): false if the frame can't be read or decoded (the bitmap is left alone). */
static mrb_value mv_decode(mrb_state* mrb, mrb_value self)
{
	Movie* m = movie_get(mrb, self);
	mrb_value bmp;
	mrb_int index;
	mrb_get_args(mrb, "oi", &bmp, &index);
	Bitmap* b = bitmap_get(mrb, bmp);
	if (index < 0 || (mrb_int)index >= (mrb_int)m->count) return mrb_false_value();

	uint32_t off = m->table[index * 2], size = m->table[index * 2 + 1];
	if (size == 0 || size > (16u << 20)) return mrb_false_value();
	if (size > m->buf_size)
	{
		uint8_t* nb = realloc(m->buf, size);
		if (!nb) return mrb_false_value();
		m->buf = nb;
		m->buf_size = size;
	}
	if (fseek(m->f, (long)off, SEEK_SET) != 0 || fread(m->buf, 1, size, m->f) != size)
		return mrb_false_value();

	int w, h, n;
	uint8_t* px = stbi_load_from_memory(m->buf, (int)size, &w, &h, &n, 4);
	if (!px)
	{
		bitmap_reclaim(4u << 20);
		px = stbi_load_from_memory(m->buf, (int)size, &w, &h, &n, 4);
	}
	if (!px)
	{
		static bool warned;
		if (!warned) log_printf("Movie frame %d: %s\n", (int)index, stbi_failure_reason());
		warned = true;
		return mrb_false_value();
	}

	int cw = w < b->width ? w : b->width, ch = h < b->height ? h : b->height;
	uint8_t* dst = bitmap_pixels_w(mrb, b);
	for (int y = 0; y < ch; y++)
		memcpy(dst + (size_t)y * b->width * 4, px + (size_t)y * w * 4, (size_t)cw * 4);
	stbi_image_free(px);
	bitmap_mark_dirty(b, 0, 0, cw, ch);
	return mrb_true_value();
}

static mrb_value mv_dispose(mrb_state* mrb, mrb_value self)
{
	Movie* m = mrb_data_get_ptr(mrb, self, &movie_type);
	if (m) movie_close(m);
	return mrb_nil_value();
}

static mrb_value mv_disposed(mrb_state* mrb, mrb_value self)
{
	Movie* m = mrb_data_get_ptr(mrb, self, &movie_type);
	return mrb_bool_value(!m || !m->f);
}

void rgss_init_movie(mrb_state* mrb)
{
	struct RClass* c = mrb_define_class(mrb, "Movie", mrb->object_class);
	MRB_SET_INSTANCE_TT(c, MRB_TT_CDATA);
	mrb_undef_class_method(mrb, c, "new");
	mrb_define_class_method(mrb, c, "open", mv_open, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, c, "width", mv_width, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "height", mv_height, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "fps", mv_fps, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "frame_count", mv_count, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "decode", mv_decode, MRB_ARGS_REQ(2));
	mrb_define_method(mrb, c, "dispose", mv_dispose, MRB_ARGS_NONE());
	mrb_define_method(mrb, c, "disposed?", mv_disposed, MRB_ARGS_NONE());
}

#endif
