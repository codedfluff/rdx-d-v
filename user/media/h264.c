/* media/h264.c - an H.264 (AVC) video decoder, from the standard (ITU-T
   H.264; the numbers of clauses and tables below are its).

   A picture is cut into macroblocks of 16x16 pixels. Each is predicted -
   from its neighbours in the picture (intra), or from pictures decoded
   before (inter: motion vectors) - and the difference to what it should be
   was sent as transformed, quantized numbers. All of that is packed with
   one of two entropy codes: CAVLC (code tables) or CABAC (an arithmetic
   coder). When the picture is complete, a filter smooths the block edges.

   In this file: bits and CABAC; parameter sets; prediction; transforms;
   macroblocks; the deblocking filter; pictures and their order. */
#include "rdx.h"
#include "media/h264.h"
#include "media/h264_tables.h"

typedef unsigned char u8;
typedef signed char i8;
typedef short i16;
typedef unsigned short u16;
typedef unsigned u32;

#define MAX_PICS 36    /* 16 for reference, 16 waiting to be shown, and some */
#define PADDING 8192   /* zeros after a NAL unit: more than one macroblock can read */

static inline int clip(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline u8 clip8(int v) { return (u8)((unsigned)v > 255 ? (v < 0 ? 0 : 255) : v); }
static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* ------------------------------------------------------------------ bits */

typedef struct {
    const u8 *p;
    u32 pos, end; /* in bits */
} Bits;

static inline u64 be64(const u8 *p) {
    u64 v;
    memcpy(&v, p, 8);
    return __builtin_bswap64(v);
}

static inline u32 peek(const Bits *b, int n) { /* n: 1 to 32 */
    return (u32)((be64(b->p + (b->pos >> 3)) << (b->pos & 7)) >> (64 - n));
}

static inline u32 bits(Bits *b, int n) {
    if (!n) return 0;
    u32 v = peek(b, n);
    b->pos += (u32)n;
    return v;
}

/* Exp-Golomb codes: unsigned and signed (9.1). */
static u32 ue(Bits *b) {
    u32 v = peek(b, 32);
    if (!v || b->pos > b->end) return 0x3FFFFFFF; /* (nothing sensible) */
    int n = __builtin_clz(v);
    b->pos += (u32)n;
    return bits(b, n + 1) - 1;
}

static int se(Bits *b) {
    u32 v = ue(b);
    return v & 1 ? (int)((v + 1) >> 1) : -(int)(v >> 1);
}

/* ------------------------------------------------------ parameter sets */

typedef struct {
    int ok;
    int profile, level, constraints;
    int log2_frame_num;
    int poc_type, log2_poc_lsb;
    int delta_pic_order_zero, offset_non_ref, offset_top_bottom, poc_cycle;
    int offset_ref[256];
    int ref_frames, gaps_allowed;
    int mb_w, mb_h;
    int frame_mbs_only, direct_8x8;
    int crop_l, crop_r, crop_t, crop_b; /* in pixels */
    int has_matrix;
    int reorder; /* pictures that may have to wait for an earlier one; -1: not said */
    u8 m4[6][16], m8[2][64]; /* scaling lists, in zigzag order */
} Sps;

typedef struct {
    int ok;
    int sps;
    int cabac;
    int poc_present;
    int refs[2];
    int weighted, weighted_bi;
    int qp;
    int chroma_qp[2];
    int deblocking_control, constrained_intra, redundant_present;
    int t8x8;
    u8 m4[6][16], m8[2][64];
} Pps;

typedef struct {
    int used;            /* has memory */
    u8 *memory;
    u8 *plane[3];
    int *mv[2];          /* per 4x4 block: x in the low half, y in the high half */
    i8 *ref[2];          /* per 8x8 block: the index in its list; -1: this list is not used */
    i8 *refpic[2];       /* the same, as the number of the picture in pics[] */
    int state;           /* for reference: 0 no, 1 short term, 2 long term */
    int frame_num, pic_num, long_idx;
    int poc, epoch;      /* when to show it (epoch: counts the pictures everything before is finished at) */
    int waiting, held;   /* to be shown; being shown */
    i64 time;
} Pic;

typedef struct {
    u16 symbol;
    u8 len; /* 0: no such code; ESCAPE: look in table `symbol` */
} Code;
#define ESCAPE 255

struct H264 {
    char error[96];
    int length_size; /* bytes of a NAL unit's length; 0: start codes */
    Sps sps[32];
    Pps pps[256];
    const Sps *s;
    const Pps *p;
    Sps active; /* (the one pictures were made for) */

    u8 *nal;
    size_t nal_cap;
    Bits b;

    /* the picture */
    int mb_w, mb_h, mbs;
    int stride, cstride;
    Pic pics[MAX_PICS];
    Pic *cur;
    int cur_ref_idc, cur_idr, mbs_done;
    int epoch;
    i64 time;

    /* order counts and frame numbers (8.2.1) */
    int prev_poc_msb, prev_poc_lsb;
    int prev_frame_num, prev_frame_num_offset, prev_ref_frame_num;
    int had_mmco5;
    int frame_num, frame_num_offset;

    /* per macroblock */
    u16 *slice_of;
    u8 *kind, *cbp, *qp, *qpc[2], *chroma_mode, *dc_coded, *direct;
    i8 *alpha_off, *beta_off;
    u8 *no_filter;
    u8 *nnz;       /* [24]: coefficients in each 4x4 block */
    i8 *ipm;       /* [16]: intra modes */
    u8 (*mvd[2])[2]; /* [16] */

    /* the slice */
    int slice_no, slice_type;
    int slice_qp, cur_qp, last_dqp;
    int cabac_idc;
    int refs[2];
    Pic *list[2][33];
    int direct_spatial;
    int filter_idc, filter_alpha, filter_beta;
    int weights_used; /* 0 no, 1 sent, 2 implied by time */
    int log_wd[2];
    short weight[2][32][3][2]; /* {weight, offset} */
    u8 weight_on[2][32][2];
    short implicit[32][32]; /* w1 (and 64 - it) */
    int col_short;
    int dist_scale[32];
    int mmco[70][3], mmcos, long_reference;

    /* dequantization: [list][qp][position] (the levels' scale << qp / 6) */
    int dq4[6][52][16], dq8[2][52][64];
    u8 dq_lists[6 * 16 + 2 * 64];
    int dq_ok;

    /* CABAC */
    u64 low;
    int extra;
    u32 range;
    const u8 *cp, *cend;
    u8 ctx[1024];

    /* the macroblock */
    int mb, mbx, mby;
    int left, top, topleft, topright; /* neighbours in this slice, or -1 */
    int mv_cache[2][48];
    i8 ref_cache[2][48];
    u8 mvd_cache[2][48][2];
    u8 direct_cache[48];
    int t8;
    _Alignas(16) i16 coef[24 * 16];
    _Alignas(16) i16 dc[3][16];
};

static int fail(H264 *d, const char *why) {
    snprintf(d->error, sizeof(d->error), "%s", why);
    return -1;
}

const char *h264_error(const H264 *d) { return d->error; }

/* ---------------------------------------------------------- code tables */

typedef struct {
    int first_bits, rest_bits;
    Code *t;
    int tables;
} Vlc;

static Code coeff_codes[4][256 * 12], zeros_codes[15][512], run_codes[7][8];
static Code dc_coeff_codes[256], dc_zeros_codes[3][8];
static int tables_ready;

static const u8 run_len[7][16] = {{1, 1}, {1, 2, 2}, {2, 2, 2, 2}, {2, 2, 2, 3, 3}, {2, 2, 3, 3, 3, 3}, {2, 3, 3, 3, 3, 3, 3},
                                  {3, 3, 3, 3, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 11}};
static const u8 run_bits[7][16] = {{1, 0}, {1, 1, 0}, {3, 2, 1, 0}, {3, 2, 1, 1, 0}, {3, 2, 3, 2, 1, 0}, {3, 0, 1, 3, 2, 5, 4},
                                   {7, 6, 5, 4, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1}};

static void codes_fill(Code *t, int bits_n, int code, int len, int symbol) {
    int shift = bits_n - len;
    for (int i = 0; i < 1 << shift; i++) t[(code << shift) | i] = (Code){(u16)symbol, (u8)len};
}

static void tables_make(void) {
    if (tables_ready) return;
    for (int k = 0; k < 4; k++) { /* coeff_token: 8 bits, and 8 more for the long ones */
        Code *t = coeff_codes[k];
        int next = 1;
        for (int i = 0; i < 68; i++) {
            int len = coeff_token_len[k][i], code = coeff_token_bits[k][i];
            if (!len) continue;
            if (len <= 8) {
                codes_fill(t, 8, code, len, i);
            } else {
                int head = code >> (len - 8);
                if (t[head].len != ESCAPE) t[head] = (Code){(u16)next++, ESCAPE};
                codes_fill(t + 256 * t[head].symbol, 8, code & ((1 << (len - 8)) - 1), len - 8, i);
            }
        }
    }
    for (int k = 0; k < 15; k++)
        for (int i = 0; i < 16; i++)
            if (total_zeros_len[k][i]) codes_fill(zeros_codes[k], 9, total_zeros_bits[k][i], total_zeros_len[k][i], i);
    for (int k = 0; k < 7; k++)
        for (int i = 0; i < 16; i++)
            if (run_len[k][i] && run_len[k][i] <= 3) codes_fill(run_codes[k], 3, run_bits[k][i], run_len[k][i], i);
    static const u8 dl[20] = {2, 0, 0, 0, 6, 1, 0, 0, 6, 6, 3, 0, 6, 7, 7, 6, 6, 8, 8, 7};
    static const u8 db[20] = {1, 0, 0, 0, 7, 1, 0, 0, 4, 6, 1, 0, 3, 3, 2, 5, 2, 3, 2, 0};
    for (int i = 0; i < 20; i++)
        if (dl[i]) codes_fill(dc_coeff_codes, 8, db[i], dl[i], i);
    static const u8 zl[3][4] = {{1, 2, 3, 3}, {1, 2, 2, 0}, {1, 1, 0, 0}}, zb[3][4] = {{1, 1, 1, 0}, {1, 1, 0, 0}, {1, 0, 0, 0}};
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 4; i++)
            if (zl[k][i]) codes_fill(dc_zeros_codes[k], 3, zb[k][i], zl[k][i], i);
    tables_ready = 1;
}

/* ---------------------------------------------------------------- CABAC */

static const u8 next_lps[64] = {0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9,  11, 11, 12, 13, 13, 15, 15, 16, 16,
                                18, 18, 19, 19, 21, 21, 22, 22, 23, 24, 24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30,
                                31, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63};

static inline void cabac_more(H264 *d) {
    if (d->cend - d->cp >= 4) {
        u32 v;
        memcpy(&v, d->cp, 4);
        d->low = (d->low << 32) | __builtin_bswap32(v);
        d->cp += 4;
        d->extra += 32;
    } else {
        d->low = (d->low << 8) | (d->cp < d->cend ? *d->cp : 0);
        d->cp++;
        d->extra += 8;
    }
}

static void cabac_start_at(H264 *d, const u8 *p, const u8 *end) {
    d->cp = p;
    d->cend = end;
    d->low = 0;
    d->extra = -9; /* (the first 9 bits are the offset itself) */
    d->range = 510;
    while (d->extra < 8) cabac_more(d);
}

static void cabac_contexts(H264 *d) {
    const signed char *t = cabac_start[d->slice_type == 2 ? 3 : d->cabac_idc];
    int qp = clip(d->slice_qp, 0, 51);
    for (int i = 0; i < 1024; i++) {
        int pre = clip(((t[2 * i] * qp) >> 4) + t[2 * i + 1], 1, 126);
        d->ctx[i] = (u8)(pre <= 63 ? (63 - pre) << 1 : ((pre - 64) << 1) | 1);
    }
}

static inline int cabac(H264 *d, int which) { /* one decision (9.3.3.2.1) */
    u8 *c = &d->ctx[which];
    if (d->extra < 8) cabac_more(d);
    int s = *c >> 1, bit = *c & 1;
    u32 lps = cabac_lps[s][(d->range >> 6) & 3];
    u32 range = d->range - lps;
    u64 scaled = (u64)range << d->extra;
    if (d->low < scaled) {
        int shift = range < 256;
        d->range = range << shift;
        d->extra -= shift;
        if (s < 62) *c += 2;
        return bit;
    }
    d->low -= scaled;
    int shift = __builtin_clz(lps) - 23;
    d->range = lps << shift;
    d->extra -= shift;
    *c = (u8)((next_lps[s] << 1) | (s ? bit : !bit));
    return !bit;
}

static inline int cabac_even(H264 *d) { /* both values as likely */
    if (d->extra < 8) cabac_more(d);
    d->extra--;
    u64 scaled = (u64)d->range << d->extra;
    if (d->low < scaled) return 0;
    d->low -= scaled;
    return 1;
}

static int cabac_end(H264 *d) { /* the end of the slice (or raw samples follow)? */
    if (d->extra < 8) cabac_more(d);
    d->range -= 2;
    u64 scaled = (u64)d->range << d->extra;
    if (d->low >= scaled) return 1;
    int shift = d->range < 256;
    d->range <<= shift;
    d->extra -= shift;
    return 0;
}

/* ------------------------------------------------- reading the headers */

