/* Pixel loops: drawing one picture onto another, and run-length packing (see blit.h). */

#include <stdbool.h>
#include <string.h>

#include "rgss/blit.h"

static inline void blend(uint8_t* d, const uint8_t* s, int sa)
{
	if (sa == 255) { memcpy(d, s, 4); return; }
	int da = d[3] * (255 - sa) / 255;
	if (da == 0) { memcpy(d, s, 3); d[3] = (uint8_t)sa; return; }
	int oa = sa + da;
	d[0] = (uint8_t)((s[0] * sa + d[0] * da) / oa);
	d[1] = (uint8_t)((s[1] * sa + d[1] * da) / oa);
	d[2] = (uint8_t)((s[2] * sa + d[2] * da) / oa);
	d[3] = (uint8_t)oa;
}

/* n pixels of s onto d. */
static void blend_span(uint8_t* d, const uint8_t* s, int n, int opacity)
{
	if (opacity == 255)
	{
		for (; n > 0; n--, d += 4, s += 4)
			if (s[3]) blend(d, s, s[3]);
		return;
	}
	for (; n > 0; n--, d += 4, s += 4)
	{
		int sa = s[3] * opacity / 255;
		if (sa) blend(d, s, sa);
	}
}

/* The 3DS's CPU has no divide instruction, so none of these loops divide to find a pixel's place. */
void blit_rows(void* ctx, int r0, int r1)
{
	const CompositeJob* j = ctx;
	const int step = j->sw / j->dw, rem = j->sw % j->dw;
	for (int y = j->y0 + r0; y < j->y0 + r1; y++)
	{
		int srcy = j->sy + (int)((long long)(y - j->dy) * j->sh / j->dh);
		if (srcy < 0 || srcy >= j->src_h) continue;
		uint8_t* d = j->dpx + ((size_t)y * j->dst_w + j->x0) * 4;
		const uint8_t* row = j->spx + (size_t)srcy * j->src_w * 4;
		if (j->sw == j->dw)
		{
			int from = j->sx + (j->x0 - j->dx), n = j->x1 - j->x0;
			if (from < 0) { d += (size_t)-from * 4; n += from; from = 0; }
			if (n > j->src_w - from) n = j->src_w - from;
			if (n > 0) blend_span(d, row + (size_t)from * 4, n, j->opacity);
			continue;
		}
		/* sx + (x - dx) * sw / dw, kept as a whole part and a remainder */
		long long start = (long long)(j->x0 - j->dx) * j->sw;
		int srcx = j->sx + (int)(start / j->dw), part = (int)(start % j->dw);
		for (int x = j->x0; x < j->x1; x++, d += 4)
		{
			if (srcx >= 0 && srcx < j->src_w)
			{
				const uint8_t* s = row + (size_t)srcx * 4;
				int sa = s[3] * j->opacity / 255;
				if (sa) blend(d, s, sa);
			}
			srcx += step;
			part += rem;
			if (part >= j->dw) { part -= j->dw; srcx++; }
		}
	}
}

/* ---- packing. A packed stream is words: a header with the top bit set is a run (low bits: length) followed
 * by the pixel; without it, a count of literal pixels that follow. */

#define RUN_BIT 0x80000000u
#define MIN_RUN 3

size_t pack_px(const uint32_t* px, size_t n, uint32_t* out)
{
	size_t o = 0, i = 0, lit = 0;   /* lit: first pixel of the literals not yet written */
	while (i < n)
	{
		size_t r = i + 1;
		while (r < n && px[r] == px[i]) r++;
		if (r - i >= MIN_RUN)
		{
			if (i > lit)
			{
				if (out) { out[o] = (uint32_t)(i - lit); memcpy(out + o + 1, px + lit, (i - lit) * 4); }
				o += 1 + (i - lit);
			}
			if (out) { out[o] = RUN_BIT | (uint32_t)(r - i); out[o + 1] = px[i]; }
			o += 2;
			lit = r;
		}
		i = r;
	}
	if (n > lit)
	{
		if (out) { out[o] = (uint32_t)(n - lit); memcpy(out + o + 1, px + lit, (n - lit) * 4); }
		o += 1 + (n - lit);
	}
	return o;
}

