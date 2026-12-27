/* draw2d.c - see draw2d.h. How areas and lines become pixels is in
   pdf/raster.c, which the PDF viewer shares. */
#include "draw2d.h"
#include "libc/math.h"

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
static double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
#include "pdf/raster.c"

/* The first ones are the blend modes of raster.c, in its order. */
const char *const D2_OPS[] = {"source-over", "multiply", "screen", "overlay", "darken", "lighten", "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion",
                              "hue", "saturation", "color", "luminosity", "source-in", "source-out", "source-atop", "destination-over", "destination-in", "destination-out", "destination-atop",
                              "lighter", "copy", "xor", NULL};
enum { OP_SOURCE_IN = B_COUNT, OP_SOURCE_OUT, OP_SOURCE_ATOP, OP_DEST_OVER, OP_DEST_IN, OP_DEST_OUT, OP_DEST_ATOP, OP_LIGHTER, OP_COPY, OP_XOR };

static const int never;

/* ---------------------------------------------------------------- gradients and patterns */

#define STEPS 512
struct Shade {
    int refs, kind;          /* 1 to 3: gradients; 4: a pattern */
    double v[6];
    struct { double at; unsigned color; } stop[64];
    int stops, ready;
    unsigned colors[STEPS + 1];
    int w, h, repeat;
    Mat own, back;           /* a pattern's matrix, and the way back */
    int whole;               /* drawn pixel for pixel */
    unsigned px[];
};
struct D2Paint { struct Shade s; };

D2Paint *d2_gradient(int kind, const double *v) {
    D2Paint *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->s.refs = 1, p->s.kind = kind;
    memcpy(p->s.v, v, sizeof(double) * (kind == 1 ? 4 : kind == 2 ? 6 : 3));
    return p;
}

void d2_stop(D2Paint *p, double at, unsigned color) {
    struct Shade *s = &p->s;
    if (s->stops == 64) return;
    int i = s->stops++;
    for (; i && s->stop[i - 1].at > at; i--) s->stop[i] = s->stop[i - 1];
    s->stop[i].at = at, s->stop[i].color = color;
    s->ready = 0;
}

D2Paint *d2_pattern(const unsigned *px, int w, int h, int repeat) {
    if (w <= 0 || h <= 0) return NULL;
    D2Paint *p = calloc(1, sizeof(*p) + (size_t)w * (size_t)h * 4);
    if (!p) return NULL;
    p->s.refs = 1, p->s.kind = 4, p->s.w = w, p->s.h = h, p->s.repeat = repeat;
    p->s.own = p->s.back = SAME;
    memcpy(p->s.px, px, (size_t)w * (size_t)h * 4);
    return p;
}
static Mat mat_from(const double m[6]) { return (Mat){m[0], m[1], m[2], m[3], m[4], m[5]}; }
void d2_pattern_matrix(D2Paint *p, const double m[6]) {
    Mat a = mat_from(m), b;
    if (mat_back(&a, &b)) p->s.own = a, p->s.back = b;
}
void d2_paint_free(D2Paint *p) {
    if (p && --p->s.refs == 0) free(p);
}

static void shade_prepare(struct Shade *s) {
    if (s->ready || s->kind > 3) return;
    s->ready = 1;
    for (int i = 0; i <= STEPS; i++) {
        double t = (double)i / STEPS;
        int k = 0;
        while (k < s->stops && s->stop[k].at <= t) k++;
        if (!s->stops) s->colors[i] = 0;
        else if (!k) s->colors[i] = s->stop[0].color;
        else if (k == s->stops) s->colors[i] = s->stop[k - 1].color;
        else {
            unsigned p = s->stop[k - 1].color, q = s->stop[k].color, out = 0;
            double f = (t - s->stop[k - 1].at) / (s->stop[k].at - s->stop[k - 1].at);
            for (int b = 24; b >= 0; b -= 8) out |= (unsigned)((p >> b & 255) + ((double)(q >> b & 255) - (double)(p >> b & 255)) * f + 0.5) << b;
            s->colors[i] = out;
        }
    }
}

static unsigned shade_at(const struct Shade *s, double x, double y) {
    const double *v = s->v;
    double t;
    if (s->kind == 4) {
        if (!s->whole) x -= 0.5, y -= 0.5;
        double fx = floor(x), fy = floor(y);
        if (!(fabs(fx) < 1e9 && fabs(fy) < 1e9)) return 0;
        int i = (int)fx, j = (int)fy, n = s->whole ? 1 : 2;
        unsigned c[4] = {0, 0, 0, 0};
        for (int k = 0; k < n * n; k++) {
            int a = i + k % n, b = j + k / n;
            if (s->repeat & 1) a %= s->w, a += a < 0 ? s->w : 0;
            if (s->repeat & 2) b %= s->h, b += b < 0 ? s->h : 0;
            if (a >= 0 && b >= 0 && a < s->w && b < s->h) c[k] = s->px[(size_t)b * (size_t)s->w + (size_t)a];
        }
        if (s->whole) return c[0];
        unsigned tx = (unsigned)((x - fx) * 256), ty = (unsigned)((y - fy) * 256);
        return between(between(c[0], c[1], tx), between(c[2], c[3], tx), ty);
    }
    if (s->kind == 1) {
        double dx = v[2] - v[0], dy = v[3] - v[1], len = dx * dx + dy * dy;
        if (!(len > 0)) return 0;
        t = ((x - v[0]) * dx + (y - v[1]) * dy) / len;
    } else if (s->kind == 3) {
        t = (atan2(y - v[2], x - v[1]) - v[0]) / (2 * M_PI);
        t -= floor(t);
    } else {
        /* the largest t whose circle goes through the point */
        double cx = v[3] - v[0], cy = v[4] - v[1], dr = v[5] - v[2], px = x - v[0], py = y - v[1];
        double a = cx * cx + cy * cy - dr * dr, b = px * cx + py * cy + v[2] * dr, c = px * px + py * py - v[2] * v[2];
        if (cx == 0 && cy == 0 && dr == 0) return 0;
        if (fabs(a) < 1e-12) {
            if (b == 0) return 0;
            t = c / (2 * b);
            if (v[2] + t * dr < 0) return 0;
        } else {
            double root = b * b - a * c;
            if (root < 0) return 0;
            root = sqrt(root);
            double t1 = (b + root) / a, t2 = (b - root) / a;
            if (t1 < t2) t = t1, t1 = t2, t2 = t;
            if (v[2] + t1 * dr >= 0) t = t1;
            else if (v[2] + t2 * dr >= 0) t = t2;
            else return 0;
        }
    }
    if (!(t > 0)) t = 0;
    return s->colors[t >= 1 ? STEPS : (int)(t * STEPS + 0.5)];
}

