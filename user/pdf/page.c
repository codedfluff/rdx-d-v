/* pdf/page.c - a page's program: carried out, it draws the page, or lists
   its letters and where they are. Included from pdffile.c. */

/* So much a page may do at the most: some files never end. */
#ifdef RDX_FUZZ
#define OPS_MAX 3000
#else
#define OPS_MAX 30000000
#endif

/* ---------------------------------------------------------------- shadings */

typedef struct Shade Shade;
struct Shade {
    int kind, plain;            /* plain: outside of it a colour of its own */
    unsigned backdrop;
    Space *space;
    Fn *fn;
    unsigned table[257];        /* the colours along it */
    float t0, t1;
    double q[6];
    int before, after;          /* it goes on past its ends */
    Mat fn_back;
    float fn_domain[4];
    Layer *mesh;                /* kinds 4 to 7: drawn beforehand, in pixels */
};

static unsigned shade_at(const Shade *s, double x, double y) {
    double t;
    if (s->kind == 1) {
        float in[FN_MAX] = {(float)mat_x(&s->fn_back, x, y), (float)mat_y(&s->fn_back, x, y)}, out[FN_MAX] = {0};
        if (in[0] < s->fn_domain[0] || in[0] > s->fn_domain[1] || in[1] < s->fn_domain[2] || in[1] > s->fn_domain[3]) return s->plain ? s->backdrop : 0;
        fn_run(s->fn, in, out);
        return 0xFF000000u | rgb_in(s->space, out);
    }
    const double *q = s->q;
    if (s->kind == 2) {
        double dx = q[2] - q[0], dy = q[3] - q[1], all = dx * dx + dy * dy;
        t = all > 0 ? ((x - q[0]) * dx + (y - q[1]) * dy) / all : 0;
    } else { /* circles, from one to another: the last one that goes through here */
        double cx = q[3] - q[0], cy = q[4] - q[1], dr = q[5] - q[2], px = x - q[0], py = y - q[1];
        double a = cx * cx + cy * cy - dr * dr, b = px * cx + py * cy + q[2] * dr, c = px * px + py * py - q[2] * q[2], ts[2];
        int n = 0, found = 0;
        if (fabs(a) < 1e-9) {
            if (fabs(b) > 1e-12) ts[n++] = c / (2 * b);
        } else {
            double under = b * b - a * c;
            if (under >= 0) {
                double r = sqrt(under), one = (b + r) / a, two = (b - r) / a;
                ts[n++] = one > two ? one : two, ts[n++] = one > two ? two : one;
            }
        }
        t = 0;
        for (int i = 0; i < n && !found; i++)
            if (q[2] + ts[i] * dr >= 0 && (ts[i] >= 0 || s->before) && (ts[i] <= 1 || s->after)) t = ts[i], found = 1;
        if (!found) return s->plain ? s->backdrop : 0;
    }
    if (!(t >= 0)) { if (!s->before) return s->plain ? s->backdrop : 0; t = 0; }
    if (t > 1) { if (!s->after) return s->plain ? s->backdrop : 0; t = 1; }
    return s->table[(int)(t * 256)];
}

/* ---------------------------------------------------------------- the state */

typedef struct {
    Space *space;
    float v[FN_MAX];
    Obj *pattern;
} Ink;

typedef struct {
    Mat m;
    Clip *clip, *soft;
    Ink fill, line;
    Pen pen;
    float fill_alpha, line_alpha;
    int blend;
    Face *face;
    double size, chars, words, stretch, lead, rise;
    int mode;
} State;

#define STATES 200
typedef struct {
    Pdf *p;
    Arena a;                    /* what is read for this page */
    Layer *to;
    int quiet;                  /* only the letters are wanted */
    State s, saved[STATES];
    int depth;
    Mat base;                   /* the page's own */
    Path path;
    double x, y, x0, y0;
    int clip_next;              /* 1, 2: the path cuts what comes, too (2: even-odd) */
    Clip *text_clip;
    Mat text, row;
    int forms, tiles;           /* how deep in drawings within drawings */
    int plain;                  /* a pattern or letter without colours of its own */
    int hidden, marks;          /* parts that are switched off */
    unsigned char mark_hides[64];
    long long ops;
    int only_glyph_color;
    PdfText *out;               /* the letters */
} Run;

static void run_stream(Run *r, Obj *content, Obj *resources);
static void run_form(Run *r, Obj *form, Obj *resources);

static Target target_of(Run *r) { return (Target){r->to, NULL, r->s.clip, r->s.soft}; }

static Layer *layer_new(int x, int y, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    Layer *l = (size_t)w * (size_t)h > 64000000 ? NULL : malloc(sizeof(Layer));
    if (!l) return NULL;
    *l = (Layer){x, y, w, h, calloc((size_t)w * (size_t)h, 4)};
    if (l->px) return l;
    free(l);
    return NULL;
}
static void layer_free(Layer *l) {
    if (l) free(l->px), free(l);
}

static void save(Run *r) {
    if (r->depth >= STATES) {
        r->depth++; /* (counted, not kept) */
        return;
    }
    r->saved[r->depth++] = r->s;
    clip_keep(r->s.clip), clip_keep(r->s.soft);
}
static void restore(Run *r, int down_to) {
    if (r->depth <= down_to) return;
    if (--r->depth >= STATES) return;
    clip_drop(r->s.clip), clip_drop(r->s.soft);
    r->s = r->saved[r->depth];
}

static void cut_box(Run *r, int x0, int y0, int x1, int y1) {
    Clip *c = r->s.clip;
    int a = x0 > c->x0 ? x0 : c->x0, b = y0 > c->y0 ? y0 : c->y0, d = x1 < c->x1 ? x1 : c->x1, e = y1 < c->y1 ? y1 : c->y1;
    Clip *n = clip_new(a, b, d, e, c->mask != NULL);
    if (!n) return;
    if (n->mask) for (int y = n->y0; y < n->y1; y++)
        memcpy(n->mask + (size_t)(y - n->y0) * (size_t)(n->x1 - n->x0), c->mask + (size_t)(y - c->y0) * (size_t)(c->x1 - c->x0) + (n->x0 - c->x0), (size_t)(n->x1 - n->x0));
    clip_drop(c);
    r->s.clip = n;
}

static int near_int(double v) { return (int)floor(clampf((float)v, -1e6f, 1e6f) + 0.5); }

/* Is the path a box along the axes? Then where it is, in pixels. */
static int path_box(const Path *o, const Mat *m, double box[4]) {
    if (o->parts != 1 || o->n < 4 || o->n > 5) return 0;
    if (o->n == 5 && (o->p[4].x != o->p[0].x || o->p[4].y != o->p[0].y)) return 0;
    double x[4], y[4];
    for (int i = 0; i < 4; i++) x[i] = mat_x(m, o->p[i].x, o->p[i].y), y[i] = mat_y(m, o->p[i].x, o->p[i].y);
    int one = fabs(x[0] - x[1]) < 0.01 && fabs(y[1] - y[2]) < 0.01 && fabs(x[2] - x[3]) < 0.01 && fabs(y[3] - y[0]) < 0.01;
    int two = fabs(y[0] - y[1]) < 0.01 && fabs(x[1] - x[2]) < 0.01 && fabs(y[2] - y[3]) < 0.01 && fabs(x[3] - x[0]) < 0.01;
    if (!one && !two) return 0;
    box[0] = x[0] < x[2] ? x[0] : x[2], box[2] = x[0] < x[2] ? x[2] : x[0];
    box[1] = y[0] < y[2] ? y[0] : y[2], box[3] = y[0] < y[2] ? y[2] : y[0];
    return 1;
}

static void cut_path(Run *r, int even_odd) {
    double b[4];
    if (r->quiet) return;
    if (!r->path.n) {
        cut_box(r, 0, 0, 0, 0);
        return;
    }
    if (path_box(&r->path, &r->s.m, b)) {
        int x0 = near_int(b[0]), y0 = near_int(b[1]), x1 = near_int(b[2]), y1 = near_int(b[3]);
        cut_box(r, x0, y0, x1 > x0 ? x1 : b[2] > b[0] ? x0 + 1 : x0, y1 > y0 ? y1 : b[3] > b[1] ? y0 + 1 : y0);
        return;
    }
    Edges e = {0};
    path_edges(&r->path, &r->s.m, &e);
    Clip *c = r->s.clip;
    int x0 = c->x0, y0 = c->y0, x1 = c->x1, y1 = c->y1;
    if (e.n) {
        if ((int)floor(e.left) > x0) x0 = (int)floor(e.left);
        if ((int)floor(e.top) > y0) y0 = (int)floor(e.top);
        if ((int)ceil(e.right) < x1) x1 = (int)ceil(e.right);
        if ((int)ceil(e.bottom) < y1) y1 = (int)ceil(e.bottom);
    } else x1 = x0;
    Clip *n = clip_new(x0, y0, x1, y1, 1);
    if (n) {
        Target t = {NULL, n, c, NULL};
        Paint p = {0};
        fill_edges(&t, &p, &e, even_odd, &r->p->stop);
        clip_drop(c);
        r->s.clip = n;
    }
    free(e.e);
}

/* ---------------------------------------------------------------- patterns and shadings as ink */

static unsigned shade_color(const Shade *s, float t) {
    float in[FN_MAX] = {t}, out[FN_MAX] = {0};
    if (s->fn) fn_run(s->fn, in, out);
    else out[0] = t;
    return 0xFF000000u | rgb_in(s->space, out);
}

typedef struct { double x, y; float v[FN_MAX]; } Corner;

