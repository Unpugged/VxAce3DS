#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The size of a PNG, from its first bytes. False if it isn't one. */
bool png_size(const char* path, int* w, int* h);

/* Reads an 8-bit (or palette) non-interlaced PNG as RGBA, row by row, so that besides the picture itself it only
 * needs about 100 KB. NULL if it isn't one of those, is damaged, or memory is short (*oom says if that's why). */
uint8_t* png_load(const char* path, int* w, int* h, int* oom);

/* The same, handing over `rows` rows at a time (fewer at the end) instead of returning the picture. The pixels are only
 * there during the call; returning false stops, as if memory was short. get allocates and may make room. */
typedef bool (*png_band_fn)(void* ctx, int w, int h, int y, int rows, const uint8_t* px);
bool png_bands(const char* path, int rows, png_band_fn fn, void* ctx, int* w, int* h, int* oom, void* (*get)(size_t));