/* ---------------------------------------------------------------- the state */

typedef struct {
    Mat m;
    Clip *clip;
    unsigned color[2], shadow;
    D2Paint *paint[2];
    double number[D2_NUMBERS];
    double dash[16];
    int dashes;
} State;

struct D2Shape { Path p; };

struct Draw2D {
    Layer to;
    State *s;                /* the last one is in use */
    int depth, room;
    D2Shape path;
};

static State *now(const Draw2D *d) { return &d->s[d->depth]; }

static void state_drop(State *s) {
    clip_drop(s->clip);
    d2_paint_free(s->paint[0]);
    d2_paint_free(s->paint[1]);
}

void d2_pixels(Draw2D *d, unsigned *px, int w, int h) {
    for (int i = 0; i <= d->depth; i++) state_drop(&d->s[i]);
    d->to = (Layer){0, 0, w, h, px};
    d->depth = 0;
    State *s = now(d);
    memset(s, 0, sizeof(*s));
    s->m = SAME;
    s->clip = clip_new(0, 0, w, h, 0);
    s->color[0] = s->color[1] = 0xFF000000u;
    s->number[D2_ALPHA] = s->number[D2_WIDTH] = s->number[D2_SMOOTH] = 1;
    s->number[D2_MITER] = 10;
    d2_begin(&d->path);
}

Draw2D *d2_new(unsigned *px, int w, int h) {
    Draw2D *d = calloc(1, sizeof(*d));
    if (!d || !(d->s = calloc(8, sizeof(State)))) {
        free(d);
        return NULL;
    }
    d->room = 8;
    d2_pixels(d, px, w, h);
    return d;
}

void d2_free(Draw2D *d) {
    if (!d) return;
    for (int i = 0; i <= d->depth; i++) state_drop(&d->s[i]);
    path_free(&d->path.p);
    free(d->s);
    free(d);
}

void d2_save(Draw2D *d) {
    if (d->depth + 1 == d->room) {
        State *s = d->room >= 100000 ? NULL : realloc(d->s, sizeof(State) * (size_t)d->room * 2);
        if (!s) return;
        d->s = s;
        d->room *= 2;
    }
    State *s = &d->s[d->depth + 1];
    *s = *now(d);
    clip_keep(s->clip);
    for (int i = 0; i < 2; i++) if (s->paint[i]) s->paint[i]->s.refs++;
    d->depth++;
}
void d2_restore(Draw2D *d) {
    if (d->depth) state_drop(&d->s[d->depth--]);
}
void d2_target(Draw2D *d, unsigned *px) { d->to.px = px; }
int d2_depth(const Draw2D *d) { return d->depth; }

void d2_set(Draw2D *d, int what, double v) { now(d)->number[what] = v; }
double d2_get(const Draw2D *d, int what) { return now(d)->number[what]; }
void d2_dash(Draw2D *d, const double *lengths, int n) {
    State *s = now(d);
    s->dashes = n > 16 ? 16 : n;
    memcpy(s->dash, lengths, sizeof(double) * (size_t)s->dashes);
}
int d2_dashes(const Draw2D *d, double *lengths) {
    memcpy(lengths, now(d)->dash, sizeof(double) * (size_t)now(d)->dashes);
    return now(d)->dashes;
}
void d2_color(Draw2D *d, int stroke, unsigned color) {
    State *s = now(d);
    s->color[stroke] = color;
    d2_paint_free(s->paint[stroke]);
    s->paint[stroke] = NULL;
}
void d2_shadow(Draw2D *d, unsigned color) { now(d)->shadow = color; }
void d2_paint(Draw2D *d, int stroke, D2Paint *p) {
    p->s.refs++;
    d2_color(d, stroke, 0);
    now(d)->paint[stroke] = p;
}
void d2_matrix(const Draw2D *d, double m[6]) {
    const Mat *a = &now(d)->m;
    m[0] = a->a, m[1] = a->b, m[2] = a->c, m[3] = a->d, m[4] = a->e, m[5] = a->f;
}
void d2_matrix_set(Draw2D *d, const double m[6]) { now(d)->m = mat_from(m); }
void d2_transform(Draw2D *d, const double m[6]) { now(d)->m = mat_mul(mat_from(m), now(d)->m); }

/* ---------------------------------------------------------------- paths */