static void mesh_triangle(Run *r, Shade *s, const Corner *a, const Corner *b, const Corner *c) {
    Layer *l = s->mesh;
    double area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    if (!(fabs(area) > 1e-9) || !isfinite(area)) return;
    double left = fmin(a->x, fmin(b->x, c->x)), right = fmax(a->x, fmax(b->x, c->x)), top = fmin(a->y, fmin(b->y, c->y)), bottom = fmax(a->y, fmax(b->y, c->y));
    int x0 = (int)fmax(left - 1, l->x), x1 = (int)fmin(right + 1, l->x + l->w), y0 = (int)fmax(top - 1, l->y), y1 = (int)fmin(bottom + 1, l->y + l->h);
    int n = s->fn ? 1 : s->space->n;
    for (int y = y0; y < y1 && !r->p->stop; y++) for (int x = x0; x < x1; x++) {
        double px = x + 0.5, py = y + 0.5;
        double wb = ((px - a->x) * (c->y - a->y) - (c->x - a->x) * (py - a->y)) / area, wc = ((b->x - a->x) * (py - a->y) - (px - a->x) * (b->y - a->y)) / area, wa = 1 - wb - wc;
        double slack = -0.6 / sqrt(fabs(area)) - 1e-3; /* (a little over the edge, so that no gaps show) */
        if (wa < slack || wb < slack || wc < slack) continue;
        float v[FN_MAX] = {0};
        for (int k = 0; k < n; k++) v[k] = (float)(wa * a->v[k] + wb * b->v[k] + wc * c->v[k]);
        l->px[(size_t)(y - l->y) * (size_t)l->w + (size_t)(x - l->x)] = s->fn ? s->table[(int)(clampf((v[0] - s->t0) / (s->t1 - s->t0 != 0 ? s->t1 - s->t0 : 1), 0, 1) * 256)] : 0xFF000000u | rgb_in(s->space, v);
    }
}

static float mesh_number(Bits *b, int bits, const float *range) {
    double v = 0, most = 0;
    for (int left = bits; left > 0;) {
        int k = left > 8 ? 8 : left;
        v = v * (1 << k) + peek(b, k);
        most = most * (1 << k) + ((1 << k) - 1);
        b->at += (size_t)k;
        left -= k;
    }
    return (float)(range[0] + v / most * (range[1] - range[0]));
}

static void mesh_patch(Run *r, Shade *s, const Pt q[16], const Corner c[4]) { /* q: four rows of four */
    enum { N = 10 };
    static const int UP[4] = {0, 0, 1, 1}, ACROSS[4] = {0, 1, 1, 0}; /* where the corners are: (row, column) in 0 and 1 */
    Corner g[N + 1][N + 1];
    int n = s->fn ? 1 : s->space->n;
    memset(g, 0, sizeof(g));
    for (int i = 0; i <= N; i++) for (int j = 0; j <= N; j++) {
        double u = (double)i / N, v = (double)j / N, bu[4] = {(1 - u) * (1 - u) * (1 - u), 3 * u * (1 - u) * (1 - u), 3 * u * u * (1 - u), u * u * u},
               bv[4] = {(1 - v) * (1 - v) * (1 - v), 3 * v * (1 - v) * (1 - v), 3 * v * v * (1 - v), v * v * v};
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) g[i][j].x += bu[a] * bv[b] * q[a * 4 + b].x, g[i][j].y += bu[a] * bv[b] * q[a * 4 + b].y;
        for (int k = 0; k < 4; k++) {
            float w = (float)((UP[k] ? u : 1 - u) * (ACROSS[k] ? v : 1 - v));
            for (int e = 0; e < n; e++) g[i][j].v[e] += w * c[k].v[e];
        }
    }
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) mesh_triangle(r, s, &g[i][j], &g[i + 1][j], &g[i][j + 1]), mesh_triangle(r, s, &g[i + 1][j + 1], &g[i + 1][j], &g[i][j + 1]);
}

static void mesh_draw(Run *r, Shade *s, Obj *o, const Mat *m) {
    Pdf *p = r->p;
    size_t n;
    unsigned char *d = stream_data(p, o, &n, NULL, NULL);
    const Clip *cl = r->s.clip;
    s->mesh = layer_new(cl->x0, cl->y0, cl->x1 - cl->x0, cl->y1 - cl->y0);
    if (!d || !s->mesh) {
        free(d);
        return;
    }
    int bc = int_of(p, o, "BitsPerCoordinate", 8), bp = int_of(p, o, "BitsPerComponent", 8), bf = int_of(p, o, "BitsPerFlag", 8), row = int_of(p, o, "VerticesPerRow", 2);
    int colors = s->fn ? 1 : s->space->n;
    float range[4 + FN_MAX * 2];
    Obj *decode = get(p, o, "Decode");
    for (int i = 0; i < 4 + colors * 2; i++) range[i] = (float)num_at(p, decode, i, i & 1);
    if (bc < 1 || bc > 32 || bp < 1 || bp > 16 || bf < 1 || bf > 8) bc = 0;
    Bits b = {d, n, 0};
    Corner v[3] = {{0}};
    if (s->kind == 4 && bc) {
        int have = 0;
        while (b.at + (size_t)(bf + bc * 2 + bp * colors) <= n * 8 && !p->stop) {
            int flag = (int)peek(&b, bf) & 3;
            b.at += (size_t)bf;
            Corner c = {0};
            double x = mesh_number(&b, bc, range), y = mesh_number(&b, bc, range + 2);
            c.x = mat_x(m, x, y), c.y = mat_y(m, x, y);
            for (int k = 0; k < colors; k++) c.v[k] = mesh_number(&b, bp, range + 4 + k * 2);
            b.at = (b.at + 7) / 8 * 8;
            if (have < 3) v[have++] = c;
            else if (flag == 1) v[0] = v[1], v[1] = v[2], v[2] = c;
            else if (flag == 2) v[1] = v[2], v[2] = c;
            else v[0] = c, have = 1;
            if (have == 3) mesh_triangle(r, s, &v[0], &v[1], &v[2]);
        }
    } else if (s->kind == 5 && bc && row >= 2 && row < 100000) {
        Corner *last = calloc((size_t)row * 2, sizeof(Corner)), *now = last ? last + row : NULL;
        for (int y = 0; last && !p->stop && b.at + (size_t)row * (size_t)(bc * 2 + bp * colors) <= n * 8; y++) {
            for (int x = 0; x < row; x++) {
                Corner c = {0};
                double u = mesh_number(&b, bc, range), w = mesh_number(&b, bc, range + 2);
                c.x = mat_x(m, u, w), c.y = mat_y(m, u, w);
                for (int k = 0; k < colors; k++) c.v[k] = mesh_number(&b, bp, range + 4 + k * 2);
                b.at = (b.at + 7) / 8 * 8;
                now[x] = c;
            }
            for (int x = 0; y && x + 1 < row; x++) mesh_triangle(r, s, &last[x], &last[x + 1], &now[x]), mesh_triangle(r, s, &now[x + 1], &last[x + 1], &now[x]);
            memcpy(last, now, sizeof(Corner) * (size_t)row);
        }
        free(last);
    } else if (bc) {
        /* The places of the 12 points round the edge, and the 4 within, in the square of 16. */
        static const int AT[16] = {0, 1, 2, 3, 7, 11, 15, 14, 13, 12, 8, 4, 5, 6, 10, 9};
        int all = s->kind == 7 ? 16 : 12;
        Pt e[16] = {{0, 0}};
        Corner c[4] = {{0}};
        while (b.at + (size_t)bf < n * 8 && !p->stop) {
            int flag = (int)peek(&b, bf) & 3, from = flag ? 4 : 0;
            b.at += (size_t)bf;
            if (b.at + (size_t)((all - from) * bc * 2 + (flag ? 2 : 4) * bp * colors) > n * 8) break;
            if (flag) { /* it shares an edge with the last one */
                Pt keep[4];
                Corner c0 = c[flag], c1 = c[(flag + 1) % 4];
                for (int i = 0; i < 4; i++) keep[i] = e[(flag * 3 + i) % 12];
                memcpy(e, keep, sizeof(keep));
                c[0] = c0, c[1] = c1;
            }
            for (int i = from; i < all; i++) {
                double x = mesh_number(&b, bc, range), y = mesh_number(&b, bc, range + 2);
                e[i] = (Pt){mat_x(m, x, y), mat_y(m, x, y)};
            }
            for (int i = flag ? 2 : 0; i < 4; i++) for (int k = 0; k < colors; k++) c[i].v[k] = mesh_number(&b, bp, range + 4 + k * 2);
            b.at = (b.at + 7) / 8 * 8;
            Pt q[16];
            for (int i = 0; i < 16; i++) q[AT[i]] = i < all ? e[i] : (Pt){0, 0};
            if (all == 12) { /* the inner four follow from the edge */
#define INNER(to, a, b1, b2, c1, c2, d1, d2, f) q[to] = (Pt){(-4 * q[a].x + 6 * (q[b1].x + q[b2].x) - 2 * (q[c1].x + q[c2].x) + 3 * (q[d1].x + q[d2].x) - q[f].x) / 9, \
                                                             (-4 * q[a].y + 6 * (q[b1].y + q[b2].y) - 2 * (q[c1].y + q[c2].y) + 3 * (q[d1].y + q[d2].y) - q[f].y) / 9}
                INNER(5, 0, 1, 4, 3, 12, 13, 7, 15);
                INNER(6, 3, 2, 7, 0, 15, 14, 4, 12);
                INNER(9, 12, 8, 13, 0, 15, 11, 1, 3);
                INNER(10, 15, 11, 14, 12, 3, 2, 8, 0);
            }
            mesh_patch(r, s, q, c);
        }
    }
    free(d);
}

static Shade *shade_read(Run *r, Obj *o, const Mat *m, int as_pattern) {
    Pdf *p = r->p;
    Shade *s = take(&r->a, sizeof(Shade));
    if (!s || !is_dict(o)) return NULL;
    s->kind = int_of(p, o, "ShadingType", 0);
    s->space = space_read(p, &r->a, get(p, o, "ColorSpace"), &NOTHING, 0);
    if (!s->space || s->space->kind == C_PATTERN || s->kind < 1 || s->kind > 7) return NULL;
    Obj *fn = get(p, o, "Function"), *coords = get(p, o, "Coords"), *domain = get(p, o, "Domain"), *extend = get(p, o, "Extend"), *back = get(p, o, "Background");
    if (fn->type) {
        s->fn = fn_read(p, &r->a, fn, 0);
        if (!s->fn) return NULL;
    } else if (s->kind < 4) return NULL;
    if (as_pattern && back->type == O_ARR) {
        float v[FN_MAX] = {0};
        for (int i = 0; i < s->space->n && i < FN_MAX; i++) v[i] = (float)num_at(p, back, i, 0);
        s->plain = 1;
        s->backdrop = 0xFF000000u | rgb_in(s->space, v);
    }
    s->t0 = (float)num_at(p, domain, 0, 0), s->t1 = (float)num_at(p, domain, 1, 1);
    if (s->kind >= 4) {
        Obj *decode = get(p, o, "Decode");
        s->t0 = (float)num_at(p, decode, 4, 0), s->t1 = (float)num_at(p, decode, 5, 1);
    }
    if (s->kind == 1) {
        Mat inner = SAME;
        Obj *matrix = get(p, o, "Matrix");
        if (matrix->type == O_ARR) inner = (Mat){num_at(p, matrix, 0, 1), num_at(p, matrix, 1, 0), num_at(p, matrix, 2, 0), num_at(p, matrix, 3, 1), num_at(p, matrix, 4, 0), num_at(p, matrix, 5, 0)};
        for (int i = 0; i < 4; i++) s->fn_domain[i] = (float)num_at(p, domain, i, i & 1);
        if (!mat_back(&inner, &s->fn_back) || s->fn->in != 2) return NULL;
        return s;
    }
    if (s->fn) {
        if (s->fn->in != 1) return NULL;
        for (int i = 0; i <= 256; i++) s->table[i] = shade_color(s, s->t0 + (s->t1 - s->t0) * (float)i / 256);
    }
    for (int i = 0; i < 6; i++) s->q[i] = num_at(p, coords, i, 0);
    s->before = is_true(item(p, extend, 0)), s->after = is_true(item(p, extend, 1));
    if (s->kind >= 4) {
        if (o->type != O_STREAM) return NULL;
        mesh_draw(r, s, o, m);
        if (!s->mesh) return NULL;
    }
    return s;
}

