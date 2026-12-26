/* webp.c - WebP pictures: lossy (a VP8 key frame, RFC 6386), lossless
   (RFC 9649), with transparency; of a moving one, the first picture. */
#include "image.h"
#include "webp.h"
#include "webp_tables.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#ifndef MAX_PIXELS /* (tools/fuzz has it smaller) */
#define MAX_PIXELS (16 * 1024 * 1024)
#endif

static int fail(char *error, const char *text) {
    size_t n = strlen(text);
    if (n > 95) n = 95;
    memcpy(error, text, n);
    error[n] = 0;
    return -1;
}

static u32 le24(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16; }
static u32 le32(const u8 *p) { return le24(p) | (u32)p[3] << 24; }

/* ================================================================ lossless */

typedef struct {
    const u8 *d;
    size_t len, at;
    u64 bits;
    int have;
    int over; /* read past the end */
} Bits;

static void bits_fill(Bits *b) {
    while (b->have <= 56) {
        if (b->at < b->len) b->bits |= (u64)b->d[b->at] << b->have;
        else if (b->at > b->len + 8) b->over = 1;
        b->at++;
        b->have += 8;
    }
}

static u32 bits_get(Bits *b, int n) { /* n <= 24 */
    if (b->have < n) bits_fill(b);
    u32 v = (u32)(b->bits & ((1ull << n) - 1));
    b->bits >>= n;
    b->have -= n;
    return v;
}

/* A prefix code: a first table by FAST bits, longer codes in tables after it.
   An entry is symbol << 8 | bits; in the first table, one whose bits are
   more than FAST points to its second table: offset << 8 | (128 + its bits). */
#define FAST 8
typedef struct {
    u32 *table;
} Code;

static u32 reverse(u32 v, int n) {
    u32 r = 0;
    for (int i = 0; i < n; i++) r = r << 1 | (v >> i & 1);
    return r;
}

/* Memory for tables: in blocks, freed together. */
typedef struct Block {
    struct Block *next;
    size_t used, size;
    u32 words[];
} Block;

static u32 *block_take(Block **blocks, size_t n) {
    if (!*blocks || (*blocks)->size - (*blocks)->used < n) {
        size_t size = n > 16384 ? n : 16384;
        Block *b = malloc(sizeof(Block) + size * 4);
        if (!b) return NULL;
        b->next = *blocks;
        b->used = 0;
        b->size = size;
        *blocks = b;
    }
    u32 *p = (*blocks)->words + (*blocks)->used;
    (*blocks)->used += n;
    return p;
}

static void blocks_free(Block *b) {
    while (b) {
        Block *next = b->next;
        free(b);
        b = next;
    }
}

static int code_build(Code *c, const u8 *lengths, int n, Block **blocks) {
    int count[16] = {0}, used = 0, last = 0;
    for (int i = 0; i < n; i++) {
        count[lengths[i]]++;
        if (lengths[i]) used++, last = i;
    }
    count[0] = 0;
    if (!used) return -1;
    if (used == 1) { /* takes no bits */
        if (!(c->table = block_take(blocks, 1 << FAST))) return -1;
        for (int i = 0; i < 1 << FAST; i++) c->table[i] = (u32)last << 8;
        return 0;
    }
    u32 next[16], code = 0;
    long long space = 0;
    for (int l = 1; l < 16; l++) {
        code = (code + (u32)count[l - 1]) << 1;
        next[l] = code;
        space += (long long)count[l] << (15 - l);
    }
    if (space != 1 << 15) return -1; /* (a code with holes, or too many) */
    /* how many bits the second tables need */
    u8 more[1 << FAST];
    memset(more, 0, sizeof(more));
    u32 at[16];
    memcpy(at, next, sizeof(at));
    for (int i = 0; i < n; i++) {
        int l = lengths[i];
        if (!l) continue;
        u32 r = reverse(at[l]++, l);
        if (l > FAST && more[r & ((1 << FAST) - 1)] < l - FAST) more[r & ((1 << FAST) - 1)] = (u8)(l - FAST);
    }
    size_t size = 1 << FAST;
    for (int i = 0; i < 1 << FAST; i++)
        if (more[i]) size += (size_t)1 << more[i];
    if (!(c->table = block_take(blocks, size))) return -1;
    size_t offset = 1 << FAST;
    for (int i = 0; i < 1 << FAST; i++)
        if (more[i]) {
            c->table[i] = (u32)offset << 8 | (u32)(128 + more[i]);
            offset += (size_t)1 << more[i];
        }
    for (int i = 0; i < n; i++) {
        int l = lengths[i];
        if (!l) continue;
        u32 r = reverse(next[l]++, l), e = (u32)i << 8 | (u32)l;
        if (l <= FAST) {
            for (u32 k = r; k < 1 << FAST; k += 1u << l) c->table[k] = e;
        } else {
            u32 first = c->table[r & ((1 << FAST) - 1)];
            u32 *second = c->table + (first >> 8);
            for (u32 k = r >> FAST; k < 1u << (first & 127); k += 1u << (l - FAST)) second[k] = e;
        }
    }
    return 0;
}

/* (at least 15 bits must be there: see bits_fill) */
static inline int code_read(const Code *c, Bits *b) {
    u32 e = c->table[b->bits & ((1 << FAST) - 1)];
    if (e & 128) e = c->table[(e >> 8) + (b->bits >> FAST & ((1u << (e & 127)) - 1))];
    b->bits >>= e & 127;
    b->have -= (int)(e & 127);
    return (int)(e >> 8);
}

static int code_lengths(Bits *b, u8 *lengths, int n) {
    static const u8 order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    memset(lengths, 0, (size_t)n);
    if (bits_get(b, 1)) { /* one or two symbols */
        int two = (int)bits_get(b, 1), wide = (int)bits_get(b, 1);
        int s = (int)bits_get(b, wide ? 8 : 1);
        if (s >= n) return -1;
        lengths[s] = 1;
        if (two) {
            s = (int)bits_get(b, 8);
            if (s >= n) return -1;
            lengths[s] = 1;
        }
        return 0;
    }
    u8 small[19] = {0};
    int count = 4 + (int)bits_get(b, 4);
    for (int i = 0; i < count; i++) small[order[i]] = (u8)bits_get(b, 3);
    int most = n;
    if (bits_get(b, 1)) {
        int width = 2 + 2 * (int)bits_get(b, 3);
        most = 2 + (int)bits_get(b, width);
        if (most > n) return -1;
    }
    Block *blocks = NULL;
    Code c;
    if (code_build(&c, small, 19, &blocks) != 0) {
        blocks_free(blocks);
        return -1;
    }
    int before = 8, ok = 1;
    for (int i = 0; i < n && most-- > 0 && ok;) {
        if (b->have < 32) bits_fill(b);
        int s = code_read(&c, b);
        if (s < 16) {
            lengths[i++] = (u8)s;
            if (s) before = s;
        } else {
            int run = s == 16 ? 3 + (int)bits_get(b, 2) : s == 17 ? 3 + (int)bits_get(b, 3) : 11 + (int)bits_get(b, 7);
            if (i + run > n) ok = 0;
            else
                while (run--) lengths[i++] = (u8)(s == 16 ? before : 0);
        }
        if (b->over) ok = 0;
    }
    blocks_free(blocks);
    return ok ? 0 : -1;
}

