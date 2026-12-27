/* media/flacwrite.h - writing a FLAC file: sound without loss, in about half
   the space. It is written piece by piece, so it may be hours long. */
#pragma once
#include "rdx.h"

typedef struct FlacWriter FlacWriter;

/* 16-bit samples, 1 or 2 channels. title may be NULL. NULL: last_error says why. */
FlacWriter *flac_write(const char *path, int rate, int channels, const char *title);
/* `frames` more samples (for each channel, one after the other). 0, or -1: the disk is full. */
int flac_write_samples(FlacWriter *w, const short *samples, int frames);
/* Finish the file. 0, or -1. */
int flac_write_end(FlacWriter *w);
