/* media/h264enc.c - an H.264 video encoder for pictures of a screen (ITU-T
   H.264, Constrained Baseline profile; the numbers are its clauses).

   A picture is made of blocks of 16x16 ("macroblocks"). Each is one of:
     - skipped: as in the picture before;
     - the block before it in time, plus a difference;
     - guessed from its neighbours above and to the left, plus a difference.
   Nothing is looked for that has moved, and there is no smoothing between
   blocks: on a screen, most of the time most of it stays where it is, and
   edges are meant to be sharp. */
#include "rdx.h"
#include "media/h264enc.h"
#include "media/h264_tables.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;

struct H264Enc {
    int width, height, mw, mh, qp, qpc;
    H264Input in;               /* the picture to write */
    H264Input seen;             /* as the decoder has it: the last one, then bit by bit this one */
    u8 *count_y, *count_uv[2];  /* how many numbers each block of 4x4 had (for the choice of codes) */
    int pictures;               /* since the last key picture */
    int key_id;
    int any;                    /* there was a picture */
    u8 *raw, *out;              /* the bits, and with what goes between */
    size_t raw_len, raw_room, out_room;
    u64 bits;
    int bits_n, failed;
};

/* ---------------------------------------------------------------- bits */

static void put(H264Enc *e, u32 v, int n) {
    if (n > 24) {
        put(e, v >> 16, n - 16);
        v &= 0xFFFF;
        n = 16;
    }
    e->bits = e->bits << n | v;
    e->bits_n += n;
    while (e->bits_n >= 8) {
        e->bits_n -= 8;
        if (e->raw_len < e->raw_room) e->raw[e->raw_len++] = (u8)(e->bits >> e->bits_n);
        else e->failed = 1;
    }
}

static void put_ue(H264Enc *e, u32 v) {
    int n = 0;
    while ((v + 1) >> (n + 1)) n++;
    put(e, 0, n);
    put(e, v + 1, n + 1);
}

static void put_se(H264Enc *e, int v) { put_ue(e, v > 0 ? (u32)(2 * v - 1) : (u32)(-2 * v)); }

/* A one, then zeros to the end of the byte (7.3.2.11). */
static void put_end(H264Enc *e) {
    put(e, 1, 1);
    if (e->bits_n) put(e, 0, 8 - e->bits_n);
}

/* The bits as they go into a file: no 00 00 00-03 inside (7.4.1.1). */
static size_t wrap(const u8 *raw, size_t len, u8 head, u8 *out) {
    size_t n = 0;
    int zeros = 0;
    out[n++] = head;
    for (size_t i = 0; i < len; i++) {
        if (zeros == 2 && raw[i] <= 3) {
            out[n++] = 3;
            zeros = 0;
        }
        out[n++] = raw[i];
        zeros = raw[i] ? 0 : zeros + 1;
    }
    return n;
}

/* ---------------------------------------------------------------- the numbers of a block (9.2) */

static const u8 run_len[7][15] = {{1, 1}, {1, 2, 2}, {2, 2, 2, 2}, {2, 2, 2, 3, 3}, {2, 2, 3, 3, 3, 3}, {2, 3, 3, 3, 3, 3, 3},
                                  {3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11}};
static const u8 run_bits[7][15] = {{1, 0}, {1, 1, 0}, {3, 2, 1, 0}, {3, 2, 1, 1, 0}, {3, 2, 3, 2, 1, 0}, {3, 0, 1, 3, 2, 5, 4},
                                   {7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1}};
static const u8 dc_len[20] = {2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7};
static const u8 dc_bits[20] = {1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0};
static const u8 dc_zeros_len[3][4] = {{1, 2, 3, 3}, {1, 2, 2, 0}, {1, 1, 0, 0}};
static const u8 dc_zeros_bits[3][4] = {{1, 1, 1, 0}, {1, 1, 0, 0}, {1, 0, 0, 0}};

/* c[n], in the order they are written; around: what the neighbours had (-1:
   the 4 of a colour). Gives how many are not zero. */
