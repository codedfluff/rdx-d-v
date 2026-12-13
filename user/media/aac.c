/* media/aac.c - an AAC Low Complexity audio decoder, from the standard
   (ISO/IEC 14496-3, part 4).

   A frame holds the spectrum of 1024 new samples, as whole numbers that
   are scaled band by band. It is turned back into sound with an inverse
   MDCT of 2048 samples (or eight short ones where sudden sounds need finer
   timing) whose halves overlap those of the frames before and after. */
#include "rdx.h"
#include "media/aac.h"
#include "media/aac_tables.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned u32;

#define CHANNELS 8
#define PI 3.14159265358979323846

typedef struct {
    const u8 *p;
    u32 pos, end; /* in bits */
} Bits;

static u32 peek(const Bits *b, int n) { /* n: 1 to 32; zeros after the end */
    u64 v = 0;
    u32 at = b->pos >> 3, last = b->end >> 3;
    for (u32 i = at; i < at + 5; i++) v = v << 8 | (i < last ? b->p[i] : 0);
    return (u32)((v << (24 + (b->pos & 7))) >> (64 - n));
}

static u32 bits(Bits *b, int n) {
    if (!n) return 0;
    u32 v = peek(b, n);
    b->pos += (u32)n;
    return v;
}

/* ------------------------------------------------------------- numbers */

static double my_sin(double x) { /* any x of the size used here */
    while (x > PI) x -= 2 * PI;
    while (x < -PI) x += 2 * PI;
    if (x > PI / 2) x = PI - x;
    if (x < -PI / 2) x = -PI - x;
    double t = x, sum = x;
    for (int k = 1; k < 12; k++) {
        t *= -x * x / ((2 * k) * (2 * k + 1));
        sum += t;
    }
    return sum;
}
static double my_cos(double x) { return my_sin(x + PI / 2); }
static double root(double v) {
    double r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(v));
    return r;
}

typedef struct {
    float re, im;
} Complex;

static float power43[8192 + 32];   /* n^(4/3) */
static float steps[512];           /* 2^((n - 256) / 4) */
static float sine_long[1024], sine_short[128], kbd_long[1024], kbd_short[128];
static Complex twiddle_long[512], twiddle_short[64], roots[256];
static int tables_ready;

typedef struct {
    u16 symbol;
    u8 len; /* 0: no such code; ESCAPE: look in table `symbol` */
} Code;
#define ESCAPE 255
static Code *books[12], *scale_book; /* [256] for the first 8 bits, then one for each longer beginning */

static Code *book_make(const u8 *lens, const u16 *codes16, const u32 *codes32, int n, int rest) {
    int heads = 0;
    u8 seen[256] = {0};
    for (int i = 0; i < n; i++)
        if (lens[i] > 8) {
            u32 head = (codes16 ? codes16[i] : codes32[i]) >> (lens[i] - 8);
            if (!seen[head]) seen[head] = 1, heads++;
        }
    Code *t = calloc(256 + ((size_t)heads << rest), sizeof(Code));
    if (!t) return NULL;
    int next = 0;
    for (int i = 0; i < n; i++) {
        u32 code = codes16 ? codes16[i] : codes32[i];
        int len = lens[i], width = 8;
        Code *at = t;
        if (len > 8) {
            u32 head = code >> (len - 8);
            if (t[head].len != ESCAPE) t[head] = (Code){(u16)next++, ESCAPE};
            at = t + 256 + ((size_t)t[head].symbol << rest);
            code &= (1u << (len - 8)) - 1;
            len -= 8;
            width = rest;
        }
        for (u32 k = 0; k < 1u << (width - len); k++) at[(code << (width - len)) | k] = (Code){(u16)i, (u8)len};
    }
    return t;
}

static int huffman(Bits *b, const Code *t, int rest) {
    Code c = t[peek(b, 8)];
    if (c.len == ESCAPE) {
        b->pos += 8;
        c = t[256 + ((size_t)c.symbol << rest) + peek(b, rest)];
    }
    if (!c.len) return -1;
    b->pos += c.len;
    return c.symbol;
}

