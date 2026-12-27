/* pdf/raster.c - areas, lines and pictures into pixels, with soft edges,
   see-through colours, blending, clipping and masks. Included from
   pdffile.c. */

typedef struct { double a, b, c, d, e, f; } Mat; /* x' = a x + c y + e, y' = b x + d y + f */

static const Mat SAME = {1, 0, 0, 1, 0, 0};
static Mat mat_mul(Mat in, Mat out) { /* first `in`, then `out` */
    return (Mat){in.a * out.a + in.b * out.c, in.a * out.b + in.b * out.d, in.c * out.a + in.d * out.c, in.c * out.b + in.d * out.d,
                 in.e * out.a + in.f * out.c + out.e, in.e * out.b + in.f * out.d + out.f};
}
static double mat_x(const Mat *m, double x, double y) { return m->a * x + m->c * y + m->e; }
static double mat_y(const Mat *m, double x, double y) { return m->b * x + m->d * y + m->f; }
static double mat_size(const Mat *m) { return sqrt(fabs(m->a * m->d - m->b * m->c)); }
static int mat_back(const Mat *m, Mat *out) {
    double det = m->a * m->d - m->b * m->c;
    if (!(fabs(det) > 1e-18) || !isfinite(det)) return 0;
    *out = (Mat){m->d / det, -m->b / det, -m->c / det, m->a / det, (m->c * m->f - m->d * m->e) / det, (m->b * m->e - m->a * m->f) / det};
    return 1;
}

/* ---------------------------------------------------------------- where it goes */

typedef struct {
    int x, y, w, h;         /* the part of the page it has */
    unsigned *px;           /* 0xAARRGGBB */
} Layer;

typedef struct {            /* where drawing is allowed */
    int refs;
    int x0, y0, x1, y1;
    unsigned char *mask;    /* for those pixels; NULL: all of them */
} Clip;

static Clip *clip_new(int x0, int y0, int x1, int y1, int masked) {
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    size_t n = masked ? (size_t)(x1 - x0) * (size_t)(y1 - y0) : 0;
    Clip *c = calloc(1, sizeof(Clip) + n);
    if (!c) return NULL;
    *c = (Clip){1, x0, y0, x1, y1, n ? (unsigned char *)(c + 1) : NULL};
    return c;
}
static Clip *clip_keep(Clip *c) {
    if (c) c->refs++;
    return c;
}
static void clip_drop(Clip *c) {
    if (c && --c->refs == 0) free(c);
}

enum { B_NORMAL, B_MULTIPLY, B_SCREEN, B_OVERLAY, B_DARKEN, B_LIGHTEN, B_DODGE, B_BURN, B_HARD, B_SOFT, B_DIFFERENCE, B_EXCLUSION, B_HUE, B_SATURATION, B_COLOR, B_LUMINOSITY, B_COUNT };
static const char *const BLENDS[B_COUNT] = {"Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "ColorDodge", "ColorBurn", "HardLight", "SoftLight", "Difference", "Exclusion",
                                            "Hue", "Saturation", "Color", "Luminosity"};

static int blend_one(int mode, int b, int s) { /* b: what is there, s: what comes; 0 to 255 */
    switch (mode) {
    case B_MULTIPLY: return b * s / 255;
    case B_SCREEN: return b + s - b * s / 255;
    case B_OVERLAY: return blend_one(B_HARD, s, b);
    case B_DARKEN: return b < s ? b : s;
    case B_LIGHTEN: return b > s ? b : s;
    case B_DODGE: return !b ? 0 : s >= 255 ? 255 : b * 255 / (255 - s) > 255 ? 255 : b * 255 / (255 - s);
    case B_BURN: return b >= 255 ? 255 : !s ? 0 : (255 - b) * 255 / s > 255 ? 0 : 255 - (255 - b) * 255 / s;
    case B_HARD: return s < 128 ? b * 2 * s / 255 : b + (2 * s - 255) - b * (2 * s - 255) / 255;
    case B_SOFT: {
        float fb = (float)b / 255, fs = (float)s / 255, d = fb <= 0.25f ? ((16 * fb - 12) * fb + 4) * fb : (float)sqrt(fb);
        return (int)((fs <= 0.5f ? fb - (1 - 2 * fs) * fb * (1 - fb) : fb + (2 * fs - 1) * (d - fb)) * 255 + 0.5f);
    }
    case B_DIFFERENCE: return b > s ? b - s : s - b;
    case B_EXCLUSION: return b + s - 2 * b * s / 255;
    }
    return s;
}

