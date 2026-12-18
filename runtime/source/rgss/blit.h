#pragma once
#include <stddef.h>
#include <stdint.h>

/* Pixel loops without any Ruby or 3DS parts, so they can be tested on a PC. Pixels are RGBA bytes, straight alpha. */

typedef struct
{
	uint8_t* dpx; const uint8_t* spx;   /* spx isn't used by blit_packed_rows */
	const uint32_t* packed;             /* the source as pack_px wrote it */
	int dst_w, src_w, src_h, x0, x1, y0;   /* destination columns [x0, x1), first row */
	int dx, dy, dw, dh, sx, sy, sw, sh, opacity;   /* opacity 1..255 */
} CompositeJob;

/* Source-over of rows [r0, r1), counted from y0. Both are worker_fn's and touch only the pixel buffers.
 * blit_packed_rows needs dw == sw and dh == sh. */
void blit_rows(void* ctx, int r0, int r1);
void blit_packed_rows(void* ctx, int r0, int r1);

/* Run-length packing. Words the packed form of n pixels needs; writes it too if out isn't NULL. */
size_t pack_px(const uint32_t* px, size_t n, uint32_t* out);
/* The same into the pixels' own buffer. Only if pack_px says the packed form needs at most n words. */
size_t pack_px_in_place(uint32_t* px, size_t n);
void unpack_px(const uint32_t* in, uint32_t* px, size_t n);