static const u8 zigzag4[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const u8 zigzag8[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                               41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                               30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static const u8 default4[2][16] = {{6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42},
                                   {10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34}};
static const u8 default8[2][64] = {
    {6,  10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
     27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31, 31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42},
    {9,  13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
     24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35}};

static void scaling_list(Bits *b, u8 *list, int n, const u8 *fallback, const u8 *standard) {
    if (!bits(b, 1)) {
        memcpy(list, fallback, (size_t)n);
        return;
    }
    int last = 8, next = 8;
    for (int i = 0; i < n; i++) {
        if (next) {
            next = (last + se(b) + 256) & 255;
            if (!i && !next) {
                memcpy(list, standard, (size_t)n);
                return;
            }
        }
        list[i] = (u8)(next ? next : last);
        last = list[i];
    }
}

/* The scaling lists of a parameter set; `from`: what a missing first list is
   taken from (NULL: the standard's own). */
static void scaling_lists(Bits *b, u8 m4[6][16], u8 m8[2][64], const Sps *from, int eights) {
    for (int i = 0; i < 6; i++) {
        const u8 *standard = default4[i / 3];
        scaling_list(b, m4[i], 16, i % 3 ? m4[i - 1] : from ? from->m4[i] : standard, standard);
    }
    for (int i = 0; i < 2; i++) {
        const u8 *other = from ? from->m8[i] : default8[i];
        if (eights) scaling_list(b, m8[i], 64, other, default8[i]);
        else memcpy(m8[i], other, 64);
    }
}

static int read_sps(H264 *d, Bits *b) {
    Sps *n = calloc(1, sizeof(Sps));
    if (!n) return fail(d, "out of memory");
    const char *bad = NULL;
    n->profile = (int)bits(b, 8);
    n->constraints = (int)bits(b, 8);
    n->level = (int)bits(b, 8);
    u32 id = ue(b);
    memset(n->m4, 16, sizeof(n->m4));
    memset(n->m8, 16, sizeof(n->m8));
    int p = n->profile;
    if (p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 || p == 128) {
        if (ue(b) != 1) bad = "only 4:2:0 colour is supported";
        if (ue(b) || ue(b)) bad = "only 8 bits per sample are supported";
        if (bits(b, 1)) bad = "lossless video is not supported";
        n->has_matrix = (int)bits(b, 1);
        if (n->has_matrix && !bad) scaling_lists(b, n->m4, n->m8, NULL, 1);
    }
    n->log2_frame_num = (int)(ue(b) & 63) + 4;
    n->poc_type = (int)ue(b);
    if (n->poc_type == 0) {
        n->log2_poc_lsb = (int)ue(b) + 4;
    } else if (n->poc_type == 1) {
        n->delta_pic_order_zero = (int)bits(b, 1);
        n->offset_non_ref = se(b);
        n->offset_top_bottom = se(b);
        n->poc_cycle = (int)ue(b);
        if (n->poc_cycle > 255) bad = "a damaged parameter set", n->poc_cycle = 0;
        for (int i = 0; i < n->poc_cycle; i++) n->offset_ref[i] = se(b);
    }
    n->ref_frames = (int)ue(b);
    n->gaps_allowed = (int)bits(b, 1);
    u32 w = ue(b), h = ue(b);
    if (w > 511 || h > 511) w = h = 1 << 12; /* (refused below) */
    n->frame_mbs_only = (int)bits(b, 1);
    if (!n->frame_mbs_only && bits(b, 1)) bad = "interlaced video is not supported";
    n->direct_8x8 = (int)bits(b, 1);
    if (w > 511 || h > 511 || n->log2_frame_num > 16 || n->poc_type > 2 || n->log2_poc_lsb > 16 || n->ref_frames > 16) bad = bad ? bad : "a damaged parameter set";
    n->mb_w = (int)w + 1;
    n->mb_h = ((int)h + 1) * (2 - n->frame_mbs_only);
    if (bits(b, 1)) {
        u32 crop[4];
        for (int i = 0; i < 4; i++) {
            crop[i] = ue(b);
            if (crop[i] > 8192) crop[i] = 8192;
        }
        n->crop_l = (int)crop[0] * 2;
        n->crop_r = (int)crop[1] * 2;
        n->crop_t = (int)crop[2] * 2 * (2 - n->frame_mbs_only);
        n->crop_b = (int)crop[3] * 2 * (2 - n->frame_mbs_only);
        if (n->crop_l + n->crop_r >= n->mb_w * 16 || n->crop_t + n->crop_b >= n->mb_h * 16)
            n->crop_l = n->crop_r = n->crop_t = n->crop_b = 0;
    }
    n->reorder = -1;
    if (bits(b, 1)) { /* VUI (annex E): only to find how far pictures are reordered */
        if (bits(b, 1) && bits(b, 8) == 255) bits(b, 32);
        if (bits(b, 1)) bits(b, 1);
        if (bits(b, 1)) {
            bits(b, 4);
            if (bits(b, 1)) bits(b, 24);
        }
        if (bits(b, 1)) ue(b), ue(b);
        if (bits(b, 1)) bits(b, 32), bits(b, 32), bits(b, 1);
        int hrd = 0;
        for (int k = 0; k < 2; k++)
            if (bits(b, 1)) {
                hrd = 1;
                u32 count = ue(b);
                bits(b, 8);
                for (u32 i = 0; i <= count && i < 32; i++) ue(b), ue(b), bits(b, 1);
                bits(b, 20);
            }
        if (hrd) bits(b, 1);
        bits(b, 1);
        if (bits(b, 1)) {
            bits(b, 1);
            ue(b), ue(b), ue(b), ue(b);
            u32 reorder = ue(b);
            if (reorder <= 16 && b->pos <= b->end) n->reorder = (int)reorder;
        }
    }
    if (id > 31) bad = "a damaged parameter set";
    if (!bad) {
        n->ok = 1;
        d->sps[id] = *n;
    }
    free(n);
    return bad ? fail(d, bad) : 0;
}

static int read_pps(H264 *d, Bits *b) {
    u32 id = ue(b), sps = ue(b);
    if (id > 255 || sps > 31) return fail(d, "a damaged parameter set");
    Pps n;
    memset(&n, 0, sizeof(n));
    const Sps *s = &d->sps[sps];
    n.sps = (int)sps;
    n.cabac = (int)bits(b, 1);
    n.poc_present = (int)bits(b, 1);
    if (ue(b)) return fail(d, "slice groups are not supported");
    n.refs[0] = (int)ue(b) + 1;
    n.refs[1] = (int)ue(b) + 1;
    n.weighted = (int)bits(b, 1);
    n.weighted_bi = (int)bits(b, 2);
    n.qp = 26 + se(b);
    se(b);
    n.chroma_qp[0] = n.chroma_qp[1] = se(b);
    n.deblocking_control = (int)bits(b, 1);
    n.constrained_intra = (int)bits(b, 1);
    n.redundant_present = (int)bits(b, 1);
    if (n.refs[0] > 32 || n.refs[1] > 32 || iabs(n.chroma_qp[0]) > 12) return fail(d, "a damaged parameter set");
    memcpy(n.m4, s->m4, sizeof(n.m4));
    memcpy(n.m8, s->m8, sizeof(n.m8));
    if (b->pos < b->end) { /* (more was sent) */
        n.t8x8 = (int)bits(b, 1);
        if (bits(b, 1)) scaling_lists(b, n.m4, n.m8, s->has_matrix ? s : NULL, n.t8x8);
        n.chroma_qp[1] = se(b);
        if (iabs(n.chroma_qp[1]) > 12) return fail(d, "a damaged parameter set");
    }
    n.ok = 1;
    d->pps[id] = n;
    return 0;
}

static void dequant_tables(H264 *d) { /* 8.5.9 */
    static const u8 v4[6][3] = {{10, 16, 13}, {11, 18, 14}, {13, 20, 16}, {14, 23, 18}, {16, 25, 20}, {18, 29, 23}};
    static const u8 v8[6][6] = {{20, 18, 32, 19, 25, 24}, {22, 19, 35, 21, 28, 26}, {26, 23, 42, 24, 33, 31},
                                {28, 25, 45, 26, 35, 33}, {32, 28, 51, 30, 40, 38}, {36, 32, 58, 34, 46, 43}};
    u8 now[6 * 16 + 2 * 64];
    memcpy(now, d->p->m4, 96);
    memcpy(now + 96, d->p->m8, 128);
    if (d->dq_ok && !memcmp(now, d->dq_lists, sizeof(now))) return;
    memcpy(d->dq_lists, now, sizeof(now));
    d->dq_ok = 1;
    for (int l = 0; l < 6; l++)
        for (int i = 0; i < 16; i++) {
            int at = zigzag4[i], x = at & 3, y = at >> 2;
            int which = !(x & 1) && !(y & 1) ? 0 : (x & 1) && (y & 1) ? 1 : 2;
            for (int q = 0; q < 52; q++) d->dq4[l][q][at] = (d->p->m4[l][i] * v4[q % 6][which]) << (q / 6);
        }
    for (int l = 0; l < 2; l++)
        for (int i = 0; i < 64; i++) {
            int at = zigzag8[i], x = at & 7, y = at >> 3;
            int which = !(x & 3) && !(y & 3)               ? 0
                        : (x & 1) && (y & 1)               ? 1
                        : (x & 3) == 2 && (y & 3) == 2     ? 2
                        : (!(x & 3) && (y & 1)) || ((x & 1) && !(y & 3)) ? 3
                        : (!(x & 3) && (y & 3) == 2) || ((x & 3) == 2 && !(y & 3)) ? 4
                                                           : 5;
            for (int q = 0; q < 52; q++) d->dq8[l][q][at] = (d->p->m8[l][i] * v8[q % 6][which]) << (q / 6);
        }
}

/* ------------------------------------------- prediction in the picture */

/* A 4x4 or 8x8 block (n) from the pixels around it: e[n] is the corner,
   before it the left side (nearest first, downwards), after it the top and
   what is to the right of it (8.3.1.2, 8.3.2.2). */
static void predict_block(u8 *dst, int stride, const u8 *e, int n, int mode, int has_left, int has_top) {
    const u8 *t = e + n + 1;
#define L(i) e[n - 1 - (i)]
#define TAP3(c) (u8)((e[(c) - 1] + 2 * e[c] + e[(c) + 1] + 2) >> 2)
#define AVG(c) (u8)((e[c] + e[(c) + 1] + 1) >> 1)
    switch (mode) {
    case 0:
        for (int y = 0; y < n; y++) memcpy(dst + y * stride, t, (size_t)n);
        break;
    case 1:
        for (int y = 0; y < n; y++) memset(dst + y * stride, L(y), (size_t)n);
        break;
    case 2: {
        int sum = 0, count = 0;
        if (has_left)
            for (int i = 0; i < n; i++) sum += L(i), count++;
        if (has_top)
            for (int i = 0; i < n; i++) sum += t[i], count++;
        int v = count ? (sum + count / 2) / count : 128;
        for (int y = 0; y < n; y++) memset(dst + y * stride, v, (size_t)n);
        break;
    }
    case 3:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                dst[y * stride + x] = x + y == 2 * n - 2 ? (u8)((t[2 * n - 2] + 3 * t[2 * n - 1] + 2) >> 2) : TAP3(n + 2 + x + y);
        break;
    case 4:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) dst[y * stride + x] = TAP3(n + x - y);
        break;
    case 5:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                int z = 2 * x - y, c = n + x - (y >> 1);
                dst[y * stride + x] = z >= 0 ? (z & 1 ? TAP3(c) : AVG(c)) : z == -1 ? TAP3(n) : TAP3(n + 1 - y + 2 * x);
            }
        break;
    case 6:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                int z = 2 * y - x, c = n - (y - (x >> 1));
                dst[y * stride + x] = z >= 0 ? (z & 1 ? TAP3(c) : AVG(c - 1)) : z == -1 ? TAP3(n) : TAP3(n - 1 + x - 2 * y);
            }
        break;
    case 7:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                int c = n + 1 + x + (y >> 1);
                dst[y * stride + x] = y & 1 ? TAP3(c + 1) : AVG(c);
            }
        break;
    default:
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                int z = x + 2 * y, i = y + (x >> 1), m = 2 * n - 3;
                dst[y * stride + x] = z > m    ? L(n - 1)
                                      : z == m ? (u8)((L(n - 2) + 3 * L(n - 1) + 2) >> 2)
                                      : z & 1  ? (u8)((L(i) + 2 * L(i + 1) + L(i + 2) + 2) >> 2)
                                               : (u8)((L(i) + L(i + 1) + 1) >> 1);
            }
    }
#undef AVG
#undef TAP3
}

static void edges4(u8 *e, const u8 *p, int stride, int left, int top, int right) {
    memset(e, 128, 13);
    if (left)
        for (int i = 0; i < 4; i++) e[3 - i] = p[i * stride - 1];
    if (top) {
        memcpy(e + 5, p - stride, 4);
        if (right) memcpy(e + 9, p - stride + 4, 4);
        else memset(e + 9, p[3 - stride], 4);
    }
    if (left && top) e[4] = p[-stride - 1]; /* (only modes that need both use it) */
}

static void edges8(u8 *e, const u8 *p, int stride, int left, int top, int corner, int right) { /* smoothed: 8.3.2.2.1 */
    u8 r[25];
    const int n = 8;
    memset(r, 128, sizeof(r));
    if (left)
        for (int i = 0; i < 8; i++) r[7 - i] = p[i * stride - 1];
    if (corner) r[8] = p[-stride - 1];
    if (top) {
        memcpy(r + 9, p - stride, 8);
        if (right) memcpy(r + 17, p - stride + 8, 8);
        else memset(r + 17, p[7 - stride], 8);
    }
    memset(e, 128, 25);
    if (top) {
        const u8 *t = r + 9;
        e[9] = (u8)(corner ? (r[8] + 2 * t[0] + t[1] + 2) >> 2 : (3 * t[0] + t[1] + 2) >> 2);
        for (int i = 1; i < 15; i++) e[9 + i] = (u8)((t[i - 1] + 2 * t[i] + t[i + 1] + 2) >> 2);
        e[24] = (u8)((t[14] + 3 * t[15] + 2) >> 2);
    }
    if (corner)
        e[8] = (u8)(left && top ? (r[7] + 2 * r[8] + r[9] + 2) >> 2 : left ? (3 * r[8] + r[7] + 2) >> 2 : top ? (3 * r[8] + r[9] + 2) >> 2 : r[8]);
    if (left) {
        e[7] = (u8)(corner ? (r[8] + 2 * r[7] + r[6] + 2) >> 2 : (3 * r[7] + r[6] + 2) >> 2);
        for (int i = 1; i < 7; i++) e[n - 1 - i] = (u8)((r[n - i] + 2 * r[n - 1 - i] + r[n - 2 - i] + 2) >> 2);
        e[0] = (u8)((r[1] + 3 * r[0] + 2) >> 2);
    }
}
#undef L

static void predict_plane(u8 *dst, int stride, int n) {
    int half = n / 2, h = 0, v = 0;
    const u8 *t = dst - stride;
    for (int i = 0; i < half; i++) {
        h += (i + 1) * (t[half + i] - t[half - 2 - i]);
        v += (i + 1) * (dst[(half + i) * stride - 1] - dst[(half - 2 - i) * stride - 1]);
    }
    int b = n == 16 ? (5 * h + 32) >> 6 : (34 * h + 32) >> 6;
    int c = n == 16 ? (5 * v + 32) >> 6 : (34 * v + 32) >> 6;
    int a = 16 * (dst[(n - 1) * stride - 1] + t[n - 1]);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) dst[y * stride + x] = clip8((a + b * (x - half + 1) + c * (y - half + 1) + 16) >> 5);
}

static void predict16(u8 *dst, int stride, int mode, int left, int top) {
    if (mode == 0) {
        for (int y = 0; y < 16; y++) memcpy(dst + y * stride, dst - stride, 16);
    } else if (mode == 1) {
        for (int y = 0; y < 16; y++) memset(dst + y * stride, dst[y * stride - 1], 16);
    } else if (mode == 2) {
        int sum = 0;
        if (left)
            for (int i = 0; i < 16; i++) sum += dst[i * stride - 1];
        if (top)
            for (int i = 0; i < 16; i++) sum += dst[i - stride];
        int v = left && top ? (sum + 16) >> 5 : left || top ? (sum + 8) >> 4 : 128;
        for (int y = 0; y < 16; y++) memset(dst + y * stride, v, 16);
    } else {
        predict_plane(dst, stride, 16);
    }
}

static void predict_chroma(u8 *dst, int stride, int mode, int left, int top) {
    if (mode == 1) {
        for (int y = 0; y < 8; y++) memset(dst + y * stride, dst[y * stride - 1], 8);
    } else if (mode == 2) {
        for (int y = 0; y < 8; y++) memcpy(dst + y * stride, dst - stride, 8);
    } else if (mode == 3) {
        predict_plane(dst, stride, 8);
    } else {
        int l[2] = {0, 0}, t[2] = {0, 0}, v[4];
        for (int i = 0; i < 8; i++) {
            if (left) l[i >> 2] += dst[i * stride - 1];
            if (top) t[i >> 2] += dst[i - stride];
        }
        for (int k = 0; k < 4; k++) { /* (8.3.4.1 to 3) */
            int x = k & 1, y = k >> 1;
            if (x == y) v[k] = left && top ? (l[y] + t[x] + 4) >> 3 : left ? (l[y] + 2) >> 2 : top ? (t[x] + 2) >> 2 : 128;
            else if (x) v[k] = top ? (t[1] + 2) >> 2 : left ? (l[0] + 2) >> 2 : 128;
            else v[k] = left ? (l[1] + 2) >> 2 : top ? (t[0] + 2) >> 2 : 128;
        }
        for (int y = 0; y < 8; y++) {
            memset(dst + y * stride, v[(y >> 2) * 2], 4);
            memset(dst + y * stride + 4, v[(y >> 2) * 2 + 1], 4);
        }
    }
}

/* -------------------------------------- prediction from other pictures */

/* The pixels around a block that reaches over the picture's edge: the edge
   is repeated outwards. */
static const u8 *with_edges(u8 *tmp, int tmp_stride, const u8 *plane, int stride, int x, int y, int w, int h, int pw, int ph) {
    for (int j = 0; j < h; j++) {
        const u8 *row = plane + clip(y + j, 0, ph - 1) * stride;
        u8 *out = tmp + j * tmp_stride;
        for (int i = 0; i < w; i++) out[i] = row[clip(x + i, 0, pw - 1)];
    }
    return tmp;
}

#define SIX(a, b, c, d, e, f) ((a) - 5 * (b) + 20 * (c) + 20 * (d) - 5 * (e) + (f))

static void half_h(u8 *restrict dst, int ds, const u8 *restrict s, int ss, int w, int h) {
    for (int y = 0; y < h; y++, dst += ds, s += ss)
        for (int x = 0; x < w; x++) dst[x] = clip8((SIX(s[x - 2], s[x - 1], s[x], s[x + 1], s[x + 2], s[x + 3]) + 16) >> 5);
}

static void half_v(u8 *restrict dst, int ds, const u8 *restrict s, int ss, int w, int h) {
    for (int y = 0; y < h; y++, dst += ds, s += ss)
        for (int x = 0; x < w; x++) dst[x] = clip8((SIX(s[x - 2 * ss], s[x - ss], s[x], s[x + ss], s[x + 2 * ss], s[x + 3 * ss]) + 16) >> 5);
}

static void half_hv(u8 *restrict dst, int ds, const u8 *restrict s, int ss, int w, int h) {
    i16 t[21][16];
    for (int y = 0; y < h + 5; y++) {
        const u8 *r = s + (y - 2) * ss;
        for (int x = 0; x < w; x++) t[y][x] = (i16)SIX(r[x - 2], r[x - 1], r[x], r[x + 1], r[x + 2], r[x + 3]);
    }
    for (int y = 0; y < h; y++, dst += ds)
        for (int x = 0; x < w; x++) dst[x] = clip8((SIX(t[y][x], t[y + 1][x], t[y + 2][x], t[y + 3][x], t[y + 4][x], t[y + 5][x]) + 512) >> 10);
}