static int luminance(const int c[3]) { return (c[0] * 77 + c[1] * 151 + c[2] * 28) >> 8; }
static void set_luminance(int c[3], int l) {
    int d = l - luminance(c);
    for (int i = 0; i < 3; i++) c[i] += d;
    int lum = luminance(c), lo = c[0] < c[1] ? c[0] : c[1], hi = c[0] > c[1] ? c[0] : c[1];
    if (c[2] < lo) lo = c[2];
    if (c[2] > hi) hi = c[2];
    if (lo < 0 && lum > lo) for (int i = 0; i < 3; i++) c[i] = lum + (c[i] - lum) * lum / (lum - lo);
    if (hi > 255 && hi > lum) for (int i = 0; i < 3; i++) c[i] = lum + (c[i] - lum) * (255 - lum) / (hi - lum);
    for (int i = 0; i < 3; i++) c[i] = c[i] < 0 ? 0 : c[i] > 255 ? 255 : c[i];
}
static int saturation(const int c[3]) {
    int lo = c[0], hi = c[0];
    for (int i = 1; i < 3; i++) lo = c[i] < lo ? c[i] : lo, hi = c[i] > hi ? c[i] : hi;
    return hi - lo;
}
static void set_saturation(int c[3], int s) {
    int lo = c[0], hi = c[0];
    for (int i = 1; i < 3; i++) lo = c[i] < lo ? c[i] : lo, hi = c[i] > hi ? c[i] : hi;
    for (int i = 0; i < 3; i++) c[i] = hi > lo ? (c[i] - lo) * s / (hi - lo) : 0;
}

/* One pixel: `color` with the strength a (0 to 255) onto *d. */
static void mix(unsigned *d, unsigned color, unsigned a, int mode) {
    if (!a) return;
    unsigned there = *d, ab = there >> 24;
    if (mode && ab) {
        int b[3] = {there >> 16 & 255, there >> 8 & 255, there & 255}, s[3] = {color >> 16 & 255, color >> 8 & 255, color & 255}, r[3];
        if (mode < B_HUE) for (int i = 0; i < 3; i++) r[i] = blend_one(mode, b[i], s[i]);
        else if (mode == B_HUE) memcpy(r, s, sizeof(r)), set_saturation(r, saturation(b)), set_luminance(r, luminance(b));
        else if (mode == B_SATURATION) memcpy(r, b, sizeof(r)), set_saturation(r, saturation(s)), set_luminance(r, luminance(b));
        else if (mode == B_COLOR) memcpy(r, s, sizeof(r)), set_luminance(r, luminance(b));
        else memcpy(r, b, sizeof(r)), set_luminance(r, luminance(s));
        color = 0;
        for (int i = 0; i < 3; i++) color = color << 8 | (unsigned)((s[i] * (int)(255 - ab) + r[i] * (int)ab + 127) / 255);
    }
    if (a >= 255) {
        *d = 0xFF000000u | (color & 0xFFFFFF);
        return;
    }
    if (ab == 255) {
        unsigned inv = 255 - a, r = 0xFF;
        for (int shift = 16; shift >= 0; shift -= 8) r = r << 8 | ((color >> shift & 255) * a + (there >> shift & 255) * inv + 127) / 255;
        *d = r;
        return;
    }
    unsigned all = a * 255 + ab * (255 - a), out = (all + 127) / 255; /* (of 255 * 255) */
    if (!all) return;
    for (int shift = 16; shift >= 0; shift -= 8) out = out << 8 | ((color >> shift & 255) * a * 255 + (there >> shift & 255) * ab * (255 - a) + all / 2) / all;
    *d = out;
}