typedef struct {
    Code code[5]; /* green (and lengths, and the cache), red, blue, alpha, distances */
} Group;

static int copy_value(int symbol, Bits *b) {
    if (symbol < 4) return symbol + 1;
    int extra = (symbol - 2) >> 1;
    return ((2 + (symbol & 1)) << extra) + (int)bits_get(b, extra) + 1;
}

/* The coded pixels of a w x h picture (top: the main one, which may use
   several groups of codes). Its memory is the caller's. NULL: broken. */
static u32 *coded_pixels(Bits *b, int w, int h, int top) {
    int cache_bits = 0;
    if (bits_get(b, 1)) {
        cache_bits = (int)bits_get(b, 4);
        if (cache_bits < 1 || cache_bits > 11) return NULL;
    }
    u32 *which = NULL;
    int which_bits = 0, which_w = 0, groups = 1;
    if (top && bits_get(b, 1)) {
        which_bits = 2 + (int)bits_get(b, 3);
        which_w = (w + (1 << which_bits) - 1) >> which_bits;
        int which_h = (h + (1 << which_bits) - 1) >> which_bits;
        which = coded_pixels(b, which_w, which_h, 0);
        if (!which) return NULL;
        for (int i = 0; i < which_w * which_h; i++) {
            which[i] = which[i] >> 8 & 0xFFFF;
            if ((int)which[i] >= groups) groups = (int)which[i] + 1;
        }
    }
    Block *blocks = NULL;
    int greens = 256 + 24 + (cache_bits ? 1 << cache_bits : 0);
    u32 *out = NULL, *cache = NULL;
    u8 *lengths = malloc((size_t)greens);
    Group *group = calloc((size_t)groups, sizeof(Group));
    if (cache_bits) cache = calloc((size_t)1 << cache_bits, 4);
    if (!lengths || !group || (cache_bits && !cache)) goto done;
    for (int g = 0; g < groups; g++)
        for (int k = 0; k < 5; k++) {
            int n = k == 0 ? greens : k == 4 ? 40 : 256;
            if (b->over || code_lengths(b, lengths, n) != 0 || code_build(&group[g].code[k], lengths, n, &blocks) != 0) goto done;
        }
    size_t total = (size_t)w * (size_t)h, at = 0, cached = 0;
    if (!(out = malloc(total * 4))) goto done;
    int x = 0, y = 0, shift = 32 - cache_bits;
    const Group *now = group;
    int mask = which ? (1 << which_bits) - 1 : 0;
    while (at < total) {
        if (which && !(x & mask)) now = group + which[(y >> which_bits) * which_w + (x >> which_bits)];
        if (b->have < 32) bits_fill(b);
        if (b->over) goto broken;
        int s = code_read(&now->code[0], b);
        if (s < 256) {
            int r = code_read(&now->code[1], b);
            if (b->have < 32) bits_fill(b);
            int bl = code_read(&now->code[2], b), a = code_read(&now->code[3], b);
            out[at++] = (u32)a << 24 | (u32)r << 16 | (u32)s << 8 | (u32)bl;
            if (++x == w) x = 0, y++;
        } else if (s < 256 + 24) {
            int length = copy_value(s - 256, b);
            if (b->have < 32) bits_fill(b);
            int far = copy_value(code_read(&now->code[4], b), b);
            if (far > 120) far -= 120;
            else {
                int place = NEAR_PLACES[far - 1];
                far = (place >> 4) * w + 8 - (place & 15);
                if (far < 1) far = 1;
            }
            if ((size_t)far > at || (size_t)length > total - at) goto broken;
            for (int i = 0; i < length; i++, at++) out[at] = out[at - (size_t)far];
            x += length;
            while (x >= w) x -= w, y++;
            if (which && at < total) now = group + which[(y >> which_bits) * which_w + (x >> which_bits)];
        } else {
            if (!cache_bits) goto broken;
            while (cached < at) cache[(0x1E35A7BDu * out[cached]) >> shift] = out[cached], cached++;
            out[at++] = cache[s - 256 - 24];
            if (++x == w) x = 0, y++;
        }
    }
    goto done;
broken:
    free(out);
    out = NULL;
done:
    blocks_free(blocks);
    free(group);
    free(lengths);
    free(cache);
    free(which);
    return out;
}

static u32 add_pixels(u32 a, u32 b) {
    return (((a & 0xFF00FF00u) + (b & 0xFF00FF00u)) & 0xFF00FF00u) | (((a & 0xFF00FFu) + (b & 0xFF00FFu)) & 0xFF00FFu);
}
static u32 average(u32 a, u32 b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }
static int limit8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static int gap(int a, int b) { return a > b ? a - b : b - a; }

static u32 predict(int mode, u32 left, const u32 *up) { /* up[-1], up[0], up[1]: the row above */
    u32 t = up[0], tl = up[-1], tr = up[1], out = 0;
    switch (mode) {
    case 1: return left;
    case 2: return t;
    case 3: return tr;
    case 4: return tl;
    case 5: return average(average(left, tr), t);
    case 6: return average(left, tl);
    case 7: return average(left, t);
    case 8: return average(tl, t);
    case 9: return average(t, tr);
    case 10: return average(average(left, tl), average(t, tr));
    case 11: {
        int to_left = 0, to_top = 0;
        for (int s = 0; s < 32; s += 8) {
            int l = left >> s & 255, u = t >> s & 255, c = tl >> s & 255;
            to_left += gap(u, c); /* (left + top - corner is this far from left) */
            to_top += gap(l, c);
        }
        return to_left < to_top ? left : t;
    }
    case 12:
        for (int s = 0; s < 32; s += 8) out |= (u32)limit8((int)(left >> s & 255) + (int)(t >> s & 255) - (int)(tl >> s & 255)) << s;
        return out;
    case 13: {
        u32 m = average(left, t);
        for (int s = 0; s < 32; s += 8) {
            int a = m >> s & 255, c = tl >> s & 255;
            out |= (u32)limit8(a + (a - c) / 2) << s;
        }
        return out;
    }
    default: return 0xFF000000u;
    }
}

typedef struct {
    int kind, bits, w; /* w: the width of the picture this makes */
    u32 *data;
} Change;

