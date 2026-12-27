/* media/stretch.h - sound faster or slower without its tones going up or
   down: it is cut into short pieces that overlap, each taken from where it
   goes on best from the one before (WSOLA). Two channels, 16 bits. */
#pragma once
#include "rdx.h"

#define STRETCH_HOP 512
#define STRETCH_LOOK 256
#define STRETCH_KEEP 8192
#define STRETCH_MOST 6144 /* frames that can come out for 1024 that go in (at 25 %) */

typedef struct {
    short in[STRETCH_KEEP][2];
    int have;           /* frames in `in` */
    double at;          /* where the next piece should come from */
    int next;           /* where the last piece would go on (-1: there is none) */
} Stretch;

void stretch_reset(Stretch *s);
/* n frames (at most 1024) go in, percent from 25 to 400; out has room for
   STRETCH_MOST. How many came out: maybe none yet. */
int stretch(Stretch *s, const short *in, int n, int percent, short *out);
/* Frames that went in and have not been used yet. */
int stretch_held(const Stretch *s);