/* ---------------------------------------------------------------- what is painted with */

typedef struct { int w, h; unsigned *px; } Pic; /* 0xAARRGGBB */

typedef struct {
    int kind;               /* 0: one colour, 1: a picture, 2: a tile, over and over, 3: a shading, 4: a layer as it is */
    unsigned color;
    unsigned alpha;         /* 0 to 255 */
    int blend;
    Mat back;               /* from pixels to the picture, tile or shading */
    const Pic *pic;
    int smooth;
    struct Shade *shade;
    const Layer *layer;
} Paint;

static unsigned shade_at(const struct Shade *s, double x, double y);

static unsigned between(unsigned p, unsigned q, unsigned t) { /* t of 256; colours count as much as they are solid */
    unsigned ap = p >> 24, aq = q >> 24;
    if (p == q) return p;
    if (ap == 255 && aq == 255) {
        unsigned rb = ((p & 0xFF00FF) * (256 - t) + (q & 0xFF00FF) * t) >> 8 & 0xFF00FF, g = ((p & 0xFF00) * (256 - t) + (q & 0xFF00) * t) >> 8 & 0xFF00;
        return 0xFF000000u | rb | g;
    }
    unsigned wp = ap * (256 - t), wq = aq * t, w = wp + wq;
    if (!w) return 0;
    unsigned out = w >> 8;
    for (int s = 16; s >= 0; s -= 8) out = out << 8 | ((p >> s & 255) * wp + (q >> s & 255) * wq) / w;
    return out;
}

static unsigned paint_at(const Paint *p, int x, int y) {
    if (p->kind == 4) {
        const Layer *l = p->layer;
        x -= l->x, y -= l->y;
        return x >= 0 && y >= 0 && x < l->w && y < l->h ? l->px[(size_t)y * (size_t)l->w + (size_t)x] : 0;
    }
    double u = mat_x(&p->back, x + 0.5, y + 0.5), v = mat_y(&p->back, x + 0.5, y + 0.5);
    if (p->kind == 3) return shade_at(p->shade, u, v);
    const Pic *s = p->pic;
    if (p->kind == 2) {
        u -= floor(u), v -= floor(v);
        int i = (int)(u * s->w), j = (int)(v * s->h);
        return s->px[(size_t)(j < s->h ? j : s->h - 1) * (size_t)s->w + (size_t)(i < s->w ? i : s->w - 1)];
    }
    if (!(u > -1e6 && u < 1e6 && v > -1e6 && v < 1e6)) return 0;
    if (!p->smooth) {
        int i = (int)floor(u), j = (int)floor(v);
        i = i < 0 ? 0 : i >= s->w ? s->w - 1 : i, j = j < 0 ? 0 : j >= s->h ? s->h - 1 : j;
        return s->px[(size_t)j * (size_t)s->w + (size_t)i];
    }
    u -= 0.5, v -= 0.5;
    int i = (int)floor(u), j = (int)floor(v);
    unsigned tx = (unsigned)((u - i) * 256), ty = (unsigned)((v - j) * 256);
    int i2 = i + 1, j2 = j + 1;
    i = i < 0 ? 0 : i >= s->w ? s->w - 1 : i, i2 = i2 < 0 ? 0 : i2 >= s->w ? s->w - 1 : i2;
    j = j < 0 ? 0 : j >= s->h ? s->h - 1 : j, j2 = j2 < 0 ? 0 : j2 >= s->h ? s->h - 1 : j2;
    const unsigned *r = s->px + (size_t)j * (size_t)s->w, *r2 = s->px + (size_t)j2 * (size_t)s->w;
    return between(between(r[i], r[i2], tx), between(r2[i], r2[i2], tx), ty);
}