static void kaiser(float *w, int n, double alpha) { /* 4.6.11.3.2 */
    double sum = 0, total = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i <= n; i++) {
            double r = 2.0 * i / n - 1, x = PI * alpha * root(1 - r * r > 0 ? 1 - r * r : 0) / 2, t = 1, v = 1;
            for (int k = 1; k < 60; k++) {
                t *= x / k * (x / k);
                v += t;
            }
            if (!pass) {
                total += v;
            } else if (i < n) {
                sum += v;
                w[i] = (float)root(sum / total);
            }
        }
}

static int tables_make(void) {
    if (tables_ready) return 1;
    for (int i = 0; i < 8192 + 32; i++) {
        double c = i > 1 ? i / 2.0 : 1;
        for (int k = 0; k < 60 && i > 1; k++) c = (2 * c + i / (c * c)) / 3; /* (the cube root) */
        power43[i] = (float)(i * (i ? c : 0));
    }
    static const double quarter[4] = {1, 1.18920711500272106672, 1.41421356237309504880, 1.68179283050742908606};
    for (int i = 0; i < 512; i++) {
        int e = (i - 256) >> 2;
        double v = quarter[i & 3];
        for (; e > 0; e--) v *= 2;
        for (; e < 0; e++) v /= 2;
        steps[i] = (float)v;
    }
    for (int i = 0; i < 1024; i++) sine_long[i] = (float)my_sin(PI / 2048 * (i + 0.5));
    for (int i = 0; i < 128; i++) sine_short[i] = (float)my_sin(PI / 256 * (i + 0.5));
    kaiser(kbd_long, 1024, 4);
    kaiser(kbd_short, 128, 6);
    for (int i = 0; i < 512; i++) twiddle_long[i] = (Complex){(float)-my_cos(2 * PI * (i + 0.125) / 2048), (float)-my_sin(2 * PI * (i + 0.125) / 2048)};
    for (int i = 0; i < 64; i++) twiddle_short[i] = (Complex){(float)-my_cos(2 * PI * (i + 0.125) / 256), (float)-my_sin(2 * PI * (i + 0.125) / 256)};
    for (int i = 0; i < 256; i++) roots[i] = (Complex){(float)my_cos(2 * PI * i / 512), (float)my_sin(2 * PI * i / 512)};
#define BOOK(n) books[n] = book_make(aac_len##n, aac_code##n, NULL, (int)sizeof(aac_len##n), 8)
    BOOK(1), BOOK(2), BOOK(3), BOOK(4), BOOK(5), BOOK(6), BOOK(7), BOOK(8), BOOK(9), BOOK(10), BOOK(11);
    scale_book = book_make(aac_sf_len, NULL, aac_sf_code, 121, 11);
    for (int i = 1; i < 12; i++)
        if (!books[i]) return 0;
    if (!scale_book) return 0;
    tables_ready = 1;
    return 1;
}

/* ------------------------------------------------------------- the MDCT */

static void fft(Complex *z, int n) { /* inverse, in place; n: 512 or 64 */
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            Complex t = z[i];
            z[i] = z[j];
            z[j] = t;
        }
    }
    for (int i = 0; i < n; i += 2) {
        Complex a = z[i], b = z[i + 1];
        z[i] = (Complex){a.re + b.re, a.im + b.im};
        z[i + 1] = (Complex){a.re - b.re, a.im - b.im};
    }
    for (int half = 2; half < n; half *= 2) {
        int step = 256 / half;
        for (int i = 0; i < n; i += 2 * half)
            for (int k = 0; k < half; k++) {
                Complex w = roots[k * step], a = z[i + k], c = z[i + k + half];
                float re = c.re * w.re - c.im * w.im, im = c.re * w.im + c.im * w.re;
                z[i + k] = (Complex){a.re + re, a.im + im};
                z[i + k + half] = (Complex){a.re - re, a.im - im};
            }
    }
}