static Mat matrix_of(Pdf *p, Obj *o) {
    if (o->type != O_ARR || o->len < 6) return SAME;
    return (Mat){num_at(p, o, 0, 1), num_at(p, o, 1, 0), num_at(p, o, 2, 0), num_at(p, o, 3, 1), num_at(p, o, 4, 0), num_at(p, o, 5, 0)};
}

typedef struct { Paint p; Layer *own; Shade *shade; Pic pic; } Brush; /* a paint and what belongs to it */

static void brush_free(Brush *b) {
    layer_free(b->own);
    if (b->shade) layer_free(b->shade->mesh), b->shade->mesh = NULL;
}

/* A small drawing that is repeated: drawn once. */
static int tile_make(Run *r, Obj *pattern, const Ink *ink, Brush *b) {
    Pdf *p = r->p;
    Mat m = mat_mul(matrix_of(p, get(p, pattern, "Matrix")), r->base);
    Obj *box = get(p, pattern, "BBox");
    double bx = num_at(p, box, 0, 0), by = num_at(p, box, 1, 0), bw = num_at(p, box, 2, 0) - bx, bh = num_at(p, box, 3, 0) - by;
    double xs = fabs(num_of(p, pattern, "XStep", bw)), ys = fabs(num_of(p, pattern, "YStep", bh));
    if (!(xs > 0)) xs = bw;
    if (!(ys > 0)) ys = bh;
    if (!(xs > 0) || !(ys > 0) || !(bw > 0) || !(bh > 0) || r->tiles > 3) return 0;
    double wide = xs * sqrt(m.a * m.a + m.b * m.b), high = ys * sqrt(m.c * m.c + m.d * m.d);
    int w = (int)fmin(ceil(wide - 0.01), 3000), h = (int)fmin(ceil(high - 0.01), 3000);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    b->own = layer_new(0, 0, w, h);
    Run *sub = b->own ? calloc(1, sizeof(Run)) : NULL;
    if (!sub) return 0;
    sub->p = p;
    sub->to = b->own;
    sub->tiles = r->tiles + 1;
    sub->forms = r->forms + 1;
    sub->ops = r->ops;
    int over_x = bw > xs * 1.01, over_y = bh > ys * 1.01;
    for (int j = -over_y; j <= over_y; j++) for (int i = -over_x; i <= over_x; i++) {
        sub->base = sub->s.m = (Mat){w / xs, 0, 0, h / ys, (-bx + i * xs) * w / xs, (-by + j * ys) * h / ys};
        sub->s.clip = clip_new(0, 0, w, h, 0);
        sub->s.fill.space = sub->s.line.space = &GRAY;
        sub->s.pen = (Pen){1, 10, 0, 0, {0}, 0, 0};
        sub->s.fill_alpha = sub->s.line_alpha = 1;
        sub->s.stretch = 1;
        if (int_of(p, pattern, "PaintType", 1) == 2 && ink->space->base) {
            sub->s.fill.space = sub->s.line.space = ink->space->base;
            memcpy(sub->s.fill.v, ink->v, sizeof(ink->v)), memcpy(sub->s.line.v, ink->v, sizeof(ink->v));
            sub->plain = 1;
        }
        if (sub->s.clip) run_stream(sub, pattern, get(p, pattern, "Resources"));
        restore(sub, 0);
        clip_drop(sub->s.clip), clip_drop(sub->s.soft);
        sub->s = (State){0};
    }
    r->ops = sub->ops;
    path_free(&sub->path);
    arena_free(&sub->a);
    free(sub);
    Mat unit = mat_mul((Mat){xs, 0, 0, ys, bx, by}, m); /* one tile as the square of 1 */
    if (!mat_back(&unit, &b->p.back)) return 0;
    b->pic = (Pic){w, h, b->own->px};
    b->p.kind = 2;
    b->p.pic = &b->pic;
    return 1;
}

/* What to paint with now. 0: nothing. */
static int brush_make(Run *r, const Ink *ink, float alpha, Brush *b) {
    memset(b, 0, sizeof(*b));
    b->p.alpha = (unsigned)(clampf(alpha, 0, 1) * 255 + 0.5f);
    b->p.blend = r->s.blend;
    if (r->quiet || r->hidden || !b->p.alpha) return 0;
    if (ink->space->kind == C_TINT && ink->space->none) return 0;
    if (ink->space->kind != C_PATTERN) {
        b->p.color = rgb_in(ink->space, ink->v);
        return 1;
    }
    Obj *pattern = ink->pattern;
    if (!pattern || !is_dict(pattern)) return 0;
    if (int_of(r->p, pattern, "PatternType", 0) == 2) {
        Mat m = mat_mul(matrix_of(r->p, get(r->p, pattern, "Matrix")), r->base);
        b->shade = shade_read(r, get(r->p, pattern, "Shading"), &m, 1);
        if (!b->shade || !mat_back(&m, &b->p.back)) return 0;
        b->p.kind = b->shade->mesh ? 4 : 3;
        b->p.shade = b->shade;
        b->p.layer = b->shade->mesh;
        return 1;
    }
    return pattern->type == O_STREAM && tile_make(r, pattern, ink, b);
}

/* ---------------------------------------------------------------- painting the path */

static void paint_edges(Run *r, Edges *e, const Ink *ink, float alpha, int even_odd) {
    Brush b;
    const Clip *c = r->s.clip;
    if (e->n && e->right > (float)c->x0 && e->left < (float)c->x1 && e->bottom > (float)c->y0 && e->top < (float)c->y1 && brush_make(r, ink, alpha, &b)) {
        Target t = target_of(r);
        fill_edges(&t, &b.p, e, even_odd, &r->p->stop);
        brush_free(&b);
    } else if (e->n && 0) brush_free(&b);
}

static void paint_path(Run *r, int fill, int even_odd, int line) {
    if (!r->quiet && !r->hidden && r->path.n) {
        if (fill) {
            Edges e = {0};
            double b[4];
            if (path_box(&r->path, &r->s.m, b) && (b[2] - b[0] < 1 || b[3] - b[1] < 1)) { /* (thin boxes are lines: they must not vanish) */
                if (b[2] - b[0] < 1) b[0] = floor((b[0] + b[2]) / 2), b[2] = b[0] + 1;
                if (b[3] - b[1] < 1) b[1] = floor((b[1] + b[3]) / 2), b[3] = b[1] + 1;
                edge_add(&e, b[0], b[1], b[0], b[3]), edge_add(&e, b[2], b[3], b[2], b[1]);
            } else path_edges(&r->path, &r->s.m, &e);
            paint_edges(r, &e, &r->s.fill, r->s.fill_alpha, even_odd);
            free(e.e);
        }
        if (line) {
            Edges e = {0};
            stroke_edges(&r->path, &r->s.m, &r->s.pen, &e);
            paint_edges(r, &e, &r->s.line, r->s.line_alpha, 0);
            free(e.e);
        }
    }
    if (r->clip_next) cut_path(r, r->clip_next == 2);
    r->clip_next = 0;
    r->path.n = r->path.parts = 0;
}

/* ---------------------------------------------------------------- pictures */

typedef struct { const Obj *o; Pic pic; unsigned long long used; } Kept;
static Kept kept[12];
static unsigned long long kept_clock;
static const Pdf *kept_of;

static void kept_forget(void) {
    for (int i = 0; i < 12; i++) free(kept[i].pic.px);
    memset(kept, 0, sizeof(kept));
}

/* A picture's numbers: n of them for each pixel, 8 bits each (or 0 / 1 / 3 / 15 at the
   most for those with fewer bits). */
static unsigned char *samples_of(Pdf *p, Obj *o, int w, int h, int *n, int *bits, int *from_jpeg) {
    const Obj *how, *kind;
    size_t len;
    unsigned char *d = stream_data(p, o, &len, &kind, &how), *out;
    *from_jpeg = 0;
    if (!d) return NULL;
    if (kind) {
        int jw, jh, jn;
        if (strcmp(kind->s, "DCTDecode") && strcmp(kind->s, "DCT")) { /* (JPEG 2000 and JBIG2 are not known) */
            free(d);
            return NULL;
        }
        unsigned char *raw = jpeg_samples(d, len, &jw, &jh, &jn, int_of(p, how, "ColorTransform", -1));
        free(d);
        if (!raw) return NULL;
        *from_jpeg = 1, *n = jn, *bits = 8;
        if (jw == w && jh == h) return raw;
        out = calloc((size_t)w * (size_t)h, (size_t)jn);
        for (int y = 0; out && y < h && y < jh; y++) memcpy(out + (size_t)y * (size_t)w * (size_t)jn, raw + (size_t)y * (size_t)jw * (size_t)jn, (size_t)(w < jw ? w : jw) * (size_t)jn);
        free(raw);
        return out;
    }
    size_t row = ((size_t)w * (size_t)*n * (size_t)*bits + 7) / 8, all = (size_t)w * (size_t)*n;
    out = malloc(all * (size_t)h);
    for (int y = 0; out && y < h; y++) {
        const unsigned char *s = d + (size_t)y * row;
        unsigned char *t = out + (size_t)y * all;
        size_t have = (size_t)y * row < len ? len - (size_t)y * row : 0;
        for (size_t i = 0; i < all; i++) {
            size_t b = i * (size_t)*bits;
            if (b / 8 >= have) t[i] = *bits == 1 && *n == 1 ? 1 : 255 >> (8 - (*bits > 8 ? 8 : *bits));
            else t[i] = *bits >= 8 ? s[b / 8] : (unsigned char)(s[b / 8] >> (8 - *bits - (int)(b % 8)) & ((1 << *bits) - 1));
        }
    }
    free(d);
    if (*bits > 8) *bits = 8;
    return out;
}