/* A lossless picture's pixels, w x h (0xAARRGGBB); NULL: broken. */
static u32 *lossless_pixels(Bits *b, int w, int h) {
    Change change[4];
    int n = 0, seen = 0, coded_w = w;
    u32 *px = NULL;
    while (bits_get(b, 1)) {
        int kind = (int)bits_get(b, 2);
        if (seen >> kind & 1) goto done;
        seen |= 1 << kind;
        Change *c = &change[n];
        *c = (Change){kind, 0, coded_w, NULL};
        if (kind <= 1) {
            c->bits = 2 + (int)bits_get(b, 3);
            int bw = (coded_w + (1 << c->bits) - 1) >> c->bits, bh = (h + (1 << c->bits) - 1) >> c->bits;
            if (!(c->data = coded_pixels(b, bw, bh, 0))) goto done;
        } else if (kind == 3) {
            int colors = 1 + (int)bits_get(b, 8);
            u32 *some = coded_pixels(b, colors, 1, 0);
            if (!some) goto done;
            c->data = calloc(256, 4);
            if (c->data)
                for (int i = 0; i < colors; i++) c->data[i] = i ? add_pixels(some[i], c->data[i - 1]) : some[0];
            free(some);
            if (!c->data) goto done;
            c->bits = colors <= 2 ? 3 : colors <= 4 ? 2 : colors <= 16 ? 1 : 0;
            coded_w = (coded_w + (1 << c->bits) - 1) >> c->bits;
        }
        n++;
    }
    px = coded_pixels(b, coded_w, h, 1);
    if (!px) goto done;
    for (int k = n - 1; k >= 0; k--) {
        Change *c = &change[k];
        int cw = c->w, bw = (cw + (1 << c->bits) - 1) >> c->bits;
        if (c->kind == 0) {
            px[0] = add_pixels(px[0], 0xFF000000u);
            for (int x = 1; x < cw; x++) px[x] = add_pixels(px[x], px[x - 1]);
            for (int y = 1; y < h; y++) {
                u32 *row = px + (size_t)y * (size_t)cw;
                const u32 *modes = c->data + (size_t)(y >> c->bits) * (size_t)bw;
                row[0] = add_pixels(row[0], row[-cw]);
                for (int x = 1; x < cw; x++) row[x] = add_pixels(row[x], predict(modes[x >> c->bits] >> 8 & 15, row[x - 1], row + x - cw));
            }
        } else if (c->kind == 1) {
            for (int y = 0; y < h; y++) {
                u32 *row = px + (size_t)y * (size_t)cw;
                const u32 *by = c->data + (size_t)(y >> c->bits) * (size_t)bw;
                for (int x = 0; x < cw; x++) {
                    u32 p = row[x], m = by[x >> c->bits];
                    int g = (signed char)(p >> 8), r = p >> 16 & 255, bl = p & 255;
                    r = (r + ((g * (signed char)m) >> 5)) & 255;
                    bl += (g * (signed char)(m >> 8)) >> 5;
                    bl += ((signed char)r * (signed char)(m >> 16)) >> 5;
                    row[x] = (p & 0xFF00FF00u) | (u32)r << 16 | (u32)(bl & 255);
                }
            }
        } else if (c->kind == 2) {
            for (size_t i = 0, all = (size_t)cw * (size_t)h; i < all; i++) {
                u32 p = px[i], g = p >> 8 & 255;
                px[i] = (p & 0xFF00FF00u) | (((p & 0xFF00FFu) + (g << 16 | g)) & 0xFF00FFu);
            }
        } else {
            u32 *wide = malloc((size_t)cw * (size_t)h * 4);
            if (!wide) {
                free(px);
                px = NULL;
                goto done;
            }
            int each = 8 >> c->bits, mask = (1 << c->bits) - 1;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < cw; x++) {
                    u32 p = px[(size_t)y * (size_t)bw + (size_t)(x >> c->bits)] >> 8 & 255;
                    wide[(size_t)y * (size_t)cw + (size_t)x] = c->data[c->bits ? p >> ((x & mask) * each) & ((1u << each) - 1) : p];
                }
            free(px);
            px = wide;
        }
    }
done:
    for (int k = 0; k < n; k++) free(change[k].data);
    return px;
}

/* ================================================================ lossy */

/* The arithmetic ("boolean") decoder of RFC 6386, section 7. */
typedef struct {
    const u8 *d, *end;
    u64 value;
    int bits; /* how many of value's bits are ready below the top 8 */
    u32 range;
} Bool;

static void bool_start(Bool *b, const u8 *d, size_t len) {
    b->d = d;
    b->end = d + len;
    b->value = 0;
    b->bits = -8;
    b->range = 255;
}

static void bool_fill(Bool *b) {
    while (b->bits < 0 || b->bits <= 40) {
        b->value = b->value << 8 | (b->d < b->end ? *b->d++ : 0);
        b->bits += 8;
    }
}

static inline int bool_get(Bool *b, int p) {
    if (b->bits < 0) bool_fill(b);
    u32 split = 1 + (((b->range - 1) * (u32)p) >> 8);
    u64 big = (u64)split << b->bits;
    int bit = b->value >= big;
    if (bit) {
        b->value -= big;
        b->range -= split;
    } else {
        b->range = split;
    }
    if (b->range < 128) {
        int shift = __builtin_clz(b->range) - 24;
        b->range <<= shift;
        b->bits -= shift;
    }
    return bit;
}

static int bool_bits(Bool *b, int n) {
    int v = 0;
    while (n--) v = v << 1 | bool_get(b, 128);
    return v;
}
static int bool_signed(Bool *b, int n) { /* a flag, the number, its sign */
    if (!bool_get(b, 128)) return 0;
    int v = bool_bits(b, n);
    return bool_get(b, 128) ? -v : v;
}

enum { P_DC, P_TM, P_VE, P_HE, P_LD, P_RD, P_VR, P_VL, P_HD, P_HU };

typedef struct {
    int dc[3], ac[3]; /* of the Y, Y2 and colour blocks */
} Quant;

typedef struct {
    u8 level, inner, many, hev; /* the loop filter for a macroblock (level 0: none) */
} Edge;

typedef struct {
    Bool head;
    int mw, mh; /* its size in macroblocks */
    u8 *y, *u, *v; /* planes with a border: one column left, one row above, and room to the right */
    int ys, cs;
    u8 probs[4][8][3][11];
    Quant quant[4];
    short coeffs[400];
} Vp8;

