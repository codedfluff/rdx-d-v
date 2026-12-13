/* media/player.h - plays video and sound: reads MP4 (a whole file, or the
   pieces a streaming site sends), decodes ahead on threads of its own, and
   has the right picture ready at the right time. All times are in
   microseconds. The functions may be called from one thread (the program's
   window); they do not wait for the network or the decoders. */
#pragma once
#include "media/h264.h"

typedef struct Player Player;

/* Up to len bytes from byte `at` of the file into buf: how many there were
   (0: the end), -1: cannot. Called on the player's threads, may wait. */
typedef long long (*PlayerRead)(void *ctx, long long at, void *buf, size_t len);

Player *player_new(void);
/* Stop. Its threads must come back from `read` soon once this is called. */
void player_free(Player *p);

/* Play a whole file. */
void player_open(Player *p, PlayerRead read, void *ctx);

/* Or pieces: buffers that each take the pieces of one stream. */
int player_buffer(Player *p);       /* a new buffer's number, or -1 */
/* More data for a buffer; its times get `offset` added, and what is not
   within [from, to) is left out. 0; -1: not understood; -2: full. */
int player_append(Player *p, int buffer, const unsigned char *data, size_t len, long long offset, long long from, long long to);
void player_remove(Player *p, int buffer, long long from, long long to);
void player_buffer_reset(Player *p, int buffer); /* forget a half-sent piece */
void player_buffer_kinds(Player *p, int buffer, int *video, int *sound); /* what its tracks are */
/* All pieces are there (until the next one is added). */
void player_complete(Player *p, int complete);
void player_set_duration(Player *p, long long duration);
/* The stretches of time there is data for: their number, at most max.
   buffer -1: all that is needed to play. */
int player_ranges(Player *p, int buffer, long long (*out)[2], int max);

void player_play(Player *p, int play);
void player_seek(Player *p, long long time);
void player_speed(Player *p, int percent);
void player_volume(Player *p, int percent);  /* 0: muted */

typedef struct {
    int known;                /* what it is and how big: yes */
    int width, height;        /* 0: no picture */
    int has_sound;
    long long duration;       /* -1: not known */
    long long time;
    int playing, waiting;     /* waiting: would play, but the data is not there yet */
    int seeking, ended;
    int data;                 /* 0 nothing at this time, 1 only for now, 2 some, 3 plenty */
    int pictures, dropped;    /* decoded, and left out because there was no time */
    const char *error;        /* NULL: none */
} PlayerState;
void player_state(Player *p, PlayerState *out);

/* The size pictures are wanted in (they are made in it from then on). */
void player_size(Player *p, int width, int height);
/* Is there another picture to show than the last one drawn? */
int player_new_picture(Player *p);
/* Draw the picture for now, w x h, into pixels (0xRRGGBB; `stride` of them
   from row to row); only what is within the clip. 0: there is none. */
int player_draw(Player *p, unsigned *pixels, int stride, int x, int y, int w, int h, int clip_l, int clip_t, int clip_r, int clip_b);

/* A decoded picture as w x h pixels. */
void picture_pixels(const VideoPicture *v, unsigned *out, int w, int h);
