/* softgl_draw.h - from corners to pixels; part of softgl.c.

   A drawing is done in pieces of some thousand corners. Each piece: the
   vertex shader for its corners (all threads), then its triangles are made
   and sorted into bands of rows, then the threads take band after band. In a
   band the triangles come in their order, so every pixel sees them so. The
   pixels are gathered in squares of 2x2, sixteen of them for one run of the
   fragment shader; depth is asked before that where the shader allows it. */

#define BAND 16                         /* rows (an even number) */
#define PIECE 6144                      /* corners */
#define THREADS 16
#define VERT 10                         /* numbers of a corner before its varyings */
enum { V_X = 4, V_Y, V_Z, V_IW, V_CODE, V_SIZE };

typedef struct { const GlTextureObj *t; GlSampling s; int ok, base, last; } Bind;
typedef struct { unsigned v[3]; int y0, y1, front; } Tri; /* rows y0 to y1 */

typedef struct { GlImage *img; void *px; unsigned char *stencil; int w, h, store, channels, srgb; } Target;

typedef struct {
    float x0, y0, z[3], iw[3], left, top, size;
    int front;
} Plane;
typedef struct { int x, y; unsigned char mask, plane; float z[4]; } Quad;

struct GlWork;
typedef struct {
    struct GlWork *k;
    unsigned *regs[2];                  /* for the vertex and the fragment shader */
    size_t room[2];
    unsigned ready[2];                  /* for which drawing they are set up */
    GlslRun run[2];
    Plane plane[16];
    float (*vary)[3];                   /* planes of the varyings: 16 * vary_n */
    int planes, quads, tri;             /* tri: whose plane is the last */
    Quad quad[16];
    unsigned long long passed;
} Worker;

typedef struct GlWork {
    Gl *g;
    GlProgram *p;
    const GlslShader *vs, *fs;
    unsigned draw;                      /* counts drawings */
    Worker worker[THREADS];
    Bind bind[4][32];
    /* the piece */
    unsigned *vid, *inst, *cache_key, *cache_slot, *cache_stamp;
    unsigned stamp;
    int vid_n;
    float *vert;
    int vert_n, vert_room, stride;
    unsigned *prim;                     /* 3 for each */
    int prim_n, corners;                /* corners: 1, 2 or 3 */
    Tri *tri;
    int tri_n, tri_room;
    int *bin, *bin_at, bins, bin_room;
    /* where to */
    Target color[8], depth;
    int box[4];                         /* what may be drawn on: x0 y0 x1 y1 */
    int early, pretest, blend_plain;
    double view[6];
    u64 deadline;
    volatile int stopped;
} Work;

/* ---- threads ---- */

typedef struct { void (*f)(Work *, Worker *, int); Work *k; int items; volatile int next, done; } Job;
static struct { mutex_t lock; cond_t wake, idle; int threads, started; volatile unsigned turn; Job *volatile job; volatile int inside; } pool;

static void job_do(Job *j, int who) {
    for (;;) {
        int i = __atomic_fetch_add(&j->next, 1, __ATOMIC_RELAXED);
        if (i >= j->items) return;
        j->f(j->k, &j->k->worker[who], i);
        __atomic_fetch_add(&j->done, 1, __ATOMIC_RELEASE);
    }
}
static void pool_thread(void *arg) {
    int who = (int)(i64)arg;
    unsigned seen = 0;
    for (;;) {
        mutex_lock(&pool.lock);
        while (pool.turn == seen || !pool.job) {
            seen = pool.turn;
            cond_wait(&pool.wake, &pool.lock);
        }
        seen = pool.turn;
        Job *j = pool.job;
        pool.inside++;
        mutex_unlock(&pool.lock);
        job_do(j, who);
        mutex_lock(&pool.lock);
        pool.inside--;
        cond_wake(&pool.idle);
        mutex_unlock(&pool.lock);
    }
}
static void pool_run(Work *k, void (*f)(Work *, Worker *, int), int items, int alone) {
    Job j = {f, k, items, 0, 0};
    if (!pool.started) {
        pool.started = 1;
        int n = cpu_count();
        if (n > THREADS) n = THREADS;
        for (int i = 1; i < n; i++) if (thread_create(pool_thread, (void *)(i64)i) >= 0) pool.threads++;
    }
    if (alone || items < 2 || !pool.threads) {
        for (int i = 0; i < items; i++) f(k, &k->worker[0], i);
        return;
    }
    mutex_lock(&pool.lock);
    pool.job = &j;
    pool.turn++;
    cond_wake(&pool.wake);
    mutex_unlock(&pool.lock);
    job_do(&j, 0);
    mutex_lock(&pool.lock);
    pool.job = NULL;
    while (pool.inside) cond_wait(&pool.idle, &pool.lock);
    mutex_unlock(&pool.lock);
}

/* ---- textures ---- */

typedef unsigned char B4 __attribute__((vector_size(4)));
static inline V load4(const void *p) { V v; __builtin_memcpy(&v, p, 16); return v; }
static inline void store4(void *p, V v) { __builtin_memcpy(p, &v, 16); }
static inline V bytes4(const unsigned *p) { B4 b; __builtin_memcpy(&b, p, 4); return __builtin_convertvector(b, V); }
static inline void turn(V *a) { /* four rows become four columns */
    V p = __builtin_shufflevector(a[0], a[1], 0, 4, 1, 5), q = __builtin_shufflevector(a[2], a[3], 0, 4, 1, 5), r = __builtin_shufflevector(a[0], a[1], 2, 6, 3, 7), s = __builtin_shufflevector(a[2], a[3], 2, 6, 3, 7);
    a[0] = __builtin_shufflevector(p, q, 0, 1, 4, 5), a[1] = __builtin_shufflevector(p, q, 2, 3, 6, 7), a[2] = __builtin_shufflevector(r, s, 0, 1, 4, 5), a[3] = __builtin_shufflevector(r, s, 2, 3, 6, 7);
}
static float from_srgb[256];