/* half coefficients (1024 or 128) to the 2 * half samples they stand for. */
static void imdct(const float *in, float *out, int half) {
    static const float scales[2] = {-1.0f / 1024, -1.0f / 128};
    int n4 = half / 2, n8 = half / 4;
    const Complex *t = half == 1024 ? twiddle_long : twiddle_short;
    float scale = scales[half != 1024];
    Complex z[512];
    for (int k = 0; k < n4; k++) {
        float a = in[half - 1 - 2 * k], b = in[2 * k];
        z[k] = (Complex){(a * t[k].re - b * t[k].im) * scale, (a * t[k].im + b * t[k].re) * scale};
    }
    fft(z, n4);
    for (int k = 0; k < n8; k++) {
        int i = n8 - 1 - k, j = n8 + k;
        Complex a = z[i], b = z[j];
        float r0 = a.im * t[i].im - a.re * t[i].re, i1 = a.im * t[i].re + a.re * t[i].im;
        float r1 = b.im * t[j].im - b.re * t[j].re, i0 = b.im * t[j].re + b.re * t[j].im;
        z[i] = (Complex){r0, i0};
        z[j] = (Complex){r1, i1};
    }
    float *mid = out + n4;
    for (int k = 0; k < n4; k++) {
        mid[2 * k] = z[k].re;
        mid[2 * k + 1] = z[k].im;
    }
    for (int k = 0; k < n4; k++) {
        out[k] = -out[half - 1 - k];
        out[2 * half - 1 - k] = out[half + k];
    }
}

/* ------------------------------------------------------------ the frame */

typedef struct {
    int sequence, shape; /* 0 long, 1 start, 2 eight short, 3 stop */
    int bands;           /* that hold something */
    int groups, group_len[8];
} Windows;

typedef struct {
    u8 book[8][64];
    short scale[8][64]; /* scale factor, intensity position or noise energy */
    int quantized[1024];
    float spectrum[1024];
    int tns;
    struct {
        u8 filters, length[4], order[4], down[4];
        float coef[4][32];
    } filter[8];
} Channel;

struct Aac {
    int rate, rate_index, channels;
    const u16 *long_bands, *short_bands;
    int long_count, short_count;
    Windows w[2];
    Channel c[2];
    float sound[CHANNELS][1024];
    float overlap[CHANNELS][1024];
    u8 last_shape[CHANNELS];
    u32 random;
};

static const int rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

static int read_windows(Aac *a, Bits *b, Windows *w) { /* ics_info */
    bits(b, 1);
    w->sequence = (int)bits(b, 2);
    w->shape = (int)bits(b, 1);
    w->groups = 1;
    w->group_len[0] = 1;
    if (w->sequence == 2) {
        w->bands = (int)bits(b, 4);
        u32 same = bits(b, 7);
        for (int i = 6; i >= 0; i--) {
            if ((same >> i) & 1) w->group_len[w->groups - 1]++;
            else w->group_len[w->groups++] = 1;
        }
        return w->bands <= a->short_count ? 0 : -1;
    }
    w->bands = (int)bits(b, 6);
    if (bits(b, 1)) return -1; /* (prediction: not in this profile) */
    return w->bands <= a->long_count ? 0 : -1;
}