/* Where a page (or a part that is put together on its own) is drawn. */
typedef struct {
    Layer *to;
    Clip *into;             /* not painted, but gathered as a new clip */
    const Clip *clip, *soft; /* soft: a mask of its own (NULL: none) */
} Target;

/* A row of pixels from x0 on, each covered `cover` (0 to 255). */
static void paint_row(const Target *t, const Paint *p, int y, int x0, int x1, const unsigned char *cover) {
    const Clip *c = t->clip, *s = t->soft;
    if (y < c->y0 || y >= c->y1) return;
    if (x0 < c->x0) cover += c->x0 - x0, x0 = c->x0;
    if (x1 > c->x1) x1 = c->x1;
    if (t->into) {
        unsigned char *row = t->into->mask;
        if (!row) return;
        row += (size_t)(y - t->into->y0) * (size_t)(t->into->x1 - t->into->x0);
        for (int x = x0; x < x1; x++, cover++) {
            unsigned a = *cover;
            if (c->mask) a = a * c->mask[(size_t)(y - c->y0) * (size_t)(c->x1 - c->x0) + (size_t)(x - c->x0)] / 255;
            if (x >= t->into->x0 && x < t->into->x1 && a) {
                unsigned was = row[x - t->into->x0];
                row[x - t->into->x0] = (unsigned char)(was + a - was * a / 255);
            }
        }
        return;
    }
    Layer *l = t->to;
    if (y < l->y || y >= l->y + l->h) return;
    if (x0 < l->x) cover += l->x - x0, x0 = l->x;
    if (x1 > l->x + l->w) x1 = l->x + l->w;
    unsigned *px = l->px + (size_t)(y - l->y) * (size_t)l->w - l->x;
    const unsigned char *mask = c->mask ? c->mask + (size_t)(y - c->y0) * (size_t)(c->x1 - c->x0) - c->x0 : NULL;
    if (!mask && !s && !p->kind && !p->blend && p->alpha == 255) { /* one solid colour: the usual thing */
        unsigned solid = 0xFF000000u | (p->color & 0xFFFFFF);
        for (int x = x0; x < x1; x++, cover++) {
            if (*cover == 255) px[x] = solid;
            else if (*cover) mix(&px[x], solid, *cover, 0);
        }
        return;
    }
    for (int x = x0; x < x1; x++, cover++) {
        unsigned a = *cover;
        if (!a) continue;
        if (mask) a = (a * mask[x] + 127) / 255;
        if (s) a = x < s->x0 || x >= s->x1 || y < s->y0 || y >= s->y1 || !s->mask ? 0 : (a * s->mask[(size_t)(y - s->y0) * (size_t)(s->x1 - s->x0) + (size_t)(x - s->x0)] + 127) / 255;
        if (p->alpha < 255) a = (a * p->alpha + 127) / 255;
        if (!a) continue;
        unsigned color = p->color;
        if (p->kind) {
            color = paint_at(p, x, y);
            if (color >> 24 < 255) a = (a * (color >> 24) + 127) / 255;
        }
        mix(&px[x], color, a, p->blend);
    }
}

/* ---------------------------------------------------------------- areas */

typedef struct { float x0, y0, x1, y1; int dir; } Edge; /* y0 < y1 */
typedef struct { Edge *e; int n, room; float left, top, right, bottom; } Edges;