static void average(u8 *restrict dst, int ds, const u8 *restrict a, int as, int w, int h) {
    for (int y = 0; y < h; y++, dst += ds, a += as)
        for (int x = 0; x < w; x++) dst[x] = (u8)((dst[x] + a[x] + 1) >> 1);
}

static void copy_block(u8 *dst, int ds, const u8 *s, int ss, int w, int h) {
    for (int y = 0; y < h; y++, dst += ds, s += ss) memcpy(dst, s, (size_t)w);
}

/* x, y: in quarters of a pixel (8.4.2.2.1). */
static void luma_from(const H264 *d, u8 *dst, int ds, const Pic *r, int x, int y, int w, int h) {
    int fx = x & 3, fy = y & 3, ss = d->stride;
    u8 around[21 * 24], other[16 * 16];
    x >>= 2;
    y >>= 2;
    const u8 *s;
    if (x < 2 || y < 2 || x + w + 3 > d->mb_w * 16 || y + h + 3 > d->mb_h * 16) {
        s = with_edges(around, 24, r->plane[0], ss, x - 2, y - 2, w + 5, h + 5, d->mb_w * 16, d->mb_h * 16) + 2 * 24 + 2;
        ss = 24;
    } else {
        s = r->plane[0] + y * ss + x;
    }
    if (!fx && !fy) {
        copy_block(dst, ds, s, ss, w, h);
    } else if (!fy) {
        half_h(dst, ds, s, ss, w, h);
        if (fx != 2) average(dst, ds, s + (fx == 3), ss, w, h);
    } else if (!fx) {
        half_v(dst, ds, s, ss, w, h);
        if (fy != 2) average(dst, ds, s + (fy == 3) * ss, ss, w, h);
    } else if (fx == 2 || fy == 2) {
        half_hv(dst, ds, s, ss, w, h);
        if (fx == 2 && fy == 2) return;
        if (fx == 2) half_h(other, 16, s + (fy == 3) * ss, ss, w, h);
        else half_v(other, 16, s + (fx == 3), ss, w, h);
        average(dst, ds, other, 16, w, h);
    } else {
        half_h(dst, ds, s + (fy == 3) * ss, ss, w, h);
        half_v(other, 16, s + (fx == 3), ss, w, h);
        average(dst, ds, other, 16, w, h);
    }
}

/* x, y: in eighths (8.4.2.2.2). */
static void chroma_from(const H264 *d, u8 *restrict dst, int ds, const u8 *plane, int x, int y, int w, int h) {
    int fx = x & 7, fy = y & 7, ss = d->cstride;
    u8 around[9 * 16];
    x >>= 3;
    y >>= 3;
    const u8 *restrict s;
    if (x < 0 || y < 0 || x + w + 1 > d->mb_w * 8 || y + h + 1 > d->mb_h * 8) {
        s = with_edges(around, 16, plane, ss, x, y, w + 1, h + 1, d->mb_w * 8, d->mb_h * 8);
        ss = 16;
    } else {
        s = plane + y * ss + x;
    }
    if (!fx && !fy) {
        copy_block(dst, ds, s, ss, w, h);
        return;
    }
    int a = (8 - fx) * (8 - fy), b = fx * (8 - fy), c = (8 - fx) * fy, e = fx * fy;
    for (int j = 0; j < h; j++, dst += ds, s += ss)
        for (int i = 0; i < w; i++) dst[i] = (u8)((a * s[i] + b * s[i + 1] + c * s[i + ss] + e * s[i + ss + 1] + 32) >> 6);
}

static void weigh_one(u8 *dst, int ds, int w, int h, int log_wd, int weight, int offset) {
    int round = log_wd ? 1 << (log_wd - 1) : 0;
    for (int y = 0; y < h; y++, dst += ds)
        for (int x = 0; x < w; x++) dst[x] = clip8(((dst[x] * weight + round) >> log_wd) + offset);
}

static void weigh_two(u8 *restrict dst, int ds, const u8 *restrict b, int bs, int w, int h, int log_wd, int w0, int w1, int offset) {
    int round = 1 << log_wd;
    for (int y = 0; y < h; y++, dst += ds, b += bs)
        for (int x = 0; x < w; x++) dst[x] = clip8(((dst[x] * w0 + b[x] * w1 + round) >> (log_wd + 1)) + offset);
}

#define CI(x, y) (4 + (x) + 8 * ((y) + 1)) /* a 4x4 block in the caches: -1 is the neighbours */

/* Predict a part of the macroblock (bx, by, w, h in 4x4 blocks). */
static void inter_part(H264 *d, int bx, int by, int bw, int bh) {
    int at = CI(bx, by), w = bw * 4, h = bh * 4;
    int px = d->mbx * 16 + bx * 4, py = d->mby * 16 + by * 4;
    u8 *y = d->cur->plane[0] + py * d->stride + px;
    u8 *c[2] = {d->cur->plane[1] + (py / 2) * d->cstride + px / 2, d->cur->plane[2] + (py / 2) * d->cstride + px / 2};
    u8 ty[16 * 16], tc[2][8 * 8];
    int r[2] = {d->ref_cache[0][at], d->ref_cache[1][at]};
    int both = r[0] >= 0 && r[1] >= 0;
    for (int l = 0; l < 2; l++) {
        if (r[l] < 0) continue;
        const Pic *from = d->list[l][r[l]];
        int mv = d->mv_cache[l][at], mx = (i16)mv, my = mv >> 16;
        int second = both && l;
        luma_from(d, second ? ty : y, second ? 16 : d->stride, from, px * 4 + mx, py * 4 + my, w, h);
        for (int k = 0; k < 2; k++)
            chroma_from(d, second ? tc[k] : c[k], second ? 8 : d->cstride, from->plane[k + 1], px * 4 + mx, py * 4 + my, w / 2, h / 2);
    }
    if (both) {
        if (d->weights_used == 2 && d->implicit[r[0]][r[1]] != 32) {
            int w1 = d->implicit[r[0]][r[1]];
            weigh_two(y, d->stride, ty, 16, w, h, 5, 64 - w1, w1, 0);
            for (int k = 0; k < 2; k++) weigh_two(c[k], d->cstride, tc[k], 8, w / 2, h / 2, 5, 64 - w1, w1, 0);
            return;
        }
        if (d->weights_used == 1) {
            const short(*a)[2] = d->weight[0][r[0]], (*b)[2] = d->weight[1][r[1]];
            if (d->weight_on[0][r[0]][0] || d->weight_on[1][r[1]][0])
                weigh_two(y, d->stride, ty, 16, w, h, d->log_wd[0], a[0][0], b[0][0], (a[0][1] + b[0][1] + 1) >> 1);
            else average(y, d->stride, ty, 16, w, h);
            for (int k = 0; k < 2; k++)
                if (d->weight_on[0][r[0]][1] || d->weight_on[1][r[1]][1])
                    weigh_two(c[k], d->cstride, tc[k], 8, w / 2, h / 2, d->log_wd[1], a[k + 1][0], b[k + 1][0], (a[k + 1][1] + b[k + 1][1] + 1) >> 1);
                else average(c[k], d->cstride, tc[k], 8, w / 2, h / 2);
            return;
        }
        average(y, d->stride, ty, 16, w, h);
        for (int k = 0; k < 2; k++) average(c[k], d->cstride, tc[k], 8, w / 2, h / 2);
    } else if (d->weights_used == 1) {
        int l = r[0] >= 0 ? 0 : 1;
        const short(*a)[2] = d->weight[l][r[l]];
        if (d->weight_on[l][r[l]][0]) weigh_one(y, d->stride, w, h, d->log_wd[0], a[0][0], a[0][1]);
        if (d->weight_on[l][r[l]][1])
            for (int k = 0; k < 2; k++) weigh_one(c[k], d->cstride, w / 2, h / 2, d->log_wd[1], a[k + 1][0], a[k + 1][1]);
    }
}

/* Is the motion the same in all of these 4x4 blocks? (Then they are
   predicted in one go, however the macroblock was divided.) */
static int same_motion(const H264 *d, int bx, int by, int bw, int bh) {
    int at = CI(bx, by);
    for (int l = 0; l < 2; l++)
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) {
                int i = at + x + 8 * y;
                if (d->ref_cache[l][i] != d->ref_cache[l][at] || (d->ref_cache[l][at] >= 0 && d->mv_cache[l][i] != d->mv_cache[l][at])) return 0;
            }
    return 1;
}

static void predict_inter(H264 *d) {
    if (same_motion(d, 0, 0, 4, 4)) {
        inter_part(d, 0, 0, 4, 4);
        return;
    }
    if (same_motion(d, 0, 0, 4, 2) && same_motion(d, 0, 2, 4, 2)) {
        inter_part(d, 0, 0, 4, 2);
        inter_part(d, 0, 2, 4, 2);
        return;
    }
    if (same_motion(d, 0, 0, 2, 4) && same_motion(d, 2, 0, 2, 4)) {
        inter_part(d, 0, 0, 2, 4);
        inter_part(d, 2, 0, 2, 4);
        return;
    }
    for (int k = 0; k < 4; k++) {
        int x = (k & 1) * 2, y = (k >> 1) * 2;
        if (same_motion(d, x, y, 2, 2)) {
            inter_part(d, x, y, 2, 2);
        } else if (same_motion(d, x, y, 2, 1) && same_motion(d, x, y + 1, 2, 1)) {
            inter_part(d, x, y, 2, 1);
            inter_part(d, x, y + 1, 2, 1);
        } else if (same_motion(d, x, y, 1, 2) && same_motion(d, x + 1, y, 1, 2)) {
            inter_part(d, x, y, 1, 2);
            inter_part(d, x + 1, y, 1, 2);
        } else {
            for (int i = 0; i < 4; i++) inter_part(d, x + (i & 1), y + (i >> 1), 1, 1);
        }
    }
}

/* ----------------------------------------------------------- transforms */

static void add4(u8 *dst, int stride, i16 *c) { /* 8.5.12 */
    int t[16];
    if (!(c[1] | c[2] | c[3] | c[4] | c[5] | c[6] | c[7] | c[8] | c[9] | c[10] | c[11] | c[12] | c[13] | c[14] | c[15])) { /* one value for all */
        int v = (c[0] + 32) >> 6;
        c[0] = 0;
        for (int y = 0; y < 4; y++, dst += stride)
            for (int x = 0; x < 4; x++) dst[x] = clip8(dst[x] + v);
        return;
    }
    for (int i = 0; i < 4; i++) {
        const i16 *r = c + i * 4;
        int e = r[0] + r[2], f = r[0] - r[2], g = (r[1] >> 1) - r[3], h = r[1] + (r[3] >> 1);
        t[i * 4] = e + h;
        t[i * 4 + 1] = f + g;
        t[i * 4 + 2] = f - g;
        t[i * 4 + 3] = e - h;
    }
    for (int i = 0; i < 4; i++) {
        int e = t[i] + t[8 + i], f = t[i] - t[8 + i], g = (t[4 + i] >> 1) - t[12 + i], h = t[4 + i] + (t[12 + i] >> 1);
        dst[i] = clip8(dst[i] + ((e + h + 32) >> 6));
        dst[i + stride] = clip8(dst[i + stride] + ((f + g + 32) >> 6));
        dst[i + 2 * stride] = clip8(dst[i + 2 * stride] + ((f - g + 32) >> 6));
        dst[i + 3 * stride] = clip8(dst[i + 3 * stride] + ((e - h + 32) >> 6));
    }
    memset(c, 0, 16 * sizeof(i16));
}

#define EIGHT(in, out) /* 8.5.13 */                                                                                  \
    do {                                                                                                             \
        int a0 = in(0) + in(4), a4 = in(0) - in(4), a2 = (in(2) >> 1) - in(6), a6 = in(2) + (in(6) >> 1);            \
        int b0 = a0 + a6, b2 = a4 + a2, b4 = a4 - a2, b6 = a0 - a6;                                                  \
        int a1 = -in(3) + in(5) - in(7) - (in(7) >> 1), a3 = in(1) + in(7) - in(3) - (in(3) >> 1);                   \
        int a5 = -in(1) + in(7) + in(5) + (in(5) >> 1), a7 = in(3) + in(5) + in(1) + (in(1) >> 1);                   \
        int b1 = a1 + (a7 >> 2), b7 = a7 - (a1 >> 2), b3 = a3 + (a5 >> 2), b5 = (a3 >> 2) - a5;                      \
        out(0, b0 + b7) out(1, b2 + b5) out(2, b4 + b3) out(3, b6 + b1) out(4, b6 - b1) out(5, b4 - b3)              \
            out(6, b2 - b5) out(7, b0 - b7)                                                                          \
    } while (0)

static void add8(u8 *dst, int stride, i16 *c) {
    int t[64];
    for (int i = 0; i < 8; i++) {
        const i16 *r = c + i * 8;
#define IN(k) r[k]
#define OUT(k, v) t[i * 8 + k] = v;
        EIGHT(IN, OUT);
#undef IN
#undef OUT
    }
    for (int i = 0; i < 8; i++) {
#define IN(k) t[k * 8 + i]
#define OUT(k, v) dst[k * stride + i] = clip8(dst[k * stride + i] + (((v) + 32) >> 6));
        EIGHT(IN, OUT);
#undef IN
#undef OUT
    }
    memset(c, 0, 64 * sizeof(i16));
}

/* --------------------------------------------------------- coefficients */