static const u8 ZIGZAG[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const u8 BAND[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};

/* One block's coefficients; returns where they end (0: none). */
static int block_read(Bool *b, u8 probs[8][3][11], int context, const int q[2], int first, short *out) {
    static const u8 cat3[] = {173, 148, 140, 0}, cat4[] = {176, 155, 140, 135, 0}, cat5[] = {180, 157, 141, 134, 130, 0},
                    cat6[] = {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0};
    static const u8 *const cats[] = {cat3, cat4, cat5, cat6};
    int n = first;
    const u8 *p = probs[BAND[n]][context];
    if (!bool_get(b, p[0])) return 0;
    for (;;) {
        while (!bool_get(b, p[1])) {
            if (++n == 16) return 16;
            p = probs[BAND[n]][0];
        }
        int v, next;
        if (!bool_get(b, p[2])) {
            v = 1;
            next = 1;
        } else {
            next = 2;
            if (!bool_get(b, p[3])) v = !bool_get(b, p[4]) ? 2 : 3 + bool_get(b, p[5]);
            else if (!bool_get(b, p[6])) {
                if (!bool_get(b, p[7])) v = 5 + bool_get(b, 159);
                else {
                    v = 7 + 2 * bool_get(b, 165);
                    v += bool_get(b, 145);
                }
            } else {
                int high = bool_get(b, p[8]), cat = 2 * high + bool_get(b, p[9 + high]);
                v = 0;
                for (const u8 *t = cats[cat]; *t; t++) v = 2 * v + bool_get(b, *t);
                v += 3 + (8 << cat);
            }
        }
        if (bool_get(b, 128)) v = -v;
        out[ZIGZAG[n]] = (short)(v * q[n > 0]);
        if (++n == 16) return 16;
        p = probs[BAND[n]][next];
        if (!bool_get(b, p[0])) return n;
    }
}

static inline u8 clip(int v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void inverse_dct(const short *in, u8 *d, int s) {
#define M1(a) (((int)((u32)(a) * 20091u) >> 16) + (a)) /* (unsigned: a broken file may have numbers too big for this) */
#define M2(a) ((int)((u32)(a) * 35468u) >> 16)
    int t[16];
    for (int i = 0; i < 4; i++) { /* down the columns */
        int a = in[i] + in[8 + i], b = in[i] - in[8 + i];
        int c = M2(in[4 + i]) - M1(in[12 + i]), e = M1(in[4 + i]) + M2(in[12 + i]);
        t[i] = a + e;
        t[4 + i] = b + c;
        t[8 + i] = b - c;
        t[12 + i] = a - e;
    }
    for (int i = 0; i < 4; i++, d += s) {
        const int *r = t + 4 * i;
        int a = r[0] + 4 + r[2], b = r[0] + 4 - r[2];
        int c = M2(r[1]) - M1(r[3]), e = M1(r[1]) + M2(r[3]);
        d[0] = clip(d[0] + ((a + e) >> 3));
        d[1] = clip(d[1] + ((b + c) >> 3));
        d[2] = clip(d[2] + ((b - c) >> 3));
        d[3] = clip(d[3] + ((a - e) >> 3));
    }
}

static void inverse_wht(const short *in, short *out) { /* the 16 blocks' first coefficients */
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a = in[i] + in[12 + i], b = in[4 + i] + in[8 + i], c = in[4 + i] - in[8 + i], d = in[i] - in[12 + i];
        t[i] = a + b;
        t[8 + i] = a - b;
        t[4 + i] = d + c;
        t[12 + i] = d - c;
    }
    for (int i = 0; i < 4; i++) {
        const int *r = t + 4 * i;
        int dc = r[0] + 3, a = dc + r[3], b = r[1] + r[2], c = r[1] - r[2], d = dc - r[3];
        out[i * 64] = (short)((a + b) >> 3);
        out[i * 64 + 16] = (short)((d + c) >> 3);
        out[i * 64 + 32] = (short)((a - b) >> 3);
        out[i * 64 + 48] = (short)((d - c) >> 3);
    }
}

/* Guess a whole n x n block from the pixels above and left of it. */
static void guess_block(u8 *d, int s, int n, int mode, int has_left, int has_top) {
    if (mode == P_VE) {
        for (int y = 0; y < n; y++) memcpy(d + y * s, d - s, (size_t)n);
    } else if (mode == P_HE) {
        for (int y = 0; y < n; y++) memset(d + y * s, d[y * s - 1], (size_t)n);
    } else if (mode == P_TM) {
        for (int y = 0; y < n; y++) {
            int from = d[y * s - 1] - d[-s - 1];
            for (int x = 0; x < n; x++) d[y * s + x] = clip(from + d[x - s]);
        }
    } else {
        int sum = 0, shift = n == 16 ? 3 : 2, dc = 128;
        if (has_top)
            for (int x = 0; x < n; x++) sum += d[x - s];
        if (has_left)
            for (int y = 0; y < n; y++) sum += d[y * s - 1];
        if (has_top && has_left) dc = (sum + n) >> (shift + 2);
        else if (has_top || has_left) dc = (sum + n / 2) >> (shift + 1);
        for (int y = 0; y < n; y++) memset(d + y * s, dc, (size_t)n);
    }
}

/* Guess a 4 x 4 block; tr: the four pixels above, to its right. */
static void guess_small(u8 *d, int s, int mode, const u8 *tr) {
    int X = d[-s - 1], A = d[-s], B = d[1 - s], C = d[2 - s], D = d[3 - s], E = tr[0], F = tr[1], G = tr[2], H = tr[3];
    int I = d[-1], J = d[s - 1], K = d[2 * s - 1], L = d[3 * s - 1];
#define AV3(a, b, c) (u8)(((a) + 2 * (b) + (c) + 2) >> 2)
#define AV2(a, b) (u8)(((a) + (b) + 1) >> 1)
#define AT(x, y) d[(x) + (y) * s]
    switch (mode) {
    case P_DC: {
        int dc = (A + B + C + D + I + J + K + L + 4) >> 3;
        for (int y = 0; y < 4; y++) memset(d + y * s, dc, 4);
        break;
    }
    case P_TM:
        for (int y = 0; y < 4; y++) {
            int from = d[y * s - 1] - X;
            for (int x = 0; x < 4; x++) AT(x, y) = clip(from + d[x - s]);
        }
        break;
    case P_VE: {
        u8 r[4] = {AV3(X, A, B), AV3(A, B, C), AV3(B, C, D), AV3(C, D, E)};
        for (int y = 0; y < 4; y++) memcpy(d + y * s, r, 4);
        break;
    }
    case P_HE:
        memset(d, AV3(X, I, J), 4);
        memset(d + s, AV3(I, J, K), 4);
        memset(d + 2 * s, AV3(J, K, L), 4);
        memset(d + 3 * s, AV3(K, L, L), 4);
        break;
    case P_LD:
        AT(0, 0) = AV3(A, B, C);
        AT(1, 0) = AT(0, 1) = AV3(B, C, D);
        AT(2, 0) = AT(1, 1) = AT(0, 2) = AV3(C, D, E);
        AT(3, 0) = AT(2, 1) = AT(1, 2) = AT(0, 3) = AV3(D, E, F);
        AT(3, 1) = AT(2, 2) = AT(1, 3) = AV3(E, F, G);
        AT(3, 2) = AT(2, 3) = AV3(F, G, H);
        AT(3, 3) = AV3(G, H, H);
        break;
    case P_RD:
        AT(0, 3) = AV3(J, K, L);
        AT(1, 3) = AT(0, 2) = AV3(I, J, K);
        AT(2, 3) = AT(1, 2) = AT(0, 1) = AV3(X, I, J);
        AT(3, 3) = AT(2, 2) = AT(1, 1) = AT(0, 0) = AV3(A, X, I);
        AT(3, 2) = AT(2, 1) = AT(1, 0) = AV3(B, A, X);
        AT(3, 1) = AT(2, 0) = AV3(C, B, A);
        AT(3, 0) = AV3(D, C, B);
        break;
    case P_VR:
        AT(0, 0) = AT(1, 2) = AV2(X, A);
        AT(1, 0) = AT(2, 2) = AV2(A, B);
        AT(2, 0) = AT(3, 2) = AV2(B, C);
        AT(3, 0) = AV2(C, D);
        AT(0, 3) = AV3(K, J, I);
        AT(0, 2) = AV3(J, I, X);
        AT(0, 1) = AT(1, 3) = AV3(I, X, A);
        AT(1, 1) = AT(2, 3) = AV3(X, A, B);
        AT(2, 1) = AT(3, 3) = AV3(A, B, C);
        AT(3, 1) = AV3(B, C, D);
        break;
    case P_VL:
        AT(0, 0) = AV2(A, B);
        AT(1, 0) = AT(0, 2) = AV2(B, C);
        AT(2, 0) = AT(1, 2) = AV2(C, D);
        AT(3, 0) = AT(2, 2) = AV2(D, E);
        AT(0, 1) = AV3(A, B, C);
        AT(1, 1) = AT(0, 3) = AV3(B, C, D);
        AT(2, 1) = AT(1, 3) = AV3(C, D, E);
        AT(3, 1) = AT(2, 3) = AV3(D, E, F);
        AT(3, 2) = AV3(E, F, G);
        AT(3, 3) = AV3(F, G, H);
        break;
    case P_HD:
        AT(0, 0) = AT(2, 1) = AV2(I, X);
        AT(0, 1) = AT(2, 2) = AV2(J, I);
        AT(0, 2) = AT(2, 3) = AV2(K, J);
        AT(0, 3) = AV2(L, K);
        AT(3, 0) = AV3(A, B, C);
        AT(2, 0) = AV3(X, A, B);
        AT(1, 0) = AT(3, 1) = AV3(I, X, A);
        AT(1, 1) = AT(3, 2) = AV3(J, I, X);
        AT(1, 2) = AT(3, 3) = AV3(K, J, I);
        AT(1, 3) = AV3(L, K, J);
        break;
    default: /* P_HU */
        AT(0, 0) = AV2(I, J);
        AT(2, 0) = AT(0, 1) = AV2(J, K);
        AT(2, 1) = AT(0, 2) = AV2(K, L);
        AT(1, 0) = AV3(I, J, K);
        AT(3, 0) = AT(1, 1) = AV3(J, K, L);
        AT(3, 1) = AT(1, 2) = AV3(K, L, L);
        AT(3, 2) = AT(2, 2) = AT(0, 3) = AT(1, 3) = AT(2, 3) = AT(3, 3) = (u8)L;
        break;
    }
}

/* ---- the loop filter: the edges between blocks made smooth */

static inline int near_zero(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static inline int step(int a, int b) { return a > b ? a - b : b - a; }

static inline void smooth2(u8 *p, int s) { /* changes 1 pixel on either side */
    int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s];
    int a = near_zero(3 * (q0 - p0) + near_zero(p1 - q1));
    p[-s] = clip(p0 + (near_zero(a + 3) >> 3));
    p[0] = clip(q0 - (near_zero(a + 4) >> 3));
}

static void edge_simple(u8 *p, int along, int across, int n, int limit) {
    for (int i = 0; i < n; i++, p += along)
        if (4 * step(p[-across], p[0]) + step(p[-2 * across], p[across]) <= 2 * limit + 1) smooth2(p, across);
}

static void edge_normal(u8 *p, int along, int s, int n, int limit, int inner, int hev, int outer) {
    for (int i = 0; i < n; i++, p += along) {
        int p3 = p[-4 * s], p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], q2 = p[2 * s], q3 = p[3 * s];
        if (4 * step(p0, q0) + step(p1, q1) > 2 * limit + 1) continue;
        if (step(p3, p2) > inner || step(p2, p1) > inner || step(p1, p0) > inner || step(q3, q2) > inner || step(q2, q1) > inner || step(q1, q0) > inner) continue;
        if (step(p1, p0) > hev || step(q1, q0) > hev) {
            smooth2(p, s);
        } else if (outer) { /* between macroblocks: 3 pixels on either side */
            int a = near_zero(3 * (q0 - p0) + near_zero(p1 - q1));
            int a1 = (27 * a + 63) >> 7, a2 = (18 * a + 63) >> 7, a3 = (9 * a + 63) >> 7;
            p[-3 * s] = clip(p2 + a3);
            p[-2 * s] = clip(p1 + a2);
            p[-s] = clip(p0 + a1);
            p[0] = clip(q0 - a1);
            p[s] = clip(q1 - a2);
            p[2 * s] = clip(q2 - a3);
        } else { /* inside: 2 */
            int a = 3 * (q0 - p0);
            int a1 = near_zero(a + 4) >> 3, a2 = near_zero(a + 3) >> 3, a3 = (a1 + 1) >> 1;
            p[-2 * s] = clip(p1 + a3);
            p[-s] = clip(p0 + a2);
            p[0] = clip(q0 - a1);
            p[s] = clip(q1 - a3);
        }
    }
}