D2Shape *d2_shape(void) { return calloc(1, sizeof(D2Shape)); }
void d2_shape_free(D2Shape *s) {
    if (s) path_free(&s->p), free(s);
}
D2Shape *d2_path(Draw2D *d) { return &d->path; }
void d2_begin(D2Shape *s) { s->p.n = s->p.parts = 0; }

static Pt through(const double *m, double x, double y) { return m ? (Pt){m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]} : (Pt){x, y}; }
static double size_of(const double *m) { return m ? sqrt(fabs(m[0] * m[3] - m[1] * m[2])) : 1; }

void d2_move(D2Shape *s, const double *m, double x, double y) {
    Pt p = through(m, x, y);
    if (isfinite(p.x) && isfinite(p.y)) path_move(&s->p, p.x, p.y);
}
/* After a part is closed the next line begins where that part began. */
static void go_on(D2Shape *s) {
    Path *p = &s->p;
    if (!p->parts || !p->closed[p->parts - 1]) return;
    Pt at = p->p[p->start[p->parts - 1]];
    path_move(p, at.x, at.y);
}
static void line_to(D2Shape *s, Pt p) {
    if (!isfinite(p.x) || !isfinite(p.y)) return;
    go_on(s);
    if (!s->p.parts) path_move(&s->p, p.x, p.y);
    else path_point(&s->p, p.x, p.y);
}
void d2_line(D2Shape *s, const double *m, double x, double y) { line_to(s, through(m, x, y)); }
void d2_curve(D2Shape *s, const double *m, double x1, double y1, double x2, double y2, double x, double y) {
    Pt a = through(m, x1, y1), b = through(m, x2, y2), c = through(m, x, y);
    if (!s->p.parts) path_move(&s->p, a.x, a.y);
    go_on(s);
    path_curve(&s->p, m ? 1 : 4, a.x, a.y, b.x, b.y, c.x, c.y);
}
static int last_point(const D2Shape *s, Pt *p) {
    const Path *o = &s->p;
    if (!o->parts || !o->n) return 0;
    *p = o->closed[o->parts - 1] ? o->p[o->start[o->parts - 1]] : o->p[o->n - 1];
    return 1;
}
void d2_quad(D2Shape *s, const double *m, double x1, double y1, double x, double y) {
    Pt a, b = through(m, x1, y1), c = through(m, x, y);
    if (!last_point(s, &a)) path_move(&s->p, b.x, b.y), a = b;
    go_on(s);
    path_curve(&s->p, m ? 1 : 4, a.x + (b.x - a.x) * 2 / 3, a.y + (b.y - a.y) * 2 / 3, c.x + (b.x - c.x) * 2 / 3, c.y + (b.y - c.y) * 2 / 3, c.x, c.y);
}
void d2_ellipse(D2Shape *s, const double *m, double x, double y, double rx, double ry, double turn, double from, double to, int backwards) {
    double way = to - from, round = 2 * M_PI;
    if (!isfinite(x + y + rx + ry + turn + from + to)) return;
    if (!backwards) {
        if (way >= round) way = round;
        else if ((way = fmod(way, round)) < 0) way += round;
    } else {
        if (way <= -round) way = -round;
        else if ((way = fmod(way, round)) > 0) way -= round;
    }
    double big = (rx > ry ? rx : ry) * size_of(m) * (m ? 1 : 4), c = cos(turn), t = sin(turn);
    int n = 1 + (int)(fabs(way) * sqrt(big < 1e6 ? big : 1e6) * 0.9 + fabs(way) * 2);
    if (n > 2000) n = 2000;
    for (int i = 0; i <= n; i++) {
        double a = from + way * i / n, u = rx * cos(a), v = ry * sin(a);
        line_to(s, through(m, x + u * c - v * t, y + u * t + v * c));
        if (way == 0) break;
    }
}
void d2_arc_to(D2Shape *s, const double *m, double x1, double y1, double x2, double y2, double r) {
    Pt p;
    double x0, y0;
    if (!last_point(s, &p)) {
        d2_move(s, m, x1, y1);
        return;
    }
    if (m) { /* back into the user's measure */
        Mat a = mat_from(m), b;
        if (!mat_back(&a, &b)) return;
        x0 = mat_x(&b, p.x, p.y), y0 = mat_y(&b, p.x, p.y);
    } else x0 = p.x, y0 = p.y;
    double ax = x0 - x1, ay = y0 - y1, bx = x2 - x1, by = y2 - y1, la = sqrt(ax * ax + ay * ay), lb = sqrt(bx * bx + by * by), cross = ax * by - ay * bx;
    if (r == 0 || la < 1e-9 || lb < 1e-9 || fabs(cross) < 1e-9 * la * lb) {
        d2_line(s, m, x1, y1);
        return;
    }
    ax /= la, ay /= la, bx /= lb, by /= lb;
    double half = acos(clamp(ax * bx + ay * by, -1, 1)) / 2, along = r / tan(half), far = r / sin(half), mx = ax + bx, my = ay + by, ml = sqrt(mx * mx + my * my);
    double cx = x1 + mx / ml * far, cy = y1 + my / ml * far;
    d2_line(s, m, x1 + ax * along, y1 + ay * along);
    d2_ellipse(s, m, cx, cy, r, r, 0, atan2(y1 + ay * along - cy, x1 + ax * along - cx), atan2(y1 + by * along - cy, x1 + bx * along - cx), cross > 0);
}
void d2_box(D2Shape *s, const double *m, double x, double y, double w, double h, const double r[8]) {
    if (!isfinite(x + y + w + h)) return;
    if (!r) {
        d2_move(s, m, x, y);
        d2_line(s, m, x + w, y), d2_line(s, m, x + w, y + h), d2_line(s, m, x, y + h);
    } else { /* top left, top right, bottom right, bottom left */
        const double K = 0.5522847498307936, *a = r, *b = r + 2, *c = r + 4, *e = r + 6;
        double sx = w < 0 ? -1 : 1, sy = h < 0 ? -1 : 1, X = x + w, Y = y + h;
        d2_move(s, m, x + a[0] * sx, y);
        d2_line(s, m, X - b[0] * sx, y);
        d2_curve(s, m, X - b[0] * (1 - K) * sx, y, X, y + b[1] * (1 - K) * sy, X, y + b[1] * sy);
        d2_line(s, m, X, Y - c[1] * sy);
        d2_curve(s, m, X, Y - c[1] * (1 - K) * sy, X - c[0] * (1 - K) * sx, Y, X - c[0] * sx, Y);
        d2_line(s, m, x + e[0] * sx, Y);
        d2_curve(s, m, x + e[0] * (1 - K) * sx, Y, x, Y - e[1] * (1 - K) * sy, x, Y - e[1] * sy);
        d2_line(s, m, x, y + a[1] * sy);
        d2_curve(s, m, x, y + a[1] * (1 - K) * sy, x + a[0] * (1 - K) * sx, y, x + a[0] * sx, y);
    }
    d2_close(s);
}
void d2_close(D2Shape *s) { path_close(&s->p); }
void d2_shape_add(D2Shape *s, const D2Shape *more, const double *m) {
    const Path *o = &more->p;
    for (int i = 0; i < o->parts; i++) {
        for (int k = o->start[i]; k < part_end(o, i); k++) {
            Pt p = through(m, o->p[k].x, o->p[k].y);
            if (k == o->start[i]) path_move(&s->p, p.x, p.y);
            else path_point(&s->p, p.x, p.y);
        }
        if (o->closed[i]) path_close(&s->p);
    }
}