static int read_channel(Aac *a, Bits *b, Windows *w, Channel *c, int common) { /* individual_channel_stream */
    int gain = (int)bits(b, 8);
    if (!common && read_windows(a, b, w)) return -1;
    int is_short = w->sequence == 2;
    const u16 *at = is_short ? a->short_bands : a->long_bands;
    int len_bits = is_short ? 3 : 5, most = (1 << len_bits) - 1;
    for (int g = 0; g < w->groups; g++) /* which code book each band uses */
        for (int k = 0; k < w->bands;) {
            int book = (int)bits(b, 4), n = 0, v;
            if (book == 12) return -1;
            do {
                v = (int)bits(b, len_bits);
                n += v;
            } while (v == most && b->pos < b->end);
            if (!n || k + n > w->bands) return -1;
            while (n--) c->book[g][k++] = (u8)book;
        }
    int scale = gain, place = 0, noise = gain - 90, first_noise = 1;
    for (int g = 0; g < w->groups; g++)
        for (int k = 0; k < w->bands; k++) {
            int book = c->book[g][k];
            if (!book) {
                c->scale[g][k] = 0;
                continue;
            }
            int d;
            if (book == 13 && first_noise) {
                d = (int)bits(b, 9) - 256;
                first_noise = 0;
            } else {
                d = huffman(b, scale_book, 11);
                if (d < 0) return -1;
                d -= 60;
            }
            int *to = book == 13 ? &noise : book >= 14 ? &place : &scale;
            *to += d;
            if (*to < -255 || *to > 355) return -1;
            c->scale[g][k] = (short)*to;
        }
    int pulses = 0, pulse_at = 0, pulse_step[4], pulse_size[4];
    if (bits(b, 1)) {
        if (is_short) return -1;
        pulses = (int)bits(b, 2) + 1;
        u32 band = bits(b, 6);
        if ((int)band >= a->long_count) return -1;
        pulse_at = at[band];
        for (int i = 0; i < pulses; i++) {
            pulse_step[i] = (int)bits(b, 5);
            pulse_size[i] = (int)bits(b, 4);
        }
    }
    c->tns = (int)bits(b, 1);
    if (c->tns)
        for (int i = 0; i < (is_short ? 8 : 1); i++) { /* tns_data */
            int n = c->filter[i].filters = (u8)bits(b, is_short ? 1 : 2);
            int res = n ? (int)bits(b, 1) + 3 : 0;
            for (int f = 0; f < n; f++) {
                c->filter[i].length[f] = (u8)bits(b, is_short ? 4 : 6);
                int order = c->filter[i].order[f] = (u8)bits(b, is_short ? 3 : 5);
                if (order > 20) return -1;
                if (!order) continue;
                c->filter[i].down[f] = (u8)bits(b, 1);
                int size = res - (int)bits(b, 1);
                double up = ((1 << (res - 1)) - 0.5) / (PI / 2), low = ((1 << (res - 1)) + 0.5) / (PI / 2);
                float *co = c->filter[i].coef[f], t[32];
                for (int m = 1; m <= order; m++) { /* (4.6.9.3: to the filter's own coefficients) */
                    int v = (int)bits(b, size);
                    if (v >> (size - 1)) v -= 1 << size;
                    float s = (float)my_sin(v / (v >= 0 ? up : low));
                    for (int k = 1; k < m; k++) t[k] = co[k] + s * co[m - k];
                    for (int k = 1; k < m; k++) co[k] = t[k];
                    co[m] = s;
                }
            }
        }
    if (bits(b, 1)) return -1; /* (gain control: not in this profile) */

    int *q = c->quantized;
    memset(q, 0, sizeof(c->quantized));
    for (int g = 0, from = 0; g < w->groups; from += w->group_len[g++])
        for (int k = 0; k < w->bands; k++) {
            int book = c->book[g][k];
            if (!book || book > 11) continue;
            for (int win = from; win < from + w->group_len[g]; win++)
                for (int i = win * 128 + at[k], end = win * 128 + at[k + 1]; i < end;) {
                    int v = huffman(b, books[book], 8);
                    if (v < 0) return -1;
                    if (book <= 4) {
                        int x[4] = {v / 27, v / 9 % 3, v / 3 % 3, v % 3};
                        for (int j = 0; j < 4; j++) {
                            if (book <= 2) x[j]--;
                            else if (x[j] && bits(b, 1)) x[j] = -x[j];
                            q[i++] = x[j];
                        }
                    } else {
                        int base = book <= 6 ? 9 : book <= 8 ? 8 : book <= 10 ? 13 : 17, x[2] = {v / base, v % base};
                        if (book <= 6) {
                            x[0] -= 4;
                            x[1] -= 4;
                        } else {
                            int minus[2];
                            for (int j = 0; j < 2; j++) minus[j] = x[j] && bits(b, 1);
                            for (int j = 0; j < 2; j++) {
                                if (book == 11 && x[j] == 16) {
                                    int n = 4;
                                    while (n < 13 && bits(b, 1)) n++;
                                    x[j] = (1 << n) + (int)bits(b, n);
                                    if (x[j] > 8191) return -1;
                                }
                                if (minus[j]) x[j] = -x[j];
                            }
                        }
                        q[i++] = x[0];
                        q[i++] = x[1];
                    }
                }
            if (b->pos > b->end) return -1;
        }
    for (int i = 0; i < pulses; i++) {
        pulse_at += pulse_step[i];
        if (pulse_at >= 1024) return -1;
        q[pulse_at] += q[pulse_at] > 0 ? pulse_size[i] : -pulse_size[i];
    }
    float *s = c->spectrum;
    memset(s, 0, sizeof(c->spectrum));
    for (int g = 0, from = 0; g < w->groups; from += w->group_len[g++])
        for (int k = 0; k < w->bands; k++) {
            int book = c->book[g][k];
            if (!book || book > 13) continue;
            int step = c->scale[g][k] + (book == 13 ? 256 : 156);
            float size = steps[step < 0 ? 0 : step > 511 ? 511 : step];
            for (int win = from; win < from + w->group_len[g]; win++) {
                int i = win * 128 + at[k], end = win * 128 + at[k + 1];
                if (book == 13) { /* noise: only its loudness was sent */
                    float energy = 0;
                    for (int j = i; j < end; j++) {
                        a->random = a->random * 1664525u + 1013904223u;
                        s[j] = (float)(int)a->random;
                        energy += s[j] * s[j];
                    }
                    float by = energy > 0 ? size / (float)root(energy) : 0;
                    for (int j = i; j < end; j++) s[j] *= by;
                } else {
                    for (; i < end; i++) s[i] = q[i] < 0 ? -power43[-q[i]] * size : power43[q[i]] * size;
                }
            }
        }
    return 0;
}

