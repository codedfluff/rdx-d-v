/* png.h - writing pictures as PNG files. (Reading them: image.h.) */
#pragma once
#include "rdx.h"

/* Save part of a canvas as a PNG file. 0, or -1 if it could not be written
   or there was not enough memory. */
int png_save(const char *path, const canvas *c, int x, int y, int w, int h);