/* ---------------------------------------------------------------- one over the other */

/* A layer onto the pixels in one of the ways that are not simply "over". */
static void put_over(Draw2D *d, const Layer *l, int op) {
    const Clip *c = now(d)->clip;
    int all = op == OP_SOURCE_IN || op == OP_SOURCE_OUT || op == OP_DEST_IN || op == OP_DEST_ATOP || op == OP_COPY; /* (what it does not cover changes, too) */
    int x0 = c->x0, y0 = c->y0, x1 = c->x1, y1 = c->y1;
    if (!all) {
        if (l->x > x0) x0 = l->x;
        if (l->y > y0) y0 = l->y;
        if (l->x + l->w < x1) x1 = l->x + l->w;
        if (l->y + l->h < y1) y1 = l->y + l->h;
    }
    for (int y = y0; y < y1; y++) {
        unsigned *to = d->to.px + (size_t)y * (size_t)d->to.w;
        const unsigned *from = y >= l->y && y < l->y + l->h ? l->px + (size_t)(y - l->y) * (size_t)l->w - l->x : NULL;
        const unsigned char *mask = c->mask ? c->mask + (size_t)(y - c->y0) * (size_t)(c->x1 - c->x0) - c->x0 : NULL;
        for (int x = x0; x < x1; x++) {
            unsigned s = from && x >= l->x && x < l->x + l->w ? from[x] : 0, b = to[x], cover = mask ? mask[x] : 255;
            if (!cover) continue;
            if (op < B_COUNT) {
                mix(&to[x], s, ((s >> 24) * cover + 127) / 255, op);
                continue;
            }
            unsigned as = s >> 24, ab = b >> 24, fs = 0, fb = 0;
            switch (op) {
            case OP_SOURCE_IN: fs = ab; break;
            case OP_SOURCE_OUT: fs = 255 - ab; break;
            case OP_SOURCE_ATOP: fs = ab, fb = 255 - as; break;
            case OP_DEST_OVER: fs = 255 - ab, fb = 255; break;
            case OP_DEST_IN: fb = as; break;
            case OP_DEST_OUT: fb = 255 - as; break;
            case OP_DEST_ATOP: fs = 255 - ab, fb = as; break;
            case OP_LIGHTER: fs = fb = 255; break;
            case OP_COPY: fs = 255; break;
            case OP_XOR: fs = 255 - ab, fb = 255 - as; break;
            }
            /* (of 255 x 255; what is not covered stays) */
            unsigned ws = as * fs, wb = ab * fb;
            if (cover < 255) ws = ws * cover / 255, wb = (wb * cover + ab * 255 * (255 - cover)) / 255;
            unsigned sum = ws + wb, alpha = (sum + 127) / 255, out;
            if (!alpha) {
                to[x] = 0;
                continue;
            }
            unsigned under = op == OP_LIGHTER && sum > 65025 ? 65025 : sum;
            out = (alpha > 255 ? 255 : alpha) << 24;
            for (int k = 16; k >= 0; k -= 8) {
                unsigned v = ((s >> k & 255) * ws + (b >> k & 255) * wb + under / 2) / under;
                out |= (v > 255 ? 255 : v) << k;
            }
            to[x] = out;
        }
    }
}