static V texel(const GlImage *m, size_t i) {
    switch (m->f->store) {
    case GS_RGBA8: {
        const unsigned char *p = (const unsigned char *)m->px + i * 4;
        if (m->f->srgb) return (V){from_srgb[p[0]], from_srgb[p[1]], from_srgb[p[2]], p[3] * (1 / 255.0f)};
        return bytes4((const unsigned *)p) * v1(1 / 255.0f);
    }
    case GS_DEPTH: return (V){((const float *)m->px)[i], 0, 0, 1};
    case GS_NONE: case GS_STENCIL: return (V){0, 0, 0, 1};
    }
    return load4((const float *)m->px + i * 4);
}
static inline int wrapped(int x, int n, int mode) {
    if (mode == 0x812F) return x < 0 ? 0 : x >= n ? n - 1 : x;
    if (mode == 0x2901) {
        if (!(n & (n - 1))) return x & (n - 1);
        x %= n;
        return x < 0 ? x + n : x;
    }
    x %= 2 * n;
    if (x < 0) x += 2 * n;
    return x < n ? x : 2 * n - 1 - x;
}
static inline int floor_of(float x) {
    int i = __builtin_ia32_cvttss2si((V){x, 0, 0, 0});
    return i - ((float)i > x);
}
/* The side of a cube a direction goes to, and where on it. */
static int cube_side(float x, float y, float z, float *s, float *t) {
    float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, az = z < 0 ? -z : z, m;
    int f;
    if (ax >= ay && ax >= az) f = x < 0, m = ax, *s = x < 0 ? z : -z, *t = -y;
    else if (ay >= az) f = 2 + (y < 0), m = ay, *s = x, *t = y < 0 ? -z : z;
    else f = 4 + (z < 0), m = az, *s = z < 0 ? -x : x, *t = -y;
    m = m > 0 ? 0.5f / m : 0;
    *s = *s * m + 0.5f, *t = *t * m + 0.5f;
    return f;
}
static V cube_texel(const GlTextureObj *t, int level, int side, int x, int y) { /* also one past an edge */
    const GlImage *m = &t->img[side][level];
    int n = m->w;
    if ((x < 0 || x >= n) && (y < 0 || y >= n)) x = x < 0 ? 0 : n - 1; /* (three meet at a corner) */
    if (x < 0 || x >= n || y < 0 || y >= n) {
        float a = ((float)x + 0.5f) * 2 / (float)n - 1, b = ((float)y + 0.5f) * 2 / (float)n - 1, d[3], s, q;
        switch (side) {
        case 0: d[0] = 1, d[1] = -b, d[2] = -a; break;
        case 1: d[0] = -1, d[1] = -b, d[2] = a; break;
        case 2: d[0] = a, d[1] = 1, d[2] = b; break;
        case 3: d[0] = a, d[1] = -1, d[2] = -b; break;
        case 4: d[0] = a, d[1] = -b, d[2] = 1; break;
        default: d[0] = -a, d[1] = -b, d[2] = -1;
        }
        side = cube_side(d[0], d[1], d[2], &s, &q);
        m = &t->img[side][level];
        x = floor_of(s * (float)n), y = floor_of(q * (float)n);
        x = x < 0 ? 0 : x >= n ? n - 1 : x, y = y < 0 ? 0 : y >= n ? n - 1 : y;
    }
    return texel(m, (size_t)y * (size_t)n + (size_t)x);
}
static int compares(int func, float r, float d) {
    switch (func) {
    case 0x200: return 0;
    case 0x201: return r < d;
    case 0x202: return r == d;
    case 0x203: return r <= d;
    case 0x204: return r > d;
    case 0x205: return r != d;
    case 0x206: return r >= d;
    }
    return 1;
}
/* One level at one place. dim: 0 2D, 1 cube, 2 3D, 3 layers. */
static V sample_level(const Bind *b, int dim, int side, int level, int linear, float u, float v, float w, const int *move, const float *ref) {
    const GlImage *m = &b->t->img[side][level];
    float fu = u * (float)m->w, fv = v * (float)m->h;
    size_t slice = 0;
    if (dim == 3) {
        int z = floor_of(w + 0.5f);
        slice = (size_t)(z < 0 ? 0 : z >= m->d ? m->d - 1 : z);
    }
#define TEST(e) ({ V c_ = (e); if (ref) c_[0] = (float)compares(b->s.func, *ref, c_[0]); c_; })
    if (!linear) {
        int x = floor_of(fu) + move[0], y = floor_of(fv) + move[1];
        if (dim == 1) return TEST(cube_texel(b->t, level, side, x < 0 ? 0 : x >= m->w ? m->w - 1 : x, y < 0 ? 0 : y >= m->h ? m->h - 1 : y));
        x = wrapped(x, m->w, b->s.wrap[0]), y = wrapped(y, m->h, b->s.wrap[1]);
        if (dim == 2) slice = (size_t)wrapped(floor_of(w * (float)m->d) + move[2], m->d, b->s.wrap[2]);
        return TEST(texel(m, (slice * (size_t)m->h + (size_t)y) * (size_t)m->w + (size_t)x));
    }
    fu -= 0.5f, fv -= 0.5f;
    int x = floor_of(fu), y = floor_of(fv);
    V p = v1(fu - (float)x), q = v1(fv - (float)y), r;
    if (dim == 1) {
        V a = TEST(cube_texel(b->t, level, side, x, y)), c = TEST(cube_texel(b->t, level, side, x + 1, y)), d = TEST(cube_texel(b->t, level, side, x, y + 1)), e = TEST(cube_texel(b->t, level, side, x + 1, y + 1));
        a += (c - a) * p, d += (e - d) * p;
        return a + (d - a) * q;
    }
    x += move[0], y += move[1];
    int x0 = wrapped(x, m->w, b->s.wrap[0]), x1 = wrapped(x + 1, m->w, b->s.wrap[0]), y0 = wrapped(y, m->h, b->s.wrap[1]), y1 = wrapped(y + 1, m->h, b->s.wrap[1]);
    size_t other = slice;
    float fw = 0;
    if (dim == 2) {
        fw = w * (float)m->d - 0.5f;
        int z = floor_of(fw);
        fw -= (float)z;
        slice = (size_t)wrapped(z + move[2], m->d, b->s.wrap[2]), other = (size_t)wrapped(z + 1 + move[2], m->d, b->s.wrap[2]);
    }
    for (int k = 0;; k++) {
        size_t at = (k ? other : slice) * (size_t)m->h, a0 = (at + (size_t)y0) * (size_t)m->w, a1 = (at + (size_t)y1) * (size_t)m->w;
        V a = TEST(texel(m, a0 + (size_t)x0)), c = TEST(texel(m, a0 + (size_t)x1)), d = TEST(texel(m, a1 + (size_t)x0)), e = TEST(texel(m, a1 + (size_t)x1));
        a += (c - a) * p, d += (e - d) * p, a += (d - a) * q;
        if (k) return r + (a - r) * v1(fw);
        r = a;
        if (dim != 2 || other == slice) return r;
    }
#undef TEST
}

static float log2_quick(float x) {
    union { float f; int i; } a = {x};
    if (!(x > 0)) return -100;
    float e = (float)((a.i >> 23) - 127);
    a.i = (a.i & 0x7FFFFF) | 0x3F800000;
    float m = a.f;
    return e - 1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m;
}

static void sample(GlslRun *r, const GlslTexture *t) {
    static const signed char DIM[] = {0, 2, 1, 3, 0, 1, 3, 0, 2, 1, 3, 0, 2, 1, 3};
    Work *k = r->data;
    int dim = DIM[t->type - G_SAMPLER2D], n = t->groups * 4, shadow = t->type >= G_SAMPLER2DSHADOW && t->type <= G_SAMPLER2DARRAYSHADOW;
    const Bind *b = &k->bind[dim][t->unit & 31];
    if (!b->ok || t->unit > 31) {
        int whole = t->type >= G_ISAMPLER2D;
        for (int i = 0; i < n; i++) t->out[0][i] = t->out[1][i] = t->out[2][i] = 0, whole ? (void)(((int *)t->out[3])[i] = 1) : (void)(t->out[3][i] = 1);
        return;
    }
    const GlTextureObj *o = b->t;
    const GlImage *m = &o->img[0][b->base];
    const int *move = t->offset;
    if (t->kind == 4 || t->kind == 3) {
        const int *lod = (const int *)t->lod, *x = (const int *)t->at[0], *y = (const int *)t->at[1], *z = (const int *)t->at[2];
        int *out[4] = {(int *)t->out[0], (int *)t->out[1], (int *)t->out[2], (int *)t->out[3]};
        for (int i = 0; i < n; i++) {
            int level = lod[i] < 0 || lod[i] > b->last - b->base ? -1 : lod[i] + b->base;
            const GlImage *l = level < 0 ? NULL : &o->img[0][level];
            if (t->kind == 4) {
                out[0][i] = l ? l->w : 0, out[1][i] = l ? l->h : 0, out[2][i] = l ? l->d : 0, out[3][i] = 0;
                continue;
            }
            int px = x[i] + move[0], py = y[i] + move[1], pz = dim >= 2 ? z[i] + (dim == 2 ? move[2] : 0) : 0;
            V v = l && px >= 0 && py >= 0 && pz >= 0 && px < l->w && py < l->h && pz < l->d ? texel(l, ((size_t)pz * (size_t)l->h + (size_t)py) * (size_t)l->w + (size_t)px) : v1(0);
            for (int c = 0; c < 4; c++) t->out[c][i] = v[c];
        }
        return;
    }
    int mips = b->s.min >= 0x2700, min_linear = b->s.min == 0x2601 || b->s.min == 0x2701 || b->s.min == 0x2703, mag_linear = b->s.mag == 0x2601, between = b->s.min >= 0x2702;
    int need = mips || min_linear != mag_linear; /* does the size on the screen matter? */
    int compare = shadow && b->s.compare;
    float lod[GLSL_LANES], cs[GLSL_LANES], ct[GLSL_LANES];
    int side[GLSL_LANES];
    if (dim == 1) for (int i = 0; i < n; i++) side[i] = cube_side(t->at[0][i], t->at[1][i], t->at[2][i], &cs[i], &ct[i]);
    if (!need) for (int i = 0; i < n; i++) lod[i] = 0;
    else if (t->kind == 1) for (int i = 0; i < n; i++) lod[i] = t->lod[i];
    else if (t->kind == 5) for (int i = 0; i < n; i++) lod[i] = 0;
    else
        for (int i = 0; i < n; i += t->kind == 2 ? 1 : 4) {
            float w = (float)m->w, h = (float)m->h, d = (float)m->d, dx[3], dy[3];
            for (int c = 0; c < 3; c++) {
                if (t->kind == 2) dx[c] = t->dx[c][i], dy[c] = t->dy[c][i];
                else dx[c] = t->at[c][i + 1] - t->at[c][i], dy[c] = t->at[c][i + 2] - t->at[c][i];
            }
            float p, q;
            if (dim == 1) { /* on the side the first one is on */
                static const signed char MAJOR[3] = {0, 1, 2};
                int a = MAJOR[side[i] >> 1], u = a == 0 ? 2 : 0, v = a == 1 ? 2 : 1;
                float c[3] = {t->at[0][i], t->at[1][i], t->at[2][i]}, by = c[a] ? 1 / c[a] : 0;
                float ux = (dx[u] - c[u] * dx[a] * by) * by, vx = (dx[v] - c[v] * dx[a] * by) * by, uy = (dy[u] - c[u] * dy[a] * by) * by, vy = (dy[v] - c[v] * dy[a] * by) * by;
                p = (ux * ux + vx * vx) * w * w * 0.25f, q = (uy * uy + vy * vy) * w * w * 0.25f;
            } else {
                p = dx[0] * dx[0] * w * w + dx[1] * dx[1] * h * h, q = dy[0] * dy[0] * w * w + dy[1] * dy[1] * h * h;
                if (dim == 2) p += dx[2] * dx[2] * d * d, q += dy[2] * dy[2] * d * d;
            }
            float l = 0.5f * log2_quick(p > q ? p : q);
            if (t->kind == 2) lod[i] = l;
            else for (int j = 0; j < 4; j++) lod[i + j] = l + t->lod[i + j];
        }
    const GlFormat *f = m->f;
    int still = !move[0] && !move[1] && !move[2];
    for (int i = 0; i < n; i += 4) {
        V out[4];
        for (int j = 0; j < 4; j++) {
            int q = i + j, level = b->base, linear;
            float l = lod[q], part = 0;
            l = l < b->s.min_lod ? b->s.min_lod : l > b->s.max_lod ? b->s.max_lod : l;
            if (l <= 0 || !need) linear = need ? mag_linear : min_linear;
            else {
                linear = min_linear;
                if (mips) {
                    float top = (float)(b->last - b->base);
                    if (l > top) l = top;
                    if (between) level += (int)l, part = l - (float)(int)l;
                    else level += (int)(l + 0.5f);
                }
            }
            float u = dim == 1 ? cs[q] : t->at[0][q], v = dim == 1 ? ct[q] : t->at[1][q], w = dim >= 2 ? t->at[2][q] : 0;
            int face = dim == 1 ? side[q] : 0;
            if (linear && dim == 0 && f->store == GS_RGBA8 && !f->srgb && still) { /* what is asked for most */
                for (;;) {
                    const GlImage *a = &o->img[0][level];
                    const unsigned *px = a->px;
                    float fu = u * (float)a->w - 0.5f, fv = v * (float)a->h - 0.5f;
                    int x = floor_of(fu), y = floor_of(fv), x1, y1;
                    V p = v1(fu - (float)x), s = v1(fv - (float)y);
                    if (x >= 0 && y >= 0 && x + 1 < a->w && y + 1 < a->h) x1 = x + 1, y1 = y + 1;
                    else {
                        x1 = wrapped(x + 1, a->w, b->s.wrap[0]), y1 = wrapped(y + 1, a->h, b->s.wrap[1]);
                        x = wrapped(x, a->w, b->s.wrap[0]), y = wrapped(y, a->h, b->s.wrap[1]);
                    }
                    const unsigned *r0 = px + (size_t)y * (size_t)a->w, *r1 = px + (size_t)y1 * (size_t)a->w;
                    V c = bytes4(r0 + x), e = bytes4(r1 + x);
                    c += (bytes4(r0 + x1) - c) * p, e += (bytes4(r1 + x1) - e) * p;
                    c = (c + (e - c) * s) * v1(1 / 255.0f);
                    if (level == b->base + (int)l || part == 0) out[j] = c;
                    else {
                        out[j] += (c - out[j]) * v1(part);
                        break;
                    }
                    if (part == 0) break;
                    level++;
                }
                continue;
            }
            const float *ref = compare ? &t->at[3][q] : NULL;
            float held;
            if (ref && f->store == GS_DEPTH) held = *ref < 0 ? 0 : *ref > 1 ? 1 : *ref, ref = &held;
            out[j] = sample_level(b, dim, face, level, linear, u, v, w, move, ref);
            if (part > 0) out[j] += (sample_level(b, dim, face, level + 1, linear, u, v, w, move, ref) - out[j]) * v1(part);
        }
        turn(out);
        for (int c = 0; c < 4; c++) store4(t->out[c] + i, out[c]);
    }
}

