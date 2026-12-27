/* media/mp3.c - MP3: MPEG 1, 2 and 2.5, layer III. */
#include "libc/math.h"
#include "media/audio.h"
#include "media/mp3_tables.h"

#define PI 3.14159265358979323846
#define RESERVE 4096

typedef struct {
    int version, rate_index, bitrate, padding, mode, extension, protected; /* version: 0 is MPEG 1, 1 MPEG 2, 2 MPEG 2.5 */
    int rate, channels, granules, size;
} Head;

typedef struct {
    int bits, pairs, gain, scale, block, mixed, tables[3], subgain[3], region[2], pre, coarse, ones;
} Part;

typedef struct {
    const unsigned char *data;
    size_t len, first;
    size_t *frames;            /* where each frame is */
    int frame_count, now;
    Head kind;
    i64 total, position;       /* samples; what the next read gives */
    int lead, skip;            /* what the encoder put in front; how much of it is still to be left out */
    int warm;                  /* frames to decode without using them, after a seek */
    unsigned char reserve[RESERVE + 2048];
    int reserve_len;
    /* reading bits */
    const unsigned char *bits;
    int at, end;
    int factors[2][39];
    float lines[2][576], overlap[2][32][18], history[2][1024];
    int turn[2];
    float ready[2][1152];
    int ready_len, used;
    Mdct long_one, short_one;
} Mp3;

/* ---------------------------------------------------------------- tables made once */

/* Codes of up to 9 bits are looked up at once, longer ones searched for. */
typedef struct { short pair; unsigned char bits; } Fast;
typedef struct { unsigned code; short bits, pair; } Slow;
static Fast fast[16][1 << 9];
static Slow slow[16][256];
static int slow_count[16];
static const struct { const unsigned char *pairs, *bits; int count; } LIST[16] = {
    {0, 0, 0}, {PAIRS_1, BITS_1, 4}, {PAIRS_2, BITS_2, 9}, {PAIRS_3, BITS_3, 9}, {PAIRS_5, BITS_5, 16}, {PAIRS_6, BITS_6, 16}, {PAIRS_7, BITS_7, 36},
    {PAIRS_8, BITS_8, 36}, {PAIRS_9, BITS_9, 36}, {PAIRS_10, BITS_10, 64}, {PAIRS_11, BITS_11, 64}, {PAIRS_12, BITS_12, 64}, {PAIRS_13, BITS_13, 256}, {PAIRS_15, BITS_15, 256}, {PAIRS_16, BITS_16, 256}, {PAIRS_24, BITS_24, 256}};
static const unsigned char WHICH[32] = {0, 1, 2, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15};
static const unsigned char EXTRA[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13};
static float power[8207], cosines[32][32], window[512], shapes[4][36], alias_c[8], alias_s[8], steps[4];

static int make_codes(const unsigned char *pairs, const unsigned char *bits, int count, Fast *f, Slow *s) {
    unsigned code = 0; /* in 19 bits */
    int n = 0;
    for (int i = 0; i < count; i++) {
        int b = bits[i];
        if (b <= 9)
            for (unsigned k = 0; k < 1u << (9 - b); k++) f[(code >> 10) + k].pair = pairs[i], f[(code >> 10) + k].bits = (unsigned char)b;
        else {
            s[n].code = code, s[n].bits = (short)b, s[n].pair = pairs[i];
            n++;
        }
        code += 1u << (19 - b);
    }
    return n;
}