/* A blurred copy of how solid the layer is, in the shadow's colour. */
static void make_shadow(Layer *l, unsigned color, double blur) {
    int w = l->w, h = l->h, r = (int)(blur / 2 * 0.94 + 0.5); /* three boxes of 2 r + 1 are nearly a bell of half the blur */
    unsigned n = (unsigned)(2 * r + 1);
    if (r > 0) {
        int most = w > h ? w : h;
        unsigned char *line = malloc((size_t)most);
        for (int pass = 0; line && pass < 6; pass++) {
            int down = pass & 1, len = down ? h : w, lines = down ? w : h, step = down ? w : 1;
            for (int i = 0; i < lines; i++) {
                unsigned *p = l->px + (down ? (size_t)i : (size_t)i * (size_t)w), sum = 0;
                for (int k = 0; k < len; k++) line[k] = (unsigned char)(p[(size_t)k * (size_t)step] >> 24);
                for (int k = 0; k <= r && k < len; k++) sum += line[k];
                for (int k = 0; k < len; k++) {
                    p[(size_t)k * (size_t)step] = (sum + n / 2) / n << 24;
                    if (k + r + 1 < len) sum += line[k + r + 1];
                    if (k - r >= 0) sum -= line[k - r];
                }
            }
        }
        free(line);
    }
    unsigned a = color >> 24;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) l->px[i] = ((l->px[i] >> 24) * a + 127) / 255 << 24 | (color & 0xFFFFFF);
}

/* What is drawn: an area, or a picture on a box. */
typedef struct { Edges *edges; int even_odd; double box[4]; int boxed; } Area;

static void fill_box(const Target *t, const Paint *p, const double box[4]) {
    double x0 = box[0], y0 = box[1], x1 = box[2], y1 = box[3];
    const Clip *c = t->clip;
    if (x0 < c->x0) x0 = c->x0;
    if (y0 < c->y0) y0 = c->y0;
    if (x1 > c->x1) x1 = c->x1;
    if (y1 > c->y1) y1 = c->y1;
    if (!(x1 > x0 && y1 > y0)) return;
    int l = (int)floor(x0), r = (int)ceil(x1), w = r - l;
    unsigned char *base = malloc((size_t)w * 2), *part = base + w;
    if (!base) return;
    for (int x = l; x < r; x++) {
        double a = x0 > x ? x0 : x, b = x1 < x + 1 ? x1 : x + 1;
        base[x - l] = (unsigned char)((b - a) * 255 + 0.5);
    }
    for (int y = (int)floor(y0); y < (int)ceil(y1); y++) {
        double a = y0 > y ? y0 : y, b = y1 < y + 1 ? y1 : y + 1;
        int f = (int)((b - a) * 256 + 0.5);
        if (f >= 256) paint_row(t, p, y, l, r, base);
        else {
            for (int x = 0; x < w; x++) part[x] = (unsigned char)(base[x] * f >> 8);
            paint_row(t, p, y, l, r, part);
        }
    }
    free(base);
}

static void fill_area(const Target *t, const Paint *p, const Area *a) {
    if (a->boxed) fill_box(t, p, a->box);
    else fill_edges(t, p, a->edges, a->even_odd, &never);
}

static void draw_area(Draw2D *d, Paint *p, const Area *a) {
    State *s = now(d);
    int op = (int)s->number[D2_OP];
    double blur = s->number[D2_SHADOW_BLUR], dx = s->number[D2_SHADOW_X], dy = s->number[D2_SHADOW_Y];
    int shadow = s->shadow >> 24 && (blur > 0 || dx != 0 || dy != 0);
    if (!s->clip || !d->to.px) return;
    p->blend = 0;
    if (op < B_COUNT && !shadow) {
        Target t = {&d->to, NULL, s->clip, NULL};
        p->blend = op;
        fill_area(&t, p, a);
        return;
    }
    /* On a layer of its own first, as large as can matter. */
    double l, t, r, b;
    if (a->boxed) l = a->box[0], t = a->box[1], r = a->box[2], b = a->box[3];
    else if (a->edges->n) l = a->edges->left, t = a->edges->top, r = a->edges->right, b = a->edges->bottom;
    else l = t = r = b = 0;
    if (blur > 300) blur = 300;
    int soft = shadow ? (int)(blur * 1.5) + 2 : 0;
    double x0 = s->clip->x0, y0 = s->clip->y0, x1 = s->clip->x1, y1 = s->clip->y1;
    if (shadow) { /* (what is outside can throw a shadow into it) */
        x0 = x0 - soft - dx < x0 ? x0 - soft - dx : x0, x1 = x1 + soft - dx > x1 ? x1 + soft - dx : x1;
        y0 = y0 - soft - dy < y0 ? y0 - soft - dy : y0, y1 = y1 + soft - dy > y1 ? y1 + soft - dy : y1;
    }
    if (l - soft > x0) x0 = l - soft;
    if (t - soft > y0) y0 = t - soft;
    if (r + soft < x1) x1 = r + soft;
    if (b + soft < y1) y1 = b + soft;
    Layer layer = {(int)floor(x0), (int)floor(y0), 0, 0, NULL};
    if (x1 > x0 && y1 > y0 && x1 - x0 < 20000 && y1 - y0 < 20000) layer.w = (int)ceil(x1) - layer.x, layer.h = (int)ceil(y1) - layer.y;
    size_t n = (size_t)layer.w * (size_t)layer.h;
    if (n && !(layer.px = calloc(n, 4))) return;
    if (n) {
        Clip *whole = clip_new(layer.x, layer.y, layer.x + layer.w, layer.y + layer.h, 0);
        Target to = {&layer, NULL, whole, NULL};
        if (whole) fill_area(&to, p, a);
        clip_drop(whole);
    }
    if (shadow && n) {
        Layer dark = layer;
        if ((dark.px = malloc(n * 4))) {
            memcpy(dark.px, layer.px, n * 4);
            make_shadow(&dark, s->shadow, blur);
            dark.x += (int)floor(dx + 0.5), dark.y += (int)floor(dy + 0.5);
            put_over(d, &dark, op == OP_COPY ? 0 : op);
            free(dark.px);
        }
    }
    put_over(d, &layer, op);
    free(layer.px);
}