/* ---- corners ---- */

static unsigned *regs_for(Work *k, Worker *w, int which) {
    const GlslShader *s = which ? k->fs : k->vs;
    size_t need = (size_t)s->regs * GLSL_LANES * 4 + 64;
    if (w->room[which] < need) {
        free(w->regs[which]);
        w->room[which] = 0;
        if (!(w->regs[which] = malloc(need + need / 4))) return NULL;
        w->room[which] = need + need / 4;
        w->ready[which] = 0;
    }
    unsigned *r = (unsigned *)(((u64)w->regs[which] + 63) & ~63ull);
    if (w->ready[which] != k->draw) {
        GlslRun *run_ = &w->run[which];
        Gl *g = k->g;
        run_->uniforms = k->p->memory[which];
        run_->texture = sample, run_->data = k, run_->fuel = 1000000;
        for (int i = 0; i < k->p->blocks_n; i++) {
            int in = k->p->blocks[i].in[which];
            if (in < 0) continue;
            const GlRange *u = &g->uniforms[k->p->blocks[i].binding];
            run_->blocks[in] = u->b ? (const unsigned *)(u->b->data + u->offset) : NULL;
            long long room = u->b ? (long long)u->b->size - u->offset : 0;
            if (u->b && u->size && u->size < room) room = u->size;
            run_->blocks_words[in] = room > 0 ? (unsigned)(room / 4) : 0;
        }
        if (s->kill) memset(r + s->kill * GLSL_LANES, 0, GLSL_LANES * 4);
        glsl_begin(s, r, run_);
        w->ready[which] = k->draw;
    }
    return r;
}

static void fetch(Work *k, unsigned *regs, const unsigned *vid, const unsigned *inst, int n) {
    Gl *g = k->g;
    for (int i = 0; i < k->p->attribs_n; i++) {
        const GlAttrib *t = &k->p->attribs[i];
        int rows = t->t.rows, whole = t->t.base != G_FLOAT;
        for (int col = 0; col < t->t.cols; col++) {
            int at = t->location + col;
            const GlArray *a = &g->vao->a[at & 15];
            float *out = (float *)regs + (t->reg + col * rows) * GLSL_LANES;
            if (!a->on || !a->buffer) {
                for (int c = 0; c < rows; c++) for (int l = 0; l < n; l++) out[c * GLSL_LANES + l] = g->generic[at & 15].f[c];
                continue;
            }
            static const unsigned char BYTES[] = {1, 1, 2, 2, 4, 4, 4, 0, 0, 0, 0, 2};
            int packed = a->type == 0x8368 || a->type == 0x8D9F, each = packed ? 4 : BYTES[a->type - 0x1400] * a->size, have = a->size < rows ? a->size : rows;
            size_t stride = (size_t)(a->stride ? a->stride : each), room = a->buffer->size;
            for (int l = 0; l < n; l++) {
                size_t where = (size_t)a->offset + stride * (a->divisor ? inst[l] / (unsigned)a->divisor : vid[l]);
                float v[4] = {0, 0, 0, 1};
                int *w = (int *)v;
                if (whole) w[3] = 1;
                if (where + (size_t)each <= room) {
                    const unsigned char *p = a->buffer->data + where;
                    if (a->type == 0x1406) memcpy(v, p, (size_t)have * 4);
                    else if (packed) {
                        unsigned x;
                        memcpy(&x, p, 4);
                        for (int c = 0; c < 4; c++) {
                            int bits = c == 3 ? 2 : 10, raw = (int)(x << (32 - bits - c * 10 + (c == 3 ? 0 : 0)));
                            int value = a->type == 0x8368 ? (int)((unsigned)raw >> (32 - bits)) : raw >> (32 - bits);
                            float most = (float)((1 << (a->type == 0x8368 ? bits : bits - 1)) - 1);
                            v[c] = a->normal ? (float)value / most : (float)value;
                            if (v[c] < -1 && a->normal) v[c] = -1;
                        }
                    } else
                        for (int c = 0; c < have; c++) {
                            long long x = 0;
                            double most = 1;
                            switch (a->type) {
                            case 0x1400: x = ((const signed char *)p)[c], most = 127; break;
                            case 0x1401: x = p[c], most = 255; break;
                            case 0x1402: { short s; memcpy(&s, p + c * 2, 2); x = s, most = 32767; break; }
                            case 0x1403: { unsigned short s; memcpy(&s, p + c * 2, 2); x = s, most = 65535; break; }
                            case 0x1404: { int s; memcpy(&s, p + c * 4, 4); x = s, most = 2147483647.0; break; }
                            case 0x1405: { unsigned s; memcpy(&s, p + c * 4, 4); x = s, most = 4294967295.0; break; }
                            case 0x140B: { unsigned short s; memcpy(&s, p + c * 2, 2); v[c] = of_half(s); continue; }
                            }
                            if (a->whole) w[c] = (int)x;
                            else if (a->normal) v[c] = (float)((double)x / most), v[c] = v[c] < -1 ? -1 : v[c];
                            else v[c] = (float)x;
                        }
                }
                for (int c = 0; c < rows; c++) out[c * GLSL_LANES + l] = v[c];
            }
        }
    }
    const GlslShader *s = k->vs;
    if (s->vertex_id) for (int l = 0; l < n; l++) regs[s->vertex_id * GLSL_LANES + l] = vid[l];
    if (s->instance_id) for (int l = 0; l < n; l++) regs[s->instance_id * GLSL_LANES + l] = inst[l];
}

static void to_screen(const Work *k, float *v) {
    float x = v[0], y = v[1], z = v[2], w = v[3];
    int code = (z < -w) | (z > w) << 1 | !(w > 1e-20f) << 2 | (x < -w) << 3 | (x > w) << 4 | (y < -w) << 5 | (y > w) << 6;
    if (x < -64 * w || x > 64 * w || y < -64 * w || y > 64 * w) code |= 128;
    if (!(x == x && y == y && z == z && w == w)) code = 1 << 12;
    if (!(code & (7 | 128 | 1 << 12))) {
        double by = 1.0 / w;
        double sx = k->view[0] + k->view[1] * (x * by), sy = k->view[2] + k->view[3] * (y * by);
        *(int *)&v[V_X] = (int)(sx * 256 + 1073741824.5) - 1073741824, *(int *)&v[V_Y] = (int)(sy * 256 + 1073741824.5) - 1073741824;
        v[V_Z] = (float)(k->view[4] + k->view[5] * (z * by));
        v[V_IW] = (float)by;
    }
    *(int *)&v[V_CODE] = code;
}

