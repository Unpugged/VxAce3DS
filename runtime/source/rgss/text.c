/*
 * Text: Font lookup, Bitmap#draw_text and Bitmap#text_size, rendered with stb_truetype.
 *
 * Fonts come from the game's Fonts folder (scanned once, on first use) and from VL Gothic, the
 * RGSS3 default, which is built into the runtime. A Font's name (a String or an Array of them) is
 * matched against each font's family and full names, then against file names; when nothing
 * matches, or a character is missing from the chosen font, VL Gothic is used.
 */
#ifdef HAVE_MRUBY

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "log.h"
#include "rgss/binding.h"
#include "rgss/bitmap.h"
#include "rgss/files.h"
#include "vlgothic_bin.h"

/* RGSS sizes are a little larger than the font's em; this matches RGSS3's line widths. */
#define EM_PER_SIZE 0.9f
#define GLYPH_CACHE_SLOTS 2048            /* power of two */
#define GLYPH_CACHE_BYTES (2 * 1024 * 1024)
#define PAD 2                             /* room around the text for bold, outline and shadow */

/* ---------------------------------------------------------------- faces */

typedef struct
{
	char path[256];        /* "" for the built-in font */
	int index;             /* face in a .ttc */
	char* names;           /* lowercased family/full names: "a\0b\0\0" */
	char stem[64];         /* lowercased file name without extension */
	bool loaded, failed;
	uint8_t* data;
	stbtt_fontinfo info;
	int ascent, descent;   /* font units */
} Face;

static Face* faces;
static int nfaces;
static bool scanned;

