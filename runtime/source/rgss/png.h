#pragma once
#include <stdint.h>

/* Reads an 8-bit (or palette) non-interlaced PNG as RGBA, row by row, so that besides the picture itself it only
 * needs about 100 KB. Only for pictures of at least min_pixels. NULL if it isn't one of those, is damaged, or memory is short (*oom says if that's why). */
uint8_t* png_load(const char* path, int* w, int* h, int* oom, long min_pixels);
