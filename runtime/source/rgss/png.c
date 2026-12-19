/* A PNG reader that never holds more than the picture: stb_image keeps the packed file, the unpacked rows and the
 * result at the same time, which for a 2100x2300 sprite sheet is 37 MB on top of a running game. Here the file is
 * read in small pieces, unpacked into a 64 KB window, and each row goes to its place as soon as it is complete.
 * Anything unusual (interlaced, 16-bit, 1-4 bit grey) is left to stb_image. */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rgss/png.h"

#define WINDOW 65536u   /* twice what deflate may refer back to */
#define FAST 11         /* code lengths up to this are looked up in one step */

typedef struct
{
	uint16_t fast[1 << FAST];   /* length << 12 | symbol (9 bits); 0: longer code */
	uint16_t count[16], symbol[288];
} Huffman;

typedef struct
{
	FILE* f;
	uint32_t chunk_left;      /* of the current IDAT chunk */
	uint8_t in[16 * 1024];
	uint32_t in_pos, in_len;
	uint32_t bits, nbits;
	bool bad, ended;
	int past;                 /* bytes asked for after the end */

	uint8_t window[WINDOW];
	uint32_t written, flushed;
	Huffman lit, dist;

	/* rows */
	int w, h, y, type, bpp;
	uint32_t row_bytes, have;   /* bytes of the current row so far, counting the filter byte */
	uint8_t *row, *prev;        /* 8 bytes of zeros, the row; row[7] holds the filter type while reading */
	uint8_t* out;               /* the picture, or band_h rows of it if fn is set */
	int band_h;
	png_band_fn fn;
	void* ctx;
	bool stopped;               /* fn returned false */
	uint8_t palette[256][4];
	int key[3];                 /* the transparent colour of a picture without alpha, or -1 */
} Png;

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* ---------------------------------------------------------------- input */

static bool refill(Png* p)
{
	if (p->ended) return false;
	while (p->chunk_left == 0)   /* the packed data may be split over any number of IDAT chunks */
	{
		uint8_t h[12];
		if (fread(h, 1, 12, p->f) != 12 || memcmp(h + 8, "IDAT", 4)) { p->ended = true; return false; }   /* CRC of the last one, header */
		p->chunk_left = be32(h + 4);
	}
	uint32_t n = p->chunk_left < sizeof(p->in) ? p->chunk_left : sizeof(p->in);
	p->in_len = (uint32_t)fread(p->in, 1, n, p->f);
	p->in_pos = 0;
	p->chunk_left -= p->in_len;
	return p->in_len > 0;
}

static inline void need(Png* p, uint32_t n)
{
	if (p->nbits >= n) return;
	while (p->nbits <= 24 && p->in_pos < p->in_len)   /* the usual case: fill up from the buffer */
	{
		p->bits |= (uint32_t)p->in[p->in_pos++] << p->nbits;
		p->nbits += 8;
	}
	while (p->nbits < n)
	{
		uint32_t byte = 0;
		if (p->in_pos < p->in_len || refill(p)) byte = p->in[p->in_pos++];
		else if (++p->past > 4) p->bad = true;   /* decode() may look a little past the end */
		p->bits |= byte << p->nbits;
		p->nbits += 8;
	}
}

static inline uint32_t take(Png* p, uint32_t n)
{
	if (n == 0) return 0;
	need(p, n);
	uint32_t v = p->bits & ((1u << n) - 1);
	p->bits >>= n;
	p->nbits -= n;
	return v;
}

/* ---------------------------------------------------------------- rows */