static void filter_picture(Vp8 *v, const Edge *edges, int simple) {
    for (int my = 0; my < v->mh; my++)
        for (int mx = 0; mx < v->mw; mx++) {
            const Edge *e = &edges[my * v->mw + mx];
            if (!e->level) continue;
            int ys = v->ys, cs = v->cs, inner = e->inner, limit = 2 * e->level + inner, hev = e->hev;
            u8 *y = v->y + my * 16 * ys + mx * 16, *c[2] = {v->u + my * 8 * cs + mx * 8, v->v + my * 8 * cs + mx * 8};
            if (simple) {
                if (mx) edge_simple(y, ys, 1, 16, limit + 4);
                if (e->many)
                    for (int k = 4; k < 16; k += 4) edge_simple(y + k, ys, 1, 16, limit);
                if (my) edge_simple(y, 1, ys, 16, limit + 4);
                if (e->many)
                    for (int k = 4; k < 16; k += 4) edge_simple(y + k * ys, 1, ys, 16, limit);
                continue;
            }
            if (mx) {
                edge_normal(y, ys, 1, 16, limit + 4, inner, hev, 1);
                for (int k = 0; k < 2; k++) edge_normal(c[k], cs, 1, 8, limit + 4, inner, hev, 1);
            }
            if (e->many) {
                for (int k = 4; k < 16; k += 4) edge_normal(y + k, ys, 1, 16, limit, inner, hev, 0);
                for (int k = 0; k < 2; k++) edge_normal(c[k] + 4, cs, 1, 8, limit, inner, hev, 0);
            }
            if (my) {
                edge_normal(y, 1, ys, 16, limit + 4, inner, hev, 1);
                for (int k = 0; k < 2; k++) edge_normal(c[k], 1, cs, 8, limit + 4, inner, hev, 1);
            }
            if (e->many) {
                for (int k = 4; k < 16; k += 4) edge_normal(y + k * ys, 1, ys, 16, limit, inner, hev, 0);
                for (int k = 0; k < 2; k++) edge_normal(c[k] + 4 * cs, 1, cs, 8, limit, inner, hev, 0);
            }
        }
}