#define FAR_AWAY 1e6f
static void edge_add(Edges *s, double ax, double ay, double bx, double by) {
    if (!(ax == ax && ay == ay && bx == bx && by == by)) return;
    float x0 = clampf((float)ax, -FAR_AWAY, FAR_AWAY), y0 = clampf((float)ay, -FAR_AWAY, FAR_AWAY), x1 = clampf((float)bx, -FAR_AWAY, FAR_AWAY), y1 = clampf((float)by, -FAR_AWAY, FAR_AWAY);
    if (!s->n) s->left = s->top = FAR_AWAY * 2, s->right = s->bottom = -FAR_AWAY * 2;
    s->left = x0 < s->left ? x0 : s->left, s->right = x0 > s->right ? x0 : s->right;
    s->left = x1 < s->left ? x1 : s->left, s->right = x1 > s->right ? x1 : s->right;
    if (y0 == y1) return;
    if (s->n == s->room) {
        int more = s->room ? s->room * 2 : 256;
        Edge *e = more > 16000000 ? NULL : realloc(s->e, sizeof(Edge) * (size_t)more);
        if (!e) return;
        s->e = e;
        s->room = more;
    }
    Edge *e = &s->e[s->n++];
    if (y0 < y1) *e = (Edge){x0, y0, x1, y1, 1};
    else *e = (Edge){x1, y1, x0, y0, -1};
    if (e->y0 < s->top) s->top = e->y0;
    if (e->y1 > s->bottom) s->bottom = e->y1;
}

static int by_top(const void *a, const void *b) {
    float x = ((const Edge *)a)->y0, y = ((const Edge *)b)->y0;
    return x < y ? -1 : x > y;
}

typedef struct { float x; int dir; } Crossing;

