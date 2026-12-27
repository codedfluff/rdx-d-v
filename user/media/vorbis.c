/* media/vorbis.c - Ogg Vorbis. */
#include "libc/math.h"
#include "media/audio.h"

#define PI 3.14159265358979323846
#define FAST 10
#define PARTS 8192

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *)); /* (libc.c) */

typedef struct {
    int dims, entries, type, coded;  /* coded: entries that have a code */
    unsigned char *bits;             /* of each entry; 0: none */
    unsigned *codes;                 /* sorted, from the first bit down (as read) */
    int *order;                      /* which entry the sorted ones are */
    int fast[1 << FAST];             /* the next bits, last first: entry << 6 | bits, or 0 */
    float *values;                   /* entries * dims, or NULL */
} Book;

typedef struct {
    int parts, multiplier, count;
    unsigned char classes[32], dims[16], subs[16], master[16];
    short books[16][8];
    int x[260];
    unsigned char sorted[260], low[260], high[260];
} Floor;

typedef struct { int type, begin, end, size, classes, book; unsigned char cascade[64]; short books[64][8]; } Residue;
typedef struct { int submaps, couplings; unsigned char mux[256], floors[16], residues[16], strong[256], angle[256]; } Mapping;

typedef struct {
    Ogg ogg;
    int channels, rate, block[2], book_count, floor_count, residue_count, mapping_count, mode_count;
    Book *books;
    Floor *floors;
    Residue *residues;
    Mapping *mappings;
    unsigned char mode_long[64], mode_mapping[64];
    float *window[2];
    Mdct mdct[2];
    /* the packet */
    const unsigned char *p;
    size_t len, at;
    int over;                        /* read past its end */
    float **spectrum, **before, *time, *out;
    int before_len, ready, used;     /* before: the right half of the last block */
    unsigned char *classes;
    int heights[256][260];
    i64 position;                    /* of the next sample to be read; -1: not known yet */
    i64 total;
    i64 want;                        /* leave out what is before this */
} Vorbis;

static unsigned bits(Vorbis *v, int n) {
    unsigned out = 0;
    for (int got = 0; got < n;) {
        if (v->at >= v->len * 8) {
            v->over = 1;
            return 0;
        }
        int in = 8 - (int)(v->at & 7), now = n - got < in ? n - got : in;
        out |= (unsigned)(v->p[v->at >> 3] >> (v->at & 7) & ((1 << now) - 1)) << got;
        got += now;
        v->at += (size_t)now;
    }
    return out;
}

static int width_of(unsigned n) { /* bits needed for it */
    int w = 0;
    while (n) w++, n >>= 1;
    return w;
}

static unsigned mirror(unsigned v) {
    v = v >> 16 | v << 16;
    v = (v >> 8 & 0xFF00FF) | (v & 0xFF00FF) << 8;
    v = (v >> 4 & 0x0F0F0F0F) | (v & 0x0F0F0F0F) << 4;
    v = (v >> 2 & 0x33333333) | (v & 0x33333333) << 2;
    return (v >> 1 & 0x55555555) | (v & 0x55555555) << 1;
}

static float float32(unsigned x) {
    double m = x & 0x1FFFFF;
    int e = (int)(x >> 21 & 0x3FF) - 788;
    if (x >> 31) m = -m;
    for (; e > 0; e--) m *= 2;
    for (; e < 0; e++) m /= 2;
    return (float)m;
}

static int by_code(const void *a, const void *b) {
    unsigned x = *(const unsigned *)a, y = *(const unsigned *)b;
    return x < y ? -1 : x > y;
}