static int picture_size(Pdf *p, Obj *o, int *w, int *h) {
    *w = integer(get2(p, o, "Width", "W"), 0), *h = integer(get2(p, o, "Height", "H"), 0);
    return *w > 0 && *h > 0 && *w <= 40000 && *h <= 40000 && (long long)*w * *h <= 60000000;
}

/* How solid each pixel is, from a picture that says so. NULL if it cannot be read. */
static unsigned char *mask_of(Pdf *p, Obj *o, int *w, int *h, int stencil) {
    int n = 1, bits = stencil ? 1 : integer(get2(p, o, "BitsPerComponent", "BPC"), 8), jpeg;
    if (!picture_size(p, o, w, h) || bits < 1 || bits > 16) return NULL;
    unsigned char *d = samples_of(p, o, *w, *h, &n, &bits, &jpeg);
    if (!d) return NULL;
    Obj *decode = get2(p, o, "Decode", "D");
    int most = (1 << bits) - 1, turned = num_at(p, decode, 0, 0) > num_at(p, decode, 1, 1);
    if (stencil) turned = !turned; /* (0 is painted) */
    size_t all = (size_t)*w * (size_t)*h;
    for (size_t i = 0; i < all; i++) {
        int v = d[i * (size_t)n] * 255 / most;
        d[i] = (unsigned char)(turned ? 255 - v : v);
    }
    return d;
}

static int picture_read(Run *r, Obj *o, Obj *resources, Pic *out) { /* 0xAARRGGBB */
    Pdf *p = r->p;
    int w, h, n = 1, bits = integer(get2(p, o, "BitsPerComponent", "BPC"), 8), jpeg = 0;
    if (!picture_size(p, o, &w, &h) || (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) return 0;
    Obj *cs = get2(p, o, "ColorSpace", "CS"), *decode = get2(p, o, "Decode", "D");
    Space *space = cs->type ? space_read(p, &r->a, cs, resources, 0) : NULL;
    if (space && space->kind == C_PATTERN) space = NULL;
    n = space ? space->n : 1;
    unsigned char *d = samples_of(p, o, w, h, &n, &bits, &jpeg);
    if (!d) return 0;
    if (!space || space->n != n) {
        if (!jpeg && space) { free(d); return 0; }
        space = n == 1 ? &GRAY : n == 4 ? &CMYK : &RGB;
    }
    size_t all = (size_t)w * (size_t)h;
    unsigned *px = malloc(all * 4);
    if (!px) {
        free(d);
        return 0;
    }
    int most = (1 << bits) - 1, usual = decode->type != O_ARR;
    float lo[FN_MAX], step[FN_MAX];
    for (int k = 0; k < n; k++) {
        double a = 0, b = space->kind == C_INDEXED ? most : 1;
        if (space->kind == C_LAB) a = k ? space->range[k * 2 - 2] : 0, b = k ? space->range[k * 2 - 1] : 100;
        lo[k] = (float)num_at(p, decode, k * 2, a);
        step[k] = ((float)num_at(p, decode, k * 2 + 1, b) - lo[k]) / (float)most;
    }
    if (space->kind == C_RGB && usual && bits == 8) for (size_t i = 0; i < all; i++) px[i] = 0xFF000000u | (unsigned)d[i * 3] << 16 | (unsigned)d[i * 3 + 1] << 8 | d[i * 3 + 2];
    else if (n == 1) {
        unsigned table[256];
        for (int v = 0; v <= most; v++) {
            float in[FN_MAX] = {lo[0] + step[0] * (float)v};
            table[v] = 0xFF000000u | rgb_in(space, in);
        }
        for (size_t i = 0; i < all; i++) px[i] = table[d[i]];
    } else {
        unsigned last = 0, color = 0;
        int have = 0;
        for (size_t i = 0; i < all; i++) {
            const unsigned char *s = d + i * (size_t)n;
            unsigned key = 0;
            for (int k = 0; k < n && k < 4; k++) key = key << 8 | s[k];
            if (!have || key != last || n > 4) { /* (neighbours are often the same) */
                float in[FN_MAX] = {0};
                for (int k = 0; k < n; k++) in[k] = lo[k] + step[k] * (float)s[k];
                color = 0xFF000000u | rgb_in(space, in);
                last = key, have = n <= 4;
            }
            px[i] = color;
            if (!(i & 0xFFFF) && p->stop) break;
        }
    }
    /* What of it can be seen through. */
    Obj *soft = get(p, o, "SMask"), *mask = get(p, o, "Mask");
    if (mask->type == O_ARR && soft->type != O_STREAM) for (size_t i = 0; i < all; i++) {
        int in = 1;
        for (int k = 0; k < n && in; k++) in = d[i * (size_t)n + (size_t)k] >= integer(item(p, mask, k * 2), 0) && d[i * (size_t)n + (size_t)k] <= integer(item(p, mask, k * 2 + 1), 255);
        if (in) px[i] = 0;
    }
    free(d);
    if (soft->type != O_STREAM && mask->type == O_STREAM) soft = mask;
    if (soft->type == O_STREAM) {
        int mw, mh;
        unsigned char *m = mask_of(p, soft, &mw, &mh, soft == mask);
        if (m) {
            if (soft == mask) for (size_t i = 0; i < (size_t)mw * (size_t)mh; i++) m[i] = m[i]; /* (0 is painted: mask_of turned it) */
            if ((size_t)mw * (size_t)mh > all) { /* the finer one gives the size */
                unsigned *bigger = malloc((size_t)mw * (size_t)mh * 4);
                if (bigger) {
                    for (int y = 0; y < mh; y++) for (int x = 0; x < mw; x++) bigger[(size_t)y * (size_t)mw + (size_t)x] = px[(size_t)((long long)y * h / mh) * (size_t)w + (size_t)((long long)x * w / mw)];
                    free(px);
                    px = bigger, w = mw, h = mh;
                }
            }
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                unsigned *q = &px[(size_t)y * (size_t)w + (size_t)x];
                *q = (*q & 0xFFFFFF) | (unsigned)m[(size_t)((long long)y * mh / h) * (size_t)mw + (size_t)((long long)x * mw / w)] << 24;
            }
            free(m);
        }
    }
    *out = (Pic){w, h, px};
    return 1;
}

/* Smaller by whole numbers, each pixel the average of those it stands for. */
static int picture_shrink(const Pic *in, int kx, int ky, Pic *out) {
    int w = (in->w + kx - 1) / kx, h = (in->h + ky - 1) / ky;
    out->px = malloc((size_t)w * (size_t)h * 4);
    if (!out->px) return 0;
    out->w = w, out->h = h;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        unsigned long long a = 0, c[3] = {0, 0, 0};
        unsigned n = 0;
        int x1 = (x + 1) * kx < in->w ? (x + 1) * kx : in->w, y1 = (y + 1) * ky < in->h ? (y + 1) * ky : in->h;
        for (int j = y * ky; j < y1; j++) {
            const unsigned *s = in->px + (size_t)j * (size_t)in->w;
            for (int i = x * kx; i < x1; i++) {
                unsigned q = s[i], qa = q >> 24;
                a += qa, c[0] += (q >> 16 & 255) * qa, c[1] += (q >> 8 & 255) * qa, c[2] += (q & 255) * qa;
                n++;
            }
        }
        out->px[(size_t)y * (size_t)w + (size_t)x] = !a ? 0 : (unsigned)((a + n / 2) / n) << 24 | (unsigned)((c[0] + a / 2) / a) << 16 | (unsigned)((c[1] + a / 2) / a) << 8 | (unsigned)((c[2] + a / 2) / a);
    }
    return 1;
}

static void picture_draw(Run *r, const Pic *pic, const Brush *under) {
    const Mat *m = &r->s.m;
    double wide = sqrt(m->a * m->a + m->b * m->b), high = sqrt(m->c * m->c + m->d * m->d);
    if (!(wide > 0) || !(high > 0)) return;
    Pic small = {0, 0, NULL};
    int kx = (int)(pic->w / (wide < 1 ? 1 : wide) + 0.25), ky = (int)(pic->h / (high < 1 ? 1 : high) + 0.25);
    if (kx < 1) kx = 1;
    if (ky < 1) ky = 1;
    if ((kx > 1 || ky > 1) && picture_shrink(pic, kx, ky, &small)) pic = &small;
    else kx = ky = 1;
    /* A picture is the square of 1, its first row at the top; what was left
       over when it was made smaller counts. */
    Mat to = {1.0 / pic->w, 0, 0, -1.0 / pic->h, 0, 1};
    to = mat_mul(to, *m);
    Paint p = under->p;
    p.kind = 1, p.pic = pic;
    p.smooth = wide < pic->w * 6.0 || high < pic->h * 6.0;
    if (mat_back(&to, &p.back)) {
        Edges e = {0};
        Path square = {0};
        double b[4];
        path_move(&square, 0, 0), path_point(&square, 1, 0), path_point(&square, 1, 1), path_point(&square, 0, 1);
        if (path_box(&square, m, b)) { /* on whole pixels, so that pictures in strips have no gaps */
            double x0 = near_int(b[0]), y0 = near_int(b[1]), x1 = near_int(b[2]), y1 = near_int(b[3]);
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            edge_add(&e, x0, y0, x0, y1), edge_add(&e, x1, y1, x1, y0);
        } else path_edges(&square, m, &e);
        Target t = target_of(r);
        fill_edges(&t, &p, &e, 0, &r->p->stop);
        free(e.e);
        path_free(&square);
    }
    free(small.px);
}