/* The packed form never gets ahead of what has been read by more than one word: a header for literals costs one,
 * but the run before them saved at least one. So only the first literals, without a run before them, move up, onto
 * the first pixel of the run that follows, which is kept in v. */
size_t pack_px_in_place(uint32_t* px, size_t n)
{
	size_t o = 0, i = 0, lit = 0;
	while (i < n)
	{
		const uint32_t v = px[i];
		size_t r = i + 1;
		while (r < n && px[r] == v) r++;
		if (r - i >= MIN_RUN)
		{
			if (i > lit)
			{
				memmove(px + o + 1, px + lit, (i - lit) * 4);
				px[o] = (uint32_t)(i - lit);
				o += 1 + (i - lit);
			}
			px[o] = RUN_BIT | (uint32_t)(r - i);
			px[o + 1] = v;
			o += 2;
			lit = r;
		}
		i = r;
	}
	if (n > lit)
	{
		memmove(px + o + 1, px + lit, (n - lit) * 4);
		px[o] = (uint32_t)(n - lit);
		o += 1 + (n - lit);
	}
	return o;
}

void unpack_px(const uint32_t* in, uint32_t* px, size_t n)
{
	size_t o = 0;
	while (o < n)
	{
		uint32_t h = *in++;
		size_t c = h & ~RUN_BIT;
		if (h & RUN_BIT) { uint32_t v = *in++; for (size_t k = 0; k < c; k++) px[o + k] = v; }
		else { memcpy(px + o, in, c * 4); in += c; }
		o += c;
	}
}

void blit_packed_rows(void* ctx, int r0, int r1)
{
	const CompositeJob* j = ctx;
	const int W = j->src_w;
	/* Source rows and columns to draw, and how far it is from there to the destination. */
	const int to_y = j->dy - j->sy, to_x = j->dx - j->sx;
	int sy0 = j->y0 + r0 - to_y, sy1 = j->y0 + r1 - to_y, sx0 = j->x0 - to_x, sx1 = j->x1 - to_x;
	if (sy0 < 0) sy0 = 0;
	if (sy1 > j->src_h) sy1 = j->src_h;
	if (sx0 < 0) sx0 = 0;
	if (sx1 > W) sx1 = W;
	if (sy0 >= sy1 || sx0 >= sx1) return;

	const size_t first = (size_t)sy0 * W, end = (size_t)sy1 * W;
	const uint32_t* in = j->packed;
	int row = sy0;           /* the row being drawn */
	size_t row_at = first;   /* where it starts */
	for (size_t o = 0; o < end; )
	{
		const uint32_t h = *in++;
		const bool run = h & RUN_BIT;
		const size_t next = o + (h & ~RUN_BIT);
		const uint32_t* data = in;
		in += run ? 1 : next - o;
		const uint8_t* colour = (const uint8_t*)data;
		const int run_a = run ? colour[3] * j->opacity / 255 : 1;
		if (next > first && run_a)   /* transparent runs are passed over whole */
		{
			size_t at = o > first ? o : first;
			const size_t stop = next < end ? next : end;
			while (at < stop)
			{
				while (at >= row_at + W) { row_at += W; row++; }
				const size_t line_end = row_at + W < stop ? row_at + W : stop;
				int x0 = (int)(at - row_at), x1 = (int)(line_end - row_at);
				if (x0 < sx0) x0 = sx0;
				if (x1 > sx1) x1 = sx1;
				if (x0 < x1)
				{
					uint8_t* d = j->dpx + ((size_t)(row + to_y) * j->dst_w + x0 + to_x) * 4;
					if (run) for (int x = x0; x < x1; x++, d += 4) blend(d, colour, run_a);
					else blend_span(d, (const uint8_t*)(data + (row_at + x0 - o)), x1 - x0, j->opacity);
				}
				at = line_end;
			}
		}
		o = next;
	}
}
