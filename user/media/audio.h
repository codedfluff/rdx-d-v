/* media/audio.h - sound files of every kind RDX knows (WAV, FLAC, MP3, Ogg
   Vorbis, Opus, M4A), all used in the same way: opened from memory, read as
   floating-point samples, and moved about in. */
#pragma once
#include "rdx.h"

typedef struct {
    char kind[12];                   /* "FLAC" */
    int rate, channels;
    i64 frames;                      /* samples for each channel; 0: not known */
    char title[200], artist[200], album[200], album_artist[200], genre[60], year[12];
    int track, disc;
    float gain;                      /* what the file says it should be played louder by, in dB (0: nothing) */
    unsigned char *cover;            /* a picture (JPEG, PNG), malloc'd, or NULL */
    size_t cover_len;
} AudioInfo;

typedef struct Audio Audio;

/* The bytes must stay as long as it is open. NULL: cannot be played (why
   says what the matter is). */
Audio *audio_open(const unsigned char *data, size_t len, const char **why);
const AudioInfo *audio_info(const Audio *a);
/* Up to `frames` samples for left and right, one after the other, from -1
   to 1 (a little more if the file was made too loud). 0: the end. */
int audio_read(Audio *a, float *stereo, int frames);
void audio_seek(Audio *a, i64 frame);
void audio_free(Audio *a);

/* Only what it is, without reading all of the file: 0, or -1. The picture
   is left out unless asked for. */
int audio_look(const char *path, AudioInfo *out, int cover);
void audio_info_free(AudioInfo *info);
/* Does the name end like one of these files? */
int audio_is_name(const char *name);

/* ---------------------------------------------------------------- inside */

typedef struct {
    void *(*open)(const unsigned char *data, size_t len, AudioInfo *info, const char **why);
    int (*read)(void *d, float *stereo, int frames);
    void (*seek)(void *d, i64 frame);
    void (*free)(void *d);
} AudioKind;
extern const AudioKind AUDIO_FLAC, AUDIO_MP3, AUDIO_VORBIS, AUDIO_OPUS;

/* How many samples an MP3 file of `size` bytes has, by its first frames. */
i64 mp3_length(const unsigned char *start, size_t len, i64 size, const AudioInfo *info);

/* Tags. "TITLE=..." lines as in FLAC, Ogg Vorbis and Opus. */
void audio_comments(const unsigned char *p, size_t len, AudioInfo *info);
void audio_tag(AudioInfo *info, const char *name, const char *value, size_t len);
void audio_picture_block(const unsigned char *p, size_t len, AudioInfo *info); /* (FLAC's) */

/* An Ogg file's packets. */
typedef struct {
    const unsigned char *data;
    size_t len, at;                  /* at: the next page */
    unsigned serial;
    int started;
    const unsigned char *body;       /* of the page now read */
    unsigned char lacing[256];
    int segments, segment;
    i64 granule;                     /* that page's: how far the sound is at its end */
    int last_page;
    unsigned char *joined;           /* a packet that goes over several pages */
    size_t joined_len, joined_room;
    int continued;
} Ogg;
void ogg_open(Ogg *o, const unsigned char *data, size_t len);
/* The next packet: 1, or 0 at the end. *granule: -1 unless it is the last
   that ends on its page. */
int ogg_packet(Ogg *o, const unsigned char **packet, size_t *len, i64 *granule);
/* Go to the last page that ends before `granule`. */
void ogg_seek(Ogg *o, i64 granule);
i64 ogg_end(const Ogg *o);           /* the last page's granule */
void ogg_close(Ogg *o);

/* The inverse modified cosine transform: n / 2 numbers become n, with
   out[i] = sum of in[k] * cos(2 pi / n * (i + 1/2 + n/4) * (k + 1/2)).
   n / 4 may have the factors 2, 3 and 5. */
typedef struct {
    int n;
    int factors[16], stages;
    float *turn;                     /* of the Fourier transform */
    float *twist;
    float *work;
} Mdct;
int mdct_new(Mdct *m, int n); /* 0, or -1 */
void mdct_free(Mdct *m);
void mdct_inverse(Mdct *m, const float *in, int stride, float *out);