static const u8 block_x[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
static const u8 block_y[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

/* One block's coefficients with CAVLC (9.2) into out[scan[i]], times dq
   (NULL: as they are) with `shift` to take off again. nc: how many its
   neighbours have (-1: chroma DC). Returns how many there were, -1: bad. */
static int cavlc_block(H264 *d, i16 *out, const u8 *scan, const int *dq, int shift, int max, int nc) {
    Bits *b = &d->b;
    Code c;
    if (nc < 0) {
        c = dc_coeff_codes[peek(b, 8)];
    } else {
        const Code *t = coeff_codes[nc < 2 ? 0 : nc < 4 ? 1 : nc < 8 ? 2 : 3];
        c = t[peek(b, 8)];
        if (c.len == ESCAPE) {
            b->pos += 8;
            c = t[256 * c.symbol + peek(b, 8)];
        }
    }
    if (!c.len) return -1;
    b->pos += c.len;
    int total = c.symbol >> 2, ones = c.symbol & 3;
    if (!total) return 0;
    if (total > max) return -1;
    int level[16];
    for (int i = 0; i < ones; i++) level[i] = bits(b, 1) ? -1 : 1;
    int suffix_len = total > 10 && ones < 3;
    for (int i = ones; i < total; i++) {
        u32 v = peek(b, 32);
        if (!v) return -1;
        int prefix = __builtin_clz(v);
        b->pos += (u32)prefix + 1;
        if (prefix > 25) return -1;
        int code = imin(15, prefix) << suffix_len;
        int size = prefix == 14 && !suffix_len ? 4 : prefix >= 15 ? prefix - 3 : suffix_len;
        code += (int)bits(b, size);
        if (prefix >= 15 && !suffix_len) code += 15;
        if (prefix >= 16) code += (1 << (prefix - 3)) - 4096;
        if (i == ones && ones < 3) code += 2;
        level[i] = code & 1 ? (-code - 1) >> 1 : (code + 2) >> 1;
        if (!suffix_len) suffix_len = 1;
        if (iabs(level[i]) > 3 << (suffix_len - 1) && suffix_len < 6) suffix_len++;
    }
    int zeros = 0;
    if (total < max) {
        c = nc < 0 ? dc_zeros_codes[total - 1][peek(b, 3)] : zeros_codes[total - 1][peek(b, 9)];
        if (!c.len) return -1;
        b->pos += c.len;
        zeros = c.symbol;
    }
    int at = total - 1 + zeros;
    if (at >= max) return -1;
    for (int i = 0; i < total; i++) {
        int pos = scan[at];
        out[pos] = (i16)(dq ? (level[i] * dq[pos] + (1 << (shift - 1))) >> shift : level[i]);
        if (i == total - 1) break;
        int run = 0;
        if (zeros) {
            u32 v = peek(b, 11);
            c = run_codes[imin(zeros, 7) - 1][v >> 8];
            if (c.len) {
                run = c.symbol;
                b->pos += c.len;
            } else { /* (000...: 7 and more) */
                if (!v) return -1;
                int n = __builtin_clz(v) - 21;
                run = 4 + n;
                b->pos += (u32)n + 1;
            }
            if (run > zeros) return -1;
            zeros -= run;
        }
        at -= 1 + run;
    }
    return total;
}

static const u8 sig8[63] = {0, 1, 2, 3, 4, 5, 5, 4, 4, 3, 3, 4, 4, 4, 5, 5, 4, 4, 4, 4, 3, 3, 6, 7, 7, 7, 8, 9, 10, 9, 8, 7,
                            7, 6, 11, 12, 13, 11, 6, 7, 8, 9, 14, 10, 9, 8, 6, 11, 12, 13, 11, 6, 9, 14, 10, 9, 11, 12, 13, 11, 14, 10, 12};
static const u8 last8[63] = {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
                             3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8};

/* The same with CABAC (9.3), of a block that has some. kind: 0 the DC of a
   16x16 block, 1 its rest, 2 4x4, 3 chroma DC, 4 chroma, 5 8x8. */
static int cabac_block(H264 *d, i16 *out, const u8 *scan, const int *dq, int shift, int max, int kind) {
    static const u16 sig_at[6] = {105, 120, 134, 149, 152, 402}, last_at[6] = {166, 181, 195, 210, 213, 417}, abs_at[6] = {227, 237, 247, 257, 266, 426};
    u8 where[64];
    int n = 0, sig = sig_at[kind], last = last_at[kind], i;
    for (i = 0; i < max - 1; i++)
        if (cabac(d, sig + (kind == 5 ? sig8[i] : i))) {
            where[n++] = (u8)i;
            if (cabac(d, last + (kind == 5 ? last8[i] : i))) break;
        }
    if (i == max - 1) where[n++] = (u8)i;
    int ones = 0, more = 0, at = abs_at[kind], count = n;
    while (n--) {
        int v = 1;
        if (!cabac(d, at + (more ? 0 : imin(4, 1 + ones)))) {
            ones++;
        } else {
            int c = at + 5 + imin(4 - (kind == 3), more);
            v = 2;
            while (v < 15 && cabac(d, c)) v++;
            if (v == 15) {
                int k = 0;
                while (k < 16 && cabac_even(d)) v += 1 << k++;
                while (k--) v += cabac_even(d) << k;
            }
            more++;
        }
        if (cabac_even(d)) v = -v;
        int pos = scan[where[n]];
        out[pos] = (i16)(dq ? (v * dq[pos] + (1 << (shift - 1))) >> shift : v);
    }
    return count;
}

#define K_INTRA 1
#define K_I16 2
#define K_PCM 4
#define K_SKIP 8
#define K_DIRECT 16 /* B_Skip or B_Direct_16x16 */
#define K_T8 32
#define K_INXN 64

/* The number of coefficients of the 4x4 block left of / above one, -1: not there. */
static inline int nnz_left(const H264 *d, int x, int y, int base, int w) {
    return x ? d->nnz[d->mb * 24 + base + y * w + x - 1] : d->left >= 0 ? d->nnz[d->left * 24 + base + y * w + w - 1] : -1;
}
static inline int nnz_top(const H264 *d, int x, int y, int base, int w) {
    return y ? d->nnz[d->mb * 24 + base + (y - 1) * w + x] : d->top >= 0 ? d->nnz[d->top * 24 + base + (w - 1) * w + x] : -1;
}

/* One 4x4 (or AC) block: count its coefficients, read them. */
static int block(H264 *d, i16 *out, const u8 *scan, const int *dq, int max, int kind, int x, int y, int base, int w) {
    int a = nnz_left(d, x, y, base, w), b = nnz_top(d, x, y, base, w), n;
    if (d->p->cabac) {
        int intra = (d->kind[d->mb] & K_INTRA) != 0;
        int inc = (a < 0 ? intra : a != 0) + 2 * (b < 0 ? intra : b != 0);
        n = cabac(d, 85 + kind * 4 + inc) ? cabac_block(d, out, scan, dq, 4, max, kind) : 0;
    } else {
        int nc = a >= 0 && b >= 0 ? (a + b + 1) >> 1 : a >= 0 ? a : b >= 0 ? b : 0;
        n = cavlc_block(d, out, scan, dq, 4, max, nc);
        if (n < 0) return -1;
    }
    d->nnz[d->mb * 24 + base + y * w + x] = (u8)n;
    return 0;
}

static int dc_context(const H264 *d, int bit) {
    int intra = (d->kind[d->mb] & K_INTRA) != 0;
    int a = d->left < 0 ? intra : (d->dc_coded[d->left] >> bit) & 1, b = d->top < 0 ? intra : (d->dc_coded[d->top] >> bit) & 1;
    return a + 2 * b;
}

static int read_coefficients(H264 *d, int cbp) { /* 7.3.5.3 */
    int mb = d->mb, kind = d->kind[mb], qp = d->cur_qp, intra = (kind & K_INTRA) != 0;
    const int *dq = d->dq4[intra ? 0 : 3][qp];
    if (kind & K_I16) {
        int n = 0;
        if (d->p->cabac) {
            if (cabac(d, 85 + dc_context(d, 0))) n = cabac_block(d, d->dc[0], zigzag4, NULL, 0, 16, 0);
        } else {
            int a = nnz_left(d, 0, 0, 0, 4), b = nnz_top(d, 0, 0, 0, 4);
            n = cavlc_block(d, d->dc[0], zigzag4, NULL, 0, 16, a >= 0 && b >= 0 ? (a + b + 1) >> 1 : a >= 0 ? a : b >= 0 ? b : 0);
            if (n < 0) return -1;
        }
        if (n) d->dc_coded[mb] |= 1;
    }
    for (int k = 0; k < 4; k++) {
        if (!((cbp >> k) & 1)) continue;
        if (d->t8) {
            const int *dq8 = d->dq8[intra ? 0 : 1][qp];
            int x = (k & 1) * 2, y = k & 2;
            u8 *n = d->nnz + mb * 24 + y * 4 + x;
            if (d->p->cabac) {
                int count = cabac_block(d, d->coef + k * 64, zigzag8, dq8, 6, 64, 5);
                n[0] = n[1] = n[4] = n[5] = (u8)count;
            } else {
                for (int i = 0; i < 4; i++) { /* sent as four blocks of 16, interleaved */
                    u8 scan[16];
                    for (int j = 0; j < 16; j++) scan[j] = zigzag8[4 * j + i];
                    int bx = x + (i & 1), by = y + (i >> 1), a = nnz_left(d, bx, by, 0, 4), b = nnz_top(d, bx, by, 0, 4);
                    int count = cavlc_block(d, d->coef + k * 64, scan, dq8, 6, 16, a >= 0 && b >= 0 ? (a + b + 1) >> 1 : a >= 0 ? a : b >= 0 ? b : 0);
                    if (count < 0) return -1;
                    d->nnz[mb * 24 + by * 4 + bx] = (u8)count;
                }
            }
            continue;
        }
        for (int i = k * 4; i < k * 4 + 4; i++) {
            int x = block_x[i], y = block_y[i];
            if (kind & K_I16 ? block(d, d->coef + i * 16, zigzag4 + 1, dq, 15, 1, x, y, 0, 4) : block(d, d->coef + i * 16, zigzag4, dq, 16, 2, x, y, 0, 4))
                return -1;
        }
    }
    if (cbp & 0x30) {
        static const u8 straight[4] = {0, 1, 2, 3};
        for (int c = 0; c < 2; c++) {
            int n = 0;
            if (d->p->cabac) {
                if (cabac(d, 97 + dc_context(d, c + 1))) n = cabac_block(d, d->dc[c + 1], straight, NULL, 0, 4, 3);
            } else {
                n = cavlc_block(d, d->dc[c + 1], straight, NULL, 0, 4, -1);
                if (n < 0) return -1;
            }
            if (n) d->dc_coded[mb] |= (u8)(2 << c);
        }
    }
    if (cbp & 0x20)
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < 4; i++)
                if (block(d, d->coef + (16 + c * 4 + i) * 16, zigzag4 + 1, d->dq4[(intra ? 1 : 4) + c][d->qpc[c][mb]], 15, 4, i & 1, i >> 1, 16 + c * 4, 2)) return -1;
    return 0;
}

static void add_chroma(H264 *d) {
    int mb = d->mb, intra = (d->kind[mb] & K_INTRA) != 0;
    for (int c = 0; c < 2; c++) {
        i16 *f = d->dc[c + 1], *coef = d->coef + (16 + c * 4) * 16;
        const u8 *nnz = d->nnz + mb * 24 + 16 + c * 4;
        u8 *dst = d->cur->plane[c + 1] + d->mby * 8 * d->cstride + d->mbx * 8;
        if (d->dc_coded[mb] & (2 << c)) { /* 8.5.11 */
            int q = d->dq4[(intra ? 1 : 4) + c][d->qpc[c][mb]][0];
            int a = f[0] + f[1], b = f[0] - f[1], e = f[2] + f[3], g = f[2] - f[3];
            coef[0] = (i16)(((a + e) * q) >> 5);
            coef[16] = (i16)(((b + g) * q) >> 5);
            coef[32] = (i16)(((a - e) * q) >> 5);
            coef[48] = (i16)(((b - g) * q) >> 5);
            memset(f, 0, 4 * sizeof(i16));
        }
        for (int i = 0; i < 4; i++)
            if (nnz[i] || coef[i * 16]) add4(dst + (i >> 1) * 4 * d->cstride + (i & 1) * 4, d->cstride, coef + i * 16);
    }
}

static void add_luma(H264 *d) { /* (not for intra 4x4 and 8x8: those go block by block) */
    u8 *dst = d->cur->plane[0] + d->mby * 16 * d->stride + d->mbx * 16;
    const u8 *nnz = d->nnz + d->mb * 24;
    if (d->t8) {
        for (int k = 0; k < 4; k++)
            if ((d->cbp[d->mb] >> k) & 1) add8(dst + (k >> 1) * 8 * d->stride + (k & 1) * 8, d->stride, d->coef + k * 64);
        return;
    }
    for (int i = 0; i < 16; i++) {
        i16 *c = d->coef + i * 16;
        if (nnz[block_y[i] * 4 + block_x[i]] || c[0]) add4(dst + block_y[i] * 4 * d->stride + block_x[i] * 4, d->stride, c);
    }
}

static void luma_dc(H264 *d) { /* 8.5.10 */
    i16 *f = d->dc[0];
    int t[16], q = d->dq4[0][d->cur_qp][0];
    for (int i = 0; i < 4; i++) {
        const i16 *r = f + i * 4;
        int a = r[0] + r[1], b = r[0] - r[1], c = r[2] + r[3], e = r[2] - r[3];
        t[i * 4] = a + c;
        t[i * 4 + 1] = a - c;
        t[i * 4 + 2] = b - e;
        t[i * 4 + 3] = b + e;
    }
    for (int i = 0; i < 4; i++) {
        int a = t[i] + t[4 + i], b = t[i] - t[4 + i], c = t[8 + i] + t[12 + i], e = t[8 + i] - t[12 + i];
        int v[4] = {a + c, a - c, b - e, b + e};
        for (int y = 0; y < 4; y++) {
            int k = (y & 2) * 4 + (i & 2) * 2 + (y & 1) * 2 + (i & 1); /* (the block's number) */
            d->coef[k * 16] = (i16)((v[y] * q + 32) >> 6);
        }
    }
    memset(f, 0, 16 * sizeof(i16));
}

/* -------------------------------------------------------------- motion */

/* Put the neighbours' motion around the macroblock's place in the caches. */
static void motion_cache(H264 *d, int l) {
    const Pic *p = d->cur;
    i8 *rc = d->ref_cache[l];
    int *mc = d->mv_cache[l];
    memset(rc, -2, 48); /* -2: not there (yet), -1: there, but without this list */
    memset(mc, 0, 48 * sizeof(int));
    if (d->top >= 0) {
        const i8 *r = p->ref[l] + d->top * 4;
        const int *m = p->mv[l] + d->top * 16 + 12;
        for (int x = 0; x < 4; x++) rc[CI(x, -1)] = r[2 + (x >> 1)], mc[CI(x, -1)] = m[x];
    }
    if (d->left >= 0) {
        const i8 *r = p->ref[l] + d->left * 4;
        const int *m = p->mv[l] + d->left * 16 + 3;
        for (int y = 0; y < 4; y++) rc[CI(-1, y)] = r[1 + (y & 2)], mc[CI(-1, y)] = m[y * 4];
    }
    if (d->topleft >= 0) rc[CI(-1, -1)] = p->ref[l][d->topleft * 4 + 3], mc[CI(-1, -1)] = p->mv[l][d->topleft * 16 + 15];
    if (d->topright >= 0) rc[CI(4, -1)] = p->ref[l][d->topright * 4 + 2], mc[CI(4, -1)] = p->mv[l][d->topright * 16 + 12];
    if (d->p->cabac) {
        u8(*v)[2] = d->mvd_cache[l];
        memset(v, 0, 96);
        if (d->top >= 0) memcpy(v[CI(0, -1)], d->mvd[l][d->top * 16 + 12], 8);
        if (d->left >= 0)
            for (int y = 0; y < 4; y++) memcpy(v[CI(-1, y)], d->mvd[l][d->left * 16 + y * 4 + 3], 2);
    }
}

static inline int median(int a, int b, int c) { return imax(imin(a, b), imin(imax(a, b), c)); }
static inline int pack(int x, int y) { return (int)((u32)(u16)x | (u32)y << 16); }

/* The expected motion vector of a part w blocks wide (8.4.1.3). */
static int expected_mv(const H264 *d, int l, int x, int y, int w, int ref, int shape) {
    const i8 *rc = d->ref_cache[l];
    const int *mc = d->mv_cache[l];
    int a = CI(x - 1, y), b = CI(x, y - 1), c = CI(x + w, y - 1);
    if (rc[c] == -2) c = CI(x - 1, y - 1);
    int ra = rc[a], rb = rc[b], rcc = rc[c];
    if (shape == 1) { /* 16x8 */
        if (y == 0 && rb == ref) return mc[b];
        if (y != 0 && ra == ref) return mc[a];
    } else if (shape == 2) { /* 8x16 */
        if (x == 0 && ra == ref) return mc[a];
        if (x != 0 && rcc == ref) return mc[c];
    }
    if (rb == -2 && rcc == -2 && ra != -2) return mc[a];
    int same = (ra == ref) + (rb == ref) + (rcc == ref);
    if (same == 1) return ra == ref ? mc[a] : rb == ref ? mc[b] : mc[c];
    return pack(median((i16)mc[a], (i16)mc[b], (i16)mc[c]), median(mc[a] >> 16, mc[b] >> 16, mc[c] >> 16));
}

static void motion_fill(H264 *d, int l, int x, int y, int w, int h, int ref, int mv) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) d->ref_cache[l][CI(i, j)] = (i8)ref, d->mv_cache[l][CI(i, j)] = mv;
}

static void motion_store(H264 *d) {
    Pic *p = d->cur;
    for (int l = 0; l < 2; l++) {
        int *m = p->mv[l] + d->mb * 16;
        for (int y = 0; y < 4; y++) memcpy(m + y * 4, &d->mv_cache[l][CI(0, y)], 4 * sizeof(int));
        for (int k = 0; k < 4; k++) {
            int r = d->ref_cache[l][CI((k & 1) * 2, k & 2)];
            p->ref[l][d->mb * 4 + k] = (i8)r;
            p->refpic[l][d->mb * 4 + k] = (i8)(r < 0 ? -1 : d->list[l][r] - d->pics);
        }
        if (d->p->cabac)
            for (int y = 0; y < 4; y++) memcpy(d->mvd[l][d->mb * 16 + y * 4], d->mvd_cache[l][CI(0, y)], 8);
    }
}

static void motion_none(H264 *d) { /* an intra macroblock */
    Pic *p = d->cur;
    for (int l = 0; l < 2; l++) {
        memset(p->mv[l] + d->mb * 16, 0, 16 * sizeof(int));
        memset(p->ref[l] + d->mb * 4, -1, 4);
        memset(p->refpic[l] + d->mb * 4, -1, 4);
        if (d->p->cabac) memset(d->mvd[l][d->mb * 16], 0, 32);
    }
}

typedef struct {
    int ref[2][4];
    int mv[2][16];
} Direct;

/* Motion that is not sent but follows from the neighbours or from the
   picture in list 1 (8.4.1.2). */