static void lower_ascii(char* s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

/* Appends a UTF-8 encoding of cp to out (room for 4 bytes required). */
static int put_utf8(char* out, unsigned cp)
{
	if (cp < 0x80) { out[0] = (char)cp; return 1; }
	if (cp < 0x800) { out[0] = (char)(0xC0 | cp >> 6); out[1] = (char)(0x80 | (cp & 63)); return 2; }
	if (cp < 0x10000)
	{
		out[0] = (char)(0xE0 | cp >> 12); out[1] = (char)(0x80 | (cp >> 6 & 63)); out[2] = (char)(0x80 | (cp & 63));
		return 3;
	}
	out[0] = (char)(0xF0 | cp >> 18); out[1] = (char)(0x80 | (cp >> 12 & 63));
	out[2] = (char)(0x80 | (cp >> 6 & 63)); out[3] = (char)(0x80 | (cp & 63));
	return 4;
}

/* Family (1), full (4) and typographic family (16) names in every language, lowercased. */
static char* read_names(const uint8_t* data, int offset)
{
	size_t cap = 256, len = 0;
	char* out = malloc(cap);
	if (!out) return NULL;
	uint32_t nm = stbtt__find_table((uint8_t*)data, offset, "name");
	if (nm)
	{
		int count = ttUSHORT(data + nm + 2);
		const uint8_t* strings = data + nm + ttUSHORT(data + nm + 4);
		for (int i = 0; i < count; i++)
		{
			const uint8_t* r = data + nm + 6 + 12 * i;
			int platform = ttUSHORT(r), encoding = ttUSHORT(r + 2), id = ttUSHORT(r + 6);
			int slen = ttUSHORT(r + 8);
			const uint8_t* s = strings + ttUSHORT(r + 10);
			if (id != 1 && id != 4 && id != 16) continue;
			bool utf16 = platform == 0 || (platform == 3 && (encoding == 0 || encoding == 1 || encoding == 10));
			bool roman = platform == 1 && encoding == 0;
			if (!utf16 && !roman) continue;

			char name[256];
			int n = 0;
			for (int k = 0; k < slen && n < (int)sizeof(name) - 5; )
			{
				unsigned cp;
				if (utf16)
				{
					if (k + 1 >= slen) break;
					cp = (unsigned)s[k] << 8 | s[k + 1];
					k += 2;
					if (cp >= 0xD800 && cp < 0xDC00 && k + 1 < slen)
					{
						unsigned lo = (unsigned)s[k] << 8 | s[k + 1];
						k += 2;
						cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
					}
				}
				else cp = s[k++] < 0x80 ? s[k - 1] : '?';
				n += put_utf8(name + n, cp);
			}
			name[n] = 0;
			if (!n) continue;
			lower_ascii(name);

			/* Skip duplicates (the same name is often stored for several platforms). */
			bool dup = false;
			for (size_t p = 0; p < len; p += strlen(out + p) + 1)
				if (!strcmp(out + p, name)) { dup = true; break; }
			if (dup) continue;

			if (len + n + 2 > cap)
			{
				char* grown = realloc(out, cap = (len + n + 2) * 2);
				if (!grown) break;
				out = grown;
			}
			memcpy(out + len, name, n + 1);
			len += n + 1;
		}
	}
	out[len] = 0;
	return out;
}

static Face* add_face(void)
{
	Face* grown = realloc(faces, sizeof(Face) * (nfaces + 1));
	if (!grown) return NULL;
	faces = grown;
	Face* f = &faces[nfaces++];
	memset(f, 0, sizeof(*f));
	return f;
}

static uint8_t* read_whole(const char* path, size_t* size)
{
	FILE* fp = fopen(path, "rb");
	if (!fp) return NULL;
	fseek(fp, 0, SEEK_END);
	long n = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	uint8_t* data = n > 0 ? malloc(n) : NULL;
	if (data && fread(data, 1, n, fp) != (size_t)n) { free(data); data = NULL; }
	fclose(fp);
	if (size) *size = data ? (size_t)n : 0;
	return data;
}

static bool face_load(Face* f)
{
	if (f->loaded) return true;
	if (f->failed) return false;
	if (!f->data) f->data = read_whole(f->path, NULL);
	int off = f->data ? stbtt_GetFontOffsetForIndex(f->data, f->index) : -1;
	if (off < 0 || !stbtt_InitFont(&f->info, f->data, off))
	{
		log_printf("Couldn't load font %s\n", f->path);
		if (f->path[0]) { free(f->data); f->data = NULL; }
		f->failed = true;
		return false;
	}
	int gap;
	stbtt_GetFontVMetrics(&f->info, &f->ascent, &f->descent, &gap);
	f->loaded = true;
	return true;
}

static bool has_ext(const char* name, const char* ext)
{
	size_t n = strlen(name), e = strlen(ext);
	return n > e && !strcasecmp(name + n - e, ext);
}

static void scan_fonts(void)
{
	if (scanned) return;
	scanned = true;

	Face* builtin = add_face();
	builtin->data = (uint8_t*)vlgothic_bin;
	builtin->names = read_names(vlgothic_bin, 0);
	strcpy(builtin->stem, "vl-gothic-regular");
	face_load(builtin);

	char dir[300];
	snprintf(dir, sizeof(dir), "%s/Fonts", rgss_game_root);
	rgss_path_fix_case(dir);
	DIR* d = opendir(dir);
	if (!d) return;
	struct dirent* e;
	while ((e = readdir(d)))
	{
		if (!has_ext(e->d_name, ".ttf") && !has_ext(e->d_name, ".otf") && !has_ext(e->d_name, ".ttc")) continue;
		char path[256];
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path)) continue;
		size_t size;
		uint8_t* data = read_whole(path, &size);
		if (!data) continue;
		int count = stbtt_GetNumberOfFonts(data);
		if (count < 1) count = 1;
		for (int i = 0; i < count && i < 16; i++)
		{
			int off = stbtt_GetFontOffsetForIndex(data, i);
			if (off < 0) break;
			Face* f = add_face();
			if (!f) break;
			strcpy(f->path, path);
			f->index = i;
			f->names = read_names(data, off);
			snprintf(f->stem, sizeof(f->stem), "%s", e->d_name);
			char* dot = strrchr(f->stem, '.');
			if (dot) *dot = 0;
			lower_ascii(f->stem);
			log_printf("Font: %s (%s)\n", f->names && f->names[0] ? f->names : f->stem, e->d_name);
		}
		free(data);
	}
	closedir(d);
}

