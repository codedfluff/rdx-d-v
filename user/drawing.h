/* drawing.h - a picture made of layers, as Paint works on it: each layer has
   transparent parts, its own strength and way of mixing with those below; a
   part can be chosen, and everything can be undone. No window here. */
#pragma once
#include "image.h"

#define DRAW_LAYERS 32
#define DRAW_MOST 8192 /* pixels each way */
#define DRAW_TILE 64

/* Layers are kept in tiles of 64 x 64 that several states can share: a step
   to undo costs only the tiles that were painted on. */
typedef struct { int refs; unsigned px[DRAW_TILE * DRAW_TILE]; } DrawTile; /* 0xAARRGGBB, the colour not multiplied */
enum { DRAW_NORMAL, DRAW_MULTIPLY, DRAW_SCREEN, DRAW_DARKEN, DRAW_LIGHTEN, DRAW_ADD, DRAW_DIFFERENCE, DRAW_OVERLAY, DRAW_MODES };
extern const char *const DRAW_MODE_NAMES[DRAW_MODES];
typedef struct {
    char name[40];
    int hidden, strength, mode; /* strength: 0 to 255 */
    DrawTile **tiles;           /* NULL: nothing on it there */
} DrawLayer;
typedef struct {
    int w, h, count, now;       /* now: the layer that is painted on */
    DrawLayer layers[DRAW_LAYERS]; /* the lowest first */
    unsigned char *chosen;      /* w * h: how much each pixel is chosen; NULL: everything */
} DrawState;

typedef struct {
    DrawState s;
    DrawState *undo, *redo;     /* the oldest first */
    int undo_count, redo_count;
    int changes;                /* counts up with each change */
    /* a stroke or a shape under way */
    unsigned char *cover;
    int begun;
    int cx0, cy0, cx1, cy1;     /* where cover is not 0 */
    /* what floats: taken out of its layer, or pasted; put down where it is */
    unsigned *lift;             /* 0xAARRGGBB, lw * lh; NULL: nothing */
    unsigned *lshown;           /* the same at the size it is shown and put down at (lift itself, if that is its own) */
    int lw, lh, lx, ly, lshow_w, lshow_h;
    /* what has to be shown again */
    int x0, y0, x1, y1;
} Drawing;

int drawing_new(Drawing *d, int w, int h, unsigned paper); /* one layer; paper 0: transparent. 0, or -1: no memory */
void drawing_free(Drawing *d);
int drawing_tiles(void); /* how many tiles there are, of all drawings (for tests) */
int drawing_from(Drawing *d, const image *img);            /* a new one with this picture. 0, or -1 */

/* Before a change: what there is can be come back to. */
void drawing_step(Drawing *d);
int drawing_undo(Drawing *d);  /* 1 if there was something */
int drawing_redo(Drawing *d);
void drawing_touch(Drawing *d, int x, int y, int w, int h);

unsigned drawing_get(const DrawLayer *l, const DrawState *s, int x, int y);
void drawing_set(Drawing *d, int layer, int x, int y, unsigned v);

/* All layers together (and what floats) for a part of the picture:
   0xAARRGGBB into `to`, rows `stride` apart. */
void drawing_show(const Drawing *d, int x, int y, int w, int h, unsigned *to, int stride);
int drawing_flat(const Drawing *d, image *out); /* the whole. 0, or -1 */

/* ---- painting. A colour is 0xAARRGGBB. begin (makes a step), then any
   number of parts, end. What a stroke covers twice is not painted twice. ---- */