static int put_block(H264Enc *e, const short *c, int n, int around) {
    int at[16], total = 0;
    for (int i = 0; i < n; i++)
        if (c[i]) at[total++] = i;
    int ones = 0;
    while (ones < 3 && ones < total && (c[at[total - 1 - ones]] == 1 || c[at[total - 1 - ones]] == -1)) ones++;
    if (around < 0) {
        put(e, dc_bits[4 * total + ones], dc_len[4 * total + ones]);
    } else {
        int t = around < 2 ? 0 : around < 4 ? 1 : around < 8 ? 2 : 3;
        put(e, coeff_token_bits[t][4 * total + ones], coeff_token_len[t][4 * total + ones]);
    }
    if (!total) return 0;
    for (int i = 0; i < ones; i++) put(e, c[at[total - 1 - i]] < 0, 1);
    int size = total > 10 && ones < 3;
    for (int i = ones; i < total; i++) {
        int v = c[at[total - 1 - i]], big = v < 0 ? -v : v;
        int code = v > 0 ? 2 * v - 2 : -2 * v - 1;
        if (i == ones && ones < 3) code -= 2;
        if (!size) {
            if (code < 14) {
                put(e, 1, code + 1);
            } else if (code < 30) {
                put(e, 1, 15);
                put(e, (u32)code - 14, 4);
            } else {
                put(e, 1, 16);
                put(e, (u32)code - 30, 12);
            }
        } else if (code < 15 << size) {
            put(e, 1, (code >> size) + 1);
            put(e, (u32)code & ((1u << size) - 1), size);
        } else {
            put(e, 1, 16);
            put(e, (u32)(code - (15 << size)), 12);
        }
        if (!size) size = 1;
        if (big > 3 << (size - 1) && size < 6) size++;
    }
    int zeros = at[total - 1] + 1 - total;
    if (total < n) {
        if (around < 0) put(e, dc_zeros_bits[total - 1][zeros], dc_zeros_len[total - 1][zeros]);
        else put(e, total_zeros_bits[total - 1][zeros], total_zeros_len[total - 1][zeros]);
    }
    for (int i = total - 1; i > 0 && zeros > 0; i--) {
        int run = at[i] - at[i - 1] - 1, t = (zeros > 7 ? 7 : zeros) - 1;
        put(e, run_bits[t][run], run_len[t][run]);
        zeros -= run;
    }
    return total;
}

/* ---------------------------------------------------------------- transform and quantizer (8.5) */