/* The face for one name, or NULL. */
static Face* find_face_named(const char* want)
{
	char name[256];
	snprintf(name, sizeof(name), "%s", want);
	lower_ascii(name);
	for (int i = 0; i < nfaces; i++)
		for (const char* p = faces[i].names; p && *p; p += strlen(p) + 1)
			if (!strcmp(p, name) && face_load(&faces[i])) return &faces[i];
	for (int i = 0; i < nfaces; i++)
		if (!strcmp(faces[i].stem, name) && face_load(&faces[i])) return &faces[i];
	return NULL;
}

/* Small cache of Font#name -> face, since scripts draw with the same few fonts all the time. */
typedef struct { char key[256]; Face* face; } NameHit;
static NameHit name_hits[8];
static int name_hit_next;

static Face* builtin_face(void) { scan_fonts(); return faces && faces[0].loaded ? &faces[0] : NULL; }

/* The face for a Font#name value (String or Array of Strings). Never NULL once fonts load. */
static Face* resolve_face(mrb_state* mrb, mrb_value name)
{
	scan_fonts();
	const mrb_value* list = &name;
	mrb_int n = 1;
	if (mrb_array_p(name)) { list = RARRAY_PTR(name); n = RARRAY_LEN(name); }

	char key[256];
	size_t k = 0;
	for (mrb_int i = 0; i < n && k < sizeof(key) - 1; i++)
	{
		if (!mrb_string_p(list[i])) continue;
		k += snprintf(key + k, sizeof(key) - k, "%s|", RSTRING_CSTR(mrb, list[i]));
		if (k >= sizeof(key)) k = sizeof(key) - 1;
	}
	key[k] = 0;
	for (int i = 0; i < 8; i++)
		if (name_hits[i].face && !strcmp(name_hits[i].key, key)) return name_hits[i].face;

	Face* found = NULL;
	for (mrb_int i = 0; i < n && !found; i++)
		if (mrb_string_p(list[i])) found = find_face_named(RSTRING_CSTR(mrb, list[i]));
	if (!found) found = builtin_face();

	NameHit* h = &name_hits[name_hit_next++ & 7];
	snprintf(h->key, sizeof(h->key), "%s", key);
	h->face = found;
	return found;
}

/* Font.exist?(name) */
static mrb_value font_exist(mrb_state* mrb, mrb_value self)
{
	mrb_value name;
	mrb_get_args(mrb, "o", &name);
	scan_fonts();
	if (!mrb_string_p(name)) return mrb_false_value();
	return mrb_bool_value(find_face_named(RSTRING_CSTR(mrb, name)) != NULL);
}

/* ---------------------------------------------------------------- glyph cache */

typedef struct
{
	Face* face;
	int glyph;
	int scale_key;
	int w, h, xoff, yoff;
	uint8_t* bm;
} Glyph;

static Glyph* glyph_slots[GLYPH_CACHE_SLOTS];
static int glyph_count;
static size_t glyph_bytes;

static void glyph_cache_clear(void)
{
	for (int i = 0; i < GLYPH_CACHE_SLOTS; i++)
		if (glyph_slots[i]) { free(glyph_slots[i]->bm); free(glyph_slots[i]); glyph_slots[i] = NULL; }
	glyph_count = 0;
	glyph_bytes = 0;
}

static Glyph* glyph_render(Face* f, int glyph, float scale)
{
	Glyph* g = calloc(1, sizeof(Glyph));
	if (!g) return NULL;
	g->face = f;
	g->glyph = glyph;
	g->scale_key = (int)(scale * 65536);
	g->bm = stbtt_GetGlyphBitmap(&f->info, scale, scale, glyph, &g->w, &g->h, &g->xoff, &g->yoff);
	return g;
}

static void glyph_free(Glyph* g) { if (g) { free(g->bm); free(g); } }