static void picture(Run *r, Obj *o, Obj *resources) {
    Brush b;
    if (r->quiet || r->hidden) return;
    if (is_true(get2(r->p, o, "ImageMask", "IM"))) {
        int w, h;
        if (!brush_make(r, &r->s.fill, r->s.fill_alpha, &b)) return;
        unsigned char *d = mask_of(r->p, o, &w, &h, 1);
        Pic pic = {w, h, d ? malloc((size_t)w * (size_t)h * 4) : NULL};
        if (pic.px) {
            unsigned color = b.p.kind ? paint_at(&b.p, (int)r->s.m.e, (int)r->s.m.f) & 0xFFFFFF : b.p.color;
            for (size_t i = 0; i < (size_t)w * (size_t)h; i++) pic.px[i] = (unsigned)d[i] << 24 | color;
            picture_draw(r, &pic, &b);
        }
        free(pic.px), free(d);
        brush_free(&b);
        return;
    }
    memset(&b, 0, sizeof(b));
    b.p.alpha = (unsigned)(clampf(r->s.fill_alpha, 0, 1) * 255 + 0.5f);
    b.p.blend = r->s.blend;
    if (kept_of != r->p) kept_forget(), kept_of = r->p;
    Kept *slot = &kept[0];
    for (int i = 0; i < 12; i++) {
        if (kept[i].pic.px && kept[i].o == o && o->id) {
            kept[i].used = ++kept_clock;
            picture_draw(r, &kept[i].pic, &b);
            return;
        }
        if (kept[i].used < slot->used) slot = &kept[i];
    }
    Pic pic;
    if (!picture_read(r, o, resources, &pic)) return;
    picture_draw(r, &pic, &b);
    if (o->id && !r->p->stop && (size_t)pic.w * (size_t)pic.h < 12000000) {
        free(slot->pic.px);
        *slot = (Kept){o, pic, ++kept_clock};
    } else free(pic.px);
}

/* ---------------------------------------------------------------- text */

static void text_add(PdfText *t, unsigned letter, double x, double y, double dx, double dy, double size, float up, float low) {
    if (t->count >= 2000000) return;
    if (t->count == t->room) {
        int more = t->room ? t->room * 2 : 1024;
        PdfLetter *l = realloc(t->letters, sizeof(PdfLetter) * (size_t)more);
        if (!l) return;
        t->letters = l;
        t->room = more;
    }
    /* The box around it, for the usual directions. */
    double nx = 0, ny = 0, len = sqrt(dx * dx + dy * dy);
    if (len > 0) nx = dy / len * size, ny = -dx / len * size; /* up from the line */
    else ny = -size;
    double xs[4] = {x + nx * up, x + dx + nx * up, x - nx * low, x + dx - nx * low}, ys[4] = {y + ny * up, y + dy + ny * up, y - ny * low, y + dy - ny * low};
    PdfLetter l = {letter, (float)xs[0], (float)ys[0], (float)xs[0], (float)ys[0], (float)x, (float)y, (float)(x + dx), (float)(y + dy), (float)size, 0};
    for (int i = 1; i < 4; i++) {
        if (xs[i] < l.x0) l.x0 = (float)xs[i];
        if (xs[i] > l.x1) l.x1 = (float)xs[i];
        if (ys[i] < l.y0) l.y0 = (float)ys[i];
        if (ys[i] > l.y1) l.y1 = (float)ys[i];
    }
    t->letters[t->count++] = l;
}

/* The outline in font_segs, painted at once: small shapes, where each
   pixel's share is worked out exactly. */
static void paint_segs(const Target *t, const Paint *p) {
    if (!font_seg_count) return;
    float left = 1e9f, right = -1e9f, top = 1e9f, bottom = -1e9f;
    for (int i = 0; i < font_seg_count; i++) {
        const FontSeg *e = &font_segs[i];
        float a = e->x0 < e->x1 ? e->x0 : e->x1, b = e->x0 < e->x1 ? e->x1 : e->x0, c = e->y0 < e->y1 ? e->y0 : e->y1, d = e->y0 < e->y1 ? e->y1 : e->y0;
        if (!(a > -1e6f && b < 1e6f && c > -1e6f && d < 1e6f)) return;
        if (a < left) left = a;
        if (b > right) right = b;
        if (c < top) top = c;
        if (d > bottom) bottom = d;
    }
    int x0 = font_floor(left), y0 = font_floor(top), w = font_ceil(right) - x0, h = font_ceil(bottom) - y0;
    if (w < 1 || h < 1 || x0 >= t->clip->x1 || x0 + w <= t->clip->x0 || y0 >= t->clip->y1 || y0 + h <= t->clip->y0) return;
    if (h > 120 || w > 400) {
        Edges e = {0};
        int zero = 0;
        for (int i = 0; i < font_seg_count; i++) edge_add(&e, font_segs[i].x0, font_segs[i].y0, font_segs[i].x1, font_segs[i].y1);
        fill_edges(t, p, &e, 0, &zero);
        free(e.e);
        return;
    }
    static float cells[402 * 121];
    static unsigned char row[402];
    memset(cells, 0, sizeof(float) * (size_t)(w + 2) * (size_t)h);
    for (int i = 0; i < font_seg_count; i++) {
        FontSeg e = font_segs[i];
        e.x0 -= (float)x0, e.x1 -= (float)x0, e.y0 -= (float)y0, e.y1 -= (float)y0;
        font_edge(cells, w, h, e);
    }
    for (int y = 0; y < h; y++) {
        const float *c = cells + (size_t)y * (size_t)(w + 2);
        float sum = 0;
        for (int x = 0; x < w; x++) {
            sum += c[x];
            float v = sum < 0 ? -sum : sum;
            row[x] = (unsigned char)((v > 1 ? 1 : v) * 255 + 0.5f);
        }
        paint_row(t, p, y0 + y, x0, x0 + w, row);
    }
}

static void show(Run *r, const Obj *string) {
    State *s = &r->s;
    Face *a = s->face;
    if (!a || string->type != O_STR) return;
    Sign sign;
    int at = 0, painted = 0, mode = s->mode & 3, have_fill = 0, have_line = 0;
    Brush fill, line;
    if (!r->quiet && a->kind != F_DRAWN) {
        if (mode == 0 || mode == 2) have_fill = brush_make(r, &s->fill, s->fill_alpha, &fill);
        if (mode == 1 || mode == 2) have_line = brush_make(r, &s->line, s->line_alpha, &line);
    }
    Target t = target_of(r);
    while (next_sign(a, string, &at, &sign) && !r->p->stop) {
        if (++r->ops > OPS_MAX) break;
        Mat size = {s->size * s->stretch, 0, 0, s->size, 0, s->rise}, whole = mat_mul(mat_mul(size, r->text), s->m);
        double go = 0, down = 0;
        if (a->down) {
            whole = mat_mul((Mat){1, 0, 0, 1, -sign.width / 2, -0.88}, whole);
            down = -s->size + s->chars + (sign.space ? s->words : 0);
            down = -(s->size - 0) - s->chars - (sign.space ? s->words : 0);
        } else go = ((a->kind == F_DRAWN ? a->widths[sign.code & 255] * a->m[0] : sign.width) * s->size + s->chars + (sign.space ? s->words : 0)) * s->stretch;
        if (r->out && mode != 3 + 4) {
            double w = (a->kind == F_DRAWN ? a->widths[sign.code & 255] * a->m[0] : sign.width), x = whole.e, y = whole.f, dx = w * whole.a, dy = w * whole.b;
            double high = sqrt(whole.c * whole.c + whole.d * whole.d);
            if (a->kind == F_DRAWN && a->m[3] != 0) high = high * fabs(a->m[3]) * 1000 > high * 3 ? high : high;
            if (sign.text) {
                int n = 0, len = (int)strlen(sign.text), k = 0;
                for (int i = 0; i < len; n++) font_next_char(sign.text, len, &i);
                for (int i = 0; i < len; k++) {
                    unsigned c = font_next_char(sign.text, len, &i);
                    text_add(r->out, c, x + dx * k / n, y + dy * k / n, dx / n, dy / n, high, 0.8f, 0.2f);
                }
            } else text_add(r->out, sign.letter ? sign.letter : 0xFFFD, x, y, dx, dy, high, 0.8f, 0.2f);
        }
        if (!r->quiet && !r->hidden && a->kind == F_DRAWN) {
            Obj *proc = a->procs[sign.code & 255];
            if (proc && proc->type == O_STREAM && r->forms < 6 && mode != 3) {
                Mat own = {a->m[0], a->m[1], a->m[2], a->m[3], a->m[4], a->m[5]}, text = r->text, first = r->row;
                int was_plain = r->plain, depth = r->depth;
                save(r);
                r->s.m = mat_mul(own, whole);
                r->s.line = r->s.fill;
                r->s.line_alpha = r->s.fill_alpha;
                r->s.pen = (Pen){1, 10, 0, 0, {0}, 0, 0};
                r->forms++;
                run_stream(r, proc, a->resources && a->resources->type ? a->resources : &NOTHING);
                r->forms--;
                while (r->depth > depth) restore(r, depth);
                r->plain = was_plain;
                r->text = text, r->row = first;
            }
        } else if (!r->quiet && !r->hidden) {
            double reach = s->size * mat_size(&r->text) * mat_size(&s->m) * 4 + 50;
            int near = whole.e > s->clip->x0 - reach && whole.e < s->clip->x1 + reach && whole.f > s->clip->y0 - reach && whole.f < s->clip->y1 + reach;
            if (near && (have_fill || have_line || s->mode >= 4)) {
                sign_outline(a, &sign, &whole);
                if (have_fill) paint_segs(&t, &fill.p);
                if (have_line && font_seg_count) { /* (as lines of their own: the outline is in pixels already) */
                    Path o = {0};
                    Edges e = {0};
                    Pen pen = s->pen;
                    double k = mat_size(&s->m);
                    pen.width *= k > 0 ? k : 1;
                    pen.join = 1, pen.cap = 1, pen.dashes = 0;
                    int from = 0;
                    for (int i = 0; i < font_seg_count; i++) {
                        const FontSeg *g = &font_segs[i];
                        /* (level lines are left out there, as they do not matter for filling) */
                        if (!o.n || fabs(o.p[o.n - 1].y - g->y0) > 0.001) {
                            if (o.n && fabs(o.p[o.n - 1].y - o.p[from].y) < 0.001) path_point(&o, o.p[from].x, o.p[from].y);
                            from = o.n;
                            path_move(&o, g->x0, g->y0);
                        } else if (fabs(o.p[o.n - 1].x - g->x0) > 0.001) path_point(&o, g->x0, g->y0);
                        path_point(&o, g->x1, g->y1);
                    }
                    if (o.n && fabs(o.p[o.n - 1].y - o.p[from].y) < 0.001) path_point(&o, o.p[from].x, o.p[from].y);
                    stroke_edges(&o, &SAME, &pen, &e);
                    fill_edges(&t, &line.p, &e, 0, &r->p->stop);
                    free(e.e);
                    path_free(&o);
                }
                if (s->mode >= 4) {
                    if (!r->text_clip) r->text_clip = clip_new(s->clip->x0, s->clip->y0, s->clip->x1, s->clip->y1, 1);
                    Target into = {NULL, r->text_clip, s->clip, NULL};
                    Paint none = {0};
                    if (r->text_clip) paint_segs(&into, &none);
                }
                painted = 1;
            }
        }
        r->text = mat_mul((Mat){1, 0, 0, 1, go, down}, r->text);
    }
    (void)painted;
    if (have_fill) brush_free(&fill);
    if (have_line) brush_free(&line);
}