static inline int paeth(int a, int b, int c)
{
	int pa = b - c, pb = a - c, pc = pa + pb;
	if (pa < 0) pa = -pa;
	if (pb < 0) pb = -pb;
	if (pc < 0) pc = -pc;
	return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static void finish_row(Png* p)
{
	uint8_t* r = p->row + 8;
	const uint8_t* up = p->prev + 8;
	const int n = (int)p->row_bytes, bpp = p->bpp;
	int filter = r[-1];
	r[-1] = 0;
	switch (filter)
	{
	case 0: break;
	case 1: for (int i = bpp; i < n; i++) r[i] = (uint8_t)(r[i] + r[i - bpp]); break;
	case 2: for (int i = 0; i < n; i++) r[i] = (uint8_t)(r[i] + up[i]); break;
	case 3:
		for (int i = 0; i < bpp; i++) r[i] = (uint8_t)(r[i] + (up[i] >> 1));
		for (int i = bpp; i < n; i++) r[i] = (uint8_t)(r[i] + ((r[i - bpp] + up[i]) >> 1));
		break;
	case 4:
		for (int i = 0; i < bpp; i++) r[i] = (uint8_t)(r[i] + up[i]);
		for (int i = bpp; i < n; i++) r[i] = (uint8_t)(r[i] + paeth(r[i - bpp], up[i], up[i - bpp]));
		break;
	default: p->bad = true; return;
	}

	uint8_t* o = p->out + (size_t)(p->y % p->band_h) * p->w * 4;
	const int w = p->w;
	switch (p->type)
	{
	case 6: memcpy(o, r, (size_t)w * 4); break;
	case 2:
		for (int x = 0; x < w; x++, r += 3, o += 4)
		{
			o[0] = r[0]; o[1] = r[1]; o[2] = r[2];
			o[3] = r[0] == p->key[0] && r[1] == p->key[1] && r[2] == p->key[2] ? 0 : 255;
		}
		break;
	case 4: for (int x = 0; x < w; x++, r += 2, o += 4) { o[0] = o[1] = o[2] = r[0]; o[3] = r[1]; } break;
	case 0: for (int x = 0; x < w; x++, r++, o += 4) { o[0] = o[1] = o[2] = r[0]; o[3] = r[0] == p->key[0] ? 0 : 255; } break;
	default:   /* palette: bpp holds bytes, so the depth comes from the row's length */
	{
		int depth = p->key[0];
		for (int x = 0; x < w; x++, o += 4)
		{
			int bit = x * depth;
			memcpy(o, p->palette[(r[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1)], 4);
		}
		break;
	}
	}
	uint8_t* t = p->prev;
	p->prev = p->row;
	p->row = t;
	p->y++;
	p->have = 0;
	if (p->fn && (p->y % p->band_h == 0 || p->y == p->h))
	{
		int rows = (p->y - 1) % p->band_h + 1;
		if (!p->fn(p->ctx, p->w, p->h, p->y - rows, rows, p->out)) p->bad = p->stopped = true;
	}
}

/* Hands the window's new bytes to the rows. */
static void flush_window(Png* p)
{
	while (p->flushed < p->written && p->y < p->h && !p->bad)
	{
		uint32_t at = p->flushed & (WINDOW - 1), n = p->written - p->flushed, want = p->row_bytes + 1 - p->have;
		if (n > WINDOW - at) n = WINDOW - at;
		if (n > want) n = want;
		memcpy(p->row + 7 + p->have, p->window + at, n);
		p->have += n;
		p->flushed += n;
		if (p->have == p->row_bytes + 1) finish_row(p);
	}
	p->flushed = p->written;
}

/* ---------------------------------------------------------------- inflate */

static bool build(Huffman* h, const uint8_t* lengths, int n)
{
	uint16_t offset[16];
	uint32_t next[16], code = 0;
	memset(h, 0, sizeof(*h));
	for (int i = 0; i < n; i++) h->count[lengths[i]]++;
	h->count[0] = 0;
	offset[1] = 0;
	for (int l = 1; l < 16; l++)
	{
		next[l] = code;
		code = (code + h->count[l]) << 1;
		if (next[l] + h->count[l] > (1u << l)) return false;
		if (l < 15) offset[l + 1] = (uint16_t)(offset[l] + h->count[l]);
	}
	for (int i = 0; i < n; i++)
	{
		int l = lengths[i];
		if (!l) continue;
		h->symbol[offset[l]++] = (uint16_t)i;
		uint32_t c = next[l]++;
		if (l > FAST) continue;
		uint32_t rev = 0;
		for (int b = 0; b < l; b++) rev |= (c >> b & 1) << (l - 1 - b);
		for (; rev < (1u << FAST); rev += 1u << l) h->fast[rev] = (uint16_t)(l << 12 | i);
	}
	return true;
}

static inline int decode(Png* p, const Huffman* h)
{
	need(p, 15);
	uint32_t e = h->fast[p->bits & ((1u << FAST) - 1)];
	if (e)
	{
		p->bits >>= e >> 12;
		p->nbits -= e >> 12;
		return (int)(e & 0xFFF);
	}
	int code = 0, first = 0, index = 0;
	uint32_t bits = p->bits;
	for (int l = 1; l < 16; l++)
	{
		code |= bits & 1;
		bits >>= 1;
		int count = h->count[l];
		if (code - count < first)
		{
			p->bits = bits;
			p->nbits -= (uint32_t)l;
			return h->symbol[index + (code - first)];
		}
		index += count;
		first = (first + count) << 1;
		code <<= 1;
	}
	p->bad = true;
	return 256;
}

static void put_block(Png* p)
{
	static const uint16_t len_base[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
	static const uint8_t len_extra[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
	static const uint16_t dist_base[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
	static const uint8_t dist_extra[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
	while (!p->bad && p->y < p->h)
	{
		int s = decode(p, &p->lit);
		if (s < 256)
		{
			p->window[p->written++ & (WINDOW - 1)] = (uint8_t)s;
			if (p->written - p->flushed >= 32000) flush_window(p);
			continue;
		}
		if (s == 256) return;
		s -= 257;
		if (s >= 29) { p->bad = true; return; }
		uint32_t len = len_base[s] + take(p, len_extra[s]);
		int d = decode(p, &p->dist);
		if (d >= 30) { p->bad = true; return; }
		uint32_t dist = dist_base[d] + take(p, dist_extra[d]);
		if (dist > p->written) { p->bad = true; return; }
		uint32_t to = p->written & (WINDOW - 1), from = (p->written - dist) & (WINDOW - 1);
		if (to + len <= WINDOW && from + len <= WINDOW)
		{
			uint8_t* o = p->window + to;
			const uint8_t* i = p->window + from;
			if (dist >= len) memcpy(o, i, len);
			else for (uint32_t k = 0; k < len; k++) o[k] = i[k];   /* overlaps on purpose: repeats the last dist bytes */
		}
		else for (uint32_t k = 0; k < len; k++) p->window[(to + k) & (WINDOW - 1)] = p->window[(from + k) & (WINDOW - 1)];
		p->written += len;
		if (p->written - p->flushed >= 32000) flush_window(p);
	}
}

static void inflate_rows(Png* p)
{
	uint8_t lengths[320];
	uint32_t head = take(p, 16);
	if ((head & 15) != 8 || (head >> 13 & 1)) { p->bad = true; return; }   /* zlib header, no preset dictionary */
	for (bool last = false; !last && !p->bad && p->y < p->h; )
	{
		last = take(p, 1);
		uint32_t kind = take(p, 2);
		if (kind == 0)
		{
			take(p, p->nbits & 7);
			uint32_t len = take(p, 16), not_len = take(p, 16);
			if ((len ^ not_len) != 0xFFFF) { p->bad = true; return; }
			while (len-- && !p->bad)
			{
				p->window[p->written++ & (WINDOW - 1)] = (uint8_t)take(p, 8);
				if (p->written - p->flushed >= 32000) flush_window(p);
			}
			continue;
		}
		if (kind == 3) { p->bad = true; return; }
		if (kind == 1)
		{
			memset(lengths, 8, 144);
			memset(lengths + 144, 9, 112);
			memset(lengths + 256, 7, 24);
			memset(lengths + 280, 8, 8);
			build(&p->lit, lengths, 288);
			memset(lengths, 5, 30);
			build(&p->dist, lengths, 30);
		}
		else
		{
			static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
			int nlit = (int)take(p, 5) + 257, ndist = (int)take(p, 5) + 1, nlen = (int)take(p, 4) + 4, n = 0;
			memset(lengths, 0, 19);
			for (int i = 0; i < nlen; i++) lengths[order[i]] = (uint8_t)take(p, 3);
			if (nlit > 286 || !build(&p->lit, lengths, 19)) { p->bad = true; return; }
			while (n < nlit + ndist && !p->bad)
			{
				int s = decode(p, &p->lit), times = 1, value = s;
				if (s == 16) { if (!n) { p->bad = true; return; } value = lengths[n - 1]; times = 3 + (int)take(p, 2); }
				else if (s == 17) { value = 0; times = 3 + (int)take(p, 3); }
				else if (s == 18) { value = 0; times = 11 + (int)take(p, 7); }
				else if (s > 18) { p->bad = true; return; }
				if (n + times > nlit + ndist) { p->bad = true; return; }
				while (times--) lengths[n++] = (uint8_t)value;
			}
			uint8_t dist[32];
			memcpy(dist, lengths + nlit, (size_t)ndist);
			if (p->bad || !build(&p->lit, lengths, nlit) || !build(&p->dist, dist, ndist)) { p->bad = true; return; }
		}
		put_block(p);
	}
	flush_window(p);
}

/* ---------------------------------------------------------------- the file */

bool png_size(const char* path, int* w, int* h)
{
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	uint8_t b[24];
	setvbuf(f, NULL, _IONBF, 0);
	bool ok = fread(b, 1, 24, f) == 24 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8) && !memcmp(b + 12, "IHDR", 4);
	fclose(f);
	if (!ok || be32(b + 16) - 1 >= 16384 || be32(b + 20) - 1 >= 16384) return false;
	*w = (int)be32(b + 16);
	*h = (int)be32(b + 20);
	return true;
}

/* Returns the picture or, if fn is set, only whether it worked. */
static bool read_png(const char* path, int band_h, png_band_fn fn, void* ctx, uint8_t** picture, int* w, int* h, int* oom, void* (*get)(size_t))
{
	*oom = 0;
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	bool ok = false;
	Png* p = NULL;
	uint8_t b[33];
	if (fread(b, 1, 33, f) != 33 || memcmp(b, "\x89PNG\r\n\x1a\n", 8) || memcmp(b + 12, "IHDR", 4)) goto done;
	int depth = b[24], type = b[25];
	if (b[26] || b[27] || b[28]) goto done;
	if (type == 3 ? depth > 8 : depth != 8) goto done;
	if (type != 0 && type != 2 && type != 3 && type != 4 && type != 6) goto done;
	uint32_t width = be32(b + 16), height = be32(b + 20);
	if (!width || !height || width > 16384 || height > 16384) goto done;

	*oom = 1;
	p = get(sizeof(Png));
	if (!p) goto done;
	memset(p, 0, offsetof(Png, window));
	p->written = p->flushed = 0;
	p->f = f;
	p->w = (int)width;
	p->h = (int)height;
	p->y = 0;
	p->have = 0;
	p->type = type;
	p->bpp = type == 6 ? 4 : type == 2 ? 3 : type == 4 ? 2 : 1;
	p->row_bytes = type == 3 ? (width * (uint32_t)depth + 7) / 8 : width * (uint32_t)p->bpp;
	p->key[0] = type == 3 ? depth : -1;
	p->key[1] = p->key[2] = -1;
	p->row = calloc(1, p->row_bytes + 8);
	p->prev = calloc(1, p->row_bytes + 8);
	p->band_h = fn && (uint32_t)band_h < height ? band_h : (int)height;
	p->fn = fn;
	p->ctx = ctx;
	p->out = NULL;
	if (p->row && p->prev) p->out = get((size_t)width * p->band_h * 4);
	if (!p->out) goto done;
	*oom = 0;
	for (int i = 0; i < 256; i++) { p->palette[i][0] = p->palette[i][1] = p->palette[i][2] = 0; p->palette[i][3] = 255; }

	for (;;)   /* the chunks before the picture */
	{
		uint8_t c[8], data[768];
		if (fread(c, 1, 8, f) != 8) goto done;
		uint32_t size = be32(c);
		if (!memcmp(c + 4, "IDAT", 4)) { p->chunk_left = size; break; }
		if (!memcmp(c + 4, "IEND", 4)) goto done;
		bool plte = !memcmp(c + 4, "PLTE", 4), trns = !memcmp(c + 4, "tRNS", 4);
		uint32_t n = plte || trns ? size : 0;
		if (n > sizeof(data) || fread(data, 1, n, f) != n) goto done;
		if (plte) for (uint32_t i = 0; i < n / 3; i++) memcpy(p->palette[i], data + i * 3, 3);
		if (trns && type == 3) for (uint32_t i = 0; i < n && i < 256; i++) p->palette[i][3] = data[i];
		if (trns && type == 2 && n >= 6) for (int i = 0; i < 3; i++) p->key[i] = data[i * 2 + 1];
		if (trns && type == 0 && n >= 2) p->key[0] = data[1];
		if (fseek(f, (long)(size - n + 4), SEEK_CUR)) goto done;
	}
	inflate_rows(p);
	if (!p->bad && p->y == p->h)
	{
		ok = true;
		if (picture) { *picture = p->out; p->out = NULL; }
		*w = p->w;
		*h = p->h;
	}
	if (p->stopped) *oom = 1;
done:
	if (p) { free(p->row); free(p->prev); free(p->out); free(p); }
	fclose(f);
	return ok;
}

uint8_t* png_load(const char* path, int* w, int* h, int* oom)
{
	uint8_t* px = NULL;
	return read_png(path, 0, NULL, NULL, &px, w, h, oom, malloc) ? px : NULL;
}

bool png_bands(const char* path, int rows, png_band_fn fn, void* ctx, int* w, int* h, int* oom, void* (*get)(size_t))
{
	return read_png(path, rows, fn, ctx, NULL, w, h, oom, get);
}