/* A rendered glyph; *temp is set when it isn't cached and must be freed with glyph_free. */
static Glyph* glyph_get(Face* f, int glyph, float scale, bool* temp)
{
	int key = (int)(scale * 65536);
	unsigned h = ((uintptr_t)f * 2654435761u) ^ ((unsigned)glyph * 40503u) ^ ((unsigned)key * 7919u);
	*temp = false;
	for (int probe = 0; probe < GLYPH_CACHE_SLOTS; probe++)
	{
		unsigned i = (h + probe) & (GLYPH_CACHE_SLOTS - 1);
		Glyph* g = glyph_slots[i];
		if (!g)
		{
			if (glyph_count >= GLYPH_CACHE_SLOTS * 3 / 4) break;
			g = glyph_render(f, glyph, scale);
			if (!g) return NULL;
			glyph_slots[i] = g;
			glyph_count++;
			glyph_bytes += (size_t)g->w * g->h + sizeof(Glyph);
			return g;
		}
		if (g->face == f && g->glyph == glyph && g->scale_key == key) return g;
	}
	*temp = true;
	return glyph_render(f, glyph, scale);
}

/* ---------------------------------------------------------------- layout */

static unsigned next_utf8(const unsigned char** p, const unsigned char* end)
{
	const unsigned char* s = *p;
	unsigned c = *s++;
	int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
	if (extra) c &= 0x3F >> extra;
	while (extra-- > 0 && s < end && (*s & 0xC0) == 0x80) c = c << 6 | (*s++ & 0x3F);
	*p = s;
	return c;
}

typedef struct { Face* face; int glyph; float x; } Placed;

typedef struct
{
	Face* face;
	float px;               /* em size in pixels */
	bool bold, italic, outline, shadow;
	uint8_t color[4], out_color[4];
} Style;

typedef struct
{
	Placed* glyphs;
	int n;
	int width;              /* advance width in pixels (bold included) */
	int line_h, ascent;     /* pixels */
} Layout;

static inline float face_scale(Face* f, float px) { return stbtt_ScaleForMappingEmToPixels(&f->info, px); }

static void color_to_bytes(mrb_state* mrb, mrb_value v, uint8_t out[4])
{
	RgssColor* c = rgss_color_get(mrb, v);
	double ch[4] = { c->red, c->green, c->blue, c->alpha };
	for (int i = 0; i < 4; i++) out[i] = ch[i] <= 0 ? 0 : ch[i] >= 255 ? 255 : (uint8_t)(ch[i] + 0.5);
}

static Style read_style(mrb_state* mrb, mrb_value bitmap)
{
	Style st;
	memset(&st, 0, sizeof(st));
	mrb_value font = mrb_funcall(mrb, bitmap, "font", 0);
	st.face = resolve_face(mrb, mrb_funcall(mrb, font, "name", 0));
	double size = rgss_num(mrb, mrb_funcall(mrb, font, "size", 0));
	if (size < 1) size = 1;
	if (size > 256) size = 256;
	st.px = (float)size * EM_PER_SIZE;
	st.bold = mrb_test(mrb_funcall(mrb, font, "bold", 0));
	st.italic = mrb_test(mrb_funcall(mrb, font, "italic", 0));
	st.outline = mrb_test(mrb_funcall(mrb, font, "outline", 0));
	st.shadow = mrb_test(mrb_funcall(mrb, font, "shadow", 0));
	color_to_bytes(mrb, mrb_funcall(mrb, font, "color", 0), st.color);
	color_to_bytes(mrb, mrb_funcall(mrb, font, "out_color", 0), st.out_color);
	return st;
}

/* A look-alike for symbols that Windows finds in its own fonts but a game's fonts rarely have.
 * Games use them to name controller buttons: thick arrows, circled letters, half-filled circles. */