/* ---------------------------------------------------------------- drawings within drawings */

static int turned_off(Run *r, Obj *layer) { /* a layer (optional content) that is not to be seen */
    Pdf *p = r->p;
    if (layer->type != O_DICT) return 0;
    Obj *config = get(p, get(p, get(p, p->trailer, "Root"), "OCProperties"), "D"), *off = get(p, config, "OFF"), *on = get(p, config, "ON");
    int hidden = is_name(get(p, config, "BaseState"), "OFF");
    if (is_name(get(p, layer, "Type"), "OCMD")) {
        Obj *of = get(p, layer, "OCGs");
        if (of->type == O_DICT) return turned_off(r, of);
        int n = 0;
        for (int i = 0; of->type == O_ARR && i < of->len; i++) {
            Obj *one = item(p, of, i);
            if (is_name(get(p, one, "Type"), "OCMD") || !turned_off(r, one)) return 0;
            n++;
        }
        return n > 0;
    }
    for (int i = 0; off->type == O_ARR && i < off->len; i++) if (item(p, off, i) == layer) hidden = 1;
    for (int i = 0; on->type == O_ARR && i < on->len; i++) if (item(p, on, i) == layer) hidden = 0;
    return hidden;
}

static void form_body(Run *r, Obj *form, Obj *resources) {
    Pdf *p = r->p;
    int depth = r->depth, was_mark = r->marks, was_hidden = r->hidden;
    Path path = r->path;
    Mat text = r->text, row = r->row;
    memset(&r->path, 0, sizeof(r->path));
    save(r);
    Mat was_base = r->base;
    r->s.m = r->base = mat_mul(matrix_of(p, get(p, form, "Matrix")), r->s.m); /* (its patterns are measured from here) */
    Obj *box = get(p, form, "BBox");
    if (box->type == O_ARR && box->len >= 4) {
        double x0 = num_at(p, box, 0, 0), y0 = num_at(p, box, 1, 0), x1 = num_at(p, box, 2, 0), y1 = num_at(p, box, 3, 0);
        path_move(&r->path, x0, y0), path_point(&r->path, x1, y0), path_point(&r->path, x1, y1), path_point(&r->path, x0, y1);
        cut_path(r, 0);
        r->path.n = r->path.parts = 0;
    }
    Obj *own = get(p, form, "Resources");
    run_stream(r, form, own->type ? own : resources);
    while (r->depth > depth) restore(r, depth);
    path_free(&r->path);
    r->path = path;
    r->text = text, r->row = row;
    r->base = was_base;
    r->marks = was_mark, r->hidden = was_hidden;
}

/* Drawn on a sheet of its own; the sheet has to be freed. */
static Layer *form_layer(Run *r, Obj *form, Obj *resources, unsigned backdrop) {
    const Clip *c = r->s.clip;
    if (c->x1 <= c->x0 || c->y1 <= c->y0) return NULL;
    Layer *l = layer_new(c->x0, c->y0, c->x1 - c->x0, c->y1 - c->y0), *was = r->to;
    if (!l) return NULL;
    if (backdrop) for (size_t i = 0; i < (size_t)l->w * (size_t)l->h; i++) l->px[i] = backdrop;
    save(r);
    r->to = l;
    r->s.fill_alpha = r->s.line_alpha = 1;
    r->s.blend = B_NORMAL;
    clip_drop(r->s.soft);
    r->s.soft = NULL;
    form_body(r, form, resources);
    r->to = was;
    restore(r, 0);
    return l;
}

static void run_form(Run *r, Obj *form, Obj *resources) {
    if (r->forms > 12 || r->ops > OPS_MAX || turned_off(r, get(r->p, form, "OC"))) return;
    r->forms++;
    Obj *group = get(r->p, form, "Group");
    int sheet = !r->quiet && !r->hidden && is_name(get(r->p, group, "S"), "Transparency") && (r->s.fill_alpha < 1 || r->s.blend || r->s.soft) && r->depth < STATES - 4;
    if (!sheet) form_body(r, form, resources);
    else {
        Layer *l = form_layer(r, form, resources, 0);
        if (l) {
            Paint p = {0};
            p.kind = 4, p.layer = l;
            p.alpha = (unsigned)(clampf(r->s.fill_alpha, 0, 1) * 255 + 0.5f);
            p.blend = r->s.blend;
            Target t = target_of(r);
            fill_all(&t, &p, &r->p->stop);
            layer_free(l);
        }
    }
    r->forms--;
}

static void soft_mask(Run *r, Obj *o) {
    Pdf *p = r->p;
    clip_drop(r->s.soft);
    r->s.soft = NULL;
    Obj *form = get(p, o, "G");
    if (o->type != O_DICT || form->type != O_STREAM || r->quiet || r->forms > 8 || r->depth >= STATES - 4) return;
    int by_light = is_name(get(p, o, "S"), "Luminosity");
    unsigned back = 0;
    if (by_light) {
        back = 0xFF000000u;
        Obj *bc = get(p, o, "BC");
        Space *space = space_read(p, &r->a, get(p, get(p, form, "Group"), "CS"), &NOTHING, 0);
        if (bc->type == O_ARR && space) {
            float v[FN_MAX] = {0};
            for (int i = 0; i < space->n && i < FN_MAX; i++) v[i] = (float)num_at(p, bc, i, 0);
            back = 0xFF000000u | rgb_in(space, v);
        }
    }
    r->forms++;
    /* (it covers more than what may be drawn on now: the clip can change) */
    save(r);
    clip_drop(r->s.clip);
    r->s.clip = clip_new(r->to->x, r->to->y, r->to->x + r->to->w, r->to->y + r->to->h, 0);
    Layer *l = r->s.clip ? form_layer(r, form, &NOTHING, back) : NULL;
    if (!r->s.clip) r->s.clip = clip_new(0, 0, 0, 0, 0);
    restore(r, 0);
    r->forms--;
    if (!l) return;
    Obj *tr = get(p, o, "TR");
    Fn *fn = is_dict(tr) ? fn_read(p, &r->a, tr, 0) : NULL;
    Clip *c = clip_new(l->x, l->y, l->x + l->w, l->y + l->h, 1);
    if (c && c->mask) {
        unsigned char map[256];
        for (int i = 0; i < 256; i++) {
            float in[FN_MAX] = {(float)i / 255}, out[FN_MAX] = {0};
            map[i] = (unsigned char)i;
            if (fn && fn->in == 1) fn_run(fn, in, out), map[i] = (unsigned char)(clampf(out[0], 0, 1) * 255 + 0.5f);
        }
        for (size_t i = 0; i < (size_t)l->w * (size_t)l->h; i++) {
            unsigned q = l->px[i];
            c->mask[i] = map[by_light ? ((q >> 16 & 255) * 77 + (q >> 8 & 255) * 151 + (q & 255) * 28) >> 8 : q >> 24];
        }
    }
    layer_free(l);
    r->s.soft = c;
}

static void set_state(Run *r, Obj *g) {
    Pdf *p = r->p;
    State *s = &r->s;
    if (g->type != O_DICT) return;
    for (int i = 0; i < g->len; i++) {
        const char *k = g->items[i * 2]->s;
        Obj *v = follow(p, g->items[i * 2 + 1]);
        if (!strcmp(k, "LW")) s->pen.width = number(v, 1);
        else if (!strcmp(k, "LC")) s->pen.cap = integer(v, 0);
        else if (!strcmp(k, "LJ")) s->pen.join = integer(v, 0);
        else if (!strcmp(k, "ML")) s->pen.miter = number(v, 10);
        else if (!strcmp(k, "CA")) s->line_alpha = (float)number(v, 1);
        else if (!strcmp(k, "ca")) s->fill_alpha = (float)number(v, 1);
        else if (!strcmp(k, "BM")) {
            s->blend = B_NORMAL;
            for (int n = 0; n < (v->type == O_ARR ? v->len : 1); n++) {
                Obj *name = v->type == O_ARR ? item(p, v, n) : v;
                int b = 0;
                while (b < B_COUNT && !is_name(name, BLENDS[b])) b++;
                if (b == B_COUNT) continue;
                s->blend = b;
                break;
            }
        } else if (!strcmp(k, "SMask")) soft_mask(r, v);
        else if (!strcmp(k, "Font") && v->type == O_ARR) s->face = face_read(p, item(p, v, 0)), s->size = number(item(p, v, 1), 1);
        else if (!strcmp(k, "D") && v->type == O_ARR) {
            Obj *d = item(p, v, 0);
            s->pen.dashes = d->type == O_ARR ? d->len > 16 ? 16 : d->len : 0;
            for (int n = 0; n < s->pen.dashes; n++) s->pen.dash[n] = fabs(num_at(p, d, n, 0));
            s->pen.phase = number(item(p, v, 1), 0);
        }
    }
}

/* ---------------------------------------------------------------- the program */

#define OP(a, b, c) ((a) | (b) << 8 | (c) << 16)

static void set_ink(Run *r, Ink *ink, Space *space, Obj **args, int n) {
    if (r->plain || !space) return;
    ink->space = space;
    if (n < 0) {
        space_first(space, ink->v);
        ink->pattern = NULL;
        return;
    }
    for (int i = 0; i < FN_MAX; i++) ink->v[i] = i < n ? (float)number(args[i], 0) : 0;
}

