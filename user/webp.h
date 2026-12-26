/* webp.h - WebP pictures (used by image.c: call image_decode). */
#pragma once
#include "image.h"

int webp_sniff(const unsigned char *data, size_t len);
int webp_decode(const unsigned char *data, size_t len, image *out, char *error);