/* Give the entries their codes: each the lowest that is still free. */
static int make_codes(Book *b) {
    unsigned free_at[33] = {0};
    typedef struct { unsigned code; int entry; } Pair;
    Pair *pairs = malloc(sizeof(Pair) * (size_t)(b->coded ? b->coded : 1));
    b->codes = malloc(sizeof(unsigned) * (size_t)(b->coded ? b->coded : 1));
    b->order = malloc(sizeof(int) * (size_t)(b->coded ? b->coded : 1));
    if (!pairs || !b->codes || !b->order) return free(pairs), -1;
    int n = 0;
    for (int e = 0; e < b->entries; e++) {
        int len = b->bits[e];
        if (!len) continue;
        unsigned code;
        if (!n) {
            code = 0;
            for (int i = 1; i <= len; i++) free_at[i] = 1u << (32 - i);
        } else {
            int z = len;
            while (z > 0 && !free_at[z]) z--;
            if (!z) return free(pairs), -1; /* more codes than there can be */
            code = free_at[z];
            free_at[z] = 0;
            for (int i = len; i > z; i--) free_at[i] = code + (1u << (32 - i));
        }
        pairs[n].code = code;
        pairs[n++].entry = e;
        if (len <= FAST) {
            unsigned low = mirror(code);
            for (unsigned k = low; k < 1 << FAST; k += 1u << len) b->fast[k] = e << 6 | len;
        }
    }
    qsort(pairs, (size_t)n, sizeof(Pair), by_code);
    for (int i = 0; i < n; i++) b->codes[i] = pairs[i].code, b->order[i] = pairs[i].entry;
    free(pairs);
    return 0;
}

static int entry(Vorbis *v, const Book *b) { /* -1: the packet has ended */
    unsigned ahead = 0;
    size_t byte = v->at >> 3;
    int shift = (int)(v->at & 7);
    u64 raw = 0;
    for (int i = 0; i < 5 && byte + (size_t)i < v->len; i++) raw |= (u64)v->p[byte + (size_t)i] << (8 * i);
    ahead = (unsigned)(raw >> shift);
    int e, len, f = b->fast[ahead & ((1 << FAST) - 1)];
    if (f) e = f >> 6, len = f & 63;
    else {
        if (!b->coded) return v->over = 1, -1;
        unsigned code = mirror(ahead);
        int low = 0, high = b->coded - 1;
        while (low < high) {
            int half = (low + high + 1) / 2;
            if (b->codes[half] <= code) low = half;
            else high = half - 1;
        }
        e = b->order[low];
        len = b->bits[e];
    }
    v->at += (size_t)len;
    if (v->at > v->len * 8) return v->over = 1, -1;
    return e;
}

static int read_book(Vorbis *v, Book *b) {
    if (bits(v, 24) != 0x564342) return -1;
    b->dims = (int)bits(v, 16);
    b->entries = (int)bits(v, 24);
    if (!b->entries || !b->dims || b->entries > 1 << 20) return -1;
    b->bits = calloc(1, (size_t)b->entries);
    if (!b->bits) return -1;
    if (bits(v, 1)) {
        int len = (int)bits(v, 5) + 1;
        for (int at = 0; at < b->entries; len++) {
            int n = (int)bits(v, width_of((unsigned)(b->entries - at)));
            if (n > b->entries - at || len > 32 || v->over) return -1;
            memset(b->bits + at, len, (size_t)n);
            at += n;
        }
    } else {
        int sparse = (int)bits(v, 1);
        for (int i = 0; i < b->entries && !v->over; i++) b->bits[i] = (unsigned char)(!sparse || bits(v, 1) ? bits(v, 5) + 1 : 0);
    }
    for (int i = 0; i < b->entries; i++) b->coded += b->bits[i] != 0;
    if (v->over || make_codes(b)) return -1;
    b->type = (int)bits(v, 4);
    if (!b->type) return 0;
    if (b->type > 2) return -1;
    float least = float32(bits(v, 32)), step = float32(bits(v, 32));
    int wide = (int)bits(v, 4) + 1, chain = (int)bits(v, 1);
    i64 all = (i64)b->entries * b->dims, count = all;
    if (all > 1 << 24) return -1;
    if (b->type == 1) { /* the most values whose dims-th power is not above entries */
        for (count = 1;; count++) {
            i64 power = 1;
            for (int i = 0; i < b->dims && power <= b->entries; i++) power *= count + 1;
            if (power > b->entries) break;
        }
    }
    unsigned short *raw = malloc(sizeof(short) * (size_t)count);
    b->values = malloc(sizeof(float) * (size_t)all);
    if (!raw || !b->values) return free(raw), -1;
    for (i64 i = 0; i < count; i++) raw[i] = (unsigned short)bits(v, wide);
    for (int e = 0; e < b->entries; e++) {
        float last = 0;
        i64 div = 1;
        for (int d = 0; d < b->dims; d++) {
            i64 at = b->type == 1 ? e / div % count : (i64)e * b->dims + d;
            float x = (float)raw[at] * step + least + last;
            b->values[(i64)e * b->dims + d] = x;
            if (chain) last = x;
            if (div <= b->entries) div *= count;
        }
    }
    free(raw);
    return v->over ? -1 : 0;
}

