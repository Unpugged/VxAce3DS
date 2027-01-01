/* Compressed squares of a big picture (see bigpic.h).
 *
 * A square is stored as palette indexes if it has up to 256 colours (game maps mostly do), else as 16-bit colours,
 * with the alpha on its own if it isn't opaque. Either is then packed LZ4-fashion: runs of new bytes and copies from
 * up to 64 KB back, which finds the repeated 32x32 tiles of a map and unpacks at copying speed. */

#include <stdlib.h>
#include <string.h>

#include "rgss/bigpic.h"
#include "rgss/png.h"

#define T BIGPIC_TILE
#define CHUNK (256 * 1024)   /* squares are put together in blocks of this size, which the page allocator takes */
#define RAW_MAX (T * T * 3)
#define PACKED_MAX (RAW_MAX + RAW_MAX / 255 + 64 + 4 + 256 * 4)

enum { PALETTE = 1, OPAQUE16, ALPHA16 };

typedef struct Chunk { struct Chunk* next; size_t used; uint8_t data[]; } Chunk;

struct BigPic
{
	int w, h, tiles_x, tiles_y;
	size_t bytes;
	Chunk* chunks;
	uint8_t* tile[];   /* NULL: fully transparent */
};

typedef struct
{
	BigPic* pic;
	void* (*get)(size_t);
	int w, h;
	uint16_t hash[4096];
	uint32_t colour[512];
	int16_t index[512];
	uint8_t raw[RAW_MAX], packed[PACKED_MAX];
} Maker;

/* ---------------------------------------------------------------- LZ4-fashion packing
 * token: high half = new bytes, low half = copied bytes - 4 (15: more in the bytes after, 255 = keep adding);
 * the new bytes; 2 bytes of distance. The last token has only new bytes. */

static uint8_t* put_len(uint8_t* o, size_t n)
{
	for (; n >= 255; n -= 255) *o++ = 255;
	*o++ = (uint8_t)n;
	return o;
}

static inline uint32_t get32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static size_t lz_pack(uint16_t* hash, const uint8_t* in, size_t n, uint8_t* out)
{
	uint8_t* o = out;
	size_t from = 0, i = 1;
	memset(hash, 0, 4096 * sizeof(*hash));   /* 0 is a real position, but a wrong guess is only a missed copy */
	while (i + 4 <= n)
	{
		uint32_t v = get32(in + i), h = (v * 2654435761u) >> 20;
		size_t at = hash[h];
		hash[h] = (uint16_t)i;
		if (at >= i || get32(in + at) != v) { i += 1 + ((i - from) >> 6); continue; }
		size_t len = 4;
		while (i + len < n && in[at + len] == in[i + len]) len++;
		size_t lit = i - from, m = len - 4;
		*o++ = (uint8_t)((lit < 15 ? lit : 15) << 4 | (m < 15 ? m : 15));
		if (lit >= 15) o = put_len(o, lit - 15);
		memcpy(o, in + from, lit);
		o += lit;
		*o++ = (uint8_t)(i - at);
		*o++ = (uint8_t)((i - at) >> 8);
		if (m >= 15) o = put_len(o, m - 15);
		i += len;
		from = i;
	}
	size_t lit = n - from;
	*o++ = (uint8_t)((lit < 15 ? lit : 15) << 4);
	if (lit >= 15) o = put_len(o, lit - 15);
	memcpy(o, in + from, lit);
	return (size_t)(o + lit - out);
}

static void lz_unpack(const uint8_t* in, uint8_t* out, size_t n)
{
	uint8_t* const end = out + n;
	for (;;)
	{
		uint32_t token = *in++;
		size_t lit = token >> 4, len = token & 15;
		if (lit == 15) { uint8_t b; do lit += b = *in++; while (b == 255); }
		memcpy(out, in, lit);
		out += lit;
		in += lit;
		if (out >= end) return;
		size_t dist = in[0] | (size_t)in[1] << 8;
		in += 2;
		if (len == 15) { uint8_t b; do len += b = *in++; while (b == 255); }
		len += 4;
		const uint8_t* s = out - dist;
		if (dist >= len) memcpy(out, s, len);
		else if (dist == 1) memset(out, *s, len);
		else for (size_t k = 0; k < len; k++) out[k] = s[k];   /* overlaps on purpose */
		out += len;
		if (out >= end) { /* the last token, without new bytes, is still to come */ if (*in == 0) return; }
	}
}

/* ---------------------------------------------------------------- squares */