static unsigned similar_char(unsigned cp)
{
	if (cp >= 0x24B6 && cp <= 0x24CF) return 'A' + (cp - 0x24B6);   /* circled capitals */
	if (cp >= 0x24D0 && cp <= 0x24E9) return 'a' + (cp - 0x24D0);   /* circled small letters */
	switch (cp)
	{
	case 0x2B05: case 0x2B60: case 0x1F844: case 0x25D0: return 0x2190;   /* left */
	case 0x2B06: case 0x2B61: case 0x1F845: case 0x25D3: return 0x2191;   /* up */
	case 0x27A1: case 0x2B95: case 0x2B62: case 0x1F846: case 0x25D1: return 0x2192;   /* right */
	case 0x2B07: case 0x2B63: case 0x1F847: case 0x25D2: return 0x2193;   /* down */
	case 0x25C9: return 0x25CE;                       /* fisheye -> double circle */
	case 0x2715: case 0x2716: case 0x274C: return 0x00D7;   /* crosses */
	case 0x2630: return 0x2261;                       /* three lines (its Menu button) */
	}
	return cp;
}

/* Lays out a string; free layout.glyphs afterwards. */
static Layout layout_text(const Style* st, const char* s, size_t len)
{
	Layout L;
	memset(&L, 0, sizeof(L));
	Face* main = st->face;
	Face* fallback = builtin_face();
	if (!main) return L;
	float ms = face_scale(main, st->px);
	L.ascent = (int)ceilf(main->ascent * ms);
	L.line_h = L.ascent + (int)ceilf(-main->descent * ms);

	L.glyphs = malloc(sizeof(Placed) * (len + 1));
	if (!L.glyphs) return L;
	const unsigned char* p = (const unsigned char*)s, *end = p + len;
	float pen = 0;
	Face* prev_face = NULL;
	int prev_glyph = 0;
	while (p < end)
	{
		unsigned cp = next_utf8(&p, end);
		if (cp < 32 || cp == 0x7F) continue;
		Face* f = main;
		int g = stbtt_FindGlyphIndex(&main->info, (int)cp);
		if (!g && fallback && fallback != main)
		{
			int fg = stbtt_FindGlyphIndex(&fallback->info, (int)cp);
			if (fg) { f = fallback; g = fg; }
		}
		if (!g && fallback)
		{
			int fg = stbtt_FindGlyphIndex(&fallback->info, (int)similar_char(cp));
			if (fg) { f = fallback; g = fg; }
		}
		float sc = face_scale(f, st->px);
		if (prev_face == f && prev_glyph) pen += stbtt_GetGlyphKernAdvance(&f->info, prev_glyph, g) * sc;
		int adv, lsb;
		stbtt_GetGlyphHMetrics(&f->info, g, &adv, &lsb);
		L.glyphs[L.n++] = (Placed){ f, g, pen };
		pen += adv * sc;
		prev_face = f;
		prev_glyph = g;
	}
	L.width = (int)ceilf(pen) + (st->bold ? 1 : 0);
	return L;
}

/* ---------------------------------------------------------------- drawing */

/* Coverage of the text alone (no outline/shadow), PAD pixels of margin on each side. */
static uint8_t* render_mask(const Style* st, const Layout* L, int* mw_out, int* mh_out)
{
	int slant = st->italic ? (int)ceilf(L->line_h * 0.2f) : 0;
	int mw = L->width + slant + PAD * 2, mh = L->line_h + PAD * 2;
	uint8_t* m = calloc((size_t)mw * mh, 1);
	if (!m) return NULL;
	for (int i = 0; i < L->n; i++)
	{
		const Placed* pl = &L->glyphs[i];
		bool temp;
		Glyph* g = glyph_get(pl->face, pl->glyph, face_scale(pl->face, st->px), &temp);
		if (!g) continue;
		int ox = PAD + (int)floorf(pl->x + 0.5f) + g->xoff, oy = PAD + L->ascent + g->yoff;
		for (int y = 0; y < g->h; y++)
		{
			int my = oy + y;
			if (my < 0 || my >= mh) continue;
			const uint8_t* src = g->bm + (size_t)y * g->w;
			uint8_t* dst = m + (size_t)my * mw;
			for (int x = 0; x < g->w; x++)
			{
				int mx = ox + x;
				if (mx < 0 || mx >= mw || !src[x]) continue;
				int v = dst[mx] + src[x];
				dst[mx] = v > 255 ? 255 : (uint8_t)v;
			}
		}
		if (temp) glyph_free(g);
	}

	if (st->bold)
		for (int y = 0; y < mh; y++)
		{
			uint8_t* row = m + (size_t)y * mw;
			for (int x = mw - 1; x > 0; x--) if (row[x - 1] > row[x]) row[x] = row[x - 1];
		}

	if (slant)
	{
		/* Shear right above the baseline, left below it, with linear filtering. */
		uint8_t* row = malloc(mw);
		if (row)
			for (int y = 0; y < mh; y++)
			{
				float shift = (PAD + L->ascent - y) * 0.2f;
				int whole = (int)floorf(shift);
				int frac = (int)((shift - whole) * 256);
				uint8_t* r = m + (size_t)y * mw;
				memcpy(row, r, mw);
				for (int x = 0; x < mw; x++)
				{
					int a = x - whole, b = a - 1;
					int va = a >= 0 && a < mw ? row[a] : 0, vb = b >= 0 && b < mw ? row[b] : 0;
					r[x] = (uint8_t)((va * (256 - frac) + vb * frac) >> 8);
				}
			}
		free(row);
	}
	*mw_out = mw;
	*mh_out = mh;
	return m;
}