static int read_floor(Vorbis *v, Floor *f) {
    int most = -1;
    if (bits(v, 16) != 1) return -1; /* (0 was never used by any encoder but the first) */
    f->parts = (int)bits(v, 5);
    for (int i = 0; i < f->parts; i++) {
        f->classes[i] = (unsigned char)bits(v, 4);
        if (f->classes[i] > most) most = f->classes[i];
    }
    for (int c = 0; c <= most; c++) {
        f->dims[c] = (unsigned char)(bits(v, 3) + 1);
        f->subs[c] = (unsigned char)bits(v, 2);
        if (f->subs[c]) f->master[c] = (unsigned char)bits(v, 8);
        if (f->master[c] >= v->book_count) return -1;
        for (int k = 0; k < 1 << f->subs[c]; k++) {
            f->books[c][k] = (short)((int)bits(v, 8) - 1);
            if (f->books[c][k] >= v->book_count) return -1;
        }
    }
    f->multiplier = (int)bits(v, 2) + 1;
    int range = (int)bits(v, 4);
    f->x[0] = 0;
    f->x[1] = 1 << range;
    f->count = 2;
    for (int i = 0; i < f->parts; i++)
        for (int k = 0; k < f->dims[f->classes[i]]; k++) f->x[f->count++] = (int)bits(v, range); /* (at most 31 * 8 + 2) */
    for (int i = 0; i < f->count; i++) {
        int k = i;
        for (; k > 0 && f->x[f->sorted[k - 1]] > f->x[i]; k--) f->sorted[k] = f->sorted[k - 1];
        f->sorted[k] = (unsigned char)i;
    }
    for (int i = 1; i < f->count; i++)
        if (f->x[f->sorted[i]] == f->x[f->sorted[i - 1]]) return -1;
    for (int i = 2; i < f->count; i++) {
        int low = 0, high = 1;
        for (int k = 0; k < i; k++) {
            if (f->x[k] < f->x[i] && f->x[k] > f->x[low]) low = k;
            if (f->x[k] > f->x[i] && f->x[k] < f->x[high]) high = k;
        }
        f->low[i] = (unsigned char)low, f->high[i] = (unsigned char)high;
    }
    return v->over ? -1 : 0;
}

static int read_residue(Vorbis *v, Residue *r) {
    r->type = (int)bits(v, 16);
    r->begin = (int)bits(v, 24);
    r->end = (int)bits(v, 24);
    r->size = (int)bits(v, 24) + 1;
    r->classes = (int)bits(v, 6) + 1;
    r->book = (int)bits(v, 8);
    if (r->type > 2 || r->book >= v->book_count) return -1;
    for (int i = 0; i < r->classes; i++) {
        r->cascade[i] = (unsigned char)bits(v, 3);
        if (bits(v, 1)) r->cascade[i] |= (unsigned char)(bits(v, 5) << 3);
    }
    for (int i = 0; i < r->classes; i++)
        for (int k = 0; k < 8; k++) {
            r->books[i][k] = (short)(r->cascade[i] >> k & 1 ? (int)bits(v, 8) : -1);
            if (r->books[i][k] >= v->book_count || (r->books[i][k] >= 0 && !v->books[r->books[i][k]].values)) return -1;
        }
    return v->over ? -1 : 0;
}

static int read_mapping(Vorbis *v, Mapping *m) {
    if (bits(v, 16)) return -1;
    m->submaps = bits(v, 1) ? (int)bits(v, 4) + 1 : 1;
    if (bits(v, 1)) {
        m->couplings = (int)bits(v, 8) + 1;
        int w = width_of((unsigned)v->channels - 1);
        for (int i = 0; i < m->couplings; i++) {
            m->strong[i & 255] = (unsigned char)bits(v, w);
            m->angle[i & 255] = (unsigned char)bits(v, w);
            if (i > 255 || m->strong[i] == m->angle[i] || m->strong[i] >= v->channels || m->angle[i] >= v->channels) return -1;
        }
    }
    if (bits(v, 2)) return -1;
    if (m->submaps > 1)
        for (int c = 0; c < v->channels; c++)
            if ((m->mux[c] = (unsigned char)bits(v, 4)) >= m->submaps) return -1;
    for (int i = 0; i < m->submaps; i++) {
        bits(v, 8);
        m->floors[i] = (unsigned char)bits(v, 8);
        m->residues[i] = (unsigned char)bits(v, 8);
        if (m->floors[i] >= v->floor_count || m->residues[i] >= v->residue_count) return -1;
    }
    return v->over ? -1 : 0;
}