/* ---- colours */

static inline u32 to_rgb(int y, int u, int v) {
    int l = (y * 19077) >> 8;
    int r = l + ((v * 26149) >> 8) - 14234, g = l - ((u * 6419) >> 8) - ((v * 13320) >> 8) + 8708, b = l + ((u * 33050) >> 8) - 17685;
    return 0xFF000000u | (u32)clip(r >> 6) << 16 | (u32)clip(g >> 6) << 8 | clip(b >> 6);
}

/* One row of pixels, its colours between the nearer colour row and the
   farther one (each colour sample covers 2 x 2 pixels). */
static void colour_row(const u8 *y, const u8 *nu, const u8 *nv, const u8 *fu, const u8 *fv, u32 *out, int w) {
    out[0] = to_rgb(y[0], (3 * nu[0] + fu[0] + 2) >> 2, (3 * nv[0] + fv[0] + 2) >> 2);
    int pairs = (w - 1) >> 1;
    for (int x = 1; x <= pairs; x++) {
        int uv[2][2];
        for (int k = 0; k < 2; k++) {
            const u8 *n = k ? nv : nu, *f = k ? fv : fu;
            int tl = n[x - 1], t = n[x], l = f[x - 1], c = f[x], sum = tl + t + l + c + 8;
            int d12 = (sum + 2 * (t + l)) >> 3, d03 = (sum + 2 * (tl + c)) >> 3;
            uv[k][0] = (d12 + tl) >> 1;
            uv[k][1] = (d03 + t) >> 1;
        }
        out[2 * x - 1] = to_rgb(y[2 * x - 1], uv[0][0], uv[1][0]);
        out[2 * x] = to_rgb(y[2 * x], uv[0][1], uv[1][1]);
    }
    if (!(w & 1)) {
        int x = w / 2 - 1;
        out[w - 1] = to_rgb(y[w - 1], (3 * nu[x] + fu[x] + 2) >> 2, (3 * nv[x] + fv[x] + 2) >> 2);
    }
}

static int bound(int v, int most) { return v < 0 ? 0 : v > most ? most : v; }