/* ---------------------------------------------------------------- drawing */

static int prepare_paint(Draw2D *d, int stroke, Paint *p) {
    State *s = now(d);
    memset(p, 0, sizeof(*p));
    double alpha = s->number[D2_ALPHA];
    p->alpha = (unsigned)(alpha * 255 + 0.5);
    if (!s->paint[stroke]) {
        p->color = s->color[stroke];
        p->alpha = (unsigned)((double)(p->color >> 24) * alpha + 0.5);
        return 1;
    }
    struct Shade *h = &s->paint[stroke]->s;
    Mat back;
    if (!mat_back(&s->m, &back)) return 0;
    p->kind = 3;
    p->shade = h;
    p->back = back;
    shade_prepare(h);
    if (h->kind == 4) {
        p->back = mat_mul(back, h->back);
        h->whole = fabs(p->back.a - 1) < 1e-6 && fabs(p->back.d - 1) < 1e-6 && fabs(p->back.b) < 1e-6 && fabs(p->back.c) < 1e-6 &&
                   fabs(p->back.e - floor(p->back.e + 0.5)) < 1e-3 && fabs(p->back.f - floor(p->back.f + 0.5)) < 1e-3;
        if (s->number[D2_SMOOTH] == 0) h->whole = 1;
    }
    return 1;
}

static void area_edges(Draw2D *d, const D2Shape *s, Edges *e) {
    memset(e, 0, sizeof(*e));
    path_edges(s ? &s->p : &d->path.p, s ? &now(d)->m : &SAME, e);
}

static void line_edges(Draw2D *d, const D2Shape *shape, Edges *e) {
    State *s = now(d);
    Pen pen;
    memset(e, 0, sizeof(*e));
    memset(&pen, 0, sizeof(pen));
    pen.width = s->number[D2_WIDTH], pen.miter = s->number[D2_MITER], pen.cap = (int)s->number[D2_CAP], pen.join = (int)s->number[D2_JOIN];
    pen.phase = s->number[D2_DASH_AT], pen.dashes = s->dashes, pen.exact = 1;
    memcpy(pen.dash, s->dash, sizeof(pen.dash));
    if (pen.phase < 0 && pen.dashes) { /* (from before the beginning) */
        double all = 0;
        for (int i = 0; i < pen.dashes; i++) all += pen.dash[i] * (pen.dashes & 1 ? 2 : 1);
        if (all > 0) pen.phase = fmod(pen.phase, all) + all;
    }
    if (shape) {
        stroke_edges(&shape->p, &s->m, &pen, e);
        return;
    }
    /* The current path is in pixels, the pen is not. */
    Mat back;
    D2Shape own = {{0}};
    if (!mat_back(&s->m, &back)) return;
    double m[6] = {back.a, back.b, back.c, back.d, back.e, back.f};
    d2_shape_add(&own, &d->path, m);
    stroke_edges(&own.p, &s->m, &pen, e);
    path_free(&own.p);
}

void d2_fill(Draw2D *d, const D2Shape *s, int even_odd) {
    Edges e;
    Paint p;
    area_edges(d, s, &e);
    if (prepare_paint(d, 0, &p)) draw_area(d, &p, &(Area){&e, even_odd, {0}, 0});
    free(e.e);
}
void d2_stroke(Draw2D *d, const D2Shape *s) {
    Edges e;
    Paint p;
    line_edges(d, s, &e);
    if (prepare_paint(d, 1, &p)) draw_area(d, &p, &(Area){&e, 0, {0}, 0});
    free(e.e);
}
void d2_fill_lines(Draw2D *d, const float *q, int n) {
    Edges e;
    Paint p;
    memset(&e, 0, sizeof(e));
    for (int i = 0; i < n; i++, q += 4) edge_add(&e, q[0], q[1], q[2], q[3]);
    if (prepare_paint(d, 0, &p)) draw_area(d, &p, &(Area){&e, 0, {0}, 0});
    free(e.e);
}

void d2_clip(Draw2D *d, const D2Shape *shape, int even_odd) {
    State *s = now(d);
    Edges e;
    if (!s->clip) return;
    area_edges(d, shape, &e);
    Clip *c;
    if (!e.n) c = clip_new(0, 0, 0, 0, 0);
    else {
        int x0 = (int)floor(e.left), y0 = (int)floor(e.top), x1 = (int)ceil(e.right), y1 = (int)ceil(e.bottom);
        if (x0 < s->clip->x0) x0 = s->clip->x0;
        if (y0 < s->clip->y0) y0 = s->clip->y0;
        if (x1 > s->clip->x1) x1 = s->clip->x1;
        if (y1 > s->clip->y1) y1 = s->clip->y1;
        /* two upright edges on whole pixels: a plain box */
        int plain = !s->clip->mask && e.n == 2 && e.e[0].x0 == e.e[0].x1 && e.e[1].x0 == e.e[1].x1 && e.left == floorf(e.left) && e.right == floorf(e.right) && e.top == floorf(e.top) && e.bottom == floorf(e.bottom);
        c = clip_new(x0, y0, x1, y1, !plain);
        if (c && c->mask) {
            Target t = {NULL, c, s->clip, NULL};
            Paint p;
            memset(&p, 0, sizeof(p));
            fill_edges(&t, &p, &e, even_odd, &never);
        }
    }
    free(e.e);
    if (!c) return;
    clip_drop(s->clip);
    s->clip = c;
}