static int read_setup(Vorbis *v) {
    v->at = 7 * 8;
    v->book_count = (int)bits(v, 8) + 1;
    if (!(v->books = calloc((size_t)v->book_count, sizeof(Book)))) return -1;
    for (int i = 0; i < v->book_count; i++)
        if (read_book(v, &v->books[i])) return -1;
    for (int i = (int)bits(v, 6) + 1; i > 0; i--)
        if (bits(v, 16)) return -1;
    v->floor_count = (int)bits(v, 6) + 1;
    if (!(v->floors = calloc((size_t)v->floor_count, sizeof(Floor)))) return -1;
    for (int i = 0; i < v->floor_count; i++)
        if (read_floor(v, &v->floors[i])) return -1;
    v->residue_count = (int)bits(v, 6) + 1;
    if (!(v->residues = calloc((size_t)v->residue_count, sizeof(Residue)))) return -1;
    for (int i = 0; i < v->residue_count; i++)
        if (read_residue(v, &v->residues[i])) return -1;
    v->mapping_count = (int)bits(v, 6) + 1;
    if (!(v->mappings = calloc((size_t)v->mapping_count, sizeof(Mapping)))) return -1;
    for (int i = 0; i < v->mapping_count; i++)
        if (read_mapping(v, &v->mappings[i])) return -1;
    v->mode_count = (int)bits(v, 6) + 1;
    for (int i = 0; i < v->mode_count; i++) {
        v->mode_long[i] = (unsigned char)bits(v, 1);
        bits(v, 32);
        v->mode_mapping[i] = (unsigned char)bits(v, 8);
        if (v->mode_mapping[i] >= v->mapping_count) return -1;
    }
    return v->over ? -1 : 0;
}

/* ---------------------------------------------------------------- a packet */

static float level[256]; /* what the heights of a floor mean: from -140 dB to 0 */

/* 1: there is one for this channel, its heights are in y (-1: not used). */
static int floor_read(Vorbis *v, const Floor *f, int *y) {
    static const int RANGES[4] = {256, 128, 86, 64};
    int range = RANGES[f->multiplier - 1], n = 2;
    if (!bits(v, 1)) return 0;
    y[0] = (int)bits(v, width_of((unsigned)range - 1));
    y[1] = (int)bits(v, width_of((unsigned)range - 1));
    for (int i = 0; i < f->parts; i++) {
        int c = f->classes[i], sub = f->subs[c], which = 0;
        if (sub) which = entry(v, &v->books[f->master[c]]);
        for (int k = 0; k < f->dims[c]; k++) {
            int book = f->books[c][which & ((1 << sub) - 1)];
            which >>= sub;
            y[n++] = book >= 0 ? entry(v, &v->books[book]) : 0;
        }
        if (v->over) return 0;
    }
    /* From what they differ by to what they are. */
    unsigned char on[260];
    on[0] = on[1] = 1;
    if (y[0] >= range) y[0] = range - 1;
    if (y[1] >= range) y[1] = range - 1;
    for (int i = 2; i < f->count; i++) {
        int a = f->low[i], b = f->high[i], wide = f->x[b] - f->x[a], up = y[b] - y[a], by = f->x[i] - f->x[a];
        int guess = y[a] + (up < 0 ? -(-up * by / wide) : up * by / wide), val = y[i], over = range - guess, room = (over < guess ? over : guess) * 2;
        on[i] = 1;
        if (!val) {
            y[i] = guess;
            on[i] = 0;
            continue;
        }
        on[a] = on[b] = 1;
        if (val >= room) y[i] = over > guess ? val : guess - val + over - 1;
        else y[i] = val & 1 ? guess - (val + 1) / 2 : guess + val / 2;
        if (y[i] < 0) y[i] = 0;
        if (y[i] >= range) y[i] = range - 1;
    }
    for (int i = 0; i < f->count; i++)
        if (!on[i]) y[i] = -1;
    return 1;
}