static void do_corners(Work *k, Worker *w, int item) {
    unsigned *r = regs_for(k, w, 0);
    int from = item * GLSL_LANES, n = k->vid_n - from > GLSL_LANES ? GLSL_LANES : k->vid_n - from;
    if (!r || k->stopped) { k->stopped = 1; return; }
    fetch(k, r, k->vid + from, k->inst + from, n);
    w->run[0].fuel = 1000000;
    glsl_run(k->vs, r, &w->run[0], n);
    const float *f = (const float *)r;
    GlProgram *p = k->p;
    for (int l = 0; l < n; l++) {
        float *v = k->vert + (size_t)(from + l) * (size_t)k->stride;
        for (int c = 0; c < 4; c++) v[c] = f[(k->vs->position + c) * GLSL_LANES + l];
        v[V_SIZE] = k->corners == 1 ? f[k->vs->point_size * GLSL_LANES + l] : 1;
        for (int c = 0; c < p->vary_n; c++) v[VERT + c] = f[p->vary[c].from * GLSL_LANES + l];
        if (k->g->feedback->active) for (int c = 0, at = VERT + p->vary_n; c < p->caught_n; c++) for (int j = 0; j < p->caught[c].words; j++) v[at++] = f[(p->caught[c].reg + j) * GLSL_LANES + l];
        to_screen(k, v);
    }
}

/* ---- pixels ---- */

static V blended(int mode, V s, V d) { /* the equation; s and d with their factors */
    switch (mode) {
    case 0x800A: return s - d;
    case 0x800B: return d - s;
    case 0x8007: return pick(s < d, s, d);
    case 0x8008: return pick(s > d, s, d);
    }
    return s + d;
}
/* What the source or the target counts: for channel c (3: alpha). */
static V factor(const Gl *g, int mode, int c, const V *s, const V *d) {
    V one = v1(1);
    switch (mode) {
    case 0: return v1(0);
    case 1: return one;
    case 0x300: return s[c];
    case 0x301: return one - s[c];
    case 0x302: return s[3];
    case 0x303: return one - s[3];
    case 0x304: return d[3];
    case 0x305: return one - d[3];
    case 0x306: return d[c];
    case 0x307: return one - d[c];
    case 0x308: return c == 3 ? one : pick(s[3] < one - d[3], s[3], one - d[3]);
    case 0x8001: return v1(g->blend_color[c]);
    case 0x8002: return v1(1 - g->blend_color[c]);
    case 0x8003: return v1(g->blend_color[3]);
    case 0x8004: return v1(1 - g->blend_color[3]);
    }
    return one;
}
static V to_srgb(V x) {
    x = pick(x > v1(0), pick(x < v1(1), x, v1(1)), v1(0));
    return pick(x <= v1(0.0031308f), x * v1(12.92f), v1(1.055f) * exp2of(log2of(x) * v1(1 / 2.4f)) - v1(0.055f));
}
static V of_srgb(V x) {
    V r;
    for (int i = 0; i < 4; i++) {
        int k = (int)(x[i] * 255 + 0.5f);
        r[i] = from_srgb[k < 0 ? 0 : k > 255 ? 255 : k];
    }
    return r;
}

static void mix_colors(const Gl *g, V *s, const V *d) {
    V r[4];
    for (int c = 0; c < 4; c++) {
        int a = c == 3, eq = g->blend_eq[a];
        if (eq == 0x8007 || eq == 0x8008) r[c] = blended(eq, s[c], d[c]);
        else r[c] = blended(eq, s[c] * factor(g, g->blend_src[a], c, s, d), d[c] * factor(g, g->blend_dst[a], c, s, d));
    }
    for (int c = 0; c < 4; c++) s[c] = r[c];
}

static void put_colors(Work *k, Worker *w, const unsigned *regs) {
    const Gl *g = k->g;
    for (int o = 0; o < 8; o++) {
        const Target *t = &k->color[o];
        int reg = k->p->outputs[o], channels = t->channels & g->color_mask;
        if (!t->px || !reg || !channels) continue;
        const V *src = (const V *)(regs + reg * GLSL_LANES);
        for (int q = 0; q < w->quads; q++) {
            const Quad *u = &w->quad[q];
            if (!u->mask) continue;
            size_t at[4];
            at[0] = (size_t)u->y * (size_t)t->w + (size_t)u->x, at[1] = at[0] + 1, at[2] = at[0] + (size_t)t->w, at[3] = at[2] + 1;
            V c[4];
            for (int i = 0; i < 4; i++) c[i] = src[i * (GLSL_LANES / 4) + q];
            if (t->store == GS_RGBA8) {
                unsigned *px = t->px;
                VU old = {px[at[0]], px[at[1]], px[at[2]], px[at[3]]};
                V zero = v1(0), one = v1(1);
                for (int i = 0; i < 4; i++) c[i] = pick(c[i] > zero, pick(c[i] < one, c[i], one), zero);
                if (g->blend) {
                    V d[4], by = v1(1 / 255.0f);
                    d[0] = vfloat((VI)(old & 255)) * by, d[1] = vfloat((VI)(old >> 8 & 255)) * by, d[2] = vfloat((VI)(old >> 16 & 255)) * by, d[3] = vfloat((VI)(old >> 24)) * by;
                    if (t->srgb) for (int i = 0; i < 3; i++) d[i] = of_srgb(d[i]);
                    if (k->blend_plain) { /* source over */
                        V rest = one - c[3];
                        V a = g->blend_src[0] == 1 ? one : c[3];
                        for (int i = 0; i < 3; i++) c[i] = c[i] * a + d[i] * rest;
                        c[3] = (g->blend_src[1] == 1 ? c[3] : c[3] * c[3]) + d[3] * rest;
                    } else mix_colors(g, c, d);
                    for (int i = 0; i < 4; i++) c[i] = pick(c[i] > zero, pick(c[i] < one, c[i], one), zero);
                }
                if (t->srgb) for (int i = 0; i < 3; i++) c[i] = to_srgb(c[i]);
                V most = v1(255), half = v1(0.5f);
                VU n = (VU)vint(c[0] * most + half) | (VU)vint(c[1] * most + half) << 8 | (VU)vint(c[2] * most + half) << 16 | (VU)vint(c[3] * most + half) << 24;
                if (channels != 15) {
                    unsigned m = (channels & 1 ? 0xFF : 0) | (channels & 2 ? 0xFF00 : 0) | (channels & 4 ? 0xFF0000 : 0) | (channels & 8 ? 0xFF000000 : 0);
                    n = (n & m) | (old & ~m);
                }
                if (u->mask == 15) {
                    unsigned two[2] = {n[0], n[1]}, more[2] = {n[2], n[3]};
                    __builtin_memcpy(px + at[0], two, 8), __builtin_memcpy(px + at[2], more, 8);
                } else for (int l = 0; l < 4; l++) if (u->mask >> l & 1) px[at[l]] = n[l];
                continue;
            }
            float *px = t->px;
            if (g->blend && t->store == GS_FLOAT) {
                V d[4];
                for (int l = 0; l < 4; l++) d[l] = load4(px + at[l] * 4);
                turn(d);
                mix_colors(g, c, d);
            }
            turn(c);
            for (int l = 0; l < 4; l++) {
                if (!(u->mask >> l & 1)) continue;
                if (channels == 15) store4(px + at[l] * 4, c[l]);
                else for (int i = 0; i < 4; i++) if (channels >> i & 1) px[at[l] * 4 + (size_t)i] = c[l][i];
            }
        }
    }
}

static VI depth_ok(int func, V z, V d) {
    switch (func) {
    case 0x200: return (VI){0};
    case 0x201: return z < d;
    case 0x202: return z == d;
    case 0x203: return z <= d;
    case 0x204: return z > d;
    case 0x205: return z != d;
    case 0x206: return z >= d;
    }
    return z == z;
}
static unsigned char stencil_op(int op, unsigned char v, int ref, unsigned write) {
    int n = v;
    switch (op) {
    case 0: n = 0; break;
    case 0x1E01: n = ref; break;
    case 0x1E02: n = v < 255 ? v + 1 : 255; break;
    case 0x1E03: n = v ? v - 1 : 0; break;
    case 0x150A: n = ~v; break;
    case 0x8507: n = v + 1; break;
    case 0x8508: n = v - 1; break;
    }
    return (unsigned char)((v & ~write) | ((unsigned)n & write));
}
/* Depth and stencil: which of the four go on. */
static int tested(Work *k, const Quad *u, int front, V z, int write) {
    const Gl *g = k->g;
    const Target *t = &k->depth;
    int mask = u->mask;
    size_t at[4];
    at[0] = (size_t)u->y * (size_t)t->w + (size_t)u->x, at[1] = at[0] + 1, at[2] = at[0] + (size_t)t->w, at[3] = at[2] + 1;
    int stencil = g->stencil_test && t->stencil && write, side = !front;
    if (stencil) {
        int left = 0;
        for (int l = 0; l < 4; l++) {
            if (!(mask >> l & 1)) continue;
            unsigned char *s = &t->stencil[at[l]];
            if (compares(g->st.func[side], (float)((unsigned)g->st.ref[side] & g->st.mask[side]), (float)(*s & g->st.mask[side]))) left |= 1 << l;
            else *s = stencil_op(g->st.fail[side], *s, g->st.ref[side], g->st.write[side]);
        }
        mask = left;
    }
    int pass = mask;
    if (g->depth_test && t->px) {
        float *d = t->px;
        pass = any(depth_ok(g->depth_func, z, (V){d[at[0]], d[at[1]], d[at[2]], d[at[3]]})) & mask;
        if (write && g->depth_mask) for (int l = 0; l < 4; l++) if (pass >> l & 1) d[at[l]] = z[l];
    }
    if (stencil)
        for (int l = 0; l < 4; l++) {
            if (!(mask >> l & 1)) continue;
            unsigned char *s = &t->stencil[at[l]];
            *s = stencil_op(pass >> l & 1 ? g->st.pass[side] : g->st.zfail[side], *s, g->st.ref[side], g->st.write[side]);
        }
    return pass;
}