static int lossy_decode(const u8 *d, size_t len, int want_w, int want_h, u32 *px, char *error) {
    if (len < 10 || (d[0] & 1) || d[3] != 0x9D || d[4] != 1 || d[5] != 0x2A) return fail(error, "the WebP picture is broken");
    size_t head = le24(d) >> 5;
    int w = (d[6] | d[7] << 8) & 0x3FFF, h = (d[8] | d[9] << 8) & 0x3FFF;
    if (w != want_w || h != want_h) return fail(error, "the WebP picture's sizes do not agree");
    d += 10;
    len -= 10;
    if (head > len) return fail(error, "the WebP file is cut short");

    Vp8 *v = calloc(1, sizeof(Vp8));
    if (!v) return fail(error, "not enough memory for the picture");
    int result = fail(error, "not enough memory for the picture");
    v->mw = (w + 15) >> 4;
    v->mh = (h + 15) >> 4;
    v->ys = v->mw * 16 + 32;
    v->cs = v->mw * 8 + 32;
    size_t ysize = (size_t)v->ys * (size_t)(v->mh * 16 + 1), csize = (size_t)v->cs * (size_t)(v->mh * 8 + 1);
    u8 *planes = malloc(ysize + 2 * csize);
    Edge *edges = calloc((size_t)v->mw * (size_t)v->mh, sizeof(Edge));
    /* what is above: 4 Y modes, and which blocks had something (4 Y, 2 U, 2 V, 1 Y2) */
    u8 *above = calloc((size_t)v->mw, 4 + 9);
    if (!planes || !edges || !above) goto done;
    /* the borders: 127 above (with the corner of the first row), 129 to the left */
    v->y = planes + v->ys + 16;
    v->u = planes + ysize + v->cs + 16;
    v->v = v->u + csize;
    memset(planes, 127, (size_t)v->ys);
    memset(planes + ysize, 127, (size_t)v->cs);
    memset(planes + ysize + csize, 127, (size_t)v->cs);
    for (int y = 0; y < v->mh * 16; y++) v->y[y * v->ys - 1] = 129;
    for (int y = 0; y < v->mh * 8; y++) v->u[y * v->cs - 1] = v->v[y * v->cs - 1] = 129;

    /* the header (section 9) */
    Bool *b = &v->head;
    bool_start(b, d, head);
    bool_bits(b, 2); /* colour space, clamping */
    int segments = bool_bits(b, 1), segment_map = 0, absolute = 0, seg_q[4] = {0}, seg_level[4] = {0};
    u8 seg_probs[3] = {255, 255, 255};
    if (segments) {
        segment_map = bool_bits(b, 1);
        if (bool_bits(b, 1)) {
            absolute = bool_bits(b, 1);
            for (int i = 0; i < 4; i++) seg_q[i] = bool_signed(b, 7);
            for (int i = 0; i < 4; i++) seg_level[i] = bool_signed(b, 6);
        }
        if (segment_map)
            for (int i = 0; i < 3; i++) seg_probs[i] = bool_bits(b, 1) ? (u8)bool_bits(b, 8) : 255;
    }
    int simple = bool_bits(b, 1), level = bool_bits(b, 6), sharp = bool_bits(b, 3), deltas = bool_bits(b, 1), ref_delta[4] = {0}, mode_delta[4] = {0};
    if (deltas && bool_bits(b, 1)) {
        for (int i = 0; i < 4; i++)
            if (bool_bits(b, 1)) ref_delta[i] = bool_bits(b, 6) * (bool_bits(b, 1) ? -1 : 1);
        for (int i = 0; i < 4; i++)
            if (bool_bits(b, 1)) mode_delta[i] = bool_bits(b, 6) * (bool_bits(b, 1) ? -1 : 1);
    }
    int parts = 1 << bool_bits(b, 2);
    Bool part[8];
    const u8 *sizes = d + head, *end = d + len;
    if ((size_t)(end - sizes) < 3 * (size_t)(parts - 1)) {
        fail(error, "the WebP file is cut short");
        goto done;
    }
    const u8 *data = sizes + 3 * (parts - 1);
    for (int i = 0; i < parts; i++) {
        size_t left = (size_t)(end - data), size = i < parts - 1 ? le24(sizes + 3 * i) : left;
        if (size > left) size = left;
        bool_start(&part[i], data, size);
        data += size;
    }
    int q = bool_bits(b, 7), dq[5];
    for (int i = 0; i < 5; i++) dq[i] = bool_signed(b, 4); /* Y dc, Y2 dc, Y2 ac, colour dc, colour ac */
    for (int i = 0; i < 4; i++) {
        int at = segments ? seg_q[i] + (absolute ? 0 : q) : q;
        Quant *t = &v->quant[i];
        t->dc[0] = VP8_DC_QUANT[bound(at + dq[0], 127)];
        t->ac[0] = VP8_AC_QUANT[bound(at, 127)];
        t->dc[1] = VP8_DC_QUANT[bound(at + dq[1], 127)] * 2;
        t->ac[1] = VP8_AC_QUANT[bound(at + dq[2], 127)] * 155 / 100;
        if (t->ac[1] < 8) t->ac[1] = 8;
        t->dc[2] = VP8_DC_QUANT[bound(at + dq[3], 117)];
        t->ac[2] = VP8_AC_QUANT[bound(at + dq[4], 127)];
    }
    bool_bits(b, 1); /* (keep the probabilities: there is only one frame) */
    u8 *probs = &v->probs[0][0][0][0];
    for (int i = 0; i < 1056; i++) probs[i] = bool_get(b, VP8_COEFF_UPDATE[i]) ? (u8)bool_bits(b, 8) : VP8_COEFF_DEFAULT[i];
    int skipping = bool_bits(b, 1), skip_prob = skipping ? bool_bits(b, 8) : 0;

    for (int my = 0; my < v->mh; my++) {
        Bool *t = &part[my & (parts - 1)];
        u8 left_modes[4] = {0}, left_some[9] = {0};
        for (int mx = 0; mx < v->mw; mx++) {
            u8 *top_modes = above + mx * 13, *top_some = top_modes + 4;
            int seg = 0;
            if (segment_map) seg = !bool_get(b, seg_probs[0]) ? bool_get(b, seg_probs[1]) : 2 + bool_get(b, seg_probs[2]);
            int skip = skipping ? bool_get(b, skip_prob) : 0;
            /* the modes (section 11) */
            u8 small[16];
            int whole = -1, colour;
            if (bool_get(b, 145)) {
                whole = bool_get(b, 156) ? (bool_get(b, 128) ? P_TM : P_HE) : (bool_get(b, 163) ? P_VE : P_DC);
                memset(top_modes, whole, 4);
                memset(left_modes, whole, 4);
            } else {
                for (int i = 0; i < 16; i++) {
                    const u8 *p = VP8_BMODE_PROBS + top_modes[i & 3] * 90 + left_modes[i >> 2] * 9;
                    int m = !bool_get(b, p[0]) ? P_DC
                            : !bool_get(b, p[1]) ? P_TM
                            : !bool_get(b, p[2]) ? P_VE
                            : !bool_get(b, p[3]) ? (!bool_get(b, p[4]) ? P_HE : !bool_get(b, p[5]) ? P_RD : P_VR)
                            : !bool_get(b, p[6]) ? P_LD
                            : !bool_get(b, p[7]) ? P_VL
                            : !bool_get(b, p[8]) ? P_HD
                                                 : P_HU;
                    small[i] = top_modes[i & 3] = left_modes[i >> 2] = (u8)m;
                }
            }
            colour = !bool_get(b, 142) ? P_DC : !bool_get(b, 114) ? P_VE : !bool_get(b, 183) ? P_HE : P_TM;

            /* the coefficients (section 13) */
            const Quant *qu = &v->quant[seg];
            short *co = v->coeffs;
            u32 some = 0; /* which of the 24 blocks have any */
            int any = 0;
            if (!skip) {
                memset(co, 0, sizeof(v->coeffs));
                int first = 0, kind = 3;
                if (whole >= 0) {
                    int y2q[2] = {qu->dc[1], qu->ac[1]};
                    short y2[16] = {0};
                    int n = block_read(t, v->probs[1], top_some[8] + left_some[8], y2q, 0, y2);
                    top_some[8] = left_some[8] = n > 0;
                    if (n) inverse_wht(y2, co);
                    first = 1;
                    kind = 0;
                }
                int yq[2] = {qu->dc[0], qu->ac[0]}, cq[2] = {qu->dc[2], qu->ac[2]};
                for (int i = 0; i < 16; i++) {
                    int n = block_read(t, v->probs[kind], top_some[i & 3] + left_some[i >> 2], yq, first, co + 16 * i);
                    top_some[i & 3] = left_some[i >> 2] = n > first;
                    if (n > first || co[16 * i]) some |= 1u << i;
                }
                for (int i = 0; i < 8; i++) {
                    u8 *a = &top_some[4 + (i >> 2) * 2 + (i & 1)], *l = &left_some[4 + (i >> 2) * 2 + (i >> 1 & 1)];
                    int n = block_read(t, v->probs[2], *a + *l, cq, 0, co + 256 + 16 * i);
                    *a = *l = n > 0;
                    if (n) some |= 1u << (16 + i);
                }
                any = some != 0;
            } else {
                memset(top_some, 0, 8);
                memset(left_some, 0, 8);
                if (whole >= 0) top_some[8] = left_some[8] = 0;
            }

            /* the pixels (section 12 and 14) */
            int ys = v->ys, cs = v->cs;
            u8 *y = v->y + my * 16 * ys + mx * 16;
            if (whole >= 0) {
                guess_block(y, ys, 16, whole, mx > 0, my > 0);
                for (int i = 0; i < 16; i++)
                    if (some >> i & 1) inverse_dct(co + 16 * i, y + (i >> 2) * 4 * ys + (i & 3) * 4, ys);
            } else {
                u8 right[4]; /* above and to the right of the macroblock: used by all rows of its last column */
                if (my && mx == v->mw - 1) memset(right, y[15 - ys], 4);
                else memcpy(right, y + 16 - ys, 4);
                for (int i = 0; i < 16; i++) {
                    u8 *p = y + (i >> 2) * 4 * ys + (i & 3) * 4;
                    guess_small(p, ys, small[i], (i & 3) == 3 ? right : p + 4 - ys);
                    if (some >> i & 1) inverse_dct(co + 16 * i, p, ys);
                }
            }
            for (int k = 0; k < 2; k++) {
                u8 *c = (k ? v->v : v->u) + my * 8 * cs + mx * 8;
                guess_block(c, cs, 8, colour, mx > 0, my > 0);
                for (int i = 0; i < 4; i++)
                    if (some >> (16 + k * 4 + i) & 1) inverse_dct(co + 256 + 16 * (k * 4 + i), c + (i >> 1) * 4 * cs + (i & 1) * 4, cs);
            }

            /* how its edges will be smoothed (section 9.6) */
            int l = segments ? seg_level[seg] + (absolute ? 0 : level) : level;
            if (deltas) l += ref_delta[0] + (whole < 0 ? mode_delta[0] : 0);
            l = level ? bound(l, 63) : 0;
            if (l) {
                int inner = l;
                if (sharp) {
                    inner >>= sharp > 4 ? 2 : 1;
                    if (inner > 9 - sharp) inner = 9 - sharp;
                }
                if (inner < 1) inner = 1;
                edges[my * v->mw + mx] = (Edge){(u8)l, (u8)inner, (u8)(whole < 0 || any), (u8)(l >= 40 ? 2 : l >= 15 ? 1 : 0)};
            }
        }
    }
    if (level) filter_picture(v, edges, simple);
    for (int y = 0; y < h; y++) {
        int at = y >> 1, far = y & 1 ? at + 1 : at - 1, last = (h - 1) >> 1;
        if (far < 0) far = 0;
        if (far > last) far = last;
        colour_row(v->y + y * v->ys, v->u + at * v->cs, v->v + at * v->cs, v->u + far * v->cs, v->v + far * v->cs, px + (size_t)y * (size_t)w, w);
    }
    error[0] = 0;
    result = 0;
done:
    free(above);
    free(edges);
    free(planes);
    free(v);
    return result;
}