static void fill_edges(const Target *t, const Paint *p, Edges *s, int even_odd, volatile const int *stop) {
    const Clip *c = t->clip;
    int x0 = (int)floor(s->left), x1 = (int)ceil(s->right), y0 = (int)floor(s->top), y1 = (int)ceil(s->bottom);
    if (!s->n) return;
    if (x0 < c->x0) x0 = c->x0;
    if (x1 > c->x1) x1 = c->x1;
    if (y0 < c->y0) y0 = c->y0;
    if (y1 > c->y1) y1 = c->y1;
    if (x0 >= x1 || y0 >= y1) return;
    int w = x1 - x0, fine = s->n < 3000 ? 16 : y1 - y0 < 300 ? 8 : 4;
    float *cov = calloc((size_t)w + 2, sizeof(float));
    unsigned char *row = malloc((size_t)w);
    int *live = malloc(sizeof(int) * (size_t)s->n);
    Crossing *x = malloc(sizeof(Crossing) * (size_t)s->n);
    if (!cov || !row || !live || !x) goto done;
    qsort(s->e, (size_t)s->n, sizeof(Edge), by_top);
    int next = 0, lives = 0;
    float share = 1.0f / (float)fine;
    for (int y = y0; y < y1 && !*stop; y++) {
        int any = 0;
        while (next < s->n && s->e[next].y0 < (float)(y + 1)) live[lives++] = next++;
        for (int k = 0; k < lives;) {
            if (s->e[live[k]].y1 <= (float)y) live[k] = live[--lives];
            else k++;
        }
        for (int f = 0; f < fine; f++) {
            float at = (float)y + ((float)f + 0.5f) * share;
            int n = 0;
            for (int k = 0; k < lives; k++) {
                const Edge *e = &s->e[live[k]];
                if (at < e->y0 || at >= e->y1) continue;
                float cx = e->x0 + (at - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                int i = n++;
                for (; i > 0 && x[i - 1].x > cx; i--) x[i] = x[i - 1];
                x[i].x = cx, x[i].dir = e->dir;
            }
            int wind = 0;
            for (int i = 0; i + 1 < n; i++) {
                wind += x[i].dir;
                if (even_odd ? i & 1 : !wind) continue;
                float a = x[i].x - (float)x0, b = x[i + 1].x - (float)x0;
                if (a < 0) a = 0;
                if (b > (float)w) b = (float)w;
                if (!(b > a)) continue;
                any = 1;
                /* Differences: what is covered is their sum up to a pixel. */
                int ia = (int)a, ib = (int)b;
                float fa = a - (float)ia, fb = b - (float)ib;
                cov[ia] += (1 - fa) * share, cov[ia + 1] += fa * share;
                cov[ib] -= (1 - fb) * share, cov[ib + 1] -= fb * share;
            }
        }
        if (!any) continue;
        float sum = 0;
        for (int i = 0; i < w; i++) {
            sum += cov[i];
            row[i] = (unsigned char)(clampf(sum, 0, 1) * 255 + 0.5f);
        }
        memset(cov, 0, sizeof(float) * ((size_t)w + 2));
        paint_row(t, p, y, x0, x1, row);
    }
done:
    free(cov), free(row), free(live), free(x);
}

/* All of the clip. */
__attribute__((unused)) static void fill_all(const Target *t, const Paint *p, volatile const int *stop) {
    const Clip *c = t->clip;
    if (c->x1 <= c->x0) return;
    unsigned char *row = malloc((size_t)(c->x1 - c->x0));
    if (!row) return;
    memset(row, 255, (size_t)(c->x1 - c->x0));
    for (int y = c->y0; y < c->y1 && !*stop; y++) paint_row(t, p, y, c->x0, c->x1, row);
    free(row);
}

/* ---------------------------------------------------------------- outlines */

typedef struct { double x, y; } Pt;
typedef struct { Pt *p; int n, room; int *start; unsigned char *closed; int parts, part_room; } Path; /* curves are lines already; in the page's own measure */

static void path_free(Path *o) {
    free(o->p), free(o->start), free(o->closed);
    memset(o, 0, sizeof(*o));
}
static void path_point(Path *o, double x, double y) {
    if (!isfinite(x) || !isfinite(y) || !o->parts) return;
    if (o->n == o->room) {
        int more = o->room ? o->room * 2 : 64;
        Pt *p = more > 8000000 ? NULL : realloc(o->p, sizeof(Pt) * (size_t)more);
        if (!p) return;
        o->p = p;
        o->room = more;
    }
    o->p[o->n++] = (Pt){x, y};
}
static void path_move(Path *o, double x, double y) {
    if (o->parts && o->start[o->parts - 1] == o->n) o->parts--; /* (one without points) */
    if (o->parts == o->part_room) {
        int more = o->part_room ? o->part_room * 2 : 16;
        int *s = realloc(o->start, sizeof(int) * (size_t)more);
        if (!s) return;
        o->start = s;
        unsigned char *c = realloc(o->closed, (size_t)more);
        if (!c) return;
        o->closed = c;
        o->part_room = more;
    }
    o->start[o->parts] = o->n;
    o->closed[o->parts++] = 0;
    path_point(o, x, y);
}
static int part_end(const Path *o, int i) { return i + 1 < o->parts ? o->start[i + 1] : o->n; }
static void path_close(Path *o) {
    if (o->parts) o->closed[o->parts - 1] = 1;
}
static void path_curve(Path *o, double scale, double x1, double y1, double x2, double y2, double x3, double y3) {
    if (!o->n) return;
    double x0 = o->p[o->n - 1].x, y0 = o->p[o->n - 1].y;
    double d1 = fabs(x0 - 2 * x1 + x2) + fabs(y0 - 2 * y1 + y2), d2 = fabs(x1 - 2 * x2 + x3) + fabs(y1 - 2 * y2 + y3), d = (d1 > d2 ? d1 : d2) * scale;
    int n = d < 1e6 ? 1 + (int)sqrt(d * 3) : 100;
    if (n > 100) n = 100;
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        path_point(o, k0 * x0 + k1 * x1 + k2 * x2 + k3 * x3, k0 * y0 + k1 * y1 + k2 * y2 + k3 * y3);
    }
}

static void path_edges(const Path *o, const Mat *m, Edges *s) {
    for (int i = 0; i < o->parts; i++) {
        int a = o->start[i], b = part_end(o, i);
        for (int k = a; k < b; k++) {
            const Pt *p = &o->p[k], *q = &o->p[k + 1 < b ? k + 1 : a];
            edge_add(s, mat_x(m, p->x, p->y), mat_y(m, p->x, p->y), mat_x(m, q->x, q->y), mat_y(m, q->x, q->y));
        }
    }
}

typedef struct { double width, miter; int cap, join; double dash[16], phase; int dashes, exact /* thin ones get no wider */; } Pen;

