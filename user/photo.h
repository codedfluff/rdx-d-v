/* photo.h - working on photographs: writing JPEG files, and corrections that
   are only a list of numbers until the picture is made (so that they can be
   changed again). */
#pragma once
#include "image.h"

/* A JPEG file (baseline), quality 1 to 100; `exif`: a file whose camera
   details are taken over (without its turn), or NULL. To be freed; NULL: no
   memory. The pixels are 0xRRGGBB, rows `stride` apart. */
unsigned char *jpeg_encode(const unsigned *px, int w, int h, int stride, int quality, const unsigned char *exif, size_t exif_len, size_t *len);

typedef struct {
    int turn, flip;             /* quarter turns to the right; then left and right changed */
    float straighten;           /* degrees to the right, -45 to 45; what sticks out is cut */
    float left, top, right, bottom; /* what is kept, 0 to 1 of the turned picture; all 0: everything */
    /* -100 to 100 */
    float light, contrast, highlights, shadows, warmth, tint, color, sharp, corners;
    int style;                  /* 0, or one of PHOTO_STYLES */
} PhotoEdit;
extern const char *const PHOTO_STYLES[]; /* names; ends with NULL */
int photo_changed(const PhotoEdit *e);

/* The picture with the corrections, no larger than most x most (0: as large
   as it gets). 0, or -1: no memory. */
int photo_make(const image *from, const PhotoEdit *e, int most, image *out);
/* How large it will be in full size. */
void photo_size(const image *from, const PhotoEdit *e, int *w, int *h);
/* What makes it look right by itself: light, contrast and warmth, from what is in it. */
void photo_auto(const image *from, PhotoEdit *e);
/* A smaller one (the mean of the pixels), at most w x h, never larger than it is. */
int photo_small(const image *from, int w, int h, image *out);
