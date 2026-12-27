/* draw2d.h - drawing with paths, colours, gradients, patterns and pictures,
   in the way of the web's canvas: a transform, a clip, line ends and joins,
   dashes, shadows and all the ways of putting one thing over another. The
   edges are soft. Pixels are 0xAARRGGBB (AA 255: solid; colours not
   multiplied with it). */
#pragma once
#include "rdx.h"

typedef struct Draw2D Draw2D;
typedef struct D2Shape D2Shape; /* a path; curves are lines by the time they are in it */
typedef struct D2Paint D2Paint; /* a gradient or a pattern, counted */

Draw2D *d2_new(unsigned *px, int w, int h); /* px stays the caller's */
void d2_free(Draw2D *d);
void d2_pixels(Draw2D *d, unsigned *px, int w, int h); /* others, and everything as at first */
void d2_save(Draw2D *d);
void d2_restore(Draw2D *d);
void d2_target(Draw2D *d, unsigned *px); /* other pixels, all else as it is */
int d2_depth(const Draw2D *d); /* how many are saved */

enum { D2_ALPHA, D2_WIDTH, D2_MITER, D2_CAP /* 0 butt, 1 round, 2 square */, D2_JOIN /* 0 miter, 1 round, 2 bevel */, D2_DASH_AT, D2_OP, D2_SMOOTH,
       D2_SHADOW_X, D2_SHADOW_Y, D2_SHADOW_BLUR, D2_NUMBERS };
extern const char *const D2_OPS[]; /* the names of the web, for D2_OP; ends with NULL */
void d2_set(Draw2D *d, int what, double v);
double d2_get(const Draw2D *d, int what);
void d2_dash(Draw2D *d, const double *lengths, int n); /* (at most 16) */
int d2_dashes(const Draw2D *d, double *lengths);
void d2_color(Draw2D *d, int stroke, unsigned color);
void d2_shadow(Draw2D *d, unsigned color);
void d2_paint(Draw2D *d, int stroke, D2Paint *p); /* (keeps it) */

/* x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5 */
void d2_matrix(const Draw2D *d, double m[6]);
void d2_matrix_set(Draw2D *d, const double m[6]);
void d2_transform(Draw2D *d, const double m[6]); /* before the one there is */

/* Gradients: 1 from (v0,v1) to (v2,v3); 2 from the circle (v0,v1,v2) to
   (v3,v4,v5); 3 around (v1,v2) from the angle v0. Patterns: repeat 1 across,
   2 down, 3 both; the pixels are copied. */
D2Paint *d2_gradient(int kind, const double *v);
void d2_stop(D2Paint *p, double at, unsigned color);
D2Paint *d2_pattern(const unsigned *px, int w, int h, int repeat);
void d2_pattern_matrix(D2Paint *p, const double m[6]);
void d2_paint_free(D2Paint *p);

/* Paths: what is added goes through m first (NULL: as it is). */
D2Shape *d2_shape(void);
void d2_shape_free(D2Shape *s);
void d2_shape_add(D2Shape *s, const D2Shape *more, const double *m);
D2Shape *d2_path(Draw2D *d); /* the current one; it is in pixels: add with the matrix there is */
void d2_begin(D2Shape *s);
void d2_move(D2Shape *s, const double *m, double x, double y);
void d2_line(D2Shape *s, const double *m, double x, double y);
void d2_curve(D2Shape *s, const double *m, double x1, double y1, double x2, double y2, double x, double y);
void d2_quad(D2Shape *s, const double *m, double x1, double y1, double x, double y);
void d2_ellipse(D2Shape *s, const double *m, double x, double y, double rx, double ry, double turn, double from, double to, int backwards);
void d2_arc_to(D2Shape *s, const double *m, double x1, double y1, double x2, double y2, double r);
void d2_box(D2Shape *s, const double *m, double x, double y, double w, double h, const double r[8]); /* r: across and down for each corner, or NULL */
void d2_close(D2Shape *s);

/* Drawing. A shape is in the user's measure; NULL is the current path. */
void d2_fill(Draw2D *d, const D2Shape *s, int even_odd);
void d2_stroke(Draw2D *d, const D2Shape *s);
void d2_clip(Draw2D *d, const D2Shape *s, int even_odd);
int d2_inside(Draw2D *d, const D2Shape *s, double x, double y, int even_odd, int stroke); /* (x, y in pixels) */
void d2_clear_box(Draw2D *d, double x, double y, double w, double h);
void d2_fill_box(Draw2D *d, double x, double y, double w, double h);
void d2_fill_lines(Draw2D *d, const float *xyxy, int n); /* the outlines of letters, in pixels */
void d2_picture(Draw2D *d, const unsigned *px, int pw, int ph, double sx, double sy, double sw, double sh, double x, double y, double w, double h);