static inline V over(const float *p, V x, V y) { return v1(p[0]) * x + v1(p[1]) * y + v1(p[2]); }

static void shade(Work *k, Worker *w) {
    const GlslShader *s = k->fs;
    GlProgram *p = k->p;
    unsigned *regs = regs_for(k, w, 1);
    if (!regs || k->stopped) { w->quads = w->planes = 0, w->tri = -1; return; }
    V *r = (V *)regs;
#define R(reg) (r + (reg) * (GLSL_LANES / 4))
    for (int q = 0; q < w->quads; q++) {
        const Quad *u = &w->quad[q];
        const Plane *a = &w->plane[u->plane];
        V px = v1((float)u->x) + (V){0.5f, 1.5f, 0.5f, 1.5f}, py = v1((float)u->y) + (V){0.5f, 0.5f, 1.5f, 1.5f}, x = px - v1(a->x0), y = py - v1(a->y0);
        V iw = over(a->iw, x, y), by = v1(1) / iw;
        const float (*f)[3] = (const float (*)[3])(w->vary + u->plane * p->vary_n);
        for (int c = 0; c < p->vary_n; c++) {
            if (!p->vary[c].to) continue;
            R(p->vary[c].to)[q] = p->vary[c].flat ? v1(f[c][2]) : over(f[c], x, y) * by;
        }
        if (s->frag_coord) R(s->frag_coord)[q] = px, R(s->frag_coord + 1)[q] = py, R(s->frag_coord + 2)[q] = load4(u->z), R(s->frag_coord + 3)[q] = iw;
        if (s->front) R(s->front)[q] = (V)(a->front ? (VI){-1, -1, -1, -1} : (VI){0});
        if (s->point_coord) R(s->point_coord)[q] = (px - v1(a->left)) * v1(a->size), R(s->point_coord + 1)[q] = (v1(a->top) - py) * v1(a->size);
        if (s->depth) R(s->depth)[q] = load4(u->z);
    }
    w->run[1].fuel = 1000000;
    glsl_run(s, regs, &w->run[1], w->quads * 4);
    if (!k->early) {
        const VI *killed = s->kill ? (const VI *)R(s->kill) : NULL;
        for (int q = 0; q < w->quads; q++) {
            Quad *u = &w->quad[q];
            if (killed) u->mask &= (unsigned char)~any(killed[q]);
            if (k->g->a2c && p->outputs[0]) u->mask &= (unsigned char)any(R(p->outputs[0] + 3)[q] >= v1(0.5f));
            V z = load4(u->z);
            if (s->depth) z = R(s->depth)[q], z = pick(z > v1(0), pick(z < v1(1), z, v1(1)), v1(0));
            if (u->mask) u->mask = (unsigned char)tested(k, u, w->plane[u->plane].front, z, 1);
            w->passed += (unsigned)__builtin_popcount(u->mask);
        }
    }
    put_colors(k, w, regs);
    w->quads = w->planes = 0, w->tri = -1;
#undef R
}

/* The planes of a triangle's (line's, point's) numbers, when its first pixels come. */
static void plane_make(Work *k, Worker *w, int index) {
    const Tri *t = &k->tri[index];
    const Gl *g = k->g;
    GlProgram *p = k->p;
    Plane *a = &w->plane[w->planes];
    float (*f)[3] = w->vary + w->planes * p->vary_n;
    const float *v[3];
    for (int i = 0; i < 3; i++) v[i] = k->vert + (size_t)t->v[i] * (size_t)k->stride;
    float x[3], y[3];
    for (int i = 0; i < 3; i++) x[i] = (float)*(const int *)&v[i][V_X] / 256, y[i] = (float)*(const int *)&v[i][V_Y] / 256;
    a->x0 = x[0], a->y0 = y[0], a->front = t->front;
    float x1 = x[1] - x[0], y1 = y[1] - y[0], x2 = x[2] - x[0], y2 = y[2] - y[0], px, py, qx, qy; /* gradient = p * (f1 - f0) + q * (f2 - f0) */
    if (k->corners == 3) {
        float by = 1 / (x1 * y2 - x2 * y1);
        px = y2 * by, py = -x2 * by, qx = -y1 * by, qy = x1 * by;
    } else { /* along a line; nowhere on a point */
        float l = x1 * x1 + y1 * y1;
        px = l > 0 ? x1 / l : 0, py = l > 0 ? y1 / l : 0, qx = qy = 0;
    }
#define PLANE(out, a0, a1, a2) do { float d1_ = (a1) - (a0), d2_ = (a2) - (a0); (out)[0] = d1_ * px + d2_ * qx, (out)[1] = d1_ * py + d2_ * qy, (out)[2] = (a0); } while (0)
    PLANE(a->z, v[0][V_Z], v[1][V_Z], v[2][V_Z]);
    PLANE(a->iw, v[0][V_IW], v[1][V_IW], v[2][V_IW]);
    if (g->offset_fill && k->corners == 3) {
        float mx = a->z[0] < 0 ? -a->z[0] : a->z[0], my = a->z[1] < 0 ? -a->z[1] : a->z[1];
        a->z[2] += g->offset_factor * (mx > my ? mx : my) + g->offset_units / 16777216.0f;
    }
    if (k->corners == 1) {
        float size = v[0][V_SIZE];
        a->left = x[0] - size / 2, a->top = y[0] + size / 2, a->size = 1 / size;
    }
    const float *last = v[k->corners - 1];
    for (int c = 0; c < p->vary_n; c++) {
        if (!p->vary[c].to) continue;
        if (p->vary[c].flat) f[c][0] = f[c][1] = 0, f[c][2] = last[VERT + c];
        else PLANE(f[c], v[0][VERT + c] * v[0][V_IW], v[1][VERT + c] * v[1][V_IW], v[2][VERT + c] * v[2][V_IW]);
    }
#undef PLANE
    w->tri = index;
    w->planes++;
}

static inline void quad_put(Work *k, Worker *w, int tri, int x, int y, int mask) {
    if (w->tri != tri) {
        if (w->planes == 16) shade(k, w);
        plane_make(k, w, tri);
    }
    Quad *u = &w->quad[w->quads];
    const Plane *a = &w->plane[w->planes - 1];
    V z = over(a->z, v1((float)x - a->x0) + (V){0.5f, 1.5f, 0.5f, 1.5f}, v1((float)y - a->y0) + (V){0.5f, 0.5f, 1.5f, 1.5f});
    z = pick(z > v1(0), pick(z < v1(1), z, v1(1)), v1(0));
    u->x = x, u->y = y, u->mask = (unsigned char)mask, u->plane = (unsigned char)(w->planes - 1);
    if (k->early) {
        if (!(u->mask = (unsigned char)tested(k, u, a->front, z, 1))) return;
        w->passed += (unsigned)__builtin_popcount(u->mask);
    } else if (k->pretest && !tested(k, u, a->front, z, 0)) return;
    store4(u->z, z);
    if (++w->quads == 16) shade(k, w);
}

static inline long long floor_div(long long a, long long b) { /* b > 0 */
    long long q = a / b;
    return q - (a % b < 0);
}