static void shape_noise(const Aac *a, const Windows *w, Channel *c) { /* temporal noise shaping, 4.6.9 */
    static const u8 most_long[13] = {31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39, 39}, most_short[13] = {9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14};
    int is_short = w->sequence == 2;
    const u16 *at = is_short ? a->short_bands : a->long_bands;
    int most = is_short ? most_short[a->rate_index] : most_long[a->rate_index];
    if (most > w->bands) most = w->bands;
    for (int i = 0; i < (is_short ? 8 : 1); i++) {
        int top = is_short ? a->short_count : a->long_count;
        for (int f = 0; f < c->filter[i].filters; f++) {
            int bottom = top - c->filter[i].length[f], order = c->filter[i].order[f];
            if (bottom < 0) bottom = 0;
            int from = at[bottom < most ? bottom : most], to = at[top < most ? top : most];
            top = bottom;
            if (!order || to <= from) continue;
            int n = to - from, step = c->filter[i].down[f] ? -1 : 1;
            float *s = c->spectrum + i * 128 + (step > 0 ? from : to - 1);
            const float *co = c->filter[i].coef[f];
            for (int k = 0; k < n; k++, s += step)
                for (int m = 1; m <= (k < order ? k : order); m++) *s -= co[m] * s[-m * step];
        }
    }
}

/* The spectrum of one channel to 1024 samples of sound. */
static void to_sound(Aac *a, const Windows *w, const float *spectrum, int channel) {
    float t[2048], *out = a->sound[channel], *over = a->overlap[channel];
    const float *rise_long = a->last_shape[channel] ? kbd_long : sine_long, *rise_short = a->last_shape[channel] ? kbd_short : sine_short;
    const float *fall_long = w->shape ? kbd_long : sine_long, *fall_short = w->shape ? kbd_short : sine_short;
    if (w->sequence == 2) {
        float sum[2048];
        memset(sum, 0, sizeof(sum));
        for (int k = 0; k < 8; k++) {
            imdct(spectrum + k * 128, t, 128);
            const float *rise = k ? fall_short : rise_short;
            float *to = sum + 448 + k * 128;
            for (int i = 0; i < 128; i++) to[i] += t[i] * rise[i], to[128 + i] += t[128 + i] * fall_short[127 - i];
        }
        for (int i = 0; i < 1024; i++) out[i] = over[i] + sum[i];
        memcpy(over, sum + 1024, 1024 * sizeof(float));
    } else {
        imdct(spectrum, t, 1024);
        if (w->sequence == 3) { /* after short ones: a short rise */
            memset(t, 0, 448 * sizeof(float));
            for (int i = 0; i < 128; i++) t[448 + i] *= rise_short[i];
        } else {
            for (int i = 0; i < 1024; i++) t[i] *= rise_long[i];
        }
        for (int i = 0; i < 1024; i++) out[i] = over[i] + t[i];
        if (w->sequence == 1) { /* before short ones: a short fall */
            for (int i = 0; i < 128; i++) t[1472 + i] *= fall_short[127 - i];
            memset(t + 1600, 0, 448 * sizeof(float));
        } else {
            for (int i = 0; i < 1024; i++) t[1024 + i] *= fall_long[1023 - i];
        }
        memcpy(over, t + 1024, 1024 * sizeof(float));
    }
    a->last_shape[channel] = (u8)w->shape;
}