/* A picture that is written within the program: BI ... ID (bytes) EI. */
static void inline_picture(Run *r, Lex *l, Obj *resources) {
    Obj **items = NULL;
    int n = 0, room = 0;
    for (;;) {
        Obj *o = read_obj(l, 0);
        if (!o) {
            skip_space(l);
            if (l->at >= l->end) return;
            l->at++;
            continue;
        }
        if (o->type == O_OP) {
            if (!strcmp(o->s, "ID")) break;
            continue;
        }
        if (n == room) {
            Obj **more = take(&r->a, sizeof(Obj *) * (size_t)(room = room ? room * 2 : 32));
            if (!more) return;
            if (n) memcpy(more, items, sizeof(Obj *) * (size_t)n);
            items = more;
        }
        if (!(n & 1) && o->type != O_NAME) continue;
        items[n++] = o;
    }
    if (l->at < l->end && is_space(l->d[l->at])) l->at++;
    /* To its end: the word EI by itself, with something after it that is no picture. */
    size_t from = l->at, at = from, end = l->end;
    for (; at + 1 < l->end; at++) {
        if (l->d[at] != 'E' || l->d[at + 1] != 'I' || !(at == from || is_space(l->d[at - 1])) || !(at + 2 >= l->end || is_space(l->d[at + 2]))) continue;
        int fine = 1;
        for (size_t i = at + 2; i < at + 12 && i < l->end; i++) if (l->d[i] > 126 || (l->d[i] < 32 && !is_space(l->d[i]))) fine = 0;
        if (!fine) continue;
        end = at;
        break;
    }
    Obj *o = take(&r->a, sizeof(Obj));
    if (!o) return;
    l->at = end + 2 < l->end ? end + 2 : l->end;
    o->type = O_STREAM;
    o->len = n / 2;
    o->items = items;
    /* (stream_data takes its bytes from the file: here they are elsewhere) */
    Pdf *p = r->p;
    unsigned char *d = p->d;
    size_t len = p->len;
    int cipher = p->cipher_streams;
    if (end <= from) return;
    p->d = (unsigned char *)l->d, p->len = l->end, p->cipher_streams = 0;
    o->at = from, o->size = end - from;
    size_t k;
    const Obj *kind, *how;
    unsigned char *bytes = stream_data(p, o, &k, &kind, &how);
    p->d = d, p->len = len, p->cipher_streams = cipher;
    if (!bytes) return;
    if (kind) free(bytes); /* (a JPEG within the program: as it is) */
    if (kind) {
        p->d = (unsigned char *)l->d, p->len = l->end, p->cipher_streams = 0;
        picture(r, o, resources);
        p->d = d, p->len = len, p->cipher_streams = cipher;
        return;
    }
    /* Unpacked already: without its filters. */
    int m = 0;
    for (int i = 0; i < o->len; i++) {
        const char *s = items[i * 2]->s;
        if (!strcmp(s, "F") || !strcmp(s, "Filter") || !strcmp(s, "DP") || !strcmp(s, "DecodeParms")) continue;
        items[m * 2] = items[i * 2], items[m * 2 + 1] = items[i * 2 + 1];
        m++;
    }
    o->len = m;
    /* Its colours may be in the file, its bytes are not: colours first. */
    Obj *named = get2(p, o, "ColorSpace", "CS");
    if (named->type == O_NAME) {
        Obj *real = get(p, get(p, resources, "ColorSpace"), named->s);
        if (real->type) for (int i = 0; i < o->len; i++) if (items[i * 2 + 1] == named) items[i * 2 + 1] = real;
    }
    p->inline_d = bytes, p->inline_n = k, p->inline_o = o;
    picture(r, o, resources);
    p->inline_o = NULL;
    free(bytes);
}

static void run_code(Run *r, const unsigned char *d, size_t len, Obj *resources) {
    Pdf *p = r->p;
    Lex l = {p, &r->a, d, 0, len, 0, 0, 0};
    Obj *args[40];
    int n = 0, floor_ = r->depth;
#define NUM(i) ((i) < n ? number(args[i], 0) : 0)
    while (!p->stop) {
        size_t was = l.at;
        Obj *o = read_obj(&l, 0);
        if (!o) {
            skip_space(&l);
            if (l.at >= l.end) break;
            if (l.at == was || is_mark(l.d[l.at])) l.at++;
            continue;
        }
        if (o->type != O_OP) {
            if (n < 40) args[n++] = o;
            else memmove(args, args + 1, sizeof(Obj *) * 39), args[39] = o;
            continue;
        }
        if (++r->ops > OPS_MAX || r->a.total > (size_t)600 << 20) break;
        const char *w = o->s;
        State *s = &r->s;
        int k = o->len > 3 ? 0 : OP(w[0], o->len > 1 ? w[1] : 0, o->len > 2 ? w[2] : 0);
        switch (k) {
        case OP('q', 0, 0): save(r); break;
        case OP('Q', 0, 0): restore(r, floor_); break;
        case OP('c', 'm', 0):
            if (n >= 6) s->m = mat_mul((Mat){NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)}, s->m);
            break;
        case OP('w', 0, 0): s->pen.width = fabs(NUM(0)); break;
        case OP('J', 0, 0): s->pen.cap = (int)NUM(0); break;
        case OP('j', 0, 0): s->pen.join = (int)NUM(0); break;
        case OP('M', 0, 0): s->pen.miter = NUM(0); break;
        case OP('d', 0, 0): {
            Obj *a = n ? args[0] : &NOTHING;
            double all = 0;
            s->pen.dashes = a->type == O_ARR ? a->len > 16 ? 16 : a->len : 0;
            for (int i = 0; i < s->pen.dashes; i++) all += s->pen.dash[i] = fabs(num_at(p, a, i, 0));
            if (!(all > 0)) s->pen.dashes = 0;
            s->pen.phase = NUM(1);
            break;
        }
        case OP('g', 's', 0): if (n && args[0]->type == O_NAME) set_state(r, get(p, get(p, resources, "ExtGState"), args[0]->s)); break;
        /* the path */
        case OP('m', 0, 0): path_move(&r->path, r->x = r->x0 = NUM(0), r->y = r->y0 = NUM(1)); break;
        case OP('l', 0, 0):
            if (!r->path.parts) path_move(&r->path, r->x0 = NUM(0), r->y0 = NUM(1));
            else {
                if (r->path.closed[r->path.parts - 1]) path_move(&r->path, r->x, r->y);
                path_point(&r->path, NUM(0), NUM(1));
            }
            r->x = NUM(0), r->y = NUM(1);
            break;
        case OP('c', 0, 0): case OP('v', 0, 0): case OP('y', 0, 0): {
            double q[6];
            if (n < (k == 'c' ? 6 : 4)) break;
            if (k == 'c') for (int i = 0; i < 6; i++) q[i] = NUM(i);
            else if (k == 'v') q[0] = r->x, q[1] = r->y, q[2] = NUM(0), q[3] = NUM(1), q[4] = NUM(2), q[5] = NUM(3);
            else q[0] = NUM(0), q[1] = NUM(1), q[2] = q[4] = NUM(2), q[3] = q[5] = NUM(3);
            if (!r->path.parts || r->path.closed[r->path.parts - 1]) path_move(&r->path, r->x, r->y);
            path_curve(&r->path, mat_size(&s->m), q[0], q[1], q[2], q[3], q[4], q[5]);
            r->x = q[4], r->y = q[5];
            break;
        }
        case OP('h', 0, 0): path_close(&r->path), r->x = r->x0, r->y = r->y0; break;
        case OP('r', 'e', 0): {
            double x = NUM(0), y = NUM(1), wide = NUM(2), high = NUM(3);
            path_move(&r->path, x, y), path_point(&r->path, x + wide, y), path_point(&r->path, x + wide, y + high), path_point(&r->path, x, y + high);
            path_close(&r->path);
            r->x = r->x0 = x, r->y = r->y0 = y;
            break;
        }
        case OP('s', 0, 0): path_close(&r->path); paint_path(r, 0, 0, 1); break;
        case OP('S', 0, 0): paint_path(r, 0, 0, 1); break;
        case OP('f', 0, 0): case OP('F', 0, 0): paint_path(r, 1, 0, 0); break;
        case OP('f', '*', 0): paint_path(r, 1, 1, 0); break;
        case OP('B', 0, 0): paint_path(r, 1, 0, 1); break;
        case OP('B', '*', 0): paint_path(r, 1, 1, 1); break;
        case OP('b', 0, 0): path_close(&r->path); paint_path(r, 1, 0, 1); break;
        case OP('b', '*', 0): path_close(&r->path); paint_path(r, 1, 1, 1); break;
        case OP('n', 0, 0): paint_path(r, 0, 0, 0); break;
        case OP('W', 0, 0): r->clip_next = 1; break;
        case OP('W', '*', 0): r->clip_next = 2; break;
        /* colours */
        case OP('g', 0, 0): set_ink(r, &s->fill, &GRAY, args, n); break;
        case OP('G', 0, 0): set_ink(r, &s->line, &GRAY, args, n); break;
        case OP('r', 'g', 0): set_ink(r, &s->fill, &RGB, args, n); break;
        case OP('R', 'G', 0): set_ink(r, &s->line, &RGB, args, n); break;
        case OP('k', 0, 0): set_ink(r, &s->fill, &CMYK, args, n); break;
        case OP('K', 0, 0): set_ink(r, &s->line, &CMYK, args, n); break;
        case OP('c', 's', 0): case OP('C', 'S', 0):
            if (n) set_ink(r, k == OP('c', 's', 0) ? &s->fill : &s->line, space_read(p, &r->a, args[0], resources, 0), NULL, -1);
            break;
        case OP('s', 'c', 0): case OP('S', 'C', 0): case OP('s', 'c', 'n'): case OP('S', 'C', 'N'): {
            Ink *ink = w[0] == 's' ? &s->fill : &s->line;
            if (r->plain) break;
            if (n && args[n - 1]->type == O_NAME) {
                ink->pattern = get(p, get(p, resources, "Pattern"), args[n - 1]->s);
                if (ink->space->kind != C_PATTERN) ink->space = &PATTERN;
                n--;
            }
            set_ink(r, ink, ink->space, args, n);
            break;
        }
        case OP('s', 'h', 0): {
            Obj *sh = n && args[0]->type == O_NAME ? get(p, get(p, resources, "Shading"), args[0]->s) : &NOTHING;
            if (r->quiet || r->hidden) break;
            Shade *shade = shade_read(r, sh, &s->m, 0);
            Paint q = {0};
            q.alpha = (unsigned)(clampf(s->fill_alpha, 0, 1) * 255 + 0.5f);
            q.blend = s->blend;
            if (shade && mat_back(&s->m, &q.back)) {
                q.kind = shade->mesh ? 4 : 3, q.shade = shade, q.layer = shade->mesh;
                Target t = target_of(r);
                fill_all(&t, &q, &p->stop);
            }
            if (shade) layer_free(shade->mesh);
            break;
        }
        /* text */
        case OP('B', 'T', 0): r->text = r->row = SAME; break;
        case OP('E', 'T', 0):
            if (r->text_clip) {
                clip_drop(s->clip);
                s->clip = r->text_clip;
                r->text_clip = NULL;
            }
            break;
        case OP('T', 'f', 0):
            if (n >= 2 && args[0]->type == O_NAME) {
                Obj *f = get(p, get(p, resources, "Font"), args[0]->s);
                s->face = f->type == O_DICT ? face_read(p, f) : NULL;
                s->size = NUM(1);
            }
            break;
        case OP('T', 'c', 0): s->chars = NUM(0); break;
        case OP('T', 'w', 0): s->words = NUM(0); break;
        case OP('T', 'z', 0): s->stretch = NUM(0) / 100; break;
        case OP('T', 'L', 0): s->lead = NUM(0); break;
        case OP('T', 's', 0): s->rise = NUM(0); break;
        case OP('T', 'r', 0): s->mode = (int)NUM(0) & 7; break;
        case OP('T', 'd', 0): case OP('T', 'D', 0):
            if (k == OP('T', 'D', 0)) s->lead = -NUM(1);
            r->text = r->row = mat_mul((Mat){1, 0, 0, 1, NUM(0), NUM(1)}, r->row);
            break;
        case OP('T', 'm', 0): r->text = r->row = (Mat){NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)}; break;
        case OP('T', '*', 0): r->text = r->row = mat_mul((Mat){1, 0, 0, 1, 0, -s->lead}, r->row); break;
        case OP('T', 'j', 0): if (n) show(r, args[n - 1]); break;
        case OP('"', 0, 0):
            if (n >= 3) s->words = NUM(0), s->chars = NUM(1);
            /* fall through */
        case OP('\'', 0, 0):
            r->text = r->row = mat_mul((Mat){1, 0, 0, 1, 0, -s->lead}, r->row);
            if (n) show(r, args[n - 1]);
            break;
        case OP('T', 'J', 0):
            if (n && args[n - 1]->type == O_ARR) for (int i = 0; i < args[n - 1]->len; i++) {
                Obj *e = args[n - 1]->items[i];
                if (e->type == O_STR) show(r, e);
                else if (e->type == O_NUM) {
                    double by = -e->num / 1000 * s->size;
                    r->text = mat_mul(s->face && s->face->down ? (Mat){1, 0, 0, 1, 0, by} : (Mat){1, 0, 0, 1, by * s->stretch, 0}, r->text);
                }
            }
            break;
        /* other things */
        case OP('D', 'o', 0): {
            Obj *x = n && args[0]->type == O_NAME ? get(p, get(p, resources, "XObject"), args[0]->s) : &NOTHING;
            if (x->type != O_STREAM) break;
            if (is_name(get(p, x, "Subtype"), "Form")) run_form(r, x, resources);
            else if (!r->hidden && !turned_off(r, get(p, x, "OC"))) picture(r, x, resources);
            break;
        }
        case OP('B', 'I', 0): inline_picture(r, &l, resources); break;
        case OP('B', 'M', 'C'): case OP('B', 'D', 'C'): {
            int hides = 0;
            if (k == OP('B', 'D', 'C') && n >= 2 && is_name(args[0], "OC") && args[1]->type == O_NAME) hides = turned_off(r, get(p, get(p, resources, "Properties"), args[1]->s));
            if (r->marks < 64) r->mark_hides[r->marks] = (unsigned char)hides, r->hidden += hides;
            r->marks++;
            break;
        }
        case OP('E', 'M', 'C'):
            if (r->marks > 0 && --r->marks < 64) r->hidden -= r->mark_hides[r->marks];
            break;
        case OP('d', '1', 0): r->plain = 1; break;
        }
        n = 0;
    }
    while (r->depth > floor_) restore(r, floor_);