static void raster(Work *k, Worker *w, int index, int y0, int y1) {
    const Tri *t = &k->tri[index];
    const int *a = (const int *)(k->vert + (size_t)t->v[0] * (size_t)k->stride), *b = (const int *)(k->vert + (size_t)t->v[1] * (size_t)k->stride), *c = (const int *)(k->vert + (size_t)t->v[2] * (size_t)k->stride);
    if (y0 < t->y0) y0 = t->y0;
    if (y1 > t->y1 + 1) y1 = t->y1 + 1;
    if (k->corners == 3) {
        /* for each side: a * x + b * y + c >= 0 inside, x and y in pixels */
        long long ea[3], eb[3], ec[3];
        const int *v[3] = {a, b, c};
        if (!t->front == (k->g->front_face == 0x901)) v[1] = c, v[2] = b; /* (always the same way round) */
        for (int i = 0; i < 3; i++) {
            const int *p = v[i], *q = v[(i + 1) % 3];
            long long dx = q[V_X] - p[V_X], dy = q[V_Y] - p[V_Y];
            ea[i] = -dy * 256, eb[i] = dx * 256;
            ec[i] = dx * (128 - p[V_Y]) - dy * (128 - p[V_X]) - !(dy < 0 || (dy == 0 && dx > 0));
        }
        for (int y = y0 & ~1; y < y1; y += 2) {
            int lo[2], hi[2];
            for (int r = 0; r < 2; r++) {
                long long l = k->box[0], h = k->box[2] - 1;
                if (y + r < y0 || y + r >= y1) l = 1, h = 0;
                for (int i = 0; i < 3 && l <= h; i++) {
                    long long rest = eb[i] * (y + r) + ec[i];
                    if (ea[i] > 0) {
                        long long x = -floor_div(rest, ea[i]);
                        if (x > l) l = x;
                    } else if (ea[i] < 0) {
                        long long x = floor_div(rest, -ea[i]);
                        if (x < h) h = x;
                    } else if (rest < 0) h = l - 1;
                }
                lo[r] = (int)l, hi[r] = (int)h;
            }
            int e0 = lo[0] <= hi[0], e1 = lo[1] <= hi[1];
            if (!e0 && !e1) continue;
            int from = !e1 || (e0 && lo[0] < lo[1]) ? lo[0] : lo[1], to = !e1 || (e0 && hi[0] > hi[1]) ? hi[0] : hi[1];
            for (int x = from & ~1; x <= to; x += 2) {
                int m = (e0 && x >= lo[0] && x <= hi[0]) | (e0 && x + 1 >= lo[0] && x + 1 <= hi[0]) << 1 | (e1 && x >= lo[1] && x <= hi[1]) << 2 | (e1 && x + 1 >= lo[1] && x + 1 <= hi[1]) << 3;
                if (m) quad_put(k, w, index, x, y, m);
            }
            if (k->stopped) return;
        }
        return;
    }
    if (k->corners == 1) {
        int half = (int)(*(const float *)&a[V_SIZE] * 128), x0 = (a[V_X] - half + 127) >> 8, x1 = (a[V_X] + half + 127) >> 8; /* pixels whose middle is in it */
        if (x0 < k->box[0]) x0 = k->box[0];
        if (x1 > k->box[2]) x1 = k->box[2];
        for (int y = y0 & ~1; y < y1; y += 2)
            for (int x = x0 & ~1; x < x1; x += 2) {
                int m = 0;
                for (int l = 0; l < 4; l++) if (x + (l & 1) >= x0 && x + (l & 1) < x1 && y + (l >> 1) >= y0 && y + (l >> 1) < y1) m |= 1 << l;
                if (m) quad_put(k, w, index, x, y, m);
            }
        return;
    }
    int dx = b[V_X] - a[V_X], dy = b[V_Y] - a[V_Y], flat = (dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy); /* a line: a pixel for each step along its longer way */
    int from = flat ? a[V_X] : a[V_Y], len = flat ? dx : dy, side = flat ? a[V_Y] : a[V_X], other = flat ? dy : dx;
    if (!len) return;
    int i0 = len > 0 ? (from + 127) >> 8 : ((from + len + 128) >> 8), i1 = len > 0 ? (from + len + 127) >> 8 : ((from + 128) >> 8); /* (the last point is not drawn) */
    for (int i = i0; i < i1; i++) {
        int j = (side + (int)((long long)other * (i * 256 + 128 - from) / len)) >> 8, x = flat ? i : j, y = flat ? j : i;
        if (x < k->box[0] || x >= k->box[2] || y < y0 || y >= y1) continue;
        quad_put(k, w, index, x & ~1, y & ~1, 1 << ((x & 1) + 2 * (y & 1)));
    }
}

static void do_band(Work *k, Worker *w, int band) {
    int y0 = (k->box[1] / BAND + band) * BAND, y1 = y0 + BAND;
    if (y0 < k->box[1]) y0 = k->box[1];
    if (y1 > k->box[3]) y1 = k->box[3];
    if (k->stopped) return;
    if (uptime_ms() > k->deadline || (gl_stop && w == &k->worker[0] && gl_stop())) { k->stopped = 1; return; }
    if (!w->vary && !(w->vary = malloc(sizeof(float) * 3 * 16 * 132))) return;
    w->tri = -1, w->quads = w->planes = 0;
    for (int i = k->bin_at[band]; i < k->bin_at[band + 1]; i++) raster(k, w, k->bin[i], y0, y1);
    if (w->quads) shade(k, w);
}

/* ---- triangles ---- */

static float *vert_at(Work *k, unsigned i) { return k->vert + (size_t)i * (size_t)k->stride; }

static void tri_add(Work *k, unsigned a, unsigned b, unsigned c) {
    const Gl *g = k->g;
    const int *p = (const int *)vert_at(k, a), *q = (const int *)vert_at(k, b), *r = (const int *)vert_at(k, c);
    Tri t = {{a, b, c}, 0, 0, 1};
    int y0, y1;
    if (k->corners == 3) {
        long long area = (long long)(q[V_X] - p[V_X]) * (r[V_Y] - p[V_Y]) - (long long)(r[V_X] - p[V_X]) * (q[V_Y] - p[V_Y]);
        if (!area) return;
        t.front = (area > 0) == (g->front_face == 0x901);
        if (g->cull && (g->cull_face == 0x408 || (g->cull_face == 0x405) != t.front)) return;
        y0 = p[V_Y] < q[V_Y] ? p[V_Y] : q[V_Y], y1 = p[V_Y] > q[V_Y] ? p[V_Y] : q[V_Y];
        if (r[V_Y] < y0) y0 = r[V_Y];
        if (r[V_Y] > y1) y1 = r[V_Y];
        int x0 = p[V_X] < q[V_X] ? p[V_X] : q[V_X], x1 = p[V_X] > q[V_X] ? p[V_X] : q[V_X];
        if (r[V_X] < x0) x0 = r[V_X];
        if (r[V_X] > x1) x1 = r[V_X];
        if (((x0 + 127) >> 8) > ((x1 - 128) >> 8) || (x1 >> 8) < k->box[0] || (x0 >> 8) >= k->box[2]) return; /* between the pixels' middles, or outside */
    } else if (k->corners == 2) y0 = (p[V_Y] < q[V_Y] ? p[V_Y] : q[V_Y]) - 256, y1 = (p[V_Y] > q[V_Y] ? p[V_Y] : q[V_Y]) + 256;
    else {
        int half = (int)(*(const float *)&p[V_SIZE] * 128);
        y0 = p[V_Y] - half, y1 = p[V_Y] + half - 1;
    }
    t.y0 = (y0 + 127) >> 8, t.y1 = (y1 - 128 + (k->corners == 1)) >> 8;
    if (t.y0 < k->box[1]) t.y0 = k->box[1];
    if (t.y1 >= k->box[3]) t.y1 = k->box[3] - 1;
    if (t.y0 > t.y1) return;
    if (k->tri_n == k->tri_room) {
        int room = k->tri_room * 2 + 4096;
        Tri *more = realloc(k->tri, sizeof(Tri) * (size_t)room);
        if (!more) return;
        k->tri = more, k->tri_room = room;
    }
    k->tri[k->tri_n++] = t;
}

static int vert_new(Work *k) {
    if (k->vert_n == k->vert_room) {
        int room = k->vert_room * 2 + 1000;
        float *more = realloc(k->vert, sizeof(float) * (size_t)k->stride * (size_t)room);
        if (!more) return -1;
        k->vert = more, k->vert_room = room;
    }
    return k->vert_n++;
}
/* How far a corner is inside of a border. */
static double inside(const float *v, int plane) {
    switch (plane) {
    case 0: return (double)v[3] - 1e-6 * (v[3] > 1 ? v[3] : 1);
    case 1: return (double)v[3] + v[2];
    case 2: return (double)v[3] - v[2];
    case 3: return 64.0 * v[3] + v[0];
    case 4: return 64.0 * v[3] - v[0];
    case 5: return 64.0 * v[3] + v[1];
    }
    return 64.0 * v[3] - v[1];
}
static void clip(Work *k, const unsigned *corner) {
    unsigned list[2][16];
    int n = k->corners, now = 0;
    for (int i = 0; i < n; i++) list[0][i] = corner[i];
    for (int plane = 0; plane < 7 && n; plane++) {
        int m = 0, out = 0;
        const unsigned *in = list[now];
        unsigned *to = list[!now];
        double d[16];
        for (int i = 0; i < n; i++) d[i] = inside(vert_at(k, in[i]), plane), out |= d[i] < 0;
        if (!out) continue;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            if (d[i] >= 0) to[m++] = in[i];
            if ((d[i] < 0) == (d[j] < 0) || (n == 2 && k->corners == 2 && i == 1)) continue;
            int x = vert_new(k);
            if (x < 0) return;
            /* (from the outer to the inner one: both triangles at an edge get the same) */
            const float *p = vert_at(k, in[d[i] < 0 ? i : j]), *q = vert_at(k, in[d[i] < 0 ? j : i]);
            double a = d[i] < 0 ? d[i] : d[j], b = d[i] < 0 ? d[j] : d[i], f = a / (a - b);
            float *v = vert_at(k, (unsigned)x);
            for (int c = 0; c < k->stride; c++) v[c] = (float)(p[c] + (q[c] - p[c]) * f);
            for (int c = 0; c < k->p->vary_n; c++) if (k->p->vary[c].flat) v[VERT + c] = vert_at(k, corner[k->corners - 1])[VERT + c];
            to[m++] = (unsigned)x;
        }
        n = m, now = !now;
    }
    if (n < k->corners) return;
    for (int i = 0; i < n; i++) {
        float *v = vert_at(k, list[now][i]);
        if (list[now][i] >= (unsigned)k->vid_n) {
            if (v[2] < -v[3]) v[2] = -v[3];
            if (v[2] > v[3]) v[2] = v[3];
            to_screen(k, v);
            if (*(int *)&v[V_CODE] & (4 | 1 << 12)) return;
            if (*(int *)&v[V_CODE] & 128) { /* (a hair beyond, by rounding) */
                float most = 64 * v[3];
                v[0] = v[0] < -most ? -most : v[0] > most ? most : v[0], v[1] = v[1] < -most ? -most : v[1] > most ? most : v[1];
                to_screen(k, v);
            }
        }
    }
    if (k->corners == 2) tri_add(k, list[now][0], list[now][1], list[now][1]);
    else for (int i = 1; i + 1 < n; i++) {
        /* (what is flat comes from the last corner of all) */
        tri_add(k, list[now][0], list[now][i], list[now][i + 1]);
    }
}