static int read_pair(Aac *a, Bits *b, int channel) { /* channel_pair_element */
    int common = (int)bits(b, 1), mask = 0;
    u8 used[8][64];
    memset(used, 0, sizeof(used));
    if (common) {
        if (read_windows(a, b, &a->w[0])) return -1;
        a->w[1] = a->w[0];
        mask = (int)bits(b, 2);
        if (mask == 3) return -1;
        for (int g = 0; g < a->w[0].groups; g++)
            for (int k = 0; k < a->w[0].bands; k++) used[g][k] = mask == 2 || (mask == 1 && bits(b, 1));
    }
    if (read_channel(a, b, &a->w[0], &a->c[0], common) || read_channel(a, b, &a->w[1], &a->c[1], common)) return -1;
    const Windows *w = &a->w[0];
    const u16 *at = w->sequence == 2 ? a->short_bands : a->long_bands;
    if (common)
        for (int g = 0, from = 0; g < w->groups; from += w->group_len[g++])
            for (int k = 0; k < w->bands; k++) {
                int book = a->c[1].book[g][k];
                for (int win = from; win < from + w->group_len[g]; win++) {
                    float *l = a->c[0].spectrum + win * 128, *r = a->c[1].spectrum + win * 128;
                    if (book >= 14) { /* intensity: the left one, at another loudness */
                        int step = 256 - a->c[1].scale[g][k];
                        float by = steps[step < 0 ? 0 : step > 511 ? 511 : step];
                        if ((book == 14) != (mask == 1 && used[g][k])) by = -by;
                        for (int i = at[k]; i < at[k + 1]; i++) r[i] = l[i] * by;
                    } else if (used[g][k] && book != 13 && a->c[0].book[g][k] != 13) { /* middle and side */
                        for (int i = at[k]; i < at[k + 1]; i++) {
                            float m = l[i], s = r[i];
                            l[i] = m + s;
                            r[i] = m - s;
                        }
                    }
                }
            }
    for (int i = 0; i < 2; i++) {
        if (a->c[i].tns) shape_noise(a, &a->w[i], &a->c[i]);
        to_sound(a, &a->w[i], a->c[i].spectrum, channel + i);
    }
    return 0;
}

static int read_frame(Aac *a, Bits *b, float mix[2][CHANNELS]) { /* raw_data_block */
    int n = 0, pairs = 0, singles = 0;
    for (;;) {
        int id = (int)bits(b, 3);
        if (id == 7 || b->pos > b->end) break;
        if (id == 4) { /* other data */
            bits(b, 4);
            int aligned = (int)bits(b, 1), count = (int)bits(b, 8);
            if (count == 255) count += (int)bits(b, 8);
            if (aligned) b->pos = (b->pos + 7) & ~7u;
            b->pos += (u32)count * 8;
        } else if (id == 6) { /* filling (and HE-AAC's upper half) */
            int count = (int)bits(b, 4);
            if (count == 15) count += (int)bits(b, 8) - 1;
            b->pos += (u32)count * 8;
        } else if (id == 5) { /* program_config_element */
            bits(b, 10);
            int front = (int)bits(b, 4), side = (int)bits(b, 4), back = (int)bits(b, 4), lfe = (int)bits(b, 2), data = (int)bits(b, 3), cc = (int)bits(b, 4);
            if (bits(b, 1)) bits(b, 4);
            if (bits(b, 1)) bits(b, 4);
            if (bits(b, 1)) bits(b, 3);
            b->pos += (u32)((front + side + back) * 5 + lfe * 4 + data * 4 + cc * 5);
            b->pos = (b->pos + 7) & ~7u;
            b->pos += bits(b, 8) * 8;
        } else if (id == 1) {
            bits(b, 4);
            if (n + 2 > CHANNELS || read_pair(a, b, n)) return -1;
            float by = pairs++ ? 0.7071f : 1;
            mix[0][n] = mix[1][n + 1] = by;
            mix[1][n] = mix[0][n + 1] = 0;
            n += 2;
        } else if (id == 0 || id == 3) {
            bits(b, 4);
            if (n + 1 > CHANNELS || read_channel(a, b, &a->w[0], &a->c[0], 0)) return -1;
            if (a->c[0].tns) shape_noise(a, &a->w[0], &a->c[0]);
            to_sound(a, &a->w[0], a->c[0].spectrum, n);
            mix[0][n] = mix[1][n] = id == 3 ? 0 : singles ? 0.5f : 0.7071f;
            singles += id == 0;
            n++;
        } else {
            return -1; /* (coupling: not in this profile's files) */
        }
    }
    if (n == 1) mix[0][0] = mix[1][0] = 1;
    return n;
}

