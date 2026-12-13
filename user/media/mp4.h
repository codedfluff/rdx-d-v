/* media/mp4.h - reading MP4 files: what tracks there are, and where the
   data of each picture or piece of sound is. Whole files, and the pieces
   ("fragments") that streaming sites send. */
#pragma once

#define MP4_TRACKS 8
#define MP4_OTHER 0
#define MP4_H264 1
#define MP4_AAC 2

typedef struct {
    int id, kind;
    char format[5];                     /* the name in the file: "avc1", "mp4a", ... */
    int video;                          /* pictures (else sound, or something else) */
    int width, height;
    unsigned scale;                     /* units of time per second */
    unsigned char *config;              /* what the decoder needs first */
    size_t config_len;
    long long shift;                    /* taken off every time (the edit list), in its units */
    unsigned each_time, each_size, each_flags; /* fragments: when a sample does not say */
    long long next;                     /* fragments: when the next one starts, if it does not say */
} Mp4Track;

typedef struct {
    Mp4Track tracks[MP4_TRACKS];
    int count;
    long long duration;                 /* in microseconds; 0: not said */
    const char *error;
} Mp4;

typedef struct {
    int track;                          /* number in tracks[] */
    long long decode, show, duration;   /* in microseconds */
    long long at;                       /* where its data is, from the start of the file */
    unsigned size;
    int key;                            /* can be decoded without the ones before */
} Mp4Sample;

/* Called for each sample, in the order of the file's tables. Not 0: stop. */
typedef int (*Mp4Each)(void *ctx, const Mp4Sample *s);

/* The size of the box that starts at p (0: more than len is needed to tell;
   -1: not a box). type gets its name. A box to the end of the file: huge. */
long long mp4_box(const unsigned char *p, size_t len, char type[5]);
/* A whole "moov" box: the tracks, and their samples if it lists them. */
int mp4_moov(Mp4 *m, const unsigned char *box, size_t len, Mp4Each each, void *ctx);
/* A whole "moof" box that starts at byte `at`: the samples of a fragment. */
int mp4_moof(Mp4 *m, const unsigned char *box, size_t len, long long at, Mp4Each each, void *ctx);
void mp4_free(Mp4 *m);