#undef NUM
}

static void run_stream(Run *r, Obj *content, Obj *resources) {
    size_t n;
    unsigned char *d = stream_data(r->p, content, &n, NULL, NULL);
    if (d) run_code(r, d, n, resources);
    free(d);
}

/* ---------------------------------------------------------------- the whole page */

/* The part of the page that is shown, in its own measure (points), and how
   it is turned. */
static int page_box(Pdf *p, const Obj *page, double box[4]) {
    double media[4] = {0, 0, 612, 792}, crop[4];
    Obj *m = get(p, page, "MediaBox"), *c = get(p, page, "CropBox");
    for (int i = 0; i < 4; i++) if (m->type == O_ARR && m->len >= 4) media[i] = num_at(p, m, i, media[i]);
    for (int i = 0; i < 4; i++) crop[i] = c->type == O_ARR && c->len >= 4 ? num_at(p, c, i, media[i]) : media[i];
#define ORDER(b) for (int i = 0; i < 2; i++) if (b[i] > b[i + 2]) { double t = b[i]; b[i] = b[i + 2], b[i + 2] = t; }
    ORDER(media)
    ORDER(crop)
#undef ORDER
    for (int i = 0; i < 4; i++) box[i] = i < 2 ? fmax(media[i], crop[i]) : fmin(media[i], crop[i]);
    if (!(box[2] - box[0] >= 1) || !(box[3] - box[1] >= 1) || box[2] - box[0] > 100000 || box[3] - box[1] > 100000) memcpy(box, media, sizeof(media));
    if (!(box[2] - box[0] >= 1) || !(box[3] - box[1] >= 1) || box[2] - box[0] > 100000 || box[3] - box[1] > 100000) box[0] = box[1] = 0, box[2] = 612, box[3] = 792;
    int turn = int_of(p, page, "Rotate", 0) % 360;
    return (turn < 0 ? turn + 360 : turn) / 90 * 90;
}

static Mat page_matrix(Pdf *p, const Obj *page, double scale, double *w, double *h) {
    double b[4];
    int turn = page_box(p, page, b);
    double pw = b[2] - b[0], ph = b[3] - b[1];
    *w = (turn % 180 ? ph : pw) * scale, *h = (turn % 180 ? pw : ph) * scale;
    if (turn == 90) return (Mat){0, scale, scale, 0, -b[1] * scale, -b[0] * scale};
    if (turn == 180) return (Mat){-scale, 0, 0, scale, b[2] * scale, -b[1] * scale};
    if (turn == 270) return (Mat){0, -scale, -scale, 0, b[3] * scale, b[2] * scale};
    return (Mat){scale, 0, 0, -scale, -b[0] * scale, b[3] * scale};
}

static void run_page(Pdf *p, int at, Layer *to, double scale, double dx, double dy, PdfText *out) {
    Obj *page = p->pages[at], *content = get(p, page, "Contents"), *resources = get(p, page, "Resources");
    Run *r = calloc(1, sizeof(Run));
    if (!r) return;
    double w, h;
    r->p = p;
    r->to = to;
    r->quiet = !to;
    r->out = out;
    r->base = page_matrix(p, page, scale, &w, &h);
    r->base.e -= dx, r->base.f -= dy;
    r->s.m = r->base;
    r->s.clip = to ? clip_new(to->x, to->y, to->x + to->w, to->y + to->h, 0) : clip_new(0, 0, (int)w + 1, (int)h + 1, 0);
    r->s.fill.space = r->s.line.space = &GRAY;
    r->s.pen = (Pen){1, 10, 0, 0, {0}, 0, 0};
    r->s.fill_alpha = r->s.line_alpha = 1;
    r->s.stretch = 1;
    if (r->s.clip) {
        /* Its programs are one, cut into pieces anywhere. */
        Out all = {0};
        for (int i = 0; i < (content->type == O_ARR ? content->len : 1); i++) {
            size_t n;
            unsigned char *d = stream_data(p, content->type == O_ARR ? item(p, content, i) : content, &n, NULL, NULL);
            for (size_t k = 0; d && k < n; k++) put_byte(&all, d[k]);
            put_byte(&all, '\n');
            free(d);
        }
        if (all.d) run_code(r, all.d, all.n, resources);
        free(all.d);
        /* What was put on the page afterwards: fields, stamps, notes. */
        Obj *notes = get(p, page, "Annots");
        for (int i = 0; notes->type == O_ARR && i < notes->len && !p->stop; i++) {
            Obj *a = item(p, notes, i), *look = get(p, get(p, a, "AP"), "N"), *box = get(p, a, "Rect");
            int flags = int_of(p, a, "F", 0);
            if (look->type == O_DICT) {
                Obj *state = get(p, a, "AS");
                look = state->type == O_NAME ? get(p, look, state->s) : &NOTHING;
            }
            if (look->type != O_STREAM || (flags & 2) || (flags & 32) || is_name(get(p, a, "Subtype"), "Popup") || box->type != O_ARR) continue;
            /* The drawing's box goes onto the note's. */
            Mat m = matrix_of(p, get(p, look, "Matrix"));
            Obj *bb = get(p, look, "BBox");
            double x[2] = {num_at(p, bb, 0, 0), num_at(p, bb, 2, 1)}, y[2] = {num_at(p, bb, 1, 0), num_at(p, bb, 3, 1)}, l = 1e30, t = 1e30, rr = -1e30, b = -1e30;
            for (int k = 0; k < 4; k++) {
                double px = mat_x(&m, x[k & 1], y[k >> 1]), py = mat_y(&m, x[k & 1], y[k >> 1]);
                l = fmin(l, px), rr = fmax(rr, px), t = fmin(t, py), b = fmax(b, py);
            }
            double q[4];
            for (int k = 0; k < 4; k++) q[k] = num_at(p, box, k, 0);
            double sx = rr > l ? fabs(q[2] - q[0]) / (rr - l) : 1, sy = b > t ? fabs(q[3] - q[1]) / (b - t) : 1;
            save(r);
            r->s.m = mat_mul((Mat){sx, 0, 0, sy, fmin(q[0], q[2]) - l * sx, fmin(q[1], q[3]) - t * sy}, r->base);
            run_form(r, look, resources);
            restore(r, 0);
        }
    }
    clip_drop(r->text_clip);
    clip_drop(r->s.clip), clip_drop(r->s.soft);
    path_free(&r->path);
    arena_free(&r->a);
    free(r);
}