static void feedback_write(Work *k) {
    GlFeedback *f = k->g->feedback;
    GlProgram *p = k->p;
    for (int i = 0; i < k->prim_n; i++) {
        /* a whole primitive, or nothing */
        for (int b = 0; b < (p->caught_mode ? p->caught_n : 1); b++) {
            GlRange *r = &f->to[b];
            long long each = 4LL * (p->caught_mode ? p->caught[b].words : p->caught_words), room = r->b ? (r->size ? r->size : (long long)r->b->size - r->offset) : 0;
            if (f->written[b] + each * k->corners > room || !each) return;
        }
        for (int c = 0; c < k->corners; c++) {
            const float *v = vert_at(k, k->prim[i * 3 + c]) + VERT + p->vary_n;
            for (int j = 0; j < p->caught_n; j++) {
                int b = p->caught_mode ? j : 0;
                memcpy(f->to[b].b->data + f->to[b].offset + f->written[b], v, (size_t)p->caught[j].words * 4);
                f->written[b] += p->caught[j].words * 4, v += p->caught[j].words;
            }
        }
        if (k->g->query[1]) k->g->query[1]->count++;
    }
}

static void piece_draw(Work *k) {
    Gl *g = k->g;
    if (!k->prim_n || k->stopped) goto done;
    if (k->vert_room < k->vid_n) {
        free(k->vert);
        k->vert_room = 0;
        if (!(k->vert = malloc(sizeof(float) * (size_t)k->stride * (size_t)(k->vid_n + 1000)))) { k->stopped = 1; goto done; }
        k->vert_room = k->vid_n + 1000;
    }
    k->vert_n = k->vid_n;
    pool_run(k, do_corners, (k->vid_n + GLSL_LANES - 1) / GLSL_LANES, k->vid_n < 512);
    if (k->stopped) goto done;
    if (g->feedback->active && !g->feedback->paused) feedback_write(k);
    if (g->discard || k->box[0] >= k->box[2] || k->box[1] >= k->box[3]) goto done;
    k->tri_n = 0;
    for (int i = 0; i < k->prim_n; i++) {
        const unsigned *p = k->prim + i * 3;
        int a = *(int *)&vert_at(k, p[0])[V_CODE], b = k->corners > 1 ? *(int *)&vert_at(k, p[1])[V_CODE] : a, c = k->corners > 2 ? *(int *)&vert_at(k, p[2])[V_CODE] : b;
        if ((a | b | c) & 1 << 12) continue;
        if (k->corners == 1) { /* (its middle has to be in the picture) */
            if (a & 0x7F) continue;
            float *s = &vert_at(k, p[0])[V_SIZE];
            *s = *s > 1024 ? 1024 : *s >= 1 ? *s : 1;
            tri_add(k, p[0], p[0], p[0]);
        } else if (a & b & c & 0x7F) continue;
        else if ((a | b | c) & (7 | 128)) clip(k, p);
        else tri_add(k, p[0], p[1], p[k->corners == 3 ? 2 : 1]);
    }
    if (!k->tri_n) goto done;
    /* into the bands */
    int first = k->box[1] / BAND, bands = (k->box[3] - 1) / BAND - first + 1;
    if (bands + 2 > k->bins) {
        free(k->bin_at);
        k->bins = 0;
        if (!(k->bin_at = malloc(sizeof(int) * (size_t)(bands + 2)))) goto done;
        k->bins = bands + 2;
    }
    memset(k->bin_at, 0, sizeof(int) * (size_t)(bands + 2));
    long long rows = 0;
    for (int i = 0; i < k->tri_n; i++) {
        rows += k->tri[i].y1 - k->tri[i].y0 + 1;
        for (int b = k->tri[i].y0 / BAND; b <= k->tri[i].y1 / BAND; b++) k->bin_at[b - first + 2]++;
    }
    for (int b = 2; b < bands + 2; b++) k->bin_at[b] += k->bin_at[b - 1];
    int all = k->bin_at[bands + 1];
    if (all > k->bin_room) {
        free(k->bin);
        k->bin_room = 0;
        if (!(k->bin = malloc(sizeof(int) * (size_t)all * 2))) goto done;
        k->bin_room = all * 2;
    }
    for (int i = 0; i < k->tri_n; i++) for (int b = k->tri[i].y0 / BAND; b <= k->tri[i].y1 / BAND; b++) k->bin[k->bin_at[b - first + 1]++] = i;
    pool_run(k, do_band, bands, rows < 64);
done:
    k->vid_n = k->prim_n = 0;
    k->stamp++;
}

static unsigned slot_of(Work *k, unsigned index, unsigned inst) {
    unsigned h = (index * 2654435761u) >> 19;
    if (k->cache_stamp[h] == k->stamp && k->cache_key[h] == index) return k->cache_slot[h];
    k->cache_stamp[h] = k->stamp, k->cache_key[h] = index;
    k->vid[k->vid_n] = index, k->inst[k->vid_n] = inst;
    return k->cache_slot[h] = (unsigned)k->vid_n++;
}
static void prim_add(Work *k, const unsigned *v, unsigned inst) {
    if (k->vid_n + 3 > PIECE || k->prim_n * 3 + 3 > PIECE * 2) piece_draw(k);
    unsigned *p = k->prim + 3 * k->prim_n++;
    for (int i = 0; i < k->corners; i++) p[i] = slot_of(k, v[i], inst);
}

static void target_of(Target *t, const GlAttachment *a) {
    int layer;
    const GlImage *m = gl_attached(a, &layer);
    memset(t, 0, sizeof(*t));
    if (!m) return;
    t->img = (GlImage *)m, t->w = m->w, t->h = m->h, t->store = m->f->store, t->channels = m->f->channels, t->srgb = m->f->srgb;
    size_t slice = (size_t)m->w * (size_t)m->h * (size_t)layer;
    if (m->px) t->px = (char *)m->px + slice * (m->f->store == GS_RGBA8 || m->f->store == GS_DEPTH ? 4 : 16);
    if (m->stencil) t->stencil = m->stencil + slice;
}