int aac_decode(Aac *a, const unsigned char *data, size_t len, short out[2048]) {
    Bits b = {data, 0, (u32)len * 8};
    float mix[2][CHANNELS];
    memset(out, 0, 2048 * sizeof(short));
    int n = len < (1u << 24) ? read_frame(a, &b, mix) : -1;
    if (n <= 0) {
        memset(a->overlap, 0, sizeof(a->overlap));
        return -1;
    }
    for (int side = 0; side < 2; side++) {
        float total = 0;
        for (int c = 0; c < n; c++) total += mix[side][c];
        if (total > 1) total = 1 / total;
        else total = 1;
        for (int i = 0; i < 1024; i++) {
            float v = 0;
            for (int c = 0; c < n; c++) v += a->sound[c][i] * mix[side][c];
            v *= total;
            out[i * 2 + side] = (short)(v >= 32767 ? 32767 : v <= -32768 ? -32768 : v < 0 ? (int)(v - 0.5f) : (int)(v + 0.5f));
        }
    }
    return 0;
}

void aac_reset(Aac *a) { memset(a->overlap, 0, sizeof(a->overlap)); }
int aac_rate(const Aac *a) { return a->rate; }
void aac_free(Aac *a) { free(a); }

Aac *aac_new(const unsigned char *config, size_t len, const char **why) { /* 1.6.2.1 */
    static const struct {
        const u16 *l, *s;
        u8 nl, ns;
    } bands[13] = {{aac_long_96, aac_short_96, 41, 12}, {aac_long_96, aac_short_96, 41, 12}, {aac_long_64, aac_short_96, 47, 12},
                   {aac_long_48, aac_short_48, 49, 14}, {aac_long_48, aac_short_48, 49, 14}, {aac_long_32, aac_short_48, 51, 14},
                   {aac_long_24, aac_short_24, 47, 15}, {aac_long_24, aac_short_24, 47, 15}, {aac_long_16, aac_short_16, 43, 15},
                   {aac_long_16, aac_short_16, 43, 15}, {aac_long_16, aac_short_16, 43, 15}, {aac_long_8, aac_short_8, 40, 15},
                   {aac_long_8, aac_short_8, 40, 15}};
    const char *other;
    if (!why) why = &other;
    Bits b = {config, 0, (u32)len * 8};
    int type = (int)bits(&b, 5);
    if (type == 31) type = 32 + (int)bits(&b, 6);
    int index = (int)bits(&b, 4), rate = index == 15 ? (int)bits(&b, 24) : index < 13 ? rates[index] : 0;
    int channels = (int)bits(&b, 4);
    if (type == 5 || type == 29) { /* HE-AAC: what is inside it? */
        if (bits(&b, 4) == 15) bits(&b, 24);
        type = (int)bits(&b, 5);
    }
    *why = "this kind of sound is not supported (only AAC-LC is)";
    if (type != 2 || rate < 7000 || rate > 96000) return NULL;
    if (bits(&b, 1)) return NULL; /* (frames of 960 samples) */
    *why = "not enough memory for the sound";
    Aac *a = tables_make() ? calloc(1, sizeof(Aac)) : NULL;
    if (!a) return NULL;
    if (index == 15) { /* an unusual rate: the bands of the nearest one */
        static const int from[12] = {92017, 75132, 55426, 46009, 37566, 27713, 23004, 18783, 13856, 11502, 9391, 0};
        for (index = 0; rate < from[index];) index++;
    }
    a->rate = rate;
    a->rate_index = index;
    a->channels = channels;
    a->long_bands = bands[index].l;
    a->short_bands = bands[index].s;
    a->long_count = bands[index].nl;
    a->short_count = bands[index].ns;
    a->random = 1;
    return a;
}
