/* png.h - writing pictures as PNG files. (Reading them: image.h.) */
#pragma once
#include "rdx.h"

/* Save part of a canvas as a PNG file. 0, or -1 if it could not be written
   or there was not enough memory. */
/* A PNG file of w x h pixels (rows `stride` apart), to be freed; NULL: no
   memory. With alpha they are 0xAARRGGBB, else 0xRRGGBB. */
unsigned char *png_encode(const unsigned *px, int w, int h, int stride, int alpha, size_t *len);
int png_save(const char *path, const canvas *c, int x, int y, int w, int h);