/* Packs the w x h square at px into m->packed; returns its size, 0 if it's fully transparent. */
static size_t pack_square(Maker* m, const uint32_t* px, int w, int h, int stride)
{
	uint8_t *raw = m->raw, *o = m->packed;
	const size_t n = (size_t)w * h;
	uint32_t seen = 0, all = 0xFFFFFFFF;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) { uint32_t c = px[(size_t)y * stride + x]; seen |= c; all &= c; }
	if (!(seen >> 24)) return 0;

	int colours = 0;
	memset(m->index, -1, sizeof(m->index));
	uint32_t last = ~px[0];
	uint8_t last_i = 0, *r = raw, *table = o + 4;
	for (int y = 0; y < h && colours <= 256; y++)
	{
		const uint32_t* row = px + (size_t)y * stride;
		for (int x = 0; x < w; x++)
		{
			uint32_t c = row[x];
			if (c != last)
			{
				uint32_t at = (c * 2654435761u) >> 23;
				while (m->index[at] >= 0 && m->colour[at] != c) at = (at + 1) & 511;
				if (m->index[at] < 0)
				{
					if (colours == 256) { colours++; break; }
					m->colour[at] = c;
					m->index[at] = (int16_t)colours;
					memcpy(table + 4 * colours++, &c, 4);
				}
				last = c;
				last_i = (uint8_t)m->index[at];
			}
			*r++ = last_i;
		}
	}
	if (colours <= 256)
	{
		o[0] = PALETTE;
		o[1] = (uint8_t)(colours - 1);
		o[2] = o[3] = 0;
		size_t head = 4 + 4 * (size_t)colours;
		return head + lz_pack(m->hash, raw, n, o + head);
	}

	bool opaque = all >> 24 == 255;
	r = raw;
	for (int y = 0; y < h; y++)
	{
		const uint8_t* s = (const uint8_t*)(px + (size_t)y * stride);
		for (int x = 0; x < w; x++, s += 4)
		{
			uint32_t c = s[3] ? (uint32_t)(s[0] >> 3) << 11 | (uint32_t)(s[1] >> 2) << 5 | s[2] >> 3 : 0;
			*r++ = (uint8_t)c;
			*r++ = (uint8_t)(c >> 8);
			if (!opaque) raw[n * 2 + (size_t)y * w + x] = s[3];
		}
	}
	o[0] = opaque ? OPAQUE16 : ALPHA16;
	o[1] = o[2] = o[3] = 0;
	return 4 + lz_pack(m->hash, raw, opaque ? n * 2 : n * 3, o + 4);
}

static bool add_square(Maker* m, int i, size_t size)
{
	BigPic* p = m->pic;
	size = (size + 3) & ~(size_t)3;
	if (!p->chunks || p->chunks->used + size > CHUNK - sizeof(Chunk))
	{
		Chunk* c = m->get(CHUNK);
		if (!c) return false;
		c->next = p->chunks;
		c->used = 0;
		p->chunks = c;
		p->bytes += CHUNK;
	}
	p->tile[i] = p->chunks->data + p->chunks->used;
	p->chunks->used += size;
	memcpy(p->tile[i], m->packed, size);
	return true;
}

static bool band(void* ctx, int w, int h, int y, int rows, const uint8_t* px)
{
	Maker* m = ctx;
	if (!m->pic)
	{
		int tx = (w + T - 1) / T, ty = (h + T - 1) / T;
		size_t bytes = sizeof(BigPic) + sizeof(uint8_t*) * (size_t)tx * ty;
		BigPic* p = m->get(bytes);
		if (!p) return false;
		memset(p, 0, bytes);
		p->w = w; p->h = h; p->tiles_x = tx; p->tiles_y = ty; p->bytes = bytes;
		m->pic = p;
	}
	for (int tx = 0; tx < m->pic->tiles_x; tx++)
	{
		int x = tx * T;
		size_t size = pack_square(m, (const uint32_t*)px + x, w - x < T ? w - x : T, rows, w);
		if (size && !add_square(m, y / T * m->pic->tiles_x + tx, size)) return false;
	}
	return true;
}

BigPic* bigpic_load(const char* path, int* w, int* h, int* oom, void* (*get)(size_t))
{
	*oom = 1;
	Maker* m = get(sizeof(Maker));
	if (!m) return NULL;
	m->pic = NULL;
	m->get = get;
	bool ok = png_bands(path, T, band, m, w, h, oom, get);
	BigPic* p = m->pic;
	free(m);
	if (ok) return p;
	bigpic_free(p);
	return NULL;
}

void bigpic_free(BigPic* p)
{
	if (!p) return;
	for (Chunk* c = p->chunks; c; ) { Chunk* next = c->next; free(c); c = next; }
	free(p);
}

bool bigpic_has(const BigPic* p, int tile) { return p->tile[tile] != NULL; }
size_t bigpic_bytes(const BigPic* p) { return p->bytes; }

void bigpic_unpack(const BigPic* p, int tile, uint8_t* out, int stride)
{
	static uint8_t raw[RAW_MAX];
	int x0 = tile % p->tiles_x * T, y0 = tile / p->tiles_x * T;
	int w = p->w - x0 < T ? p->w - x0 : T, h = p->h - y0 < T ? p->h - y0 : T;
	const size_t n = (size_t)w * h;
	const uint8_t* in = p->tile[tile];
	if (!in)
	{
		for (int y = 0; y < h; y++) memset(out + (size_t)y * stride * 4, 0, (size_t)w * 4);
		return;
	}
	if (in[0] == PALETTE)
	{
		const uint32_t* table = (const uint32_t*)(in + 4);
		lz_unpack(in + 4 + 4 * ((size_t)in[1] + 1), raw, n);
		const uint8_t* r = raw;
		for (int y = 0; y < h; y++)
		{
			uint32_t* d = (uint32_t*)out + (size_t)y * stride;
			for (int x = 0; x < w; x++) d[x] = table[*r++];
		}
		return;
	}
	bool opaque = in[0] == OPAQUE16;
	lz_unpack(in + 4, raw, opaque ? n * 2 : n * 3);
	const uint8_t *r = raw, *a = raw + n * 2;
	for (int y = 0; y < h; y++)
	{
		uint8_t* d = out + (size_t)y * stride * 4;
		for (int x = 0; x < w; x++, d += 4, r += 2)
		{
			uint32_t c = r[0] | (uint32_t)r[1] << 8, red = c >> 11, green = c >> 5 & 63, blue = c & 31;
			d[0] = (uint8_t)(red << 3 | red >> 2);
			d[1] = (uint8_t)(green << 2 | green >> 4);
			d[2] = (uint8_t)(blue << 3 | blue >> 2);
			d[3] = opaque ? 255 : *a++;
		}
	}
}