/* Shrinks the mask's text area (PAD..PAD+from) horizontally to `to` pixels. */
static uint8_t* squeeze_mask(uint8_t* m, int mw, int mh, int from, int to, int* new_w)
{
	int nw = to + (mw - from);
	uint8_t* out = calloc((size_t)nw * mh, 1);
	if (!out) { *new_w = mw; return m; }
	float ratio = (float)from / to;
	for (int y = 0; y < mh; y++)
	{
		const uint8_t* src = m + (size_t)y * mw;
		uint8_t* dst = out + (size_t)y * nw;
		for (int x = 0; x < nw; x++)
		{
			/* Average the source pixels this output pixel spans (box filter). */
			float a = (x - PAD) * ratio + PAD, b = (x + 1 - PAD) * ratio + PAD;
			if (x < PAD) { a = x; b = x + 1; }
			int ia = (int)floorf(a), ib = (int)ceilf(b);
			float sum = 0, wsum = 0;
			for (int sx = ia; sx < ib; sx++)
			{
				if (sx < 0 || sx >= mw) continue;
				float lo = sx < a ? a : sx, hi = sx + 1 > b ? b : sx + 1;
				float wgt = hi - lo;
				if (wgt <= 0) continue;
				sum += src[sx] * wgt;
				wsum += wgt;
			}
			dst[x] = wsum > 0 ? (uint8_t)(sum / wsum + 0.5f) : 0;
		}
	}
	free(m);
	*new_w = nw;
	return out;
}

/* Source-over of a colour with the given coverage onto a straight-alpha RGBA pixel. */
static inline void blend(uint8_t* d, const uint8_t c[4], int cov)
{
	int sa = c[3] * cov / 255;
	if (!sa) return;
	int da = d[3] * (255 - sa) / 255;
	int oa = sa + da;
	for (int i = 0; i < 3; i++) d[i] = (uint8_t)((c[i] * sa + d[i] * da) / oa);
	d[3] = (uint8_t)oa;
}