static void floor_apply(const Floor *f, const int *y, float *x, int n) {
    int lx = 0, ly = y[0] * f->multiplier;
    for (int i = 1; i < f->count; i++) {
        int k = f->sorted[i];
        if (y[k] < 0) continue;
        int hx = f->x[k], hy = y[k] * f->multiplier, up = hy - ly, wide = hx - lx, base = up / wide, err = 0, at = ly;
        int rest = (up < 0 ? -up : up) - (base < 0 ? -base : base) * wide, dir = up < 0 ? base - 1 : base + 1;
        for (int j = lx; j < hx && j < n; j++) { /* (a line, in whole numbers) */
            x[j] *= level[at & 255];
            err += rest;
            if (err >= wide) err -= wide, at += dir;
            else at += base;
        }
        lx = hx, ly = hy;
    }
    for (int j = lx; j < n; j++) x[j] *= level[ly & 255];
}

/* Adds up to the numbers of `count` channels (skip: those that have none). */
static void residue(Vorbis *v, const Residue *r, float **x, const char *skip, int count, int n) {
    unsigned char *classes = v->classes; /* PARTS for each channel */
    int streams = count, len = n;
    if (r->type == 2) {
        int any = 0;
        for (int c = 0; c < count; c++) any |= !skip[c];
        if (!any) return;
        streams = 1, len = n * count;
    }
    int begin = r->begin < len ? r->begin : len, end = r->end < len ? r->end : len, parts = (end - begin) / r->size;
    const Book *book = &v->books[r->book];
    if (parts > PARTS) parts = PARTS;
    for (int pass = 0; pass < 8; pass++)
        for (int part = 0; part < parts;) {
            if (!pass)
                for (int s = 0; s < streams; s++) {
                    if (r->type != 2 && skip[s]) continue;
                    int e = entry(v, book);
                    if (e < 0) return;
                    for (int i = book->dims - 1; i >= 0; i--, e /= r->classes)
                        if (part + i < parts) classes[s * PARTS + part + i] = (unsigned char)(e % r->classes);
                }
            for (int i = 0; i < book->dims && part < parts; i++, part++)
                for (int s = 0; s < streams; s++) {
                    if (r->type != 2 && skip[s]) continue;
                    int which = r->books[classes[s * PARTS + part]][pass], from = begin + part * r->size;
                    if (which < 0) continue;
                    const Book *b = &v->books[which];
                    int dims = b->dims;
                    if (r->type == 0) {
                        int step = r->size / dims;
                        for (int k = 0; k < step; k++) {
                            int e = entry(v, b);
                            if (e < 0) return;
                            for (int d = 0; d < dims; d++) x[s][from + k + d * step] += b->values[e * dims + d];
                        }
                    } else if (r->type == 1) {
                        for (int k = 0; k + dims <= r->size; k += dims) {
                            int e = entry(v, b);
                            if (e < 0) return;
                            for (int d = 0; d < dims; d++) x[s][from + k + d] += b->values[e * dims + d];
                        }
                    } else {
                        int c = from % count, at = from / count;
                        for (int k = 0; k + dims <= r->size; k += dims) {
                            int e = entry(v, b);
                            if (e < 0) return;
                            const float *val = &b->values[e * dims];
                            for (int d = 0; d < dims; d++) {
                                x[c][at] += val[d];
                                if (++c == count) c = 0, at++;
                            }
                        }
                    }
                }
        }
}

/* The sound of a packet into v->out: how many samples (0: none), -1: it is
   not a sound packet. */