static int inside(const Edges *e, double x, double y, int even_odd) {
    int wind = 0;
    for (int i = 0; i < e->n; i++) {
        const Edge *q = &e->e[i];
        if (y < q->y0 || y >= q->y1) continue;
        double cx = q->x0 + (y - q->y0) * (q->x1 - q->x0) / (q->y1 - q->y0);
        if (cx <= x + 1e-6) wind += q->dir;
    }
    return even_odd ? wind & 1 : wind != 0;
}
int d2_inside(Draw2D *d, const D2Shape *s, double x, double y, int even_odd, int stroke) {
    Edges e;
    if (stroke) line_edges(d, s, &e);
    else area_edges(d, s, &e);
    int in = inside(&e, x, y, even_odd);
    /* (a line is many pieces side by side: the point may be just between two) */
    for (int k = 0; stroke && !in && k < 4; k++) in = inside(&e, x + (k & 1 ? 0.01 : -0.01), y + (k & 2 ? 0.01 : -0.01), 0);
    free(e.e);
    return in;
}

/* Is the matrix without turns? Then a box stays one. */
static int stays_box(const Mat *m, double x, double y, double w, double h, double box[4]) {
    if (m->b != 0 || m->c != 0) return 0;
    double x0 = mat_x(m, x, y), y0 = mat_y(m, x, y), x1 = mat_x(m, x + w, y + h), y1 = mat_y(m, x + w, y + h);
    box[0] = x0 < x1 ? x0 : x1, box[1] = y0 < y1 ? y0 : y1, box[2] = x0 < x1 ? x1 : x0, box[3] = y0 < y1 ? y1 : y0;
    for (int i = 0; i < 4; i++) box[i] = clamp(box[i], -1e6, 1e6);
    return 1;
}

static void draw_box(Draw2D *d, Paint *p, double x, double y, double w, double h) {
    Area a;
    Edges e;
    memset(&a, 0, sizeof(a));
    memset(&e, 0, sizeof(e));
    if (!isfinite(x + y + w + h)) return;
    if ((a.boxed = stays_box(&now(d)->m, x, y, w, h, a.box))) {
        draw_area(d, p, &a);
        return;
    }
    D2Shape s = {{0}};
    d2_box(&s, NULL, x, y, w, h, NULL);
    path_edges(&s.p, &now(d)->m, &e);
    a.edges = &e;
    draw_area(d, p, &a);
    free(e.e);
    path_free(&s.p);
}

void d2_fill_box(Draw2D *d, double x, double y, double w, double h) {
    Paint p;
    if (prepare_paint(d, 0, &p)) draw_box(d, &p, x, y, w, h);
}

void d2_clear_box(Draw2D *d, double x, double y, double w, double h) {
    State *s = now(d);
    double box[4];
    if (!s->clip || !d->to.px || !isfinite(x + y + w + h)) return;
    if (!s->clip->mask && stays_box(&s->m, x, y, w, h, box)) {
        int l = (int)floor(box[0]), t = (int)floor(box[1]), r = (int)ceil(box[2]), b = (int)ceil(box[3]);
        if (l < s->clip->x0) l = s->clip->x0;
        if (t < s->clip->y0) t = s->clip->y0;
        if (r > s->clip->x1) r = s->clip->x1;
        if (b > s->clip->y1) b = s->clip->y1;
        if ((l == box[0] || box[0] < l) && (t == box[1] || box[1] < t) && (r == box[2] || box[2] > r) && (b == box[3] || box[3] > b)) { /* whole pixels */
            for (int k = t; k < b; k++) if (r > l) memset(d->to.px + (size_t)k * (size_t)d->to.w + l, 0, (size_t)(r - l) * 4);
            return;
        }
    }
    double op = s->number[D2_OP];
    unsigned shadow = s->shadow;
    Paint p;
    memset(&p, 0, sizeof(p));
    p.alpha = 255, p.color = 0xFF000000u;
    s->number[D2_OP] = OP_DEST_OUT, s->shadow = 0;
    draw_box(d, &p, x, y, w, h);
    s->number[D2_OP] = op, s->shadow = shadow;
}

/* Half as large, each pixel the middle of four */
static int halve(unsigned **px, int *w, int *h, int across, int down, int own) {
    int nw = across ? (*w + 1) / 2 : *w, nh = down ? (*h + 1) / 2 : *h;
    unsigned *to = malloc((size_t)nw * (size_t)nh * 4);
    if (!to) return own;
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++) {
            int x0 = across ? 2 * x : x, y0 = down ? 2 * y : y, x1 = across && x0 + 1 < *w ? x0 + 1 : x0, y1 = down && y0 + 1 < *h ? y0 + 1 : y0;
            const unsigned *a = *px + (size_t)y0 * (size_t)*w, *b = *px + (size_t)y1 * (size_t)*w;
            unsigned c[4] = {a[x0], a[x1], b[x0], b[x1]}, alpha = 0, r = 0, g = 0, l = 0;
            for (int k = 0; k < 4; k++) {
                unsigned q = c[k] >> 24;
                alpha += q, r += (c[k] >> 16 & 255) * q, g += (c[k] >> 8 & 255) * q, l += (c[k] & 255) * q;
            }
            to[(size_t)y * (size_t)nw + (size_t)x] = !alpha ? 0 : (alpha + 2) / 4 << 24 | (r + alpha / 2) / alpha << 16 | (g + alpha / 2) / alpha << 8 | (l + alpha / 2) / alpha;
        }
    if (own) free(*px);
    *px = to, *w = nw, *h = nh;
    return 1;
}