static const u8 zigzag[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const u16 make[6][3] = {{13107, 5243, 8066}, {11916, 4660, 7490}, {10082, 4194, 6554},
                               {9362, 3647, 5825},  {8192, 3355, 5243},  {7282, 2893, 4559}};
static const u8 back[6][3] = {{10, 16, 13}, {11, 18, 14}, {13, 20, 16}, {14, 23, 18}, {16, 25, 20}, {18, 29, 23}};
#define KIND_OF(i) (((i) & 5) == 0 ? 0 : ((i) & 5) == 5 ? 1 : 2) /* (by row and column being even) */

static void forward(const u8 *a, int as, const u8 *b, int bs, int *d) {
    int t[16];
    for (int i = 0; i < 4; i++, a += as, b += bs) {
        int p0 = a[0] - b[0], p1 = a[1] - b[1], p2 = a[2] - b[2], p3 = a[3] - b[3];
        int s0 = p0 + p3, s1 = p1 + p2, s2 = p1 - p2, s3 = p0 - p3;
        t[4 * i] = s0 + s1;
        t[4 * i + 1] = 2 * s3 + s2;
        t[4 * i + 2] = s0 - s1;
        t[4 * i + 3] = s3 - 2 * s2;
    }
    for (int i = 0; i < 4; i++) {
        int s0 = t[i] + t[i + 12], s1 = t[i + 4] + t[i + 8], s2 = t[i + 4] - t[i + 8], s3 = t[i] - t[i + 12];
        d[i] = s0 + s1;
        d[i + 4] = 2 * s3 + s2;
        d[i + 8] = s0 - s1;
        d[i + 12] = s3 - 2 * s2;
    }
}

static int clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* p += what d says. */
static void inverse(int *d, u8 *p, int ps) {
    for (int i = 0; i < 16; i += 4) {
        int a = d[i] + d[i + 2], b = d[i] - d[i + 2], c = (d[i + 1] >> 1) - d[i + 3], f = d[i + 1] + (d[i + 3] >> 1);
        d[i] = a + f;
        d[i + 1] = b + c;
        d[i + 2] = b - c;
        d[i + 3] = a - f;
    }
    for (int i = 0; i < 4; i++) {
        int a = d[i] + d[i + 8], b = d[i] - d[i + 8], c = (d[i + 4] >> 1) - d[i + 12], f = d[i + 4] + (d[i + 12] >> 1);
        p[i] = (u8)clip8(p[i] + ((a + f + 32) >> 6));
        p[i + ps] = (u8)clip8(p[i + ps] + ((b + c + 32) >> 6));
        p[i + 2 * ps] = (u8)clip8(p[i + 2 * ps] + ((b - c + 32) >> 6));
        p[i + 3 * ps] = (u8)clip8(p[i + 3 * ps] + ((a - f + 32) >> 6));
    }
}

static int quant(int v, int m, int shift, int round) {
    int a = v < 0 ? -v : v;
    a = (int)(((i64)a * m + round) >> shift);
    if (a > 2000) a = 2000; /* (what the codes of this profile can say) */
    return v < 0 ? -a : a;
}

/* d becomes what the decoder will have; c its numbers in order. first: 1 leaves the first one out. */
static int quant_block(int *d, short *c, int qp, int first, int intra) {
    const u16 *m = make[qp % 6];
    const u8 *b = back[qp % 6];
    int shift = 15 + qp / 6, round = (1 << shift) / (intra ? 3 : 6), any = 0;
    for (int i = first; i < 16; i++) {
        int at = zigzag[i], k = KIND_OF(at), q = quant(d[at], m[k], shift, round);
        c[i - first] = (short)q;
        d[at] = (q * b[k]) * (1 << (qp / 6));
        any |= q;
    }
    return any != 0;
}

static void hadamard4(const int *a, int *o) {
    int t[16];
    for (int i = 0; i < 16; i += 4) {
        int s0 = a[i] + a[i + 3], s1 = a[i + 1] + a[i + 2], s2 = a[i + 1] - a[i + 2], s3 = a[i] - a[i + 3];
        t[i] = s0 + s1;
        t[i + 1] = s3 + s2;
        t[i + 2] = s0 - s1;
        t[i + 3] = s3 - s2;
    }
    for (int i = 0; i < 4; i++) {
        int s0 = t[i] + t[i + 12], s1 = t[i + 4] + t[i + 8], s2 = t[i + 4] - t[i + 8], s3 = t[i] - t[i + 12];
        o[i] = s0 + s1;
        o[i + 4] = s3 + s2;
        o[i + 8] = s0 - s1;
        o[i + 12] = s3 - s2;
    }
}

/* ---------------------------------------------------------------- guessing from the neighbours (8.3) */

enum { UP, ACROSS, FLAT };

static void guess(const u8 *p, int s, int n, int how, int left, int top, u8 *o) {
    if (how == UP) {
        for (int y = 0; y < n; y++) memcpy(o + y * 16, p - s, (size_t)n);
    } else if (how == ACROSS) {
        for (int y = 0; y < n; y++) memset(o + y * 16, p[y * s - 1], (size_t)n);
    } else if (n == 16) {
        int sum = 0;
        for (int i = 0; i < 16; i++) sum += (top ? p[i - s] : 0) + (left ? p[i * s - 1] : 0);
        sum = top && left ? (sum + 16) >> 5 : top || left ? (sum + 8) >> 4 : 128;
        for (int y = 0; y < 16; y++) memset(o + y * 16, sum, 16);
    } else {
        for (int k = 0; k < 4; k++) { /* each quarter from what is nearest to it */
            int bx = (k & 1) * 4, by = (k >> 1) * 4, a = 0, b = 0, v;
            for (int i = 0; i < 4; i++) {
                if (top) a += p[bx + i - s];
                if (left) b += p[(by + i) * s - 1];
            }
            if (k == 1) v = top ? (a + 2) >> 2 : left ? (b + 2) >> 2 : 128;
            else if (k == 2) v = left ? (b + 2) >> 2 : top ? (a + 2) >> 2 : 128;
            else v = top && left ? (a + b + 4) >> 3 : top ? (a + 2) >> 2 : left ? (b + 2) >> 2 : 128;
            for (int y = 0; y < 4; y++) memset(o + (by + y) * 16 + bx, v, 4);
        }
    }
}

static int difference(const u8 *a, int as, const u8 *b, int bs, int n) {
    int sum = 0;
    for (int y = 0; y < n; y++, a += as, b += bs)
        for (int x = 0; x < n; x++) {
            int d = a[x] - b[x];
            sum += d < 0 ? -d : d;
        }
    return sum;
}

/* ---------------------------------------------------------------- one block of 16x16 */

static const u8 order_x[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
static const u8 order_y[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

static int around(const u8 *count, int stride, int x, int y) {
    const u8 *c = count + y * stride + x;
    if (x && y) return (c[-1] + c[-stride] + 1) >> 1;
    return x ? c[-1] : y ? c[-stride] : 0;
}

static void clear_counts(H264Enc *e, int mx, int my) {
    for (int y = 0; y < 4; y++) memset(e->count_y + (my * 4 + y) * e->mw * 4 + mx * 4, 0, 4);
    for (int k = 0; k < 2; k++)
        for (int y = 0; y < 2; y++) memset(e->count_uv[k] + (my * 2 + y) * e->mw * 2 + mx * 2, 0, 2);
}

/* The two colour planes: guess (if intra), difference, numbers. What the
   decoder will have is put in place. Gives the kind (0 none, 1 only the
   averages, 2 all). */
typedef struct {
    short dc[2][4], ac[2][4][15];
    int mode;
} Colours;

static int do_colours(H264Enc *e, int mx, int my, int intra, Colours *c) {
    int s = e->seen.uv_stride, is = e->in.uv_stride, at = my * 8 * s + mx * 8, iat = my * 8 * is + mx * 8, kind = 0;
    u8 *p[2] = {e->seen.u + at, e->seen.v + at};
    const u8 *src[2] = {e->in.u + iat, e->in.v + iat};
    u8 g[2][8 * 16];
    c->mode = 0;
    if (intra) {
        int best = -1;
        for (int how = 0; how < 3; how++) {
            if ((how == UP && !my) || (how == ACROSS && !mx)) continue;
            u8 t[2][8 * 16];
            int d = 0;
            for (int k = 0; k < 2; k++) {
                guess(p[k], s, 8, how, mx > 0, my > 0, t[k]);
                d += difference(src[k], is, t[k], 16, 8);
            }
            if (best < 0 || d < best) {
                best = d;
                memcpy(g, t, sizeof(g));
                c->mode = how == FLAT ? 0 : how == ACROSS ? 1 : 2;
            }
        }
        for (int k = 0; k < 2; k++)
            for (int y = 0; y < 8; y++) memcpy(p[k] + y * s, g[k] + y * 16, 8);
    }
    int qp = e->qpc, shift = 15 + qp / 6, round = (1 << shift) / (intra ? 3 : 6);
    for (int k = 0; k < 2; k++) {
        int d[4][16], f[4], has = 0, dc_any = 0;
        for (int b = 0; b < 4; b++) {
            int off = (b >> 1) * 4, x = (b & 1) * 4;
            forward(src[k] + off * is + x, is, p[k] + off * s + x, s, d[b]);
            f[b] = d[b][0];
            has |= quant_block(d[b], c->ac[k][b], qp, 1, intra);
        }
        int q[4] = {f[0] + f[1] + f[2] + f[3], f[0] - f[1] + f[2] - f[3], f[0] + f[1] - f[2] - f[3], f[0] - f[1] - f[2] + f[3]};
        for (int i = 0; i < 4; i++) {
            q[i] = quant(q[i], make[qp % 6][0], shift + 1, 2 * round);
            c->dc[k][i] = (short)q[i];
            dc_any |= q[i];
        }
        if (has) kind = 2;
        else if (dc_any && !kind) kind = 1;
        int back_dc[4] = {q[0] + q[1] + q[2] + q[3], q[0] - q[1] + q[2] - q[3], q[0] + q[1] - q[2] - q[3], q[0] - q[1] - q[2] + q[3]};
        for (int b = 0; b < 4; b++) {
            d[b][0] = (back_dc[b] * back[qp % 6][0] * (1 << (qp / 6))) >> 1;
            inverse(d[b], p[k] + (b >> 1) * 4 * s + (b & 1) * 4, s);
        }
    }
    return kind;
}

static void put_colours(H264Enc *e, int mx, int my, int kind, const Colours *c) {
    int w = e->mw * 2;
    if (kind)
        for (int k = 0; k < 2; k++) put_block(e, c->dc[k], 4, -1);
    if (kind == 2)
        for (int k = 0; k < 2; k++)
            for (int b = 0; b < 4; b++) {
                int x = mx * 2 + (b & 1), y = my * 2 + (b >> 1);
                int n = put_block(e, c->ac[k][b], 15, around(e->count_uv[k], w, x, y));
                e->count_uv[k][y * w + x] = (u8)n;
            }
}

/* The code numbers of which quarters have a difference (table 9-4, for blocks from the picture before). */
static const u8 cbp_order[48] = {0,  16, 1,  2,  4,  8,  32, 3,  5,  10, 12, 15, 47, 7,  11, 13, 14, 6,  9,  31, 35, 37, 42, 44,
                                 33, 34, 36, 40, 39, 43, 45, 46, 17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41};

/* Gives 1 if it was written, 0 if it can be skipped after all. */
static int do_block(H264Enc *e, int mx, int my, int key, int *skipped) {
    int s = e->seen.y_stride, is = e->in.y_stride, cw = e->mw * 4;
    u8 *p = e->seen.y + my * 16 * s + mx * 16;
    const u8 *src = e->in.y + my * 16 * is + mx * 16;
    u8 g[256], t[256];
    int best = 1 << 30, mode = FLAT;
    for (int how = 0; how < 3; how++) {
        if ((how == UP && !my) || (how == ACROSS && !mx)) continue;
        guess(p, s, 16, how, mx > 0, my > 0, t);
        int d = difference(src, is, t, 16, 16);
        if (d < best) {
            best = d;
            mode = how;
            memcpy(g, t, 256);
        }
    }
    int intra = key || best + 64 < difference(src, is, p, s, 16);
    short dc[16], ac[16][16];
    int d[16][16], has = 0;
    Colours col;
    if (intra)
        for (int y = 0; y < 16; y++) memcpy(p + y * s, g + y * 16, 16);
    int f[16], any[16];
    for (int b = 0; b < 16; b++) {
        int x = order_x[b] * 4, y = order_y[b] * 4;
        forward(src + y * is + x, is, p + y * s + x, s, d[b]);
        f[order_y[b] * 4 + order_x[b]] = d[b][0];
        any[b] = quant_block(d[b], ac[b], e->qp, intra, intra);
        has |= any[b] << (b >> 2);
    }
    if (intra) {
        int h[16], qp = e->qp, shift = 15 + qp / 6, round = (1 << shift) / 3;
        hadamard4(f, h);
        for (int i = 0; i < 16; i++) {
            int v = h[zigzag[i]];
            v = v < 0 ? -((-v + 1) >> 1) : (v + 1) >> 1;
            dc[i] = (short)quant(v, make[qp % 6][0], shift + 1, 2 * round);
        }
        int q[16];
        for (int i = 0; i < 16; i++) q[zigzag[i]] = dc[i];
        hadamard4(q, h);
        for (int b = 0; b < 16; b++) {
            int v = h[order_y[b] * 4 + order_x[b]] * back[qp % 6][0];
            d[b][0] = qp >= 12 ? v * (1 << (qp / 6 - 2)) : (v + (1 << (1 - qp / 6))) >> (2 - qp / 6);
        }
        if (has) has = 15;
    }
    for (int b = 0; b < 16; b++)
        if (intra || any[b]) inverse(d[b], p + order_y[b] * 4 * s + order_x[b] * 4, s);
    int kind = do_colours(e, mx, my, intra, &col);
    clear_counts(e, mx, my);

    if (!intra && !has && !kind) return 0;
    if (!key) {
        put_ue(e, (u32)*skipped);
        *skipped = 0;
    }
    if (intra) {
        put_ue(e, (u32)((key ? 0 : 5) + 1 + mode + 4 * kind + (has ? 12 : 0)));
        put_ue(e, (u32)col.mode);
        put_se(e, 0); /* (the quantizer stays) */
        put_block(e, dc, 16, around(e->count_y, cw, mx * 4, my * 4));
    } else {
        put_ue(e, 0); /* the whole block from the picture before, */
        put_se(e, 0); /* from the same place */
        put_se(e, 0);
        int code = 0;
        while (cbp_order[code] != (kind << 4 | has)) code++;
        put_ue(e, (u32)code);
        put_se(e, 0);
    }
    for (int b = 0; b < 16; b++) {
        if (!(has >> (b >> 2) & 1)) continue;
        int x = mx * 4 + order_x[b], y = my * 4 + order_y[b];
        e->count_y[y * cw + x] = (u8)put_block(e, ac[b], intra ? 15 : 16, around(e->count_y, cw, x, y));
    }
    put_colours(e, mx, my, kind, &col);
    return 1;
}

/* ---------------------------------------------------------------- pictures */

const unsigned char *h264enc_picture(H264Enc *e, int key, size_t *len) {
    if (!e->any || e->pictures >= 1 << 16) key = 1;
    e->raw_len = 0;
    e->bits_n = 0;
    e->failed = 0;
    e->pictures = key ? 0 : e->pictures + 1;
    if (key) e->key_id ^= 1;
    /* The slice's header (7.3.3). */
    put_ue(e, 0);
    put_ue(e, key ? 7 : 5);
    put_ue(e, 0);
    put(e, (u32)e->pictures & 255, 8);
    if (key) {
        put_ue(e, (u32)e->key_id);
        put(e, 0, 2);
    } else {
        put(e, 0, 3); /* as many pictures as ever, in their order; none is forgotten by name */
    }
    put_se(e, 0);
    put_ue(e, 1); /* no smoothing */
    int skipped = 0;
    for (int my = 0; my < e->mh; my++)
        for (int mx = 0; mx < e->mw; mx++) {
            if (!key && e->in.same[my * e->mw + mx]) {
                clear_counts(e, mx, my);
                skipped++;
            } else if (!do_block(e, mx, my, key, &skipped)) {
                skipped++;
            }
        }
    if (skipped) put_ue(e, (u32)skipped);
    put_end(e);
    if (e->failed) return NULL;
    size_t n = wrap(e->raw, e->raw_len, key ? 0x65 : 0x61, e->out + 4);
    for (int i = 0; i < 4; i++) e->out[i] = (u8)(n >> (24 - 8 * i));
    e->any = 1;
    *len = n + 4;
    return e->out;
}

static int level_of(int blocks) {
    static const struct { int blocks, level; } LEVELS[] = {{1620, 30}, {3600, 31}, {5120, 32}, {8192, 40}, {8704, 42}, {22080, 50}, {36864, 51}, {139264, 60}};
    for (int i = 0; i < 7; i++)
        if (blocks <= LEVELS[i].blocks) return LEVELS[i].level;
    return LEVELS[7].level;
}

int h264enc_config(const H264Enc *from, unsigned char out[64]) {
    u8 raw[64];
    H264Enc e = *from;
    e.raw = raw;
    e.raw_room = sizeof(raw);
    int level = level_of(e.mw * e.mh), n = 0;
    out[n++] = 1;
    out[n++] = 66;
    out[n++] = 0xC0;
    out[n++] = (u8)level;
    out[n++] = 0xFF; /* (lengths take 4 bytes) */
    out[n++] = 0xE1;
    /* The sequence (7.3.2.1). */
    e.raw_len = 0;
    e.bits_n = 0;
    put(&e, 66, 8);
    put(&e, 0xC0, 8);
    put(&e, (u32)level, 8);
    put_ue(&e, 0);
    put_ue(&e, 4); /* pictures are counted with 8 bits */
    put_ue(&e, 2); /* and shown in the order they come */
    put_ue(&e, 1);
    put(&e, 0, 1);
    put_ue(&e, (u32)e.mw - 1);
    put_ue(&e, (u32)e.mh - 1);
    put(&e, 3, 2);
    int right = (e.mw * 16 - e.width) / 2, below = (e.mh * 16 - e.height) / 2;
    put(&e, right || below, 1);
    if (right || below) {
        put_ue(&e, 0);
        put_ue(&e, (u32)right);
        put_ue(&e, 0);
        put_ue(&e, (u32)below);
    }
    put(&e, 1, 1); /* what the colours mean (E.1.1): */
    put(&e, 0, 2);
    put(&e, 1, 1);
    put(&e, 5, 3);
    put(&e, 0, 1);
    put(&e, 1, 1);
    u32 colours = e.height >= 720 ? 1 : 6;
    put(&e, colours, 8);
    put(&e, colours, 8);
    put(&e, colours, 8);
    put(&e, 0, 6);
    put_end(&e);
    size_t len = wrap(raw, e.raw_len, 0x67, out + n + 2);
    out[n] = 0;
    out[n + 1] = (u8)len;
    n += 2 + (int)len;
    /* The picture (7.3.2.2). */
    out[n++] = 1;
    e.raw_len = 0;
    e.bits_n = 0;
    put_ue(&e, 0);
    put_ue(&e, 0);
    put(&e, 0, 2);
    put_ue(&e, 0);
    put_ue(&e, 0);
    put_ue(&e, 0);
    put(&e, 0, 3);
    put_se(&e, e.qp - 26);
    put_se(&e, 0);
    put_se(&e, 0);
    put(&e, 4, 3); /* (slices say whether edges are smoothed) */
    put_end(&e);
    len = wrap(raw, e.raw_len, 0x68, out + n + 2);
    out[n] = 0;
    out[n + 1] = (u8)len;
    return n + 2 + (int)len;
}

static int planes(H264Input *p, int mw, int mh) {
    size_t n = (size_t)mw * (size_t)mh;
    p->y = calloc(n, 385);
    if (!p->y) return -1;
    p->u = p->y + n * 256;
    p->v = p->u + n * 64;
    p->same = p->v + n * 64;
    p->y_stride = mw * 16;
    p->uv_stride = mw * 8;
    p->blocks_w = mw;
    p->blocks_h = mh;
    return 0;
}

H264Enc *h264enc_new(int width, int height, int quality) {
    static const u8 colour_qp[22] = {29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};
    if (width < 16 || height < 16 || width > 8192 || height > 8192 || (width | height) & 1) return NULL;
    H264Enc *e = calloc(1, sizeof(H264Enc));
    if (!e) return NULL;
    e->width = width;
    e->height = height;
    e->mw = (width + 15) / 16;
    e->mh = (height + 15) / 16;
    e->qp = quality < 12 ? 12 : quality > 45 ? 45 : quality;
    e->qpc = e->qp < 30 ? e->qp : colour_qp[e->qp - 30];
    size_t n = (size_t)e->mw * (size_t)e->mh;
    e->raw_room = n * 1024 + 256;
    e->out_room = e->raw_room + e->raw_room / 2 + 16;
    e->raw = malloc(e->raw_room);
    e->out = malloc(e->out_room);
    e->count_y = calloc(n, 24);
    if (!e->raw || !e->out || !e->count_y || planes(&e->in, e->mw, e->mh) < 0 || planes(&e->seen, e->mw, e->mh) < 0) {
        h264enc_free(e);
        return NULL;
    }
    e->count_uv[0] = e->count_y + n * 16;
    e->count_uv[1] = e->count_y + n * 20;
    return e;
}

void h264enc_free(H264Enc *e) {
    if (!e) return;
    free(e->raw);
    free(e->out);
    free(e->count_y);
    free(e->in.y);
    free(e->seen.y);
    free(e);
}

H264Input *h264enc_input(H264Enc *e) { return &e->in; }
const H264Input *h264enc_seen(H264Enc *e) { return &e->seen; }