/* ================================================================ the file */

/* The ALPH chunk: how opaque each pixel is. */
static int alpha_apply(const u8 *d, size_t len, int w, int h, u32 *px) {
    if (len < 1) return -1;
    int packed = d[0] & 3, filter = d[0] >> 2 & 3;
    size_t total = (size_t)w * (size_t)h;
    u8 *a = malloc(total);
    if (!a) return -1;
    if (packed == 0) {
        if (len - 1 < total) {
            free(a);
            return -1;
        }
        memcpy(a, d + 1, total);
    } else {
        Bits b = {d + 1, len - 1, 0, 0, 0, 0};
        u32 *green = packed == 1 ? lossless_pixels(&b, w, h) : NULL;
        if (!green) {
            free(a);
            return -1;
        }
        for (size_t i = 0; i < total; i++) a[i] = (u8)(green[i] >> 8);
        free(green);
    }
    for (int y = 0; y < h && filter; y++) {
        u8 *r = a + (size_t)y * (size_t)w, *t = r - w;
        for (int x = 0; x < w; x++) {
            int guess = 0;
            if (!y) guess = x ? r[x - 1] : 0;
            else if (!x) guess = t[0];
            else if (filter == 1) guess = r[x - 1];
            else if (filter == 2) guess = t[x];
            else guess = clip(r[x - 1] + t[x] - t[x - 1]);
            r[x] = (u8)(r[x] + guess);
        }
    }
    for (size_t i = 0; i < total; i++) px[i] = (px[i] & 0xFFFFFF) | (u32)a[i] << 24;
    free(a);
    return 0;
}

/* The picture in chunks d..d+len ([ALPH] VP8, or VP8L): its size, and (px
   not NULL) its pixels. */
static int picture_read(const u8 *d, size_t len, int *w, int *h, u32 **px, char *error) {
    const u8 *alpha = NULL;
    size_t alpha_len = 0;
    while (len >= 8) {
        size_t size = le32(d + 4), left = len - 8;
        const u8 *body = d + 8;
        if (size > left) size = left; /* (cut short: what is there is shown) */
        if (!memcmp(d, "ALPH", 4)) {
            alpha = body;
            alpha_len = size;
        } else if (!memcmp(d, "VP8 ", 4) || !memcmp(d, "VP8L", 4)) {
            int lossless = d[3] == 'L';
            if (size < 10 && !(lossless && size >= 5)) return fail(error, "the WebP file is cut short");
            if (lossless) {
                if (body[0] != 0x2F) return fail(error, "the WebP picture is broken");
                u32 bits = le32(body + 1);
                *w = (int)(bits & 0x3FFF) + 1;
                *h = (int)(bits >> 14 & 0x3FFF) + 1;
                if ((long long)*w * *h > MAX_PIXELS) return fail(error, "the picture is too big (or has no size)");
                Bits b = {body + 5, size - 5, 0, 0, 0, 0};
                *px = lossless_pixels(&b, *w, *h);
                if (!*px) return fail(error, "the WebP picture is broken");
                if (!(bits >> 28 & 1))
                    for (size_t i = 0, n = (size_t)*w * (size_t)*h; i < n; i++) (*px)[i] |= 0xFF000000u;
                return 0;
            }
            *w = (body[6] | body[7] << 8) & 0x3FFF;
            *h = (body[8] | body[9] << 8) & 0x3FFF;
            if (!*w || !*h || (long long)*w * *h > MAX_PIXELS) return fail(error, "the picture is too big (or has no size)");
            *px = malloc((size_t)*w * (size_t)*h * 4);
            if (!*px) return fail(error, "not enough memory for the picture");
            if (lossy_decode(body, size, *w, *h, *px, error) != 0) {
                free(*px);
                *px = NULL;
                return -1;
            }
            if (alpha) alpha_apply(alpha, alpha_len, *w, *h, *px);
            return 0;
        }
        size += size & 1;
        if (size > left) break;
        d += 8 + size;
        len -= 8 + size;
    }
    return fail(error, "the WebP file has no picture in it");
}

int webp_sniff(const u8 *d, size_t len) { return len >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4); }

int webp_decode(const u8 *d, size_t len, image *out, char *error) {
    if (!webp_sniff(d, len)) return fail(error, "not a WebP picture");
    d += 12;
    len -= 12;
    int cw = 0, ch = 0;
    if (len >= 18 && !memcmp(d, "VP8X", 4)) {
        cw = (int)le24(d + 12) + 1;
        ch = (int)le24(d + 15) + 1;
    }
    for (const u8 *p = d; cw && (size_t)(p - d) + 8 <= len;) { /* a moving one: its first picture, where it belongs */
        size_t size = le32(p + 4), left = len - (size_t)(p - d) - 8;
        if (size > left) size = left;
        if (!memcmp(p, "ANMF", 4) && size > 16) {
            int x = (int)le24(p + 8) * 2, y = (int)le24(p + 11) * 2, w, h;
            u32 *px;
            if ((long long)cw * ch > MAX_PIXELS) return fail(error, "the picture is too big (or has no size)");
            if (picture_read(p + 24, size - 16, &w, &h, &px, error) != 0) return -1;
            u32 *all = calloc((size_t)cw * (size_t)ch, 4);
            if (!all) {
                free(px);
                return fail(error, "not enough memory for the picture");
            }
            for (int r = 0; r < h && y + r < ch; r++)
                if (x < cw) memcpy(all + (size_t)(y + r) * (size_t)cw + x, px + (size_t)r * (size_t)w, (size_t)(w < cw - x ? w : cw - x) * 4);
            free(px);
            out->width = cw;
            out->height = ch;
            out->pixels = all;
            return 0;
        }
        size += size & 1;
        if (size > left) break;
        p += 8 + size;
    }
    return picture_read(d, len, &out->width, &out->height, &out->pixels, error);
}