static void direct_motion(H264 *d, Direct *o) {
    const Pic *col = d->list[1][0];
    int corner = d->s->direct_8x8;
    if (d->direct_spatial) {
        int ref[2], mv[2];
        for (int l = 0; l < 2; l++) {
            const i8 *rc = d->ref_cache[l];
            int a = rc[CI(-1, 0)], b = rc[CI(0, -1)], c = rc[CI(4, -1)];
            if (c == -2) c = rc[CI(-1, -1)];
            u32 r = (u32)(a < 0 ? -1 : a);
            if ((u32)(b < 0 ? -1 : b) < r) r = (u32)b;
            if ((u32)(c < 0 ? -1 : c) < r) r = (u32)c;
            ref[l] = (int)r;
        }
        int zero = ref[0] < 0 && ref[1] < 0;
        for (int l = 0; l < 2; l++) {
            mv[l] = ref[l] >= 0 ? expected_mv(d, l, 0, 0, 4, ref[l], 0) : 0;
            if (zero) ref[l] = 0, mv[l] = 0;
        }
        for (int l = 0; l < 2; l++)
            for (int k = 0; k < 4; k++) o->ref[l][k] = ref[l];
        for (int i = 0; i < 16; i++) {
            int x = i & 3, y = i >> 2, still = 0;
            int at = d->mb * 16 + (corner ? (x >> 1) * 3 + (y >> 1) * 12 : i), k = d->mb * 4 + (y & 2) + (x >> 1);
            if (d->col_short && !zero) {
                int l = col->ref[0][k] >= 0 ? 0 : 1;
                if (col->ref[l][k] == 0) {
                    int m = col->mv[l][at];
                    still = iabs((i16)m) <= 1 && iabs(m >> 16) <= 1;
                }
            }
            for (int l = 0; l < 2; l++) o->mv[l][i] = still && ref[l] == 0 ? 0 : mv[l];
        }
        return;
    }
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2, b8 = (y & 2) + (x >> 1);
        int at = d->mb * 16 + (corner ? (x >> 1) * 3 + (y >> 1) * 12 : i), k = d->mb * 4 + b8;
        int l = col->ref[0][k] >= 0 ? 0 : 1, r0 = 0, m = 0;
        if (col->ref[l][k] >= 0) {
            const Pic *wanted = &d->pics[col->refpic[l][k]];
            m = col->mv[l][at];
            for (int r = 0; r < d->refs[0]; r++)
                if (d->list[0][r] == wanted) {
                    r0 = r;
                    break;
                }
        }
        o->ref[0][b8] = r0;
        o->ref[1][b8] = 0;
        int scale = d->dist_scale[r0];
        if (scale == 9999) {
            o->mv[0][i] = m;
            o->mv[1][i] = 0;
        } else {
            int mx = (scale * (i16)m + 128) >> 8, my = (scale * (m >> 16) + 128) >> 8;
            o->mv[0][i] = pack(mx, my);
            o->mv[1][i] = pack(mx - (i16)m, my - (m >> 16));
        }
    }
}

static void direct_fill(H264 *d, const Direct *o, int l, int k) { /* 8x8 block k */
    for (int i = 0; i < 4; i++) {
        int x = (k & 1) * 2 + (i & 1), y = (k & 2) + (i >> 1);
        d->ref_cache[l][CI(x, y)] = (i8)o->ref[l][k];
        d->mv_cache[l][CI(x, y)] = o->mv[l][y * 4 + x];
    }
}

static int read_ref(H264 *d, int l, int x, int y) {
    int count = d->refs[l];
    if (d->p->cabac) {
        int a = CI(x - 1, y), b = CI(x, y - 1), n = 0;
        int inc = (d->ref_cache[l][a] > 0 && !d->direct_cache[a]) + 2 * (d->ref_cache[l][b] > 0 && !d->direct_cache[b]);
        if (count == 1) return 0;
        while (cabac(d, 54 + inc)) {
            inc = (inc >> 2) + 4;
            if (++n >= 32) return -1;
        }
        return n < count ? n : -1;
    }
    if (count == 1) return 0;
    if (count == 2) return !bits(&d->b, 1);
    u32 v = ue(&d->b);
    return v < (u32)count ? (int)v : -1;
}

static int cabac_mvd(H264 *d, int at, int sum) {
    if (!cabac(d, at + (sum > 2) + (sum > 32))) return 0;
    int v = 1, c = at + 3;
    while (v < 9 && cabac(d, c)) {
        if (v < 4) c++;
        v++;
    }
    if (v >= 9) {
        int k = 3;
        while (k < 20 && cabac_even(d)) v += 1 << k++;
        while (k--) v += cabac_even(d) << k;
    }
    return cabac_even(d) ? -v : v;
}

/* Read the motion vector of a part and put it in place. */
static void read_mv(H264 *d, int l, int x, int y, int w, int h, int ref, int shape) {
    int e = expected_mv(d, l, x, y, w, ref, shape), dx, dy;
    if (d->p->cabac) {
        u8(*v)[2] = d->mvd_cache[l];
        const u8 *a = v[CI(x - 1, y)], *b = v[CI(x, y - 1)];
        dx = cabac_mvd(d, 40, a[0] + b[0]);
        dy = cabac_mvd(d, 47, a[1] + b[1]);
        u8 ax = (u8)imin(iabs(dx), 100), ay = (u8)imin(iabs(dy), 100);
        for (int j = y; j < y + h; j++)
            for (int i = x; i < x + w; i++) v[CI(i, j)][0] = ax, v[CI(i, j)][1] = ay;
    } else {
        dx = se(&d->b);
        dy = se(&d->b);
    }
    motion_fill(d, l, x, y, w, h, ref, pack((i16)e + dx, (e >> 16) + dy));
}

/* -------------------------------------------------------- macroblocks */

static const u8 chroma_qps[52] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25,
                                  26, 27, 28, 29, 29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39};

static void set_qp(H264 *d, int qp) {
    d->qp[d->mb] = (u8)qp;
    for (int c = 0; c < 2; c++) d->qpc[c][d->mb] = chroma_qps[clip(qp + d->p->chroma_qp[c], 0, 51)];
}

static int same_slice(const H264 *d, int mb) { return mb >= 0 && d->slice_of[mb] == d->slice_no ? mb : -1; }

static void find_neighbours(H264 *d) {
    d->mbx = d->mb % d->mb_w;
    d->mby = d->mb / d->mb_w;
    d->left = d->mbx ? same_slice(d, d->mb - 1) : -1;
    d->top = same_slice(d, d->mb - d->mb_w);
    d->topleft = d->mbx ? same_slice(d, d->mb - d->mb_w - 1) : -1;
    d->topright = d->mbx < d->mb_w - 1 ? same_slice(d, d->mb - d->mb_w + 1) : -1;
}

static void begin_mb(H264 *d) {
    int mb = d->mb;
    d->slice_of[mb] = (u16)d->slice_no;
    d->kind[mb] = d->cbp[mb] = d->chroma_mode[mb] = d->dc_coded[mb] = d->direct[mb] = 0;
    memset(d->nnz + mb * 24, 0, 24);
    memset(d->ipm + mb * 16, 2, 16);
    d->alpha_off[mb] = (i8)d->filter_alpha;
    d->beta_off[mb] = (i8)d->filter_beta;
    d->no_filter[mb] = (u8)d->filter_idc;
    d->t8 = 0;
    d->mbs_done++;
}

static void skipped_mb(H264 *d) {
    begin_mb(d);
    d->kind[d->mb] = K_SKIP;
    set_qp(d, d->cur_qp);
    d->last_dqp = 0;
    motion_cache(d, 0);
    if (d->slice_type == 1) {
        motion_cache(d, 1);
        d->kind[d->mb] |= K_DIRECT;
        d->direct[d->mb] = 15;
        Direct o;
        direct_motion(d, &o);
        for (int l = 0; l < 2; l++)
            for (int k = 0; k < 4; k++) direct_fill(d, &o, l, k);
    } else {
        int a = CI(-1, 0), b = CI(0, -1), mv = 0;
        const i8 *rc = d->ref_cache[0];
        const int *mc = d->mv_cache[0];
        if (rc[a] != -2 && rc[b] != -2 && !(rc[a] == 0 && !mc[a]) && !(rc[b] == 0 && !mc[b])) mv = expected_mv(d, 0, 0, 0, 4, 0, 0);
        motion_fill(d, 0, 0, 0, 4, 4, 0, mv);
        motion_fill(d, 1, 0, 0, 4, 4, -1, 0);
    }
    motion_store(d);
    predict_inter(d);
}

static int cabac_intra_type(H264 *d, int at, int in_intra) {
    if (in_intra) {
        int a = d->left >= 0 && !(d->kind[d->left] & K_INXN), b = d->top >= 0 && !(d->kind[d->top] & K_INXN);
        if (!cabac(d, at + a + b)) return 0;
        at += 2;
    } else if (!cabac(d, at)) {
        return 0;
    }
    if (cabac_end(d)) return 25;
    int t = 1 + 12 * cabac(d, at + 1);
    if (cabac(d, at + 2)) t += 4 + 4 * cabac(d, at + 2 + in_intra);
    t += 2 * cabac(d, at + 3 + in_intra);
    t += cabac(d, at + 3 + 2 * in_intra);
    return t;
}

/* The type of a macroblock: 0-4 of P, 0-22 of B, 100 + intra types. */
static int read_mb_type(H264 *d) {
    if (!d->p->cabac) {
        u32 t = ue(&d->b);
        int own = d->slice_type == 2 ? 0 : d->slice_type == 0 ? 5 : 23;
        return t > 60 ? -1 : (int)t >= own ? 100 + (int)t - own : (int)t;
    }
    if (d->slice_type == 2) return 100 + cabac_intra_type(d, 3, 1);
    if (d->slice_type == 0) {
        if (cabac(d, 14)) return 100 + cabac_intra_type(d, 17, 0);
        if (!cabac(d, 15)) return 3 * cabac(d, 16);
        return 2 - cabac(d, 17);
    }
    int a = d->left >= 0 && !(d->kind[d->left] & K_DIRECT), b = d->top >= 0 && !(d->kind[d->top] & K_DIRECT);
    if (!cabac(d, 27 + a + b)) return 0;
    if (!cabac(d, 30)) return 1 + cabac(d, 32);
    int t = cabac(d, 31) << 3;
    t |= cabac(d, 32) << 2;
    t |= cabac(d, 32) << 1;
    t |= cabac(d, 32);
    if (t < 8) return t + 3;
    if (t == 13) return 100 + cabac_intra_type(d, 32, 0);
    if (t == 14) return 11;
    if (t == 15) return 22;
    return ((t << 1) | cabac(d, 32)) - 4;
}

static int read_sub_type(H264 *d) {
    if (!d->p->cabac) {
        u32 t = ue(&d->b);
        return t < (d->slice_type == 0 ? 4u : 13u) ? (int)t : -1;
    }
    if (d->slice_type == 0) return cabac(d, 21) ? 0 : !cabac(d, 22) ? 1 : cabac(d, 23) ? 2 : 3;
    if (!cabac(d, 36)) return 0;
    if (!cabac(d, 37)) return 1 + cabac(d, 39);
    int t = 3;
    if (cabac(d, 38)) {
        if (cabac(d, 39)) return 11 + cabac(d, 39);
        t += 4;
    }
    t += 2 * cabac(d, 39);
    return t + cabac(d, 39);
}

static int read_cbp(H264 *d, int intra4) {
    if (!d->p->cabac) {
        static const u8 in[48] = {47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46, 16, 3, 5, 10, 12, 19, 21, 26,
                                  28, 35, 37, 42, 44, 1, 2, 4, 8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41};
        static const u8 out[48] = {0, 16, 1, 2, 4, 8, 32, 3, 5, 10, 12, 15, 47, 7, 11, 13, 14, 6, 9, 31, 35, 37, 42, 44,
                                   33, 34, 36, 40, 39, 43, 45, 46, 17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41};
        u32 v = ue(&d->b);
        return v > 47 ? -1 : intra4 ? in[v] : out[v];
    }
    int l = d->left >= 0 ? d->cbp[d->left] : 15, t = d->top >= 0 ? d->cbp[d->top] : 15, c = 0;
    c |= cabac(d, 73 + !(l & 2) + 2 * !(t & 4));
    c |= cabac(d, 73 + !(c & 1) + 2 * !(t & 8)) << 1;
    c |= cabac(d, 73 + !(l & 8) + 2 * !(c & 1)) << 2;
    c |= cabac(d, 73 + !(c & 4) + 2 * !(c & 2)) << 3;
    l >>= 4;
    t >>= 4;
    if (!cabac(d, 77 + (l != 0) + 2 * (t != 0))) return c;
    return c | (1 + cabac(d, 81 + (l == 2) + 2 * (t == 2))) << 4;
}

static int raw_mb(H264 *d) { /* I_PCM: the samples themselves */
    Bits *b = &d->b;
    if (d->p->cabac) {
        const u8 *at = d->cp - d->extra / 8; /* (what was read ahead goes back) */
        b->pos = (u32)(at - b->p) * 8;
    } else {
        b->pos = (b->pos + 7) & ~7u;
    }
    if (b->pos + 384 * 8 > b->end + 8) return -1;
    const u8 *s = b->p + (b->pos >> 3);
    for (int c = 0; c < 3; c++) {
        int n = c ? 8 : 16, stride = c ? d->cstride : d->stride;
        u8 *dst = d->cur->plane[c] + d->mby * n * stride + d->mbx * n;
        for (int y = 0; y < n; y++, s += n) memcpy(dst + y * stride, s, (size_t)n);
    }
    b->pos += 384 * 8;
    if (d->p->cabac) cabac_start_at(d, s, d->cend);
    int mb = d->mb;
    d->kind[mb] = K_INTRA | K_PCM;
    memset(d->nnz + mb * 24, 16, 24);
    d->cbp[mb] = 0x2F;
    d->dc_coded[mb] = 7;
    set_qp(d, 0);
    d->last_dqp = 0;
    motion_none(d);
    return 0;
}

static int usable(const H264 *d, int mb) { /* may an intra macroblock be predicted from this one? */
    return mb >= 0 && (!d->p->constrained_intra || (d->kind[mb] & K_INTRA));
}

static int read_intra_modes(H264 *d) {
    i8 *m = d->ipm + d->mb * 16;
    const i8 *l = d->left >= 0 ? d->ipm + d->left * 16 : NULL, *t = d->top >= 0 ? d->ipm + d->top * 16 : NULL;
    int ul = usable(d, d->left), ut = usable(d, d->top), step = d->t8 ? 4 : 1;
    for (int i = 0; i < 16; i += step) {
        int x = block_x[i], y = block_y[i], sent;
        int a = x ? m[y * 4 + x - 1] : ul ? l[y * 4 + 3] : -1, b = y ? m[y * 4 - 4 + x] : ut ? t[12 + x] : -1;
        int mode = a < 0 || b < 0 ? 2 : imin(a, b);
        if (d->p->cabac) {
            if (!cabac(d, 68)) {
                sent = cabac(d, 69);
                sent |= cabac(d, 69) << 1;
                sent |= cabac(d, 69) << 2;
                mode = sent + (sent >= mode);
            }
        } else if (!bits(&d->b, 1)) {
            sent = (int)bits(&d->b, 3);
            mode = sent + (sent >= mode);
        }
        m[y * 4 + x] = (i8)mode;
        if (step == 4) m[y * 4 + x + 1] = m[y * 4 + x + 4] = m[y * 4 + x + 5] = (i8)mode;
    }
    return 0;
}

static int read_chroma_mode(H264 *d) {
    int m;
    if (d->p->cabac) {
        int a = d->left >= 0 && d->chroma_mode[d->left], b = d->top >= 0 && d->chroma_mode[d->top];
        m = !cabac(d, 64 + a + b) ? 0 : !cabac(d, 67) ? 1 : !cabac(d, 67) ? 2 : 3;
    } else {
        u32 v = ue(&d->b);
        if (v > 3) return -1;
        m = (int)v;
    }
    d->chroma_mode[d->mb] = (u8)m;
    int l = usable(d, d->left), t = usable(d, d->top);
    if ((m == 1 && !l) || (m == 2 && !t) || (m == 3 && !(l && t))) return -1;
    return 0;
}

static int read_dqp(H264 *d) {
    int v;
    if (d->p->cabac) {
        int c = d->last_dqp != 0, n = 0;
        while (cabac(d, 60 + c)) {
            c = 2 + (c >> 1);
            if (++n > 104) return -1;
        }
        v = n & 1 ? (n + 1) >> 1 : -(n >> 1);
    } else {
        v = se(&d->b);
    }
    if (v < -26 || v > 26) return -1;
    d->last_dqp = v;
    d->cur_qp = (d->cur_qp + v + 52) % 52;
    return 0;
}