static void make_tables(void) {
    static int ready;
    if (ready) return;
    for (int t = 1; t < 16; t++) slow_count[t] = make_codes(LIST[t].pairs, LIST[t].bits, LIST[t].count, fast[t], slow[t]);
    for (int i = 0; i < 8207; i++) power[i] = (float)(i * pow(i, 1.0 / 3));
    for (int i = 0; i < 4; i++) steps[i] = (float)pow(2, i / 4.0);
    for (int i = 0; i < 32; i++)
        for (int k = 0; k < 32; k++) cosines[i][k] = (float)cos((2 * k + 1) * i * PI / 64);
    for (int i = 0; i < 512; i++) window[i] = (float)(i <= 256 ? WINDOW[i] : i % 64 ? -WINDOW[512 - i] : WINDOW[512 - i]) / 65536.0f;
    for (int i = 0; i < 36; i++) {
        double whole = sin(PI / 36 * (i + 0.5));
        shapes[0][i] = (float)whole;
        shapes[1][i] = (float)(i < 18 ? whole : i < 24 ? 1 : i < 30 ? sin(PI / 12 * (i - 18 + 0.5)) : 0);
        shapes[3][i] = (float)(i < 6 ? 0 : i < 12 ? sin(PI / 12 * (i - 6 + 0.5)) : i < 18 ? 1 : whole);
        shapes[2][i] = i < 12 ? (float)sin(PI / 12 * (i + 0.5)) : 0;
    }
    static const double C[8] = {-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037};
    for (int i = 0; i < 8; i++) alias_s[i] = (float)(1 / sqrt(1 + C[i] * C[i])), alias_c[i] = (float)(C[i] / sqrt(1 + C[i] * C[i]));
    ready = 1;
}