static int packet_sound(Vorbis *v) {
    v->at = 0;
    v->over = 0;
    if (bits(v, 1)) return -1;
    int mode = (int)bits(v, width_of((unsigned)v->mode_count - 1));
    if (v->over || mode >= v->mode_count) return -1;
    int is_long = v->mode_long[mode], n = v->block[is_long], prev = 1, half = n / 2;
    if (is_long) prev = (int)bits(v, 1), bits(v, 1);
    const Mapping *m = &v->mappings[v->mode_mapping[mode]];
    char silent[256], skip[256];
    for (int c = 0; c < v->channels; c++) {
        silent[c] = !floor_read(v, &v->floors[m->floors[m->mux[c]]], v->heights[c]);
        if (v->over) silent[c] = 1;
        memset(v->spectrum[c], 0, sizeof(float) * (size_t)half);
    }
    memcpy(skip, silent, sizeof(skip));
    for (int i = 0; i < m->couplings; i++)
        if (!skip[m->strong[i]] || !skip[m->angle[i]]) skip[m->strong[i]] = skip[m->angle[i]] = 0;
    for (int s = 0; s < m->submaps; s++) {
        float *x[256];
        char left_out[256];
        int count = 0;
        for (int c = 0; c < v->channels; c++)
            if (m->mux[c] == s) x[count] = v->spectrum[c], left_out[count++] = skip[c];
        if (count) residue(v, &v->residues[m->residues[s]], x, left_out, count, half);
    }
    for (int i = m->couplings - 1; i >= 0; i--) {
        float *a = v->spectrum[m->strong[i]], *b = v->spectrum[m->angle[i]];
        for (int k = 0; k < half; k++) {
            float s = a[k], t = b[k];
            if (s > 0) {
                if (t > 0) b[k] = s - t;
                else b[k] = s, a[k] = s + t;
            } else {
                if (t > 0) b[k] = s + t;
                else b[k] = s, a[k] = s - t;
            }
        }
    }
    int left = is_long && !prev ? v->block[0] : n; /* the size of the slope, times 2 */
    int from = n / 4 - left / 4, made = v->before_len ? v->before_len / 4 + n / 4 : 0;
    const float *up = v->window[left == v->block[1]];
    float *out = v->out;
    for (int c = 0; c < v->channels; c++) {
        float *t = v->time;
        if (silent[c]) memset(t, 0, sizeof(float) * (size_t)n);
        else {
            floor_apply(&v->floors[m->floors[m->mux[c]]], v->heights[c], v->spectrum[c], half);
            mdct_inverse(&v->mdct[is_long], v->spectrum[c], 1, t);
        }
        if (made) {
            /* The old block's right half and the new one's left half, with
               their middles before_len / 4 + n / 4 apart. */
            float *old = v->before[c];
            int older = v->before_len / 2, start = older / 2 - left / 4; /* where the new one comes in */
            for (int i = 0; i < made; i++) {
                float s = i < older ? old[i] : 0;
                int k = i - start; /* in the slope */
                if (k >= left / 2) s = t[from + k];
                else if (k >= 0) s = s * up[left / 2 - 1 - k] + t[from + k] * up[k];
                out[i * v->channels + c] = s;
            }
        }
        memcpy(v->before[c], t + half, sizeof(float) * (size_t)half);
    }
    v->before_len = n;
    return made;
}

static void vorbis_free(void *d) {
    Vorbis *v = d;
    for (int i = 0; v->books && i < v->book_count; i++) free(v->books[i].bits), free(v->books[i].codes), free(v->books[i].order), free(v->books[i].values);
    free(v->books), free(v->floors), free(v->residues), free(v->mappings);
    for (int c = 0; c < v->channels; c++) {
        if (v->spectrum) free(v->spectrum[c]);
        if (v->before) free(v->before[c]);
    }
    free(v->spectrum), free(v->before), free(v->time), free(v->out), free(v->classes);
    for (int i = 0; i < 2; i++) free(v->window[i]), mdct_free(&v->mdct[i]);
    ogg_close(&v->ogg);
    free(v);
}