/* Intra 4x4 / 8x8: predict a block, add its coefficients, go on to the next. */
static void intra_blocks(H264 *d) {
    u8 *dst = d->cur->plane[0] + d->mby * 16 * d->stride + d->mbx * 16, e[25];
    int left = usable(d, d->left), top = usable(d, d->top), corner = usable(d, d->topleft), right = usable(d, d->topright);
    const i8 *m = d->ipm + d->mb * 16;
    const u8 *nnz = d->nnz + d->mb * 24;
    if (d->t8) {
        for (int k = 0; k < 4; k++) {
            int x = k & 1, y = k >> 1;
            u8 *p = dst + y * 8 * d->stride + x * 8;
            int l = x || left, t = y || top, c = x ? (y ? 1 : top) : y ? left : corner, r = k == 0 ? top : k == 1 ? right : k == 2;
            edges8(e, p, d->stride, l, t, c, r);
            predict_block(p, d->stride, e, 8, m[y * 8 + x * 2], l, t);
            if ((d->cbp[d->mb] >> k) & 1) add8(p, d->stride, d->coef + k * 64);
        }
        return;
    }
    for (int i = 0; i < 16; i++) {
        int x = block_x[i], y = block_y[i];
        u8 *p = dst + y * 4 * d->stride + x * 4;
        int l = x || left, t = y || top;
        int r = !y ? (x < 3 ? top : right) : x != 3 && !(x == 1 && (y & 1));
        edges4(e, p, d->stride, l, t, r);
        if (l && t) e[4] = p[-d->stride - 1];
        predict_block(p, d->stride, e, 4, m[y * 4 + x], l, t);
        if (nnz[y * 4 + x]) add4(p, d->stride, d->coef + i * 16);
    }
}

/* Do the intra modes only use neighbours that are there? */
static int modes_ok(const H264 *d) {
    int left = usable(d, d->left), top = usable(d, d->top);
    const i8 *m = d->ipm + d->mb * 16;
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2, mode = m[i];
        int l = x || left, t = y || top;
        if (d->t8 ? (x & 1) || (y & 1) : 0) continue;
        if ((mode == 0 || mode == 3 || mode == 7) && !t) return 0;
        if ((mode == 1 || mode == 8) && !l) return 0;
        if (mode >= 4 && mode <= 6 && !(l && t)) return 0;
    }
    return 1;
}

/* Which lists the two halves of types 1-21 use (bit 0: list 0, bit 1: list 1). */
static const u8 b_lists[22][2] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {1, 1}, {1, 1}, {2, 2}, {2, 2}, {1, 2}, {1, 2}, {2, 1},
                                  {2, 1}, {1, 3}, {1, 3}, {2, 3}, {2, 3}, {3, 1}, {3, 1}, {3, 2}, {3, 2}, {3, 3}, {3, 3}};
static const u8 b_sub_lists[13] = {0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3};
static const u8 b_sub_shape[13] = {0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3}; /* 8x8, 8x4, 4x8, 4x4 */

static int macroblock(H264 *d) { /* 7.3.5 */
    begin_mb(d);
    int mb = d->mb, type = read_mb_type(d), cbp = -1, i16_mode = 0, may_t8 = d->p->t8x8;
    if (type < 0) return -1;
    if (type >= 100) {
        type -= 100;
        if (type == 25) return raw_mb(d);
        if (type > 25) return -1;
        d->kind[mb] = type ? K_INTRA | K_I16 : K_INTRA | K_INXN;
        motion_none(d);
        if (!type) {
            if (may_t8) {
                d->t8 = d->p->cabac ? cabac(d, 399 + (d->left >= 0 && (d->kind[d->left] & K_T8)) + (d->top >= 0 && (d->kind[d->top] & K_T8))) : (int)bits(&d->b, 1);
                may_t8 = 0;
            }
            read_intra_modes(d);
            if (!modes_ok(d)) return -1;
        } else {
            may_t8 = 0;
            i16_mode = (type - 1) & 3;
            cbp = ((type - 1) / 4 % 3) << 4 | (type >= 13 ? 15 : 0);
            int l = usable(d, d->left), t = usable(d, d->top);
            if ((i16_mode == 0 && !t) || (i16_mode == 1 && !l) || (i16_mode == 3 && !(l && t))) return -1;
        }
        if (read_chroma_mode(d)) return -1;
    } else {
        int bi = d->slice_type == 1;
        motion_cache(d, 0);
        if (bi) motion_cache(d, 1);
        else motion_fill(d, 1, 0, 0, 4, 4, -1, 0);
        if (bi && d->p->cabac) { /* (refs of direct blocks count as 0) */
            memset(d->direct_cache, 0, sizeof(d->direct_cache));
            if (d->top >= 0)
                for (int x = 0; x < 4; x++) d->direct_cache[CI(x, -1)] = (d->direct[d->top] >> (2 + (x >> 1))) & 1;
            if (d->left >= 0)
                for (int y = 0; y < 4; y++) d->direct_cache[CI(-1, y)] = (d->direct[d->left] >> (1 + (y & 2))) & 1;
        } else if (d->p->cabac) {
            memset(d->direct_cache, 0, sizeof(d->direct_cache));
        }
        if (bi && type == 0) { /* B_Direct_16x16 */
            Direct o;
            direct_motion(d, &o);
            for (int l = 0; l < 2; l++)
                for (int k = 0; k < 4; k++) direct_fill(d, &o, l, k);
            d->kind[mb] = K_DIRECT;
            d->direct[mb] = 15;
            may_t8 = may_t8 && d->s->direct_8x8;
        } else if (bi ? type == 22 : type >= 3) { /* four 8x8 blocks */
            int sub[4], lists[4], shape[4], ref[2][4], any_direct = 0;
            Direct o;
            for (int k = 0; k < 4; k++) {
                sub[k] = read_sub_type(d);
                if (sub[k] < 0) return -1;
                lists[k] = bi ? b_sub_lists[sub[k]] : 1;
                shape[k] = bi ? b_sub_shape[sub[k]] : sub[k];
                if (bi && !sub[k]) {
                    any_direct = 1;
                    d->direct[mb] |= (u8)(1 << k);
                    if (!d->s->direct_8x8) may_t8 = 0;
                } else if (shape[k]) {
                    may_t8 = 0;
                }
            }
            if (any_direct) direct_motion(d, &o);
            for (int l = 0; l < 1 + bi; l++) {
                for (int k = 0; k < 4; k++) {
                    int x = (k & 1) * 2, y = k & 2, is_direct = (d->direct[mb] >> k) & 1;
                    ref[l][k] = -1;
                    if ((lists[k] >> l) & 1) {
                        ref[l][k] = !bi && type == 4 ? 0 : read_ref(d, l, x, y);
                        if (ref[l][k] < 0) return -1;
                    }
                    /* (the next one's context looks at it) */
                    for (int i = 0; i < 4; i++) {
                        int at = CI(x + (i & 1), y + (i >> 1));
                        d->ref_cache[l][at] = (i8)ref[l][k];
                        d->direct_cache[at] = (u8)is_direct;
                    }
                }
                for (int y = 0; y < 4; y++) memset(&d->ref_cache[l][CI(0, y)], -2, 4);
            }
            for (int l = 0; l < 1 + bi; l++)
                for (int k = 0; k < 4; k++) {
                    int x = (k & 1) * 2, y = k & 2, r = ref[l][k];
                    if ((d->direct[mb] >> k) & 1) {
                        direct_fill(d, &o, l, k);
                        continue;
                    }
                    if (r < 0) {
                        motion_fill(d, l, x, y, 2, 2, -1, 0);
                        continue;
                    }
                    if (shape[k] == 0) read_mv(d, l, x, y, 2, 2, r, 0);
                    else if (shape[k] == 1) read_mv(d, l, x, y, 2, 1, r, 0), read_mv(d, l, x, y + 1, 2, 1, r, 0);
                    else if (shape[k] == 2) read_mv(d, l, x, y, 1, 2, r, 0), read_mv(d, l, x + 1, y, 1, 2, r, 0);
                    else
                        for (int i = 0; i < 4; i++) read_mv(d, l, x + (i & 1), y + (i >> 1), 1, 1, r, 0);
                }
        } else { /* one part, or two halves */
            int shape = bi ? (type <= 3 ? 0 : type & 1 ? 2 : 1) : type, parts = shape ? 2 : 1, ref[2][2];
            int w = shape == 2 ? 2 : 4, h = shape == 1 ? 2 : 4;
            for (int l = 0; l < 1 + bi; l++) {
                for (int k = 0; k < parts; k++) {
                    int x = shape == 2 ? k * 2 : 0, y = shape == 1 ? k * 2 : 0;
                    ref[l][k] = -1;
                    if (!bi || ((b_lists[type][k] >> l) & 1)) {
                        ref[l][k] = read_ref(d, l, x, y);
                        if (ref[l][k] < 0) return -1;
                    }
                    for (int j = y; j < y + h; j++) memset(&d->ref_cache[l][CI(x, j)], ref[l][k], (size_t)w);
                }
                for (int y = 0; y < 4; y++) memset(&d->ref_cache[l][CI(0, y)], -2, 4);
            }
            for (int l = 0; l < 1 + bi; l++)
                for (int k = 0; k < parts; k++) {
                    int x = shape == 2 ? k * 2 : 0, y = shape == 1 ? k * 2 : 0;
                    if (ref[l][k] < 0) motion_fill(d, l, x, y, w, h, -1, 0);
                    else read_mv(d, l, x, y, w, h, ref[l][k], shape);
                }
        }
        motion_store(d);
    }
    if (cbp < 0) {
        cbp = read_cbp(d, (d->kind[mb] & K_INTRA) != 0);
        if (cbp < 0) return -1;
        if ((cbp & 15) && may_t8)
            d->t8 = d->p->cabac ? cabac(d, 399 + (d->left >= 0 && (d->kind[d->left] & K_T8)) + (d->top >= 0 && (d->kind[d->top] & K_T8))) : (int)bits(&d->b, 1);
    }
    if (d->t8) d->kind[mb] |= K_T8;
    d->cbp[mb] = (u8)cbp;
    if (cbp || (d->kind[mb] & K_I16)) {
        if (read_dqp(d)) return -1;
        set_qp(d, d->cur_qp);
        if (read_coefficients(d, cbp)) {
            memset(d->coef, 0, sizeof(d->coef));
            memset(d->dc, 0, sizeof(d->dc));
            return -1;
        }
    } else {
        d->last_dqp = 0;
        set_qp(d, d->cur_qp);
    }
    if (d->kind[mb] & K_INTRA) {
        int l = usable(d, d->left), t = usable(d, d->top);
        if (d->kind[mb] & K_I16) {
            predict16(d->cur->plane[0] + d->mby * 16 * d->stride + d->mbx * 16, d->stride, i16_mode, l, t);
            if (d->dc_coded[mb] & 1) luma_dc(d);
            if ((d->dc_coded[mb] & 1) || (cbp & 15)) add_luma(d);
        } else {
            intra_blocks(d);
        }
        for (int c = 1; c < 3; c++) predict_chroma(d->cur->plane[c] + d->mby * 8 * d->cstride + d->mbx * 8, d->cstride, d->chroma_mode[mb], l, t);
    } else {
        predict_inter(d);
        if (cbp & 15) add_luma(d);
    }
    if (cbp & 0x30) add_chroma(d);
    return 0;
}

static int slice_data(H264 *d) { /* 7.3.4 */
    Bits *b = &d->b;
    int inter = d->slice_type != 2;
    d->last_dqp = 0;
    if (d->p->cabac) {
        b->pos = (b->pos + 7) & ~7u;
        cabac_contexts(d);
        cabac_start_at(d, b->p + (b->pos >> 3), b->p + ((b->end + 8) >> 3));
        for (; d->mb < d->mbs; d->mb++) {
            find_neighbours(d);
            int skip = 0;
            if (inter) {
                int a = d->left >= 0 && !(d->kind[d->left] & K_SKIP), t = d->top >= 0 && !(d->kind[d->top] & K_SKIP);
                skip = cabac(d, (d->slice_type == 1 ? 24 : 11) + a + t);
            }
            if (skip) skipped_mb(d);
            else if (macroblock(d)) return fail(d, "damaged video data");
            if (d->cp > d->cend + 16) return fail(d, "the video data ends too early");
            if (cabac_end(d)) {
                d->mb++;
                return 0;
            }
        }
        return 0;
    }
    while (d->mb < d->mbs) {
        if (inter) {
            u32 run = ue(b);
            if (run > (u32)(d->mbs - d->mb)) return fail(d, "damaged video data");
            for (; run; run--, d->mb++) {
                find_neighbours(d);
                skipped_mb(d);
            }
            if (d->mb >= d->mbs || b->pos >= b->end) return 0;
        }
        find_neighbours(d);
        if (macroblock(d)) return fail(d, "damaged video data");
        d->mb++;
        if (b->pos > b->end) return fail(d, "the video data ends too early");
        if (b->pos == b->end) return 0;
    }
    return 0;
}

/* ----------------------------------------------- the deblocking filter */

static const u8 alphas[52] = {0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  4,  4,  5,  6,  7,  8,   9,   10,  12,  13,
                              15, 17, 20, 22, 25, 28, 32, 36, 40, 45, 50, 56, 63, 71, 80, 90, 101, 113, 127, 144, 162, 182, 203, 226, 255, 255};
static const u8 betas[52] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,  0,  2,  2,  2,  3,  3,  3,  3,  4,  4,  4,
                             6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18};
static const u8 tc0s[52][3] = {{0, 0, 0},   {0, 0, 0},   {0, 0, 0},   {0, 0, 0},   {0, 0, 0},    {0, 0, 0},    {0, 0, 0},    {0, 0, 0},   {0, 0, 0},
                               {0, 0, 0},   {0, 0, 0},   {0, 0, 0},   {0, 0, 0},   {0, 0, 0},    {0, 0, 0},    {0, 0, 0},    {0, 0, 0},   {0, 0, 1},
                               {0, 0, 1},   {0, 0, 1},   {0, 0, 1},   {0, 1, 1},   {0, 1, 1},    {1, 1, 1},    {1, 1, 1},    {1, 1, 1},   {1, 1, 1},
                               {1, 1, 2},   {1, 1, 2},   {1, 1, 2},   {1, 1, 2},   {1, 2, 3},    {1, 2, 3},    {2, 2, 3},    {2, 2, 4},   {2, 3, 4},
                               {2, 3, 4},   {3, 3, 5},   {3, 4, 6},   {3, 4, 6},   {4, 5, 7},    {4, 5, 8},    {4, 6, 9},    {5, 7, 10},  {6, 8, 11},
                               {6, 8, 13},  {7, 10, 14}, {8, 11, 16}, {9, 12, 18}, {10, 13, 20}, {11, 15, 23}, {13, 17, 25}};

/* Filter an edge of 16 (luma) or 8 (chroma) pixels; `across` steps over it,
   `along` follows it. s: the four strengths along it (8.7.2). */
