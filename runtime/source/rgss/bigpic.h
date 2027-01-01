#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Pictures too big to hold unpacked (a 2880x3072 map background is 34 MB): kept compressed in squares, so that
 * only the squares on screen are ever unpacked. No Ruby or 3DS parts, so it can be tested on a PC. */

#define BIGPIC_TILE 128   /* pixels a side; BITMAP_TILE must be the same */

typedef struct BigPic BigPic;

/* Reads a PNG (the kinds png.c reads). get is used for every allocation and may make room; free() frees. NULL if
 * it can't be read; *oom says if memory was why. */
BigPic* bigpic_load(const char* path, int* w, int* h, int* oom, void* (*get)(size_t));
void bigpic_free(BigPic* p);

/* Squares count from the top left, row by row. False if a square is fully transparent. */
bool bigpic_has(const BigPic* p, int tile);
/* Writes a square's RGBA pixels, rows `stride` pixels apart. A square of up to 256 colours comes back exactly;
 * others with the colours of a 16-bit texture. */
void bigpic_unpack(const BigPic* p, int tile, uint8_t* out, int stride);
size_t bigpic_bytes(const BigPic* p);   /* memory it holds */