static void *vorbis_open(const unsigned char *data, size_t len, AudioInfo *info, const char **why) {
    Vorbis *v = calloc(1, sizeof(Vorbis));
    *why = "there is not enough memory";
    if (!v) return NULL;
    i64 granule;
    ogg_open(&v->ogg, data, len);
    *why = "this Ogg file is damaged";
    if (!ogg_packet(&v->ogg, &v->p, &v->len, &granule) || v->len < 30 || memcmp(v->p, "\1vorbis", 7)) return vorbis_free(v), NULL;
    v->at = 11 * 8;
    int channels = (int)bits(v, 8);
    v->rate = (int)bits(v, 32);
    bits(v, 32), bits(v, 32), bits(v, 32);
    v->block[0] = 1 << bits(v, 4), v->block[1] = 1 << bits(v, 4);
    if (!channels || v->rate < 1000 || v->rate > 400000 || v->block[0] < 64 || v->block[1] > 8192 || v->block[0] > v->block[1]) return vorbis_free(v), NULL;
    v->channels = channels;
    if (!ogg_packet(&v->ogg, &v->p, &v->len, &granule) || v->len < 7 || memcmp(v->p, "\3vorbis", 7)) return vorbis_free(v), NULL;
    audio_comments(v->p + 7, v->len - 7, info);
    if (!ogg_packet(&v->ogg, &v->p, &v->len, &granule) || v->len < 7 || memcmp(v->p, "\5vorbis", 7) || read_setup(v)) return vorbis_free(v), NULL;
    int bad = !(v->spectrum = calloc((size_t)channels, sizeof(float *))) || !(v->before = calloc((size_t)channels, sizeof(float *)));
    for (int c = 0; c < channels && !bad; c++)
        bad = !(v->spectrum[c] = malloc(sizeof(float) * (size_t)v->block[1])) || !(v->before[c] = malloc(sizeof(float) * (size_t)v->block[1]));
    bad = bad || !(v->time = malloc(sizeof(float) * (size_t)v->block[1])) || !(v->out = malloc(sizeof(float) * (size_t)v->block[1] * (size_t)channels));
    bad = bad || !(v->classes = malloc(PARTS * (size_t)channels));
    for (int i = 0; i < 2 && !bad; i++) {
        int half = v->block[i] / 2;
        bad = mdct_new(&v->mdct[i], v->block[i]) || !(v->window[i] = malloc(sizeof(float) * (size_t)half));
        for (int k = 0; k < half && !bad; k++) {
            double s = sin((k + 0.5) / half * PI / 2);
            v->window[i][k] = (float)sin(PI / 2 * s * s);
        }
    }
    if (bad) return *why = "there is not enough memory", vorbis_free(v), NULL;
    if (level[255] == 0)
        for (int i = 0; i < 256; i++) level[i] = (float)exp(log(1.0649863e-07) * (255 - i) / 255);
    v->total = ogg_end(&v->ogg);
    strcpy(info->kind, "Ogg Vorbis");
    info->rate = v->rate;
    info->channels = channels;
    info->frames = v->total;
    return v;
}

static int vorbis_read(void *d, float *stereo, int frames) {
    Vorbis *v = d;
    while (v->used >= v->ready) {
        i64 granule;
        if (!ogg_packet(&v->ogg, &v->p, &v->len, &granule)) return 0;
        int n = packet_sound(v);
        if (n < 0) continue;
        v->ready = n;
        v->used = 0;
        if (granule >= 0) {
            if (v->position < 0) {
                v->position = granule - n;
                if (v->want > v->position) v->used = (int)(v->want - v->position < n ? v->want - v->position : n);
                v->position += v->used;
                continue;
            }
            /* (The last page says where the sound ends, within the packet.) */
            if (v->ogg.last_page && granule < v->position + n) v->ready = granule > v->position ? (int)(granule - v->position) : 0;
        }
        if (v->position < 0) v->used = v->ready;
        else if (v->want > v->position) {
            v->used = (int)(v->want - v->position < v->ready ? v->want - v->position : v->ready);
            v->position += v->used;
        }
    }
    int n = v->ready - v->used;
    if (n > frames) n = frames;
    const float *p = v->out + v->used * v->channels;
    for (int i = 0; i < n; i++, p += v->channels) {
        float l = p[0], r = v->channels > 1 ? p[v->channels == 3 || v->channels > 4 ? 2 : 1] : l;
        if (v->channels > 2) { /* the middle is second then; those behind follow */
            float middle = v->channels == 4 ? 0 : p[1] * 0.7f;
            int back = v->channels == 4 ? 2 : 3;
            l = (l + middle + (v->channels > back ? p[back] * 0.7f : 0)) * 0.6f;
            r = (r + middle + (v->channels > back + 1 ? p[back + 1] * 0.7f : 0)) * 0.6f;
        }
        stereo[2 * i] = l, stereo[2 * i + 1] = r;
    }
    v->used += n;
    v->position += n;
    return n;
}

static void vorbis_seek(void *d, i64 frame) {
    Vorbis *v = d;
    v->before_len = v->ready = v->used = 0;
    v->want = frame;
    if (frame < v->rate) { /* from the start, over the three headers */
        const unsigned char *p;
        size_t len;
        i64 granule;
        v->ogg.at = 0;
        v->ogg.segments = v->ogg.segment = 0;
        v->ogg.continued = 0;
        v->ogg.joined_len = 0;
        for (int i = 0; i < 3; i++) ogg_packet(&v->ogg, &p, &len, &granule);
        v->position = 0;
        return;
    }
    ogg_seek(&v->ogg, frame);
    v->position = -1; /* (known once a page has ended) */
}

const AudioKind AUDIO_VORBIS = {vorbis_open, vorbis_read, vorbis_seek, vorbis_free};