static void filter_edge(u8 *p, int across, int along, const u8 *s, int qp, int alpha_off, int beta_off, int chroma) {
    int ia = clip(qp + alpha_off, 0, 51), alpha = alphas[ia], beta = betas[clip(qp + beta_off, 0, 51)];
    if (!alpha || !beta) return;
    int each = chroma ? 2 : 4;
    for (int k = 0; k < 4; k++) {
        if (!s[k]) {
            p += each * along;
            continue;
        }
        int tc0 = s[k] < 4 ? tc0s[ia][s[k] - 1] : 0;
        for (int i = 0; i < each; i++, p += along) {
            int p0 = p[-across], p1 = p[-2 * across], q0 = p[0], q1 = p[across];
            if (iabs(p0 - q0) >= alpha || iabs(p1 - p0) >= beta || iabs(q1 - q0) >= beta) continue;
            if (chroma) {
                if (s[k] == 4) {
                    p[-across] = (u8)((2 * p1 + p0 + q1 + 2) >> 2);
                    p[0] = (u8)((2 * q1 + q0 + p1 + 2) >> 2);
                } else {
                    int tc = tc0 + 1, delta = clip(((q0 - p0) * 4 + p1 - q1 + 4) >> 3, -tc, tc);
                    p[-across] = clip8(p0 + delta);
                    p[0] = clip8(q0 - delta);
                }
                continue;
            }
            int p2 = p[-3 * across], q2 = p[2 * across], ap = iabs(p2 - p0) < beta, aq = iabs(q2 - q0) < beta;
            if (s[k] == 4) {
                int strong = iabs(p0 - q0) < (alpha >> 2) + 2;
                if (strong && ap) {
                    int p3 = p[-4 * across];
                    p[-across] = (u8)((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
                    p[-2 * across] = (u8)((p2 + p1 + p0 + q0 + 2) >> 2);
                    p[-3 * across] = (u8)((2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
                } else {
                    p[-across] = (u8)((2 * p1 + p0 + q1 + 2) >> 2);
                }
                if (strong && aq) {
                    int q3 = p[3 * across];
                    p[0] = (u8)((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
                    p[across] = (u8)((p0 + q0 + q1 + q2 + 2) >> 2);
                    p[2 * across] = (u8)((2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3);
                } else {
                    p[0] = (u8)((2 * q1 + q0 + p1 + 2) >> 2);
                }
            } else {
                int tc = tc0 + ap + aq, delta = clip(((q0 - p0) * 4 + p1 - q1 + 4) >> 3, -tc, tc);
                p[-across] = clip8(p0 + delta);
                p[0] = clip8(q0 - delta);
                if (ap) p[-2 * across] = (u8)(p1 + clip((p2 + ((p0 + q0 + 1) >> 1) - 2 * p1) >> 1, -tc0, tc0));
                if (aq) p[across] = (u8)(q1 + clip((q2 + ((p0 + q0 + 1) >> 1) - 2 * q1) >> 1, -tc0, tc0));
            }
        }
    }
}

static inline int far_apart(int a, int b) { return iabs((i16)a - (i16)b) >= 4 || iabs((a >> 16) - (b >> 16)) >= 4; }

/* Does the motion differ between block a and block b (numbers of 4x4 blocks in the picture)? */
static int motion_differs(const Pic *p, int a, int b) {
    int a8 = (a & ~15) / 4 + ((a >> 2) & 2) + ((a >> 1) & 1), b8 = (b & ~15) / 4 + ((b >> 2) & 2) + ((b >> 1) & 1);
    int a0 = p->refpic[0][a8], a1 = p->refpic[1][a8], b0 = p->refpic[0][b8], b1 = p->refpic[1][b8];
    const int *m0 = p->mv[0], *m1 = p->mv[1];
    if (a0 == b0 && a1 == b1) {
        int straight = far_apart(m0[a], m0[b]) || far_apart(m1[a], m1[b]);
        if (!straight || a0 != a1) return straight;
        return far_apart(m0[a], m1[b]) || far_apart(m1[a], m0[b]);
    }
    if (a0 == b1 && a1 == b0) return far_apart(m0[a], m1[b]) || far_apart(m1[a], m0[b]);
    return 1;
}

static void filter_mb(H264 *d, int mb) {
    int idc = d->no_filter[mb];
    if (idc == 1) return;
    int x = mb % d->mb_w, y = mb / d->mb_w;
    const Pic *pic = d->cur;
    u8 *luma = pic->plane[0] + y * 16 * d->stride + x * 16;
    u8 *chroma[2] = {pic->plane[1] + y * 8 * d->cstride + x * 8, pic->plane[2] + y * 8 * d->cstride + x * 8};
    int kind = d->kind[mb], ao = d->alpha_off[mb], bo = d->beta_off[mb];
    u8 full[2][16]; /* which blocks have coefficients: here, and in the neighbour */
#define FILLED(to, of)                                                                                                   \
    do {                                                                                                                 \
        const u8 *n_ = d->nnz + (of) * 24;                                                                               \
        if (d->kind[of] & K_T8)                                                                                          \
            for (int i = 0; i < 16; i++) {                                                                               \
                int c_ = (i & 8) + (i & 2);                                                                              \
                to[i] = n_[c_] | n_[c_ + 1] | n_[c_ + 4] | n_[c_ + 5];                                                   \
            }                                                                                                            \
        else memcpy(to, n_, 16);                                                                                         \
    } while (0)
    if (!(kind & K_INTRA)) FILLED(full[0], mb);
    for (int dir = 0; dir < 2; dir++) { /* upright edges, then level ones */
        int near = dir ? (y ? mb - d->mb_w : -1) : (x ? mb - 1 : -1);
        if (near >= 0 && idc == 2 && d->slice_of[near] != d->slice_of[mb]) near = -1;
        for (int e = near < 0; e < 4; e++) {
            if ((e & 1) && (kind & K_T8)) continue;
            u8 s[4];
            int other = e ? mb : near;
            if ((kind | d->kind[other]) & K_INTRA) {
                memset(s, e ? 3 : 4, 4);
            } else {
                if (!e) FILLED(full[1], near);
                const u8 *of = full[!e];
                int any = 0;
                for (int i = 0; i < 4; i++) {
                    int q = dir ? e * 4 + i : i * 4 + e, p = dir ? ((e + 3) & 3) * 4 + i : i * 4 + ((e + 3) & 3);
                    s[i] = full[0][q] || of[p] ? 2 : (u8)motion_differs(pic, other * 16 + p, mb * 16 + q);
                    any |= s[i];
                }
                if (!any) continue;
            }
            int across = dir ? d->stride : 1, along = dir ? 1 : d->stride;
            filter_edge(luma + e * 4 * across, across, along, s, (d->qp[mb] + d->qp[other] + 1) >> 1, ao, bo, 0);
            if (e & 1) continue;
            across = dir ? d->cstride : 1;
            along = dir ? 1 : d->cstride;
            for (int c = 0; c < 2; c++) filter_edge(chroma[c] + e * 2 * across, across, along, s, (d->qpc[c][mb] + d->qpc[c][other] + 1) >> 1, ao, bo, 1);
        }
    }
#undef FILLED
}

/* ------------------------------------------------------------- pictures */

static void pictures_free(H264 *d) {
    for (int i = 0; i < MAX_PICS; i++) {
        free(d->pics[i].memory);
        memset(&d->pics[i], 0, sizeof(Pic));
    }
    free(d->slice_of);
    d->slice_of = NULL;
    d->cur = NULL;
    d->mbs = 0;
}

static int pictures_make(H264 *d, const Sps *s) { /* what a size needs (each picture's own memory comes when it is first used) */
    pictures_free(d);
    d->mb_w = s->mb_w;
    d->mb_h = s->mb_h;
    int n = d->mbs = s->mb_w * s->mb_h;
    d->stride = s->mb_w * 16;
    d->cstride = s->mb_w * 8;
    size_t each = 2 + 10 + 3 + 24 + 16 + 64;
    u8 *m = calloc((size_t)n + 8, each);
    if (!m) {
        d->mbs = 0;
        return fail(d, "not enough memory for this video");
    }
    d->slice_of = (u16 *)(void *)m;
    m += 2 * n;
    u8 **bytes[] = {&d->kind, &d->cbp, &d->qp, &d->qpc[0], &d->qpc[1], &d->chroma_mode, &d->dc_coded, &d->direct, &d->no_filter, (u8 **)(void *)&d->alpha_off, (u8 **)(void *)&d->beta_off};
    for (size_t i = 0; i < sizeof(bytes) / sizeof(bytes[0]); i++, m += n) *bytes[i] = m;
    d->nnz = m;
    m += 24 * n;
    d->ipm = (i8 *)m;
    m += 16 * n;
    for (int l = 0; l < 2; l++, m += 32 * n) d->mvd[l] = (u8(*)[2])(void *)m;
    return 0;
}

static Pic *picture_new(H264 *d) {
    Pic *p = NULL;
    for (int i = 0; i < MAX_PICS && !p; i++)
        if (!d->pics[i].state && !d->pics[i].waiting && !d->pics[i].held && &d->pics[i] != d->cur) p = &d->pics[i];
    if (!p) return NULL;
    size_t luma = (size_t)d->mbs * 256, blocks = (size_t)d->mbs * 16;
    if (!p->memory) {
        p->memory = malloc(luma * 3 / 2 + blocks * 2 * sizeof(int) + (size_t)d->mbs * 16 + 64);
        if (!p->memory) return NULL;
        u8 *m = p->memory;
        p->plane[0] = m;
        p->plane[1] = m + luma;
        p->plane[2] = m + luma + luma / 4;
        m += luma * 3 / 2;
        p->mv[0] = (int *)(void *)m;
        p->mv[1] = p->mv[0] + blocks;
        m += blocks * 2 * sizeof(int);
        for (int l = 0; l < 2; l++) {
            p->ref[l] = (i8 *)m;
            p->refpic[l] = (i8 *)m + d->mbs * 4;
            m += d->mbs * 8;
        }
        memset(p->plane[0], 16, luma);
        memset(p->plane[1], 128, luma / 2);
    }
    memset(p->mv[0], 0, blocks * 2 * sizeof(int));
    memset(p->ref[0], -1, (size_t)d->mbs * 16);
    p->poc = 0;
    p->epoch = d->epoch;
    return p;
}

/* Only so many may be kept for reference: the oldest goes (8.2.5.3). */
static void sliding_window(H264 *d) {
    int n = 0;
    Pic *oldest = NULL;
    int max = 1 << d->s->log2_frame_num;
    for (int i = 0; i < MAX_PICS; i++) {
        Pic *p = &d->pics[i];
        if (!p->state || p == d->cur) continue;
        n++;
        if (p->state == 1) {
            p->pic_num = p->frame_num > d->frame_num ? p->frame_num - max : p->frame_num;
            if (!oldest || p->pic_num < oldest->pic_num) oldest = p;
        }
    }
    if (n >= imax(d->s->ref_frames, 1) && oldest) oldest->state = 0;
}

static void mark_references(H264 *d) { /* 8.2.5 */
    Pic *cur = d->cur;
    d->had_mmco5 = 0;
    if (!d->cur_ref_idc) return;
    if (d->cur_idr) {
        cur->state = d->long_reference ? 2 : 1;
        cur->long_idx = 0;
        return;
    }
    if (d->mmcos < 0) {
        sliding_window(d);
        cur->state = 1;
        return;
    }
    cur->state = 1;
    int max = 1 << d->s->log2_frame_num;
    for (int k = 0; k < d->mmcos; k++) {
        int op = d->mmco[k][0], a = d->mmco[k][1], b = d->mmco[k][2];
        for (int i = 0; i < MAX_PICS; i++) {
            Pic *p = &d->pics[i];
            if (!p->state || p == cur) continue;
            int num = p->frame_num > d->frame_num ? p->frame_num - max : p->frame_num;
            if (op == 1 && p->state == 1 && num == d->frame_num - (a + 1)) p->state = 0;
            else if (op == 2 && p->state == 2 && p->long_idx == a) p->state = 0;
            else if (op == 3 && p->state == 2 && p->long_idx == b) p->state = 0;
            else if (op == 4 && p->state == 2 && p->long_idx >= a) p->state = 0;
            else if (op == 5) p->state = 0;
            else if (op == 6 && p->state == 2 && p->long_idx == a) p->state = 0;
        }
        if (op == 3)
            for (int i = 0; i < MAX_PICS; i++) {
                Pic *p = &d->pics[i];
                int num = p->frame_num > d->frame_num ? p->frame_num - max : p->frame_num;
                if (p != cur && p->state == 1 && num == d->frame_num - (a + 1)) p->state = 2, p->long_idx = b;
            }
        if (op == 5) d->had_mmco5 = 1;
        if (op == 6) cur->state = 2, cur->long_idx = a;
    }
}

static void picture_finish(H264 *d) {
    Pic *cur = d->cur;
    if (!cur) return;
    if (d->mbs_done < d->mbs) { /* parts are missing: take them from the picture before */
        const Pic *from = NULL;
        for (int i = 0; i < MAX_PICS; i++) {
            const Pic *p = &d->pics[i];
            if (p != cur && p->state && (!from || iabs(p->poc - cur->poc) < iabs(from->poc - cur->poc))) from = p;
        }
        for (int mb = 0; mb < d->mbs; mb++) {
            if (d->slice_of[mb] != 0xFFFF) continue;
            d->no_filter[mb] = 1;
            d->kind[mb] = 0;
            int x = mb % d->mb_w, y = mb / d->mb_w;
            if (from)
                for (int c = 0; c < 3; c++) {
                    int n = c ? 8 : 16, stride = c ? d->cstride : d->stride;
                    for (int j = 0; j < n; j++) memcpy(cur->plane[c] + (y * n + j) * stride + x * n, from->plane[c] + (y * n + j) * stride + x * n, (size_t)n);
                }
        }
    }
    for (int mb = 0; mb < d->mbs; mb++) filter_mb(d, mb);
    mark_references(d);
    if (d->had_mmco5) {
        d->epoch++;
        cur->epoch = d->epoch;
        cur->poc = 0;
        cur->frame_num = 0;
        d->prev_frame_num = d->prev_frame_num_offset = 0;
    } else {
        d->prev_frame_num = d->frame_num;
        d->prev_frame_num_offset = d->frame_num_offset;
    }
    if (d->cur_ref_idc) {
        d->prev_ref_frame_num = d->had_mmco5 ? 0 : d->frame_num;
        if (d->had_mmco5) d->prev_poc_msb = d->prev_poc_lsb = 0;
    }
    cur->waiting = 1;
    d->cur = NULL;
}

static int picture_order(H264 *d, int ref_idc, int idr, int lsb, int delta_bottom, const int *delta) { /* 8.2.1 */
    const Sps *s = d->s;
    int top, bottom, max_frame = 1 << s->log2_frame_num;
    if (s->poc_type == 0) {
        int max = 1 << s->log2_poc_lsb, msb;
        if (idr) d->prev_poc_msb = d->prev_poc_lsb = 0;
        if (lsb < d->prev_poc_lsb && d->prev_poc_lsb - lsb >= max / 2) msb = d->prev_poc_msb + max;
        else if (lsb > d->prev_poc_lsb && lsb - d->prev_poc_lsb > max / 2) msb = d->prev_poc_msb - max;
        else msb = d->prev_poc_msb;
        top = msb + lsb;
        bottom = top + delta_bottom;
        if (ref_idc) {
            d->prev_poc_msb = msb;
            d->prev_poc_lsb = lsb;
        }
        return imin(top, bottom);
    }
    d->frame_num_offset = idr ? 0 : d->prev_frame_num > d->frame_num ? d->prev_frame_num_offset + max_frame : d->prev_frame_num_offset;
    if (s->poc_type == 2) return idr ? 0 : 2 * (d->frame_num_offset + d->frame_num) - !ref_idc;
    int abs_num = s->poc_cycle ? d->frame_num_offset + d->frame_num : 0, expected = 0, sum = 0;
    if (!ref_idc && abs_num > 0) abs_num--;
    for (int i = 0; i < s->poc_cycle; i++) sum += s->offset_ref[i];
    if (abs_num > 0) {
        expected = (abs_num - 1) / s->poc_cycle * sum;
        for (int i = 0; i <= (abs_num - 1) % s->poc_cycle; i++) expected += s->offset_ref[i];
    }
    if (!ref_idc) expected += s->offset_non_ref;
    top = expected + delta[0];
    bottom = top + s->offset_top_bottom + delta[1];
    return imin(top, bottom);
}

/* Frame numbers that were left out: pictures that only count (8.2.5.2). */
static void fill_gap(H264 *d) {
    int max = 1 << d->s->log2_frame_num, now = d->frame_num;
    int missing = (now - d->prev_ref_frame_num - 1 + max) % max;
    if (missing > d->s->ref_frames) {
        d->prev_ref_frame_num = (now - d->s->ref_frames - 1 + max) % max;
        missing = d->s->ref_frames;
    }
    Pic *last = NULL;
    for (int i = 0; i < MAX_PICS; i++)
        if (d->pics[i].state == 1 && d->pics[i].frame_num == d->prev_ref_frame_num) last = &d->pics[i];
    for (; missing > 0; missing--) {
        d->frame_num = (d->prev_ref_frame_num + 1) % max;
        sliding_window(d);
        Pic *p = picture_new(d);
        if (!p) break;
        if (last) memcpy(p->plane[0], last->plane[0], (size_t)d->mbs * 384);
        p->state = 1;
        p->frame_num = d->frame_num;
        if (d->prev_frame_num > d->frame_num) d->prev_frame_num_offset += max;
        d->prev_ref_frame_num = d->prev_frame_num = d->frame_num;
        last = p;
    }
    d->frame_num = now;
}

static void sort_list(Pic **l, int n, int by, int down) { /* by: 0 pic_num, 1 long_idx, 2 poc */
    for (int i = 1; i < n; i++) {
        Pic *p = l[i];
        int k = by == 0 ? p->pic_num : by == 1 ? p->long_idx : p->poc, j = i;
        for (; j > 0; j--) {
            const Pic *q = l[j - 1];
            int v = by == 0 ? q->pic_num : by == 1 ? q->long_idx : q->poc;
            if (down ? v >= k : v <= k) break;
            l[j] = l[j - 1];
        }
        l[j] = p;
    }
}

static void first_lists(H264 *d) { /* 8.2.4.2 */
    Pic *shorts[MAX_PICS], *longs[MAX_PICS], *l0[2 * MAX_PICS], *l1[2 * MAX_PICS];
    int ns = 0, nl = 0, max = 1 << d->s->log2_frame_num, n0 = 0, n1 = 0;
    for (int i = 0; i < MAX_PICS; i++) {
        Pic *p = &d->pics[i];
        if (p == d->cur || !p->state) continue;
        if (p->state == 1) {
            p->pic_num = p->frame_num > d->frame_num ? p->frame_num - max : p->frame_num;
            shorts[ns++] = p;
        } else {
            longs[nl++] = p;
        }
    }
    sort_list(longs, nl, 1, 0);
    memset(d->list, 0, sizeof(d->list));
    if (d->slice_type == 0) {
        sort_list(shorts, ns, 0, 1);
        for (int i = 0; i < ns; i++) l0[n0++] = shorts[i];
        for (int i = 0; i < nl; i++) l0[n0++] = longs[i];
    } else {
        sort_list(shorts, ns, 2, 0);
        int before = 0, now = d->cur->poc;
        while (before < ns && shorts[before]->poc < now) before++;
        for (int i = before - 1; i >= 0; i--) l0[n0++] = shorts[i];
        for (int i = before; i < ns; i++) l0[n0++] = shorts[i], l1[n1++] = shorts[i];
        for (int i = before - 1; i >= 0; i--) l1[n1++] = shorts[i];
        for (int i = 0; i < nl; i++) l0[n0++] = longs[i], l1[n1++] = longs[i];
        if (n1 > 1 && !memcmp(l0, l1, (size_t)n1 * sizeof(Pic *))) {
            Pic *t = l1[0];
            l1[0] = l1[1];
            l1[1] = t;
        }
        for (int i = 0; i < n1 && i < d->refs[1]; i++) d->list[1][i] = l1[i];
    }
    for (int i = 0; i < n0 && i < d->refs[0]; i++) d->list[0][i] = l0[i];
}

static int change_lists(H264 *d, Bits *b) { /* 7.3.3.1, 8.2.4.3 */
    int max = 1 << d->s->log2_frame_num;
    for (int l = 0; l < 1 + (d->slice_type == 1); l++) {
        if (!bits(b, 1)) continue;
        int expected = d->frame_num, n = d->refs[l];
        for (int at = 0;;) {
            u32 op = ue(b);
            if (op == 3) break;
            if (op > 3 || at >= n) return -1;
            int v = (int)ue(b);
            Pic *found = NULL;
            if (op < 2) {
                expected += op ? v + 1 : -(v + 1);
                expected = ((expected % max) + max) % max;
                int num = expected > d->frame_num ? expected - max : expected;
                for (int i = 0; i < MAX_PICS; i++)
                    if (d->pics[i].state == 1 && &d->pics[i] != d->cur && d->pics[i].pic_num == num) found = &d->pics[i];
            } else {
                for (int i = 0; i < MAX_PICS; i++)
                    if (d->pics[i].state == 2 && &d->pics[i] != d->cur && d->pics[i].long_idx == v) found = &d->pics[i];
            }
            if (!found) continue; /* (lost: leave the list as it is) */
            Pic **list = d->list[l];
            for (int i = n; i > at; i--) list[i] = list[i - 1];
            list[at++] = found;
            int to = at;
            for (int i = at; i <= n; i++)
                if (list[i] != found) list[to++] = list[i];
        }
    }
    return 0;
}

static void read_weights(H264 *d, Bits *b) { /* 7.3.3.2 */
    d->log_wd[0] = (int)(ue(b) & 7);
    d->log_wd[1] = (int)(ue(b) & 7);
    for (int l = 0; l < 1 + (d->slice_type == 1); l++)
        for (int r = 0; r < d->refs[l]; r++)
            for (int c = 0; c < 2; c++) {
                int on = d->weight_on[l][r][c] = (u8)bits(b, 1);
                for (int k = c; k < 1 + 2 * c; k++) {
                    d->weight[l][r][k][0] = (short)(on ? se(b) : 1 << d->log_wd[c]);
                    d->weight[l][r][k][1] = (short)(on ? se(b) : 0);
                }
            }
}

static void time_distances(H264 *d) { /* for direct motion and implied weights (8.4.1.2.3, 8.4.2.3.1) */
    int now = d->cur->poc;
    for (int r1 = 0; r1 < d->refs[1]; r1++)
        for (int r0 = 0; r0 < d->refs[0]; r0++) {
            const Pic *a = d->list[0][r0], *b = d->list[1][r1];
            int tb = clip(now - a->poc, -128, 127), td = clip(b->poc - a->poc, -128, 127), scale = 9999, w = 32;
            if (td && a->state != 2) {
                int tx = (16384 + iabs(td / 2)) / td;
                scale = clip((tb * tx + 32) >> 6, -1024, 1023);
                if (b->state != 2 && scale >> 2 >= -64 && scale >> 2 <= 128) w = scale >> 2;
            }
            d->implicit[r0][r1] = (short)w;
            if (!r1) d->dist_scale[r0] = scale;
        }
    d->col_short = d->list[1][0]->state == 1;
}

static int slice(H264 *d, Bits *b, int nal_type, int ref_idc) { /* 7.3.3 */
    u32 first = ue(b), type = ue(b), pps_id = ue(b);
    if (type > 9 || pps_id > 255 || !d->pps[pps_id].ok || !d->sps[d->pps[pps_id].sps].ok) return fail(d, "video data without its parameters");
    const Pps *pps = &d->pps[pps_id];
    const Sps *sps = &d->sps[pps->sps];
    type %= 5;
    if (type > 2) return fail(d, "this kind of slice is not supported");
    int idr = nal_type == 5;
    int frame_num = (int)bits(b, sps->log2_frame_num);
    if (!sps->frame_mbs_only && bits(b, 1)) return fail(d, "interlaced video is not supported");
    if (idr) ue(b);
    int lsb = 0, delta_bottom = 0, delta[2] = {0, 0};
    if (sps->poc_type == 0) {
        lsb = (int)bits(b, sps->log2_poc_lsb);
        if (pps->poc_present) delta_bottom = se(b);
    } else if (sps->poc_type == 1 && !sps->delta_pic_order_zero) {
        delta[0] = se(b);
        if (pps->poc_present) delta[1] = se(b);
    }
    if (pps->redundant_present && ue(b)) return 0; /* (a spare copy) */

    if (first == 0 && d->cur && d->mbs_done) picture_finish(d);
    if (!d->cur) { /* a new picture */
        if (!d->mbs || d->active.mb_w != sps->mb_w || d->active.mb_h != sps->mb_h) {
            if (!idr && d->mbs) return fail(d, "the picture size changes in the middle");
            if (pictures_make(d, sps)) return -1;
            d->epoch++;
        }
        d->active = *sps;
        d->s = &d->active;
        d->frame_num = frame_num;
        if (idr) {
            for (int i = 0; i < MAX_PICS; i++) d->pics[i].state = 0;
            d->epoch++;
            d->prev_ref_frame_num = 0;
        } else if (frame_num != d->prev_ref_frame_num && frame_num != (d->prev_ref_frame_num + 1) % (1 << sps->log2_frame_num)) {
            fill_gap(d);
        }
        Pic *p = picture_new(d);
        if (!p) { /* (nobody fetched the pictures, or no memory) */
            for (int i = 0; i < MAX_PICS; i++) d->pics[i].waiting = 0;
            p = picture_new(d);
            if (!p) return fail(d, "not enough memory for this video");
        }
        d->cur = p;
        d->cur_ref_idc = ref_idc;
        d->cur_idr = idr;
        d->mbs_done = 0;
        d->slice_no = 0;
        memset(d->slice_of, 0xFF, (size_t)d->mbs * 2);
        p->frame_num = frame_num;
        p->time = d->time;
        p->poc = picture_order(d, ref_idc, idr, lsb, delta_bottom, delta);
    }
    d->p = pps;
    dequant_tables(d);
    d->slice_no++;
    d->slice_type = (int)type;
    if (first >= (u32)d->mbs) return fail(d, "damaged video data");
    d->mb = (int)first;

    d->refs[0] = pps->refs[0];
    d->refs[1] = pps->refs[1];
    if (type == 1) d->direct_spatial = (int)bits(b, 1);
    if (type != 2) {
        if (bits(b, 1)) {
            d->refs[0] = (int)ue(b) + 1;
            if (type == 1) d->refs[1] = (int)ue(b) + 1;
        }
        if (type == 0) d->refs[1] = 0;
        if (d->refs[0] < 1 || d->refs[0] > 32 || d->refs[1] < 0 || d->refs[1] > 32) return fail(d, "damaged video data");
        first_lists(d);
        if (change_lists(d, b)) return fail(d, "damaged video data");
        Pic *any = NULL; /* (for holes in the lists) */
        for (int i = 0; i < MAX_PICS; i++)
            if (d->pics[i].state && &d->pics[i] != d->cur && (!any || d->pics[i].poc > any->poc)) any = &d->pics[i];
        if (!any) return fail(d, "the picture this one builds on is missing");
        for (int l = 0; l < 2; l++)
            for (int i = 0; i < d->refs[l]; i++)
                if (!d->list[l][i]) d->list[l][i] = any;
    }
    d->weights_used = 0;
    if ((pps->weighted && type == 0) || (pps->weighted_bi == 1 && type == 1)) {
        d->weights_used = 1;
        read_weights(d, b);
    } else if (pps->weighted_bi == 2 && type == 1) {
        d->weights_used = 2;
    }
    if (type == 1) time_distances(d);
    if (ref_idc) {
        d->mmcos = -1;
        d->long_reference = 0;
        if (idr) {
            bits(b, 1);
            d->long_reference = (int)bits(b, 1);
        } else if (bits(b, 1)) {
            d->mmcos = 0;
            for (;;) {
                u32 op = ue(b);
                if (!op) break;
                if (op > 6 || d->mmcos >= 70) return fail(d, "damaged video data");
                int *m = d->mmco[d->mmcos++];
                m[0] = (int)op;
                m[1] = op != 5 ? (int)ue(b) : 0;
                m[2] = op == 3 ? (int)ue(b) : 0;
            }
        }
    }
    d->cabac_idc = 0;
    if (pps->cabac && type != 2) {
        u32 v = ue(b);
        if (v > 2) return fail(d, "damaged video data");
        d->cabac_idc = (int)v;
    }
    d->slice_qp = d->cur_qp = clip(pps->qp + se(b), 0, 51);
    d->filter_idc = d->filter_alpha = d->filter_beta = 0;
    if (pps->deblocking_control) {
        u32 v = ue(b);
        if (v > 2) return fail(d, "damaged video data");
        d->filter_idc = (int)v;
        if (v != 1) {
            d->filter_alpha = clip(se(b), -6, 6) * 2;
            d->filter_beta = clip(se(b), -6, 6) * 2;
        }
    }
    d->b = *b;
    return slice_data(d);
}

/* ----------------------------------------------------------- NAL units */

static int nal_unit(H264 *d, const u8 *s, size_t len) {
    while (len && !s[len - 1]) len--; /* (zeros after it) */
    if (len < 2) return 0;
    int ref_idc = (s[0] >> 5) & 3, type = s[0] & 31;
    if (type != 1 && type != 5 && type != 7 && type != 8) return 0;
    if (d->nal_cap < len + PADDING) {
        free(d->nal);
        d->nal_cap = len * 2 + PADDING;
        d->nal = malloc(d->nal_cap);
        if (!d->nal) {
            d->nal_cap = 0;
            return fail(d, "out of memory");
        }
    }
    u8 *o = d->nal;
    size_t n = 0;
    for (size_t i = 1; i < len;) { /* 00 00 03: the 3 was put there so that no start code appears */
        const u8 *z = memchr(s + i, 0, len - i);
        size_t to = z ? (size_t)(z - s) : len;
        memcpy(o + n, s + i, to - i);
        n += to - i;
        i = to;
        if (i >= len) break;
        if (i + 2 < len && !s[i + 1] && s[i + 2] == 3) {
            o[n++] = 0;
            o[n++] = 0;
            i += 3;
        } else {
            o[n++] = 0;
            i++;
        }
    }
    memset(o + n, 0, PADDING);
    while (n && !o[n - 1]) n--;
    if (!n) return 0;
    Bits b = {o, 0, (u32)(n * 8 - 1 - (size_t)__builtin_ctz(o[n - 1]))}; /* (up to the closing 1 bit) */
    if (type == 7) return read_sps(d, &b);
    if (type == 8) return read_pps(d, &b);
    return slice(d, &b, type, ref_idc);
}

H264 *h264_new(void) {
    tables_make();
    return calloc(1, sizeof(H264));
}

void h264_free(H264 *d) {
    if (!d) return;
    pictures_free(d);
    free(d->nal);
    free(d);
}

void h264_reset(H264 *d) {
    d->cur = NULL;
    for (int i = 0; i < MAX_PICS; i++) d->pics[i].state = d->pics[i].waiting = d->pics[i].held = 0;
    d->prev_ref_frame_num = d->prev_frame_num = d->prev_frame_num_offset = d->prev_poc_msb = d->prev_poc_lsb = 0;
}

int h264_config(H264 *d, const unsigned char *a, size_t len) {
    if (len < 7 || a[0] != 1) return fail(d, "the video's parameters are damaged");
    d->length_size = (a[4] & 3) + 1;
    size_t at = 5;
    for (int part = 0; part < 2; part++) {
        if (at >= len) break;
        int n = part ? a[at] : a[at] & 31;
        at++;
        while (n--) {
            if (at + 2 > len) return fail(d, "the video's parameters are damaged");
            size_t size = (size_t)a[at] << 8 | a[at + 1];
            at += 2;
            if (at + size > len) return fail(d, "the video's parameters are damaged");
            if (nal_unit(d, a + at, size)) return -1;
            at += size;
        }
    }
    return 0;
}

int h264_decode(H264 *d, const unsigned char *s, size_t len, long long time) {
    int bad = 0;
    d->error[0] = 0;
    d->time = time;
    if (d->length_size) {
        for (size_t at = 0; at + (size_t)d->length_size < len;) {
            size_t n = 0;
            for (int i = 0; i < d->length_size; i++) n = n << 8 | s[at++];
            if (n > len - at) n = len - at;
            bad |= nal_unit(d, s + at, n);
            at += n;
        }
    } else {
        size_t at = 0;
        while (at + 3 < len && !(s[at] == 0 && s[at + 1] == 0 && s[at + 2] == 1)) at++;
        while (at + 3 < len) {
            size_t from = at += 3;
            while (at + 3 <= len && !(s[at] == 0 && s[at + 1] == 0 && s[at + 2] <= 1)) at++;
            if (at + 3 > len) at = len;
            bad |= nal_unit(d, s + from, at - from);
            while (at + 3 < len && s[at + 2] == 0) at++;
        }
    }
    picture_finish(d);
    return bad ? -1 : 0;
}

int h264_picture(H264 *d, VideoPicture *out, int flush) { /* C.4.5.3 */
    for (int i = 0; i < MAX_PICS; i++) d->pics[i].held = 0;
    if (!d->mbs) return 0;
    const Sps *s = &d->active;
    int wait = s->reorder;
    if (wait < 0) {
        if (s->poc_type == 2) {
            wait = 0;
        } else {
            static const struct {
                int level, mbs;
            } most[] = {{10, 396}, {11, 900}, {12, 2376}, {20, 2376}, {21, 4752}, {22, 8100}, {30, 8100}, {31, 18000}, {32, 20480}, {41, 32768}, {42, 34816}, {50, 110400}};
            int mbs = 184320;
            for (int i = (int)(sizeof(most) / sizeof(most[0])) - 1; i >= 0; i--)
                if (s->level <= most[i].level) mbs = most[i].mbs;
            wait = imin(16, mbs / (s->mb_w * s->mb_h));
        }
    }
    Pic *next = NULL;
    int n = 0;
    for (int i = 0; i < MAX_PICS; i++) {
        Pic *p = &d->pics[i];
        if (!p->waiting) continue;
        n++;
        if (!next || p->epoch < next->epoch || (p->epoch == next->epoch && p->poc < next->poc)) next = p;
    }
    if (!next || (!flush && n <= wait && next->epoch == d->epoch)) return 0;
    next->waiting = 0;
    next->held = 1;
    out->width = d->mb_w * 16 - s->crop_l - s->crop_r;
    out->height = d->mb_h * 16 - s->crop_t - s->crop_b;
    out->y = next->plane[0] + s->crop_t * d->stride + s->crop_l;
    out->u = next->plane[1] + s->crop_t / 2 * d->cstride + s->crop_l / 2;
    out->v = next->plane[2] + s->crop_t / 2 * d->cstride + s->crop_l / 2;
    out->y_stride = d->stride;
    out->uv_stride = d->cstride;
    out->time = next->time;
    return 1;
}