/* Where the bands end, for each rate of each version. */
static const short LONG_BANDS[9][23] = {
    {0, 4, 8, 12, 16, 20, 24, 30, 36, 44, 52, 62, 74, 90, 110, 134, 162, 196, 238, 288, 342, 418, 576},
    {0, 4, 8, 12, 16, 20, 24, 30, 36, 42, 50, 60, 72, 88, 106, 128, 156, 190, 230, 276, 330, 384, 576},
    {0, 4, 8, 12, 16, 20, 24, 30, 36, 44, 54, 66, 82, 102, 126, 156, 194, 240, 296, 364, 448, 550, 576},
    {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
    {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 114, 136, 162, 194, 232, 278, 332, 394, 464, 540, 576},
    {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
    {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
    {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
    {0, 12, 24, 36, 48, 60, 72, 88, 108, 132, 160, 192, 232, 280, 336, 400, 476, 566, 568, 570, 572, 574, 576}};
static const short SHORT_BANDS[9][14] = {
    {0, 4, 8, 12, 16, 22, 30, 40, 52, 66, 84, 106, 136, 192}, {0, 4, 8, 12, 16, 22, 28, 38, 50, 64, 80, 100, 126, 192}, {0, 4, 8, 12, 16, 22, 30, 42, 58, 78, 104, 138, 180, 192},
    {0, 4, 8, 12, 18, 24, 32, 42, 56, 74, 100, 132, 174, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 136, 180, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192},
    {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192}, {0, 8, 16, 24, 36, 52, 72, 96, 124, 160, 162, 164, 166, 192}};

/* ---------------------------------------------------------------- the frames */

static int read_head(const unsigned char *p, size_t len, Head *h) {
    static const unsigned short RATES[3] = {44100, 48000, 32000};
    static const short BITRATES[2][15] = {{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}, {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
    if (len < 4 || p[0] != 0xFF || (p[1] & 0xE6) != 0xE2) return 0;
    int version = p[1] >> 3 & 3, bitrate = p[2] >> 4, rate = p[2] >> 2 & 3;
    if (version == 1 || !bitrate || bitrate == 15 || rate == 3) return 0;
    h->version = version == 3 ? 0 : version == 2 ? 1 : 2;
    h->rate_index = rate + 3 * h->version;
    h->rate = RATES[rate] >> h->version;
    h->bitrate = BITRATES[h->version > 0][bitrate];
    h->padding = p[2] >> 1 & 1;
    h->mode = p[3] >> 6;
    h->extension = p[3] >> 4 & 3;
    h->protected = !(p[1] & 1);
    h->channels = h->mode == 3 ? 1 : 2;
    h->granules = h->version ? 1 : 2;
    h->size = (h->version ? 72000 : 144000) * h->bitrate / h->rate + h->padding;
    return 1;
}

static int same_kind(const Head *a, const Head *b) { return a->version == b->version && a->rate_index == b->rate_index && (a->channels == b->channels); }

static unsigned take(Mp3 *m, int n) {
    unsigned v = 0;
    for (int left = n; left > 0;) {
        int in = 8 - (m->at & 7), now = left < in ? left : in;
        unsigned b = m->at < m->end + 64 ? m->bits[m->at >> 3] : 0;
        v = v << now | (b >> (in - now) & ((1u << now) - 1));
        m->at += now;
        left -= now;
    }
    return v;
}

static unsigned peek19(const Mp3 *m) {
    const unsigned char *p = m->bits + (m->at >> 3);
    unsigned v = (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
    return v << (m->at & 7) >> 13; /* (at least 25 good bits) */
}

static int take_pair(Mp3 *m, int table) {
    int w = WHICH[table];
    const Fast *f = fast[w];
    unsigned v = peek19(m);
    if (f[v >> 10].bits) {
        m->at += f[v >> 10].bits;
        return f[v >> 10].pair;
    }
    const Slow *s = slow[w];
    int low = 0, high = slow_count[w] - 1;
    if (high < 0) return m->at += 19, 0;
    while (low < high) { /* the last one that begins at or before v */
        int half = (low + high + 1) / 2;
        if (s[half].code <= v) low = half;
        else high = half - 1;
    }
    m->at += s[low].bits;
    return s[low].pair;
}

static float take_value(Mp3 *m, int v, int extra) {
    if (v == 15 && extra) v += (int)take(m, extra);
    if (!v) return 0;
    return take(m, 1) ? -power[v] : power[v];
}

static void read_part(Mp3 *m, const Head *h, Part *p) {
    memset(p, 0, sizeof(*p));
    p->bits = (int)take(m, 12);
    p->pairs = (int)take(m, 9);
    p->gain = (int)take(m, 8);
    p->scale = (int)take(m, h->version ? 9 : 4);
    if (p->pairs > 288) p->pairs = 288;
    if (take(m, 1)) {
        p->block = (int)take(m, 2);
        p->mixed = (int)take(m, 1);
        p->tables[0] = (int)take(m, 5);
        p->tables[1] = (int)take(m, 5);
        for (int i = 0; i < 3; i++) p->subgain[i] = (int)take(m, 3);
        p->region[0] = p->block == 2 && !p->mixed ? -1 : 7; /* (-1: three short bands) */
        p->region[1] = 99;
    } else {
        for (int i = 0; i < 3; i++) p->tables[i] = (int)take(m, 5);
        p->region[0] = (int)take(m, 4);
        p->region[1] = p->region[0] + (int)take(m, 3) + 1;
    }
    p->pre = h->version ? 0 : (int)take(m, 1);
    p->coarse = (int)take(m, 1);
    p->ones = (int)take(m, 1);
}

/* How loud each band is. right_intensity: this is the right channel of a
   pair in intensity stereo (MPEG 2 writes the places otherwise then). most
   gets the place that means "none". */
static void read_factors(Mp3 *m, const Head *h, Part *p, int *f, const int *before, int share, int right_intensity, int *most) {
    int count = p->block == 2 ? (p->mixed ? (h->version ? 6 : 8) + 27 : 36) : 21, n = 0;
    if (!h->version) {
        static const unsigned char FIRST[16] = {0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4}, SECOND[16] = {0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3};
        int a = FIRST[p->scale & 15], b = SECOND[p->scale & 15], edge = p->block == 2 ? (p->mixed ? 17 : 18) : 11;
        static const unsigned char GROUP[21] = {0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3};
        for (; n < count; n++) {
            if (p->block != 2 && share & 8 >> GROUP[n]) f[n] = before[n];
            else f[n] = (int)take(m, n < edge ? a : b);
            most[n] = 7;
        }
    } else {
        static const unsigned char COUNTS[6][3][4] = {{{6, 5, 5, 5}, {9, 9, 9, 9}, {6, 9, 9, 9}}, {{6, 5, 7, 3}, {9, 9, 12, 6}, {6, 9, 12, 6}}, {{11, 10, 0, 0}, {18, 18, 0, 0}, {15, 18, 0, 0}},
                                                      {{7, 7, 7, 0}, {12, 12, 12, 0}, {6, 15, 12, 0}}, {{6, 6, 6, 3}, {12, 9, 9, 6}, {6, 12, 9, 6}}, {{8, 8, 5, 0}, {15, 12, 9, 0}, {6, 18, 9, 0}}};
        int c = p->scale, bits[4] = {0, 0, 0, 0}, which;
        if (right_intensity) {
            c >>= 1;
            if (c < 180) bits[0] = c / 36, bits[1] = c % 36 / 6, bits[2] = c % 6, which = 3;
            else if (c < 244) c -= 180, bits[0] = c >> 4 & 3, bits[1] = c >> 2 & 3, bits[2] = c & 3, which = 4;
            else c -= 244, bits[0] = c / 3, bits[1] = c % 3, which = 5;
        } else if (c < 400) bits[0] = (c >> 4) / 5, bits[1] = (c >> 4) % 5, bits[2] = c >> 2 & 3, bits[3] = c & 3, which = 0;
        else if (c < 500) c -= 400, bits[0] = (c >> 2) / 5, bits[1] = (c >> 2) % 5, bits[2] = c & 3, which = 1;
        else c -= 500, bits[0] = c / 3, bits[1] = c % 3, which = 2, p->pre = 1;
        const unsigned char *counts = COUNTS[which][p->block == 2 ? 1 + p->mixed : 0];
        for (int g = 0; g < 4; g++)
            for (int i = 0; i < counts[g] && n < 39; i++, n++) f[n] = (int)take(m, bits[g]), most[n] = (1 << bits[g]) - 1;
    }
    for (; n < 39; n++) f[n] = 0, most[n] = h->version ? 0 : 7;
}

/* The numbers themselves; returns how many there may be that are not 0. */
static int read_lines(Mp3 *m, const Head *h, const Part *p, int end, float *x) {
    const short *bands = LONG_BANDS[h->rate_index];
    int n = 0, edges[3];
    edges[0] = p->region[0] < 0 ? 3 * SHORT_BANDS[h->rate_index][3] : bands[p->region[0] + 1 > 22 ? 22 : p->region[0] + 1];
    edges[1] = bands[p->region[1] + 1 > 22 ? 22 : p->region[1] + 1];
    edges[2] = 576;
    for (int r = 0; r < 3; r++) {
        int to = edges[r] < p->pairs * 2 ? edges[r] : p->pairs * 2, table = p->tables[r], extra = EXTRA[table];
        if (!WHICH[table]) {
            for (; n < to; n++) x[n] = 0;
            continue;
        }
        while (n < to) {
            if (m->at >= end) break;
            int v = take_pair(m, table);
            x[n++] = take_value(m, v >> 4, extra);
            x[n++] = take_value(m, v & 15, extra);
        }
        for (; n < to; n++) x[n] = 0;
    }
    while (n <= 572 && m->at < end) { /* only 0, 1 and -1 from here on */
        static const unsigned char FOURS[16] = {1, 5, 4, 5, 6, 5, 4, 4, 7, 3, 6, 0, 7, 2, 3, 1}, LENGTHS[16] = {1, 4, 4, 5, 4, 6, 5, 6, 4, 5, 5, 6, 5, 6, 6, 6};
        int v = 0;
        if (p->ones) v = 15 - (int)take(m, 4);
        else {
            unsigned ahead = peek19(m) >> 13;
            for (; v < 16; v++)
                if (ahead >> (6 - LENGTHS[v]) == FOURS[v]) break;
            if (v == 16) break;
            m->at += LENGTHS[v];
        }
        float four[4];
        for (int i = 0; i < 4; i++) four[i] = v & 8 >> i ? (take(m, 1) ? -1.0f : 1.0f) : 0;
        if (m->at > end) break; /* (these were not meant) */
        for (int i = 0; i < 4; i++) x[n++] = four[i];
    }
    int count = n;
    for (; n < 576; n++) x[n] = 0;
    while (count && x[count - 1] == 0) count--;
    return count;
}

static float two_to(int quarters) { /* 2 ^ (quarters / 4) */
    int whole = quarters >> 2;
    float v = steps[quarters & 3];
    for (; whole < 0; whole += 16) v *= 1.0f / 65536;
    for (; whole > 15; whole -= 16) v *= 65536;
    return v * (float)(1 << whole);
}

static const unsigned char LOUDER[22] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0};

typedef struct { int from, to, window, factor; } Band; /* window: of short blocks 0 to 2, else -1 */

static int bands_of(const Head *h, const Part *p, Band *b) {
    int n = 0, f = 0, first = 0;
    const short *l = LONG_BANDS[h->rate_index], *s = SHORT_BANDS[h->rate_index];
    int longs = p->block != 2 ? 22 : p->mixed ? (h->version ? 6 : 8) : 0;
    for (int i = 0; i < longs; i++) b[n++] = (Band){l[i], l[i + 1], -1, f++};
    if (p->block != 2) return n;
    if (p->mixed) first = 3;
    for (int i = first; i < 13; i++)
        for (int w = 0; w < 3; w++) {
            int width = s[i + 1] - s[i], at = 3 * s[i] + w * width;
            b[n++] = (Band){at, at + width, w, f++};
        }
    return n;
}

static void scale_lines(const Head *h, const Part *p, const int *f, int middle, float *x) {
    Band b[40];
    int n = bands_of(h, p, b), shift = p->coarse ? 4 : 2;
    for (int i = 0; i < n; i++) {
        int down = b[i].window < 0 ? f[b[i].factor] + (p->pre ? LOUDER[b[i].factor] : 0) : f[b[i].factor];
        if (b[i].factor >= (p->block == 2 ? n - 3 : 21)) down = 0; /* (the last band has none of its own) */
        int q = p->gain - 210 - down * shift - (b[i].window < 0 ? 0 : 8 * p->subgain[b[i].window]) - (middle ? 2 : 0);
        float by = two_to(q);
        for (int k = b[i].from; k < b[i].to; k++) x[k] *= by;
    }
}

static void stereo(const Head *h, const Part *right, const int *places, const int *most, int right_count, float *l, float *r) {
    int middle = h->extension & 2, until = 576;
    if (h->extension & 1) {
        Band b[40];
        int n = bands_of(h, right, b), last[4] = {-1, -1, -1, -1};
        for (int i = 0; i < n; i++) /* the last band with something in it, of each window */
            for (int k = b[i].from; k < b[i].to && k < right_count; k++)
                if (r[k] != 0) last[b[i].window + 1] = i;
        int longs_too = last[1] < 0 && last[2] < 0 && last[3] < 0;
        for (int i = 0; i < n; i++) {
            if (b[i].window < 0 ? (right->block == 2 && !longs_too) || i <= last[0] : i <= last[b[i].window + 1]) goto as_usual;
            int from_last = b[i].factor >= (right->block == 2 ? n - 3 : 21) ? b[i].factor - (right->block == 2 ? 3 : 1) : b[i].factor;
            int place = places[from_last];
            if (place >= most[from_last] && (h->version == 0 || place == most[from_last])) goto as_usual;
            float a, c;
            if (!h->version) {
                double t = place >= 6 ? 1e9 : tan(place * PI / 12);
                a = place >= 6 ? 1 : (float)(t / (1 + t)), c = place >= 6 ? 0 : (float)(1 / (1 + t));
            } else {
                float io = right->scale & 1 ? 0.70710678f : 0.84089642f, v = 1;
                for (int e = (place + 1) >> 1; e > 0; e--) v *= io;
                a = place & 1 ? v : 1, c = place & 1 ? 1 : v;
            }
            if (middle) a *= 1.41421356f, c *= 1.41421356f; /* (what scale_lines took off) */
            for (int k = b[i].from; k < b[i].to; k++) {
                float v = l[k];
                l[k] = v * a, r[k] = v * c;
            }
            continue;
        as_usual:
            if (middle)
                for (int k = b[i].from; k < b[i].to; k++) {
                    float v = l[k], s = r[k];
                    l[k] = v + s, r[k] = v - s;
                }
        }
        return;
    }
    if (middle)
        for (int k = 0; k < until; k++) {
            float v = l[k], s = r[k];
            l[k] = v + s, r[k] = v - s;
        }
}

/* Lines to samples in 32 bands, and those to sound. */
static void to_sound(Mp3 *m, int c, const Head *h, const Part *p, float *x, float *out) {
    float bands[18][32];
    int shorts = p->block == 2, longs = !shorts ? 32 : p->mixed ? 2 : 0;
    if (shorts) { /* the three windows, each together: one after the other for each line */
        float t[576];
        const short *s = SHORT_BANDS[h->rate_index];
        int first = p->mixed ? 3 : 0;
        for (int i = first; i < 13; i++) {
            int width = s[i + 1] - s[i];
            for (int k = 0; k < width; k++)
                for (int w = 0; w < 3; w++) t[3 * (s[i] + k) + w] = x[3 * s[i] + w * width + k];
        }
        for (int k = 3 * s[first]; k < 576; k++) x[k] = t[k];
    }
    for (int b = 1; b < longs; b++)
        for (int i = 0; i < 8; i++) {
            float up = x[18 * b + i], down = x[18 * b - 1 - i];
            x[18 * b - 1 - i] = down * alias_s[i] - up * alias_c[i];
            x[18 * b + i] = up * alias_s[i] + down * alias_c[i];
        }
    for (int b = 0; b < 32; b++) {
        float o[36], *before = m->overlap[c][b], *in = x + 18 * b;
        int shape = b < longs ? (shorts ? 0 : p->block) : 2;
        if (shape == 2) {
            float part[12];
            memset(o, 0, sizeof(o));
            for (int w = 0; w < 3; w++) {
                mdct_inverse(&m->short_one, in + w, 3, part);
                for (int i = 0; i < 12; i++) o[6 + 6 * w + i] += part[i] * shapes[2][i];
            }
        } else {
            mdct_inverse(&m->long_one, in, 1, o);
            for (int i = 0; i < 36; i++) o[i] *= shapes[shape][i];
        }
        for (int i = 0; i < 18; i++) {
            float v = o[i] + before[i];
            bands[i][b] = b & i & 1 ? -v : v;
            before[i] = o[18 + i];
        }
    }
    for (int t = 0; t < 18; t++) {
        float *v = m->history[c], s[32];
        int at = m->turn[c] = (m->turn[c] - 64) & 1023;
        for (int i = 0; i < 32; i++) {
            float sum = 0;
            for (int k = 0; k < 32; k++) sum += cosines[i][k] * bands[t][k];
            s[i] = sum;
        }
        /* V[i] = sum of cos((16 + i)(2k + 1) pi / 64) S[k], i from 0 to 63 */
        for (int i = 0; i < 16; i++) v[at + i] = s[16 + i];
        v[at + 16] = 0;
        for (int i = 17; i < 48; i++) v[at + i] = -s[48 - i];
        for (int i = 48; i < 64; i++) v[at + i] = -s[i - 48];
        for (int j = 0; j < 32; j++) {
            float sum = 0;
            for (int i = 0; i < 8; i++)
                sum += v[(at + 128 * i + j) & 1023] * window[64 * i + j] + v[(at + 128 * i + 96 + j) & 1023] * window[64 * i + 32 + j];
            out[32 * t + j] = sum;
        }
    }
}

/* The next frame into m->ready: 1, or 0 at the end. */
static int next_frame(Mp3 *m) {
    Head h;
    if (m->now >= m->frame_count) return 0;
    const unsigned char *p = m->data + m->frames[m->now++];
    read_head(p, 4, &h);
    int head = 4 + (h.protected ? 2 : 0), side = h.version ? (h.channels == 1 ? 9 : 17) : h.channels == 1 ? 17 : 32, share[2] = {0, 0};
    Part parts[2][2];
    m->ready_len = 576 * h.granules;
    m->used = 0;
    if (h.size < head + side) {
        memset(m->ready, 0, sizeof(m->ready));
        return 1;
    }
    m->bits = p + head;
    m->at = 0;
    m->end = side * 8;
    int back = (int)take(m, h.version ? 8 : 9);
    take(m, h.version ? h.channels : h.channels == 1 ? 5 : 3);
    if (!h.version)
        for (int c = 0; c < h.channels; c++) share[c] = (int)take(m, 4);
    for (int g = 0; g < h.granules; g++)
        for (int c = 0; c < h.channels; c++) read_part(m, &h, &parts[g][c]);
    /* The numbers may have begun in the frames before. */
    int own = h.size - head - side, had = m->reserve_len;
    if (m->reserve_len + own > RESERVE) {
        int keep = 511;
        if (keep > m->reserve_len) keep = m->reserve_len;
        memmove(m->reserve, m->reserve + m->reserve_len - keep, (size_t)keep);
        m->reserve_len = had = keep;
    }
    memcpy(m->reserve + m->reserve_len, p + head + side, (size_t)own);
    m->reserve_len += own;
    memset(m->reserve + m->reserve_len, 0, 64);
    int missing = back > had;
    m->bits = m->reserve;
    m->at = (had - back) * 8;
    m->end = m->reserve_len * 8;
    for (int g = 0; g < h.granules; g++) {
        int count[2] = {0, 0}, most[2][39];
        for (int c = 0; c < h.channels; c++) {
            Part *q = &parts[g][c];
            int end = m->at + q->bits;
            if (missing || end > m->end || m->at < 0) {
                memset(m->lines[c], 0, sizeof(m->lines[c]));
                missing = 1;
                continue;
            }
            read_factors(m, &h, q, m->factors[c], m->factors[c], g ? share[c] : 0, c == 1 && h.mode == 1 && h.extension & 1, most[c]);
            count[c] = read_lines(m, &h, q, end, m->lines[c]);
            m->at = end;
        }
        if (!missing) {
            int joint = h.mode == 1 && h.channels == 2;
            for (int c = 0; c < h.channels; c++) scale_lines(&h, &parts[g][c], m->factors[c], joint && h.extension & 2, m->lines[c]);
            if (joint && h.extension) stereo(&h, &parts[g][1], m->factors[1], most[1], count[1], m->lines[0], m->lines[1]);
        }
        for (int c = 0; c < h.channels; c++) to_sound(m, c, &h, &parts[g][c], m->lines[c], m->ready[c] + 576 * g);
        if (h.channels == 1) memcpy(m->ready[1] + 576 * g, m->ready[0] + 576 * g, 576 * sizeof(float));
    }
    return 1;
}

/* ---------------------------------------------------------------- opening */

static void mp3_free(void *d) {
    Mp3 *m = d;
    mdct_free(&m->long_one);
    mdct_free(&m->short_one);
    free(m->frames);
    free(m);
}

static void *mp3_open(const unsigned char *data, size_t len, AudioInfo *info, const char **why) {
    Mp3 *m = calloc(1, sizeof(Mp3));
    *why = "there is not enough memory";
    if (!m) return NULL;
    make_tables();
    if (mdct_new(&m->long_one, 36) || mdct_new(&m->short_one, 12)) return mp3_free(m), NULL;
    m->data = data;
    m->len = len;
    /* The first header that is followed by others like it. */
    size_t at = 0;
    Head h, next;
    for (;; at++) {
        const unsigned char *p = at < len ? memchr(data + at, 0xFF, len - at) : NULL;
        if (!p) return *why = "there is no sound in it", mp3_free(m), NULL;
        at = (size_t)(p - data);
        if (!read_head(p, len - at, &h) || at + (size_t)h.size > len) continue;
        size_t then = at + (size_t)h.size;
        if (then + 4 > len || (read_head(data + then, len - then, &next) && same_kind(&h, &next))) break;
    }
    m->kind = h;
    int room = (int)((len - at) / (size_t)(h.size / 2 + 24)) + 64;
    int delay = -1, padding = 0;
    size_t tag = at + 4 + (h.version ? (h.channels == 1 ? 9 : 17) : h.channels == 1 ? 17 : 32);
    if (tag + 160 < len && (!memcmp(data + tag, "Xing", 4) || !memcmp(data + tag, "Info", 4))) { /* no sound, but how much there is */
        const unsigned char *p = data + tag + 8;
        int flags = data[tag + 7];
        p += (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
        if ((!memcmp(p, "LAME", 4) || !memcmp(p, "Lavc", 4) || !memcmp(p, "Lavf", 4))) delay = p[21] << 4 | p[22] >> 4, padding = (p[22] & 15) << 8 | p[23];
        at += (size_t)h.size;
    }
    m->first = at;
    while (at + 4 <= len) {
        if (!read_head(data + at, len - at, &next) || !same_kind(&h, &next) || next.size < 24) {
            const unsigned char *p = memchr(data + at + 1, 0xFF, len - at - 1);
            if (!p || !memcmp(data + at, "TAG", 3)) break;
            at = (size_t)(p - data);
            continue;
        }
        if (at + (size_t)next.size > len) break;
        if (m->frame_count == room || !m->frames) {
            if (m->frames) room *= 2;
            size_t *more = realloc(m->frames, sizeof(size_t) * (size_t)room);
            if (!more) break;
            m->frames = more;
        }
        m->frames[m->frame_count++] = at;
        at += (size_t)next.size;
    }
    if (!m->frame_count) return *why = "there is no sound in it", mp3_free(m), NULL;
    i64 all = (i64)m->frame_count * 576 * h.granules;
    m->lead = m->skip = delay >= 0 ? delay + 529 : 0; /* (this decoder's own delay, too) */
    m->total = delay >= 0 ? all - delay - padding : all;
    if (m->total < 0) m->total = all;
    m->position = 0;
    strcpy(info->kind, "MP3");
    info->rate = h.rate;
    info->channels = h.channels;
    info->frames = m->total;
    m->used = 0;
    return m;
}

i64 mp3_length(const unsigned char *p, size_t len, i64 size, const AudioInfo *info) {
    Head h;
    size_t at = 0;
    while (at + 4 < len && !(read_head(p + at, len - at, &h) && h.rate == info->rate)) at++;
    if (at + 4 >= len) return 0;
    int each = 576 * h.granules;
    size_t tag = at + 4 + (h.version ? (h.channels == 1 ? 9 : 17) : h.channels == 1 ? 17 : 32);
    if (tag + 160 < len && (!memcmp(p + tag, "Xing", 4) || !memcmp(p + tag, "Info", 4)) && p[tag + 7] & 1) {
        i64 all = (i64)((unsigned)p[tag + 8] << 24 | (unsigned)p[tag + 9] << 16 | (unsigned)p[tag + 10] << 8 | p[tag + 11]) * each;
        int flags = p[tag + 7];
        const unsigned char *q = p + tag + 12 + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
        if (!memcmp(q, "LAME", 4) || !memcmp(q, "Lav", 3)) all -= (q[21] << 4 | q[22] >> 4) + ((q[22] & 15) << 8 | q[23]);
        return all > 0 ? all : 0;
    }
    return (size - (i64)at) * 8 * h.rate / (h.bitrate * 1000);
}

static int mp3_read(void *d, float *out, int frames) {
    Mp3 *m = d;
    if (m->position >= m->total) return 0;
    for (;;) {
        if (m->used >= m->ready_len && !next_frame(m)) {
            /* The end of the last frame is still on its way through the filters. */
            if (m->position >= m->total) return 0;
            memset(m->ready, 0, sizeof(m->ready));
            m->ready_len = 1152, m->used = 0;
        }
        if (m->warm) {
            m->warm--;
            m->used = m->ready_len;
            continue;
        }
        if (!m->skip) break;
        int n = m->ready_len - m->used < m->skip ? m->ready_len - m->used : m->skip;
        m->used += n;
        m->skip -= n;
        if (m->used < m->ready_len) break;
    }
    int n = m->ready_len - m->used;
    if (n > frames) n = frames;
    if (n > m->total - m->position) n = (int)(m->total - m->position);
    for (int i = 0; i < n; i++) out[2 * i] = m->ready[0][m->used + i], out[2 * i + 1] = m->ready[1][m->used + i];
    m->used += n;
    m->position += n;
    return n;
}

/* A frame needs what the ones before it left behind, in the filters and in
   the reserve: some are decoded first and not used. */
static void mp3_seek(void *d, i64 to) {
    Mp3 *m = d;
    int each = 576 * m->kind.granules;
    if (to < 0) to = 0;
    if (to > m->total) to = m->total;
    i64 at = to + m->lead;
    int frame = (int)(at / each), before = frame < 12 ? frame : 12;
    memset(m->overlap, 0, sizeof(m->overlap));
    memset(m->history, 0, sizeof(m->history));
    m->reserve_len = 0;
    m->ready_len = m->used = 0;
    m->now = frame - before;
    m->warm = before;
    m->skip = (int)(at - (i64)frame * each);
    m->position = to;
}

const AudioKind AUDIO_MP3 = {mp3_open, mp3_read, mp3_seek, mp3_free};