/* A shape without dents, always the same way round: many of them together
   are filled as one. */
static void convex(Edges *s, const Mat *m, const Pt *p, int n) {
    double area = 0;
    Pt q[40];
    if (n > 40) n = 40;
    for (int i = 0; i < n; i++) q[i] = (Pt){mat_x(m, p[i].x, p[i].y), mat_y(m, p[i].x, p[i].y)};
    for (int i = 0; i < n; i++) area += q[i].x * q[(i + 1) % n].y - q[(i + 1) % n].x * q[i].y;
    for (int i = 0; i < n; i++) {
        const Pt *a = &q[i], *b = &q[(i + 1) % n];
        if (area > 0) edge_add(s, a->x, a->y, b->x, b->y);
        else edge_add(s, b->x, b->y, a->x, a->y);
    }
}

static void dot(Edges *s, const Mat *m, Pt at, double r, double scale) {
    Pt p[32];
    int n = 8 + (int)sqrt(r * scale * 20);
    if (n > 32) n = 32;
    for (int i = 0; i < n; i++) p[i] = (Pt){at.x + r * cos(2 * M_PI * i / n), at.y + r * sin(2 * M_PI * i / n)};
    convex(s, m, p, n);
}

static void line_piece(Edges *s, const Mat *m, Pt a, Pt b, double r, int cap_a, int cap_b) { /* (caps: 2 stands out half the width) */
    double dx = b.x - a.x, dy = b.y - a.y, len = sqrt(dx * dx + dy * dy);
    if (!(len > 0)) return;
    dx *= r / len, dy *= r / len;
    if (cap_a == 2) a.x -= dx, a.y -= dy;
    if (cap_b == 2) b.x += dx, b.y += dy;
    Pt q[4] = {{a.x - dy, a.y + dx}, {b.x - dy, b.y + dx}, {b.x + dy, b.y - dx}, {a.x + dy, a.y - dx}};
    convex(s, m, q, 4);
}

static void corner(Edges *s, const Mat *m, Pt a, Pt at, Pt b, double r, const Pen *pen, double scale) {
    double ux = at.x - a.x, uy = at.y - a.y, vx = b.x - at.x, vy = b.y - at.y, lu = sqrt(ux * ux + uy * uy), lv = sqrt(vx * vx + vy * vy);
    if (!(lu > 0) || !(lv > 0)) return;
    ux /= lu, uy /= lu, vx /= lv, vy /= lv;
    double cross = ux * vy - uy * vx, dot_ = ux * vx + uy * vy;
    if (fabs(cross) < 1e-6 && dot_ > 0) return;
    if (pen->join == 1) {
        if (r * scale > 0.6) dot(s, m, at, r, scale);
        return;
    }
    double side = cross > 0 ? -1 : 1; /* the outer side */
    Pt p = {at.x - uy * r * side, at.y + ux * r * side}, q = {at.x - vy * r * side, at.y + vx * r * side};
    double half = sqrt((1 - dot_) / 2), cosine = sqrt((1 + dot_) / 2); /* (of half the turn) */
    (void)half;
    if (pen->join == 0 && cosine > 1e-6 && 1 / cosine <= pen->miter) {
        double mx = -uy - vy, my = ux + vx, ml = sqrt(mx * mx + my * my);
        if (ml > 1e-9) {
            Pt tip = {at.x + mx / ml * r / cosine * side, at.y + my / ml * r / cosine * side}, four[4] = {at, p, tip, q};
            convex(s, m, four, 4);
            return;
        }
    }
    Pt three[3] = {at, p, q};
    convex(s, m, three, 3);
}

