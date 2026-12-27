/* media/captions.h - subtitles from a file beside the video (.srt, .vtt). */
#pragma once
#include "rdx.h"

typedef struct {
    long long from, to; /* microseconds */
    char *text;         /* lines with \n between, without marks */
} Caption;
typedef struct {
    Caption *list;
    int count;
} Captions;

/* From the text of such a file: how many there are. */
int captions_read(Captions *c, const char *text);
/* For video.mp4 in the current folder: video.srt, video.vtt, or video.en.srt
   and the like. 1: found. */
int captions_for(Captions *c, const char *video);
/* What is to be shown at this time, or NULL. */
const char *captions_at(const Captions *c, long long time);
void captions_free(Captions *c);
