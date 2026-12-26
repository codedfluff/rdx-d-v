/* deflate.h - compressing data as gzip, zip and PNG do. (inflate.h undoes it.) */
#pragma once
#include "rdx.h"

/* malloc'd; *out_len says how long. NULL if there is no memory. level 1 (fast) to 9 (small). */
unsigned char *deflate_raw(const unsigned char *in, size_t len, int level, size_t *out_len);
unsigned char *gzip_compress(const unsigned char *in, size_t len, int level, size_t *out_len);