void gl_draw(Gl *g, int mode, long long first, long long count, int type, long long offset, long long instances) {
    GlProgram *p = g->program;
    if (mode < 0 || mode > 6) { gl_fail(g, 0x500); return; }
    if (first < 0 || count < 0 || instances < 0) { gl_fail(g, 0x501); return; }
    GlBuffer *e = g->vao->elements;
    int bytes = type == 0x1401 ? 1 : type == 0x1403 ? 2 : 4;
    if (type) {
        if (type != 0x1401 && type != 0x1403 && !(type == 0x1405 && (g->version == 2 || g->extensions & GX_UINT))) { gl_fail(g, 0x500); return; }
        if (offset < 0) { gl_fail(g, 0x501); return; }
        if (!e || offset % bytes || (count && offset + count * bytes > (long long)e->size)) { gl_fail(g, 0x502); return; }
    }
    if (!p || !p->linked) { gl_fail(g, 0x502); return; }
    GlFeedback *fb = g->feedback;
    if (fb->active && !fb->paused && (type || mode != fb->mode)) { gl_fail(g, 0x502); return; }
    if (gl_framebuffer_status(g, g->draw) != 0x8CD5) { gl_fail(g, 0x506); return; }
    for (int i = 0; i < p->blocks_n; i++) {
        const GlRange *u = &g->uniforms[p->blocks[i].binding];
        if (!u->b || u->offset + p->blocks[i].words * 4LL > (long long)u->b->size) { gl_fail(g, 0x502); return; }
    }
    int divided = 0, plain = 0;
    for (int i = 0; i < 16; i++) if (g->vao->a[i].on && !g->vao->a[i].buffer) { gl_fail(g, 0x502); return; }
    for (int i = 0; i < p->attribs_n; i++)
        for (int c = 0; c < p->attribs[i].t.cols; c++) {
            const GlArray *a = &g->vao->a[(p->attribs[i].location + c) & 15];
            int whole = a->on ? !a->whole ? 0 : a->type & 1 ? 2 : 1 : g->generic[(p->attribs[i].location + c) & 15].whole;
            if (whole != (p->attribs[i].t.base == G_FLOAT ? 0 : p->attribs[i].t.base == G_INT ? 1 : 2)) { gl_fail(g, 0x502); return; }
            if (!a->on) { plain = 1; continue; }
            if (a->divisor) divided = 1;
            else plain = 1;
        } /* (a buffer that is too short: fetch() gives zeros) */
    if (g->version == 1 && divided && !plain) { gl_fail(g, 0x502); return; }
    if (!count || !instances || g->lost) return;

    Work *k = (Work *)g->work;
    if (!k) {
        if (!(k = g->work = calloc(1, sizeof(Work)))) { gl_fail(g, 0x505); return; }
        k->g = g;
        for (int i = 0; i < THREADS; i++) k->worker[i].k = k;
        k->vid = malloc((PIECE + 8) * 4), k->inst = malloc((PIECE + 8) * 4), k->prim = malloc((PIECE * 2 + 8) * 4);
        k->cache_key = malloc(8192 * 4), k->cache_slot = malloc(8192 * 4), k->cache_stamp = calloc(8192, 4);
        k->stamp = 1;
        for (int i = 0; i < 256; i++) {
            double x = i / 255.0;
            from_srgb[i] = (float)(x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4));
        }
    }
    if (!k->vid || !k->inst || !k->prim || !k->cache_key || !k->cache_slot || !k->cache_stamp) { gl_fail(g, 0x505); return; }
    k->p = p, k->vs = p->code[0]->s, k->fs = p->code[1]->s;
    k->draw++;
    k->corners = mode == 0 ? 1 : mode < 4 ? 2 : 3;
    int stride = VERT + p->vary_n + (fb->active ? p->caught_words : 0);
    if (stride != k->stride) k->stride = stride, k->vert_room = 0, free(k->vert), k->vert = NULL;
    /* textures: one unit cannot be two kinds */
    signed char kind[32];
    memset(kind, -1, sizeof(kind));
    for (int i = 0; i < p->uniforms_n; i++) {
        const GlUniform *u = &p->uniforms[i];
        if (u->t.base < G_SAMPLER2D) continue;
        static const signed char DIM[] = {0, 2, 1, 3, 0, 1, 3, 0, 2, 1, 3, 0, 2, 1, 3};
        for (int j = 0; j < u->size; j++) {
            int which = u->at[0] >= 0 ? 0 : 1;
            unsigned unit = p->memory[which][u->at[which] + j * u->step[which]] & 31;
            int dim = DIM[u->t.base - G_SAMPLER2D];
            if (kind[unit] >= 0 && kind[unit] != u->t.base) { gl_fail(g, 0x502); return; }
            kind[unit] = (signed char)u->t.base;
            Bind *b = &k->bind[dim][unit];
            GlTextureObj *t = g->bound[dim][unit];
            b->t = t, b->ok = 0;
            if (!t) continue;
            b->s = g->sampler[unit] ? g->sampler[unit]->s : t->s;
            b->ok = texture_ready(g, t, &b->s, &b->base, &b->last);
            if (b->ok) { /* the right kind of numbers? */
                int store = t->img[0][b->base].f->store, wants = u->t.base >= G_USAMPLER2D ? GS_UINT : u->t.base >= G_ISAMPLER2D ? GS_INT : 0;
                if (wants ? store != wants : store == GS_INT || store == GS_UINT) { gl_fail(g, 0x502); return; }
            }
        }
    }
    /* where it goes */
    GlFramebuffer *f = g->draw;
    int w = 1 << 20, h = 1 << 20;
    memset(k->color, 0, sizeof(k->color));
    for (int i = 0; i < 8; i++) {
        if (f->draw[i] && i < f->draws) target_of(&k->color[i], &f->color[i]);
        const GlImage *m = gl_attached(&f->color[i], NULL);
        if (m) w = m->w < w ? m->w : w, h = m->h < h ? m->h : h;
        if (k->color[i].px && p->outputs[i] && !g->discard && (k->color[i].store == GS_INT ? 1 : k->color[i].store == GS_UINT ? 2 : 0) != p->output_type[i]) { gl_fail(g, 0x502); return; }
    }
    target_of(&k->depth, &f->depth);
    const GlImage *dm = gl_attached(&f->depth, NULL), *sm = gl_attached(&f->stencil, NULL);
    if (dm) w = dm->w < w ? dm->w : w, h = dm->h < h ? dm->h : h;
    if (sm) w = sm->w < w ? sm->w : w, h = sm->h < h ? sm->h : h;
    Target st;
    target_of(&st, &f->stencil);
    k->depth.stencil = st.stencil;
    if (!k->depth.px) k->depth.w = st.w, k->depth.h = st.h;
    k->box[0] = g->viewport[0] > 0 ? g->viewport[0] : 0, k->box[1] = g->viewport[1] > 0 ? g->viewport[1] : 0;
    k->box[2] = g->viewport[0] + g->viewport[2] < w ? g->viewport[0] + g->viewport[2] : w, k->box[3] = g->viewport[1] + g->viewport[3] < h ? g->viewport[1] + g->viewport[3] : h;
    if (k->corners == 1) k->box[0] = k->box[1] = 0, k->box[2] = w, k->box[3] = h;
    if (g->scissor_test) {
        const int *s = g->scissor;
        if (s[0] > k->box[0]) k->box[0] = s[0];
        if (s[1] > k->box[1]) k->box[1] = s[1];
        if ((long long)s[0] + s[2] < k->box[2]) k->box[2] = s[0] + s[2];
        if ((long long)s[1] + s[3] < k->box[3]) k->box[3] = s[1] + s[3];
    }
    k->view[1] = g->viewport[2] / 2.0, k->view[0] = g->viewport[0] + k->view[1], k->view[3] = g->viewport[3] / 2.0, k->view[2] = g->viewport[1] + k->view[3];
    k->view[5] = (g->far_ - g->near_) / 2.0, k->view[4] = (g->far_ + g->near_) / 2.0;
    for (int i = 0; i < 2; i++) {
        float range[3] = {g->near_, g->far_, g->far_ - g->near_};
        memcpy(p->memory[i], range, 12);
    }
    k->early = !k->fs->kill && !k->fs->depth && !g->a2c;
    k->pretest = !k->fs->depth && !(g->stencil_test && k->depth.stencil) && g->depth_test && k->depth.px != NULL;
    k->blend_plain = g->blend && g->blend_eq[0] == 0x8006 && g->blend_eq[1] == 0x8006 && g->blend_dst[0] == 0x303 && g->blend_dst[1] == 0x303 && (g->blend_src[0] == 1 || g->blend_src[0] == 0x302) && (g->blend_src[1] == 1 || g->blend_src[1] == 0x302);
    k->deadline = uptime_ms() + 20000;
    k->stopped = 0;
    for (int i = 0; i < THREADS; i++) k->worker[i].passed = 0;
    if (f == &g->screen) g->drawn = 1;

    unsigned restart = g->version == 2 && type ? (type == 0x1401 ? 0xFF : type == 0x1403 ? 0xFFFF : 0xFFFFFFFF) : 0;
    const unsigned char *from = type ? e->data + offset : NULL;
    for (long long inst = 0; inst < instances && !k->stopped; inst++) {
        unsigned v[3] = {0}, head = 0;
        int have = 0, odd = 0;
        k->stamp++;
        for (long long i = 0; i <= count; i++) {
            unsigned x = (unsigned)(first + i);
            int cut = i == count;
            if (type && !cut) {
                x = type == 0x1401 ? from[i] : 0;
                if (type == 0x1403) { unsigned short s; memcpy(&s, from + i * 2, 2); x = s; }
                if (type == 0x1405) memcpy(&x, from + i * 4, 4);
                cut = restart && x == restart;
            }
            if (cut) {
                if (mode == 2 && have >= 2) v[0] = v[1], v[1] = head, prim_add(k, v, (unsigned)inst); /* the loop closes */
                have = odd = 0;
                continue;
            }
            switch (mode) {
            case 0: v[0] = x, prim_add(k, v, (unsigned)inst); break;
            case 1:
                v[have++] = x;
                if (have == 2) prim_add(k, v, (unsigned)inst), have = 0;
                break;
            case 2: case 3:
                if (!have) head = v[1] = x, have = 1;
                else v[0] = v[1], v[1] = x, prim_add(k, v, (unsigned)inst), have = 2;
                break;
            case 4:
                v[have++] = x;
                if (have == 3) prim_add(k, v, (unsigned)inst), have = 0;
                break;
            case 5:
                if (have < 2) v[have++] = x;
                else {
                    unsigned t[3] = {odd ? v[1] : v[0], odd ? v[0] : v[1], x};
                    prim_add(k, t, (unsigned)inst);
                    v[0] = v[1], v[1] = x, odd = !odd;
                }
                break;
            case 6:
                if (have < 2) v[have++] = x;
                else {
                    v[2] = x;
                    prim_add(k, v, (unsigned)inst);
                    v[1] = x;
                }
            }
        }
    }
    piece_draw(k);
    if (g->query[0]) for (int i = 0; i < THREADS; i++) g->query[0]->count += k->worker[i].passed;
    if (k->stopped) g->lost = 1;
}

static void work_free(Work *k) {
    if (!k) return;
    for (int i = 0; i < THREADS; i++) free(k->worker[i].regs[0]), free(k->worker[i].regs[1]), free(k->worker[i].vary);
    free(k->vid), free(k->inst), free(k->prim), free(k->cache_key), free(k->cache_slot), free(k->cache_stamp), free(k->vert), free(k->tri), free(k->bin), free(k->bin_at), free(k);
}