/* draw_text(x, y, width, height, str, align = 0) / draw_text(rect, str, align = 0) */
static mrb_value bm_draw_text(mrb_state* mrb, mrb_value self)
{
	int x, y, w, h;
	const mrb_value* rest;
	mrb_int nrest;
	bitmap_get_rect_args(mrb, &x, &y, &w, &h, &rest, &nrest);
	if (nrest < 1) mrb_raise(mrb, E_ARGUMENT_ERROR, "draw_text needs a string");
	mrb_value str = mrb_obj_as_string(mrb, rest[0]);
	int align = nrest >= 2 ? (int)rgss_num(mrb, rest[1]) : 0;
	Bitmap* b = bitmap_get(mrb, self);
	if (RSTRING_LEN(str) == 0 || w <= 0 || h <= 0) return self;

	Style st = read_style(mrb, self);
	if (!st.face) return self;
	if (glyph_bytes > GLYPH_CACHE_BYTES) glyph_cache_clear();
	Layout L = layout_text(&st, RSTRING_PTR(str), RSTRING_LEN(str));
	if (!L.n) { free(L.glyphs); return self; }

	int mw, mh;
	uint8_t* m = render_mask(&st, &L, &mw, &mh);
	free(L.glyphs);
	if (!m) return self;

	int tw = L.width;
	if (tw > w)
	{
		/* RGSS squeezes text that doesn't fit rather than cutting it off. */
		m = squeeze_mask(m, mw, mh, mw - PAD * 2, mw - PAD * 2 - (tw - w), &mw);
		tw = w;
	}
	int left = x + (align == 1 ? (w - tw) / 2 : align == 2 ? w - tw : 0);
	int top = y + (h - L.line_h) / 2;

	/* Bitmap area touched, clipped. */
	int bx0 = left - PAD, by0 = top - PAD, bx1 = bx0 + mw, by1 = by0 + mh;
	if (bx0 < 0) bx0 = 0;
	if (by0 < 0) by0 = 0;
	if (bx1 > b->width) bx1 = b->width;
	if (by1 > b->height) by1 = b->height;
	if (bx0 >= bx1 || by0 >= by1) { free(m); return self; }

	static const uint8_t shadow_rgb[3] = { 0, 0, 0 };
	uint8_t shadow_c[4] = { shadow_rgb[0], shadow_rgb[1], shadow_rgb[2], st.color[3] };
	uint8_t* px = bitmap_pixels_w(mrb, b);
	for (int by = by0; by < by1; by++)
	{
		int my = by - (top - PAD);
		uint8_t* d = px + ((size_t)by * b->width + bx0) * 4;
		for (int bx = bx0; bx < bx1; bx++, d += 4)
		{
			int mx = bx - (left - PAD);
			int cov = m[(size_t)my * mw + mx];
			if (st.shadow && mx >= 1 && my >= 1)
			{
				int s = m[(size_t)(my - 1) * mw + mx - 1];
				if (s) blend(d, shadow_c, s);
			}
			if (st.outline)
			{
				int o = 0;
				for (int dy = -1; dy <= 1; dy++)
				{
					int yy = my + dy;
					if (yy < 0 || yy >= mh) continue;
					const uint8_t* r = m + (size_t)yy * mw;
					for (int dx = -1; dx <= 1; dx++)
					{
						int xx = mx + dx;
						if (xx >= 0 && xx < mw && r[xx] > o) o = r[xx];
					}
				}
				if (o) blend(d, st.out_color, o);
			}
			if (cov) blend(d, st.color, cov);
		}
	}
	bitmap_mark_dirty(b, bx0, by0, bx1 - bx0, by1 - by0);
	free(m);
	return self;
}

/* text_size(str) -> Rect */
static mrb_value bm_text_size(mrb_state* mrb, mrb_value self)
{
	mrb_value v;
	mrb_get_args(mrb, "o", &v);
	mrb_value str = mrb_obj_as_string(mrb, v);
	bitmap_get(mrb, self);
	Style st = read_style(mrb, self);
	if (!st.face) return rgss_rect_new(mrb, 0, 0, 0, (int)(st.px / EM_PER_SIZE));
	Layout L = layout_text(&st, RSTRING_PTR(str), RSTRING_LEN(str));
	free(L.glyphs);
	int height = L.line_h;
	int size = (int)(st.px / EM_PER_SIZE + 0.5f);
	if (height < size) height = size;
	return rgss_rect_new(mrb, 0, 0, L.width, height);
}

void rgss_init_text(mrb_state* mrb)
{
	struct RClass* font = mrb_define_class(mrb, "Font", mrb->object_class);
	mrb_define_class_method(mrb, font, "exist?", font_exist, MRB_ARGS_REQ(1));
	mrb_define_method(mrb, rgss_bitmap_class, "draw_text", bm_draw_text, MRB_ARGS_ANY());
	mrb_define_method(mrb, rgss_bitmap_class, "text_size", bm_text_size, MRB_ARGS_REQ(1));
}

#endif