typedef struct { unsigned color; int erase, size, soft; /* soft: 0 a hard edge, to 100 */ } DrawBrush;
int drawing_begin(Drawing *d); /* 0, or -1: no memory, or the layer is hidden */
void drawing_line(Drawing *d, const DrawBrush *b, float x0, float y0, float x1, float y1);
enum { DRAW_LINE, DRAW_ARROW, DRAW_BOX, DRAW_ELLIPSE, DRAW_ROUND, DRAW_SHAPES };
/* The shape from corner to corner in place of the last one of this begin. */
void drawing_shape(Drawing *d, const DrawBrush *b, int shape, int filled, float x0, float y0, float x1, float y1);
/* From one colour to another along the line, over what is chosen. */
void drawing_gradient(Drawing *d, unsigned from, unsigned to, int round, float x0, float y0, float x1, float y1);
void drawing_end(Drawing *d);
/* Colour in what hangs together with (x, y) and is not further than `near`
   (0 to 255) from its colour; all: looking at all layers. */
void drawing_fill(Drawing *d, int x, int y, unsigned color, int near, int all);
/* Paint through a stencil (w * h, 0 to 255) at (x, y): writing. */
void drawing_stencil(Drawing *d, const unsigned char *cover, int w, int h, int x, int y, unsigned color);

/* ---- choosing a part. how: ---- */
enum { CHOOSE_NEW, CHOOSE_MORE, CHOOSE_LESS };
void drawing_choose_shape(Drawing *d, int how, int shape, int x0, int y0, int x1, int y1); /* DRAW_BOX or DRAW_ELLIPSE */
void drawing_choose_around(Drawing *d, int how, const float *xy, int points);
void drawing_choose_alike(Drawing *d, int how, int x, int y, int near, int all);
void drawing_choose_all(Drawing *d);
void drawing_choose_none(Drawing *d);
void drawing_choose_others(Drawing *d);
int drawing_chosen_box(const Drawing *d, int *x, int *y, int *w, int *h); /* 1; 0 (and everything) if nothing is */

/* ---- what floats ---- */
int drawing_lift(Drawing *d, int copy);           /* what is chosen, out of the layer (copy: it stays there, too). 0, or -1 */
int drawing_paste(Drawing *d, const image *img, int x, int y); /* on a layer of its own. 0, or -1 */
int drawing_lift_size(Drawing *d, int w, int h);  /* it gets this size. 0, or -1 */
void drawing_put_down(Drawing *d);
void drawing_drop(Drawing *d);                    /* forget it */
int drawing_copy(const Drawing *d, int all, image *out); /* what is chosen (or floats), of this layer or all */
void drawing_erase(Drawing *d);

/* ---- layers ---- */
int drawing_layer_add(Drawing *d, const char *name); /* above the one of now. 0, or -1 */
int drawing_layer_copy(Drawing *d);
void drawing_layer_remove(Drawing *d);
void drawing_layer_move(Drawing *d, int by);
int drawing_layer_join(Drawing *d);                /* with the one below. 0, or -1 */
void drawing_join_all(Drawing *d);

/* ---- the whole ---- */
enum { DRAW_TURN_RIGHT, DRAW_TURN_LEFT, DRAW_TURN_HALF, DRAW_MIRROR, DRAW_UPSIDE };
int drawing_turn(Drawing *d, int how);             /* only what floats, if something does */
int drawing_scale(Drawing *d, int w, int h);       /* the picture gets larger or smaller */
int drawing_paper(Drawing *d, int w, int h, int x, int y); /* only the paper; the old one's corner comes to (x, y) */
int drawing_crop(Drawing *d);                      /* to what is chosen */

/* ---- looks, of this layer where it is chosen ---- */
enum { DRAW_INVERT, DRAW_GREY, DRAW_LIGHT, DRAW_CONTRAST, DRAW_COLOR, DRAW_HUE, DRAW_BLUR, DRAW_SHARPEN, DRAW_LOOKS };
int drawing_look(Drawing *d, int look, int amount); /* -100 to 100 (the hue in degrees, -180 to 180; blur 1 to 50 pixels). 0, or -1 */

/* ---- files: OpenRaster (.ora), a zip with a PNG for each layer, which
   Krita, GIMP and others know ---- */
unsigned char *drawing_ora(const Drawing *d, size_t *len);
int drawing_from_ora(Drawing *d, const unsigned char *data, size_t len, char *error); /* error: 96 bytes */