void d2_picture(Draw2D *d, const unsigned *px, int pw, int ph, double sx, double sy, double sw, double sh, double x, double y, double w, double h) {
    State *s = now(d);
    if (!isfinite(sx + sy + sw + sh + x + y + w + h) || !px || pw <= 0 || ph <= 0) return;
    if (sw < 0) sx += sw, sw = -sw;
    if (sh < 0) sy += sh, sh = -sh;
    if (w < 0) x += w, w = -w;
    if (h < 0) y += h, h = -h;
    if (!(sw > 0 && sh > 0 && w > 0 && h > 0)) return;
    /* What is outside of the picture is not drawn. */
    double kx = w / sw, ky = h / sh;
    if (sx < 0) x -= sx * kx, w += sx * kx, sw += sx, sx = 0;
    if (sy < 0) y -= sy * ky, h += sy * ky, sh += sy, sy = 0;
    if (sx + sw > pw) w -= (sx + sw - pw) * kx, sw = pw - sx;
    if (sy + sh > ph) h -= (sy + sh - ph) * ky, sh = ph - sy;
    if (!(sw > 0 && sh > 0) || !s->clip || !d->to.px) return;
    int smooth = s->number[D2_SMOOTH] != 0;
    Mat m = mat_mul((Mat){kx, 0, 0, ky, x - sx * kx, y - sy * ky}, s->m), back; /* from the picture to pixels */
    if (!mat_back(&m, &back)) return;
    int op = (int)s->number[D2_OP], plain = m.b == 0 && m.c == 0 && op == 0 && !(s->shadow >> 24);
    /* Pixel for pixel: the usual thing in games. */
    if (plain && m.a == 1 && m.d == 1 && m.e == floor(m.e) && m.f == floor(m.f) && sx == floor(sx) && sy == floor(sy) && sw == floor(sw) && sh == floor(sh)) {
        const Clip *c = s->clip;
        int ox = (int)clamp(m.e, -1e8, 1e8), oy = (int)clamp(m.f, -1e8, 1e8), x0 = ox + (int)sx, y0 = oy + (int)sy, x1 = x0 + (int)sw, y1 = y0 + (int)sh;
        if (x0 < c->x0) x0 = c->x0;
        if (y0 < c->y0) y0 = c->y0;
        if (x1 > c->x1) x1 = c->x1;
        if (y1 > c->y1) y1 = c->y1;
        unsigned alpha = (unsigned)(s->number[D2_ALPHA] * 255 + 0.5);
        for (int j = y0; j < y1; j++) {
            const unsigned *from = px + (size_t)(j - oy) * (size_t)pw - ox;
            unsigned *to = d->to.px + (size_t)j * (size_t)d->to.w;
            const unsigned char *mask = c->mask ? c->mask + (size_t)(j - c->y0) * (size_t)(c->x1 - c->x0) - c->x0 : NULL;
            for (int i = x0; i < x1; i++) {
                unsigned q = from[i], a = q >> 24;
                if (a == 255 && alpha == 255 && !mask) {
                    to[i] = q;
                    continue;
                }
                if (!a) continue;
                if (alpha < 255) a = (a * alpha + 127) / 255;
                if (mask) a = (a * mask[i] + 127) / 255;
                mix(&to[i], q, a, 0);
            }
        }
        return;
    }
    /* Only the part that is wanted, so that its edges do not take from beside it; made smaller first if need be. */
    unsigned *part = (unsigned *)px;
    int own = 0, cut_x = 0, cut_y = 0, w2 = pw, h2 = ph;
    if (sx > 0 || sy > 0 || sx + sw < pw || sy + sh < ph) {
        cut_x = (int)floor(sx), cut_y = (int)floor(sy);
        w2 = (int)ceil(sx + sw) - cut_x, h2 = (int)ceil(sy + sh) - cut_y;
        if (cut_x + w2 > pw) w2 = pw - cut_x;
        if (cut_y + h2 > ph) h2 = ph - cut_y;
        if (w2 <= 0 || h2 <= 0 || !(part = malloc((size_t)w2 * (size_t)h2 * 4))) return;
        own = 1;
        for (int j = 0; j < h2; j++) memcpy(part + (size_t)j * (size_t)w2, px + (size_t)(cut_y + j) * (size_t)pw + cut_x, (size_t)w2 * 4);
    }
    double gx = sqrt(m.a * m.a + m.b * m.b), gy = sqrt(m.c * m.c + m.d * m.d), shrunk_x = 1, shrunk_y = 1;
    while (smooth && ((gx * shrunk_x < 0.51 && w2 > 1) || (gy * shrunk_y < 0.51 && h2 > 1))) {
        int across = gx * shrunk_x < 0.51 && w2 > 1, down = gy * shrunk_y < 0.51 && h2 > 1, was = w2, was_h = h2;
        own = halve(&part, &w2, &h2, across, down, own);
        if (was == w2 && was_h == h2) break; /* (no memory) */
        if (across) shrunk_x *= 2;
        if (down) shrunk_y *= 2;
    }
    Pic pic = {w2, h2, part};
    Paint p;
    memset(&p, 0, sizeof(p));
    p.kind = 1, p.pic = &pic, p.smooth = smooth;
    p.alpha = (unsigned)(s->number[D2_ALPHA] * 255 + 0.5);
    p.back = mat_mul(back, (Mat){1 / shrunk_x, 0, 0, 1 / shrunk_y, -cut_x / shrunk_x, -cut_y / shrunk_y});
    draw_box(d, &p, x, y, w, h);
    if (own) free(part);
}