static void stroke_run(Edges *s, const Mat *m, const Pt *p, int n, int closed, double r, const Pen *pen, double scale) {
    if (n == 1 || (n == 2 && p[0].x == p[1].x && p[0].y == p[1].y)) {
        if (pen->cap == 1) dot(s, m, p[0], r, scale);
        else if (pen->cap == 2) {
            Pt q[4] = {{p[0].x - r, p[0].y - r}, {p[0].x + r, p[0].y - r}, {p[0].x + r, p[0].y + r}, {p[0].x - r, p[0].y + r}};
            convex(s, m, q, 4);
        }
        return;
    }
    int pieces = closed ? n : n - 1;
    for (int i = 0; i < pieces; i++) line_piece(s, m, p[i], p[(i + 1) % n], r, !closed && !i ? pen->cap : 0, !closed && i == pieces - 1 ? pen->cap : 0);
    for (int i = closed ? 0 : 1; i < (closed ? n : n - 1); i++) corner(s, m, p[(i + n - 1) % n], p[i], p[(i + 1) % n], r, pen, scale);
    if (!closed && pen->cap == 1) dot(s, m, p[0], r, scale), dot(s, m, p[n - 1], r, scale);
}

static void stroke_edges(const Path *o, const Mat *m, const Pen *pen, Edges *s) {
    double scale = mat_size(m), r = pen->width / 2;
    if (!(scale > 0)) return;
    if (r * scale < 0.45 && !pen->exact) r = 0.45 / scale; /* (the thinnest lines can still be seen) */
    double all = 0;
    for (int i = 0; i < pen->dashes; i++) all += pen->dash[i];
    int dashed = pen->dashes && all * scale > 0.3;
    for (int i = 0; i < o->parts; i++) {
        int a = o->start[i], n = part_end(o, i) - a, closed = o->closed[i];
        if (n <= 0) continue;
        const Pt *from = o->p + a;
        Pt *p = malloc(sizeof(Pt) * (size_t)(n + 2));
        if (!p) return;
        int k = 0;
        for (int j = 0; j < n; j++) /* (no two in the same place) */
            if (!k || fabs(from[j].x - p[k - 1].x) + fabs(from[j].y - p[k - 1].y) > 1e-9) p[k++] = from[j];
        while (closed && k > 1 && fabs(p[0].x - p[k - 1].x) + fabs(p[0].y - p[k - 1].y) <= 1e-9) k--;
        if (pen->exact && k < 2) { /* (the web's canvas: a line without length is none) */
            free(p);
            continue;
        }
        if (closed && k < 3 && k > 1) p[k++] = p[0], closed = 0;
        if (!dashed) {
            stroke_run(s, m, p, k, closed && k > 2, r, pen, scale);
            free(p);
            continue;
        }
        if (closed) p[k++] = p[0];
        Pt *run = malloc(sizeof(Pt) * (size_t)(k + 2));
        if (!run) {
            free(p);
            return;
        }
        int at = 0, on = 1, rn = 0;
        double left = fmod(pen->phase, all * (pen->dashes & 1 ? 2 : 1)), length = 0;
        if (!(left >= 0)) left = 0;
        while (left >= pen->dash[at] && (left > 0 || pen->dash[at] == 0)) {
            left -= pen->dash[at];
            at = (at + 1) % pen->dashes, on = !on;
            if (++length > 100) break;
        }
        left = pen->dash[at] - left;
        if (on && k) run[rn++] = p[0];
        long long count = 0;
        for (int j = 0; j + 1 < k; j++) {
            double dx = p[j + 1].x - p[j].x, dy = p[j + 1].y - p[j].y, len = sqrt(dx * dx + dy * dy), gone = 0;
            while (len - gone > left && ++count < 200000) {
                gone += left;
                Pt q = {p[j].x + dx * gone / len, p[j].y + dy * gone / len};
                if (on) {
                    run[rn++] = q;
                    stroke_run(s, m, run, rn, 0, r, pen, scale);
                    rn = 0;
                } else run[0] = q, rn = 1;
                on = !on;
                at = (at + 1) % pen->dashes;
                left = pen->dash[at];
            }
            left -= len - gone;
            if (on && rn <= k) run[rn++] = p[j + 1];
        }
        if (on && rn > 1) stroke_run(s, m, run, rn, 0, r, pen, scale);
        free(run), free(p);
    }
}
