/* media/flac.c - FLAC: sound without loss. */
#include "media/audio.h"

#define MOST_CHANNELS 8
#define MOST_BLOCK 65535

typedef struct {
    const unsigned char *data;
    size_t len, first, at; /* first: where the frames begin */
    int rate, channels, bits, block_most;
    i64 frames;
    int *sound[MOST_CHANNELS]; /* the block that was decoded */
    int block, used;
    i64 position;              /* the number of its first sample */
    /* reading bits */
    size_t end;
    u64 hold;
    int held, over;
} Flac;

static unsigned big(const unsigned char *p, int n) {
    unsigned v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

static void fill(Flac *f) {
    while (f->held <= 56) {
        u64 b = 0;
        if (f->at < f->end) b = f->data[f->at];
        else if (f->at > f->end + 16) f->over = 1;
        f->at++;
        f->hold |= b << (56 - f->held);
        f->held += 8;
    }
}

static unsigned bits(Flac *f, int n) { /* up to 32 */
    if (!n) return 0;
    if (f->held < n) fill(f);
    unsigned v = (unsigned)(f->hold >> (64 - n));
    f->hold <<= n;
    f->held -= n;
    return v;
}

static int bits_signed(Flac *f, int n) { return n ? (int)(bits(f, n) << (32 - n)) >> (32 - n) : 0; }

static int zeros(Flac *f) { /* how many before the next 1 */
    int n = 0;
    for (;;) {
        if (f->held < 32) fill(f);
        if (f->hold) {
            int z = __builtin_clzll(f->hold);
            if (z < f->held) {
                f->hold = z == 63 ? 0 : f->hold << (z + 1);
                f->held -= z + 1;
                return n + z;
            }
        }
        n += f->held;
        f->hold = 0;
        f->held = 0;
        if (f->over || n > 1 << 26) {
            f->over = 1;
            return 0;
        }
    }
}

static int header_crc(const unsigned char *p, size_t n) {
    unsigned c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = c & 0x80 ? (c << 1 ^ 0x07) & 255 : c << 1;
    }
    return (int)c;
}

typedef struct { int block, rate, mode, bits; i64 first; size_t len; } Header;

/* A frame's header at `at`: 0 if there is none. */
static int read_header(const Flac *f, size_t at, Header *h) {
    static const int RATES[12] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000}, BITS[8] = {0, 8, 12, 0, 16, 20, 24, 32};
    const unsigned char *p = f->data + at;
    if (at + 16 > f->len || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8 || p[3] & 1) return 0;
    int block = p[2] >> 4, rate = p[2] & 15, k = 4, more = 0;
    h->mode = p[3] >> 4;
    h->bits = BITS[p[3] >> 1 & 7];
    if (!block || rate == 15 || h->mode > 10 || (p[3] >> 1 & 7) == 3) return 0;
    i64 number = p[k++];
    if (number >= 0xC0) {
        while (more < 6 && number & 0x40 >> more) more++;
        number &= 0x3F >> more;
        for (int i = 0; i < more; i++) number = number << 6 | (p[k] & 0x3F), k++;
    } else if (number >= 0x80) return 0;
    if (at + (size_t)k + 6 > f->len) return 0;
    h->block = block == 1 ? 192 : block <= 5 ? 576 << (block - 2) : 256 << (block - 8);
    if (block == 6) h->block = p[k++] + 1;
    if (block == 7) h->block = (int)big(p + k, 2) + 1, k += 2;
    h->rate = rate < 12 ? RATES[rate] : 0;
    if (rate == 12) h->rate = p[k++] * 1000;
    if (rate == 13) h->rate = (int)big(p + k, 2), k += 2;
    if (rate == 14) h->rate = (int)big(p + k, 2) * 10, k += 2;
#ifndef RDX_FUZZ
    if (header_crc(p, (size_t)k) != p[k]) return 0;
#endif
    if ((h->mode < 8 ? h->mode + 1 : 2) != f->channels || (h->bits && h->bits != f->bits) || h->block > f->block_most) return 0;
    h->first = p[1] & 1 ? number : number * f->block_most;
    h->len = (size_t)k + 1;
    return 1;
}

static int rest_of(Flac *f, int *out, int order, int n) {
    int kind = (int)bits(f, 2), parts = (int)bits(f, 4), wide = kind == 1 ? 5 : 4;
    if (kind > 1 || n >> parts << parts != n || n >> parts < order) return -1;
    int i = order;
    for (int part = 0; part < 1 << parts; part++) {
        int k = (int)bits(f, wide), to = (part + 1) * (n >> parts);
        if (k == (1 << wide) - 1) {
            int raw = (int)bits(f, 5);
            for (; i < to; i++) out[i] = bits_signed(f, raw);
        } else
            for (; i < to; i++) {
                unsigned v = (unsigned)zeros(f) << k;
                v |= bits(f, k);
                out[i] = (int)(v >> 1) ^ -(int)(v & 1);
            }
        if (f->over) return -1;
    }
    return 0;
}

static int subframe(Flac *f, int *out, int n, int wide) {
    if (bits(f, 1)) return -1;
    int kind = (int)bits(f, 6), waste = bits(f, 1) ? zeros(f) + 1 : 0;
    wide -= waste;
    if (wide < 1 || wide > 32) return -1;
    if (kind == 0) {
        int v = bits_signed(f, wide);
        for (int i = 0; i < n; i++) out[i] = v;
    } else if (kind == 1) {
        for (int i = 0; i < n; i++) out[i] = bits_signed(f, wide);
    } else if (kind >= 8 && kind <= 12) {
        int order = kind - 8;
        if (order > n) return -1;
        for (int i = 0; i < order; i++) out[i] = bits_signed(f, wide);
        if (rest_of(f, out, order, n)) return -1;
        unsigned *o = (unsigned *)out;
        for (int i = order; i < n; i++) {
            if (order == 1) o[i] += o[i - 1];
            else if (order == 2) o[i] += 2 * o[i - 1] - o[i - 2];
            else if (order == 3) o[i] += 3 * (o[i - 1] - o[i - 2]) + o[i - 3];
            else if (order == 4) o[i] += 4 * (o[i - 1] + o[i - 3]) - 6 * o[i - 2] - o[i - 4];
        }
    } else if (kind >= 32) {
        int order = kind - 31, by[32];
        if (order > n) return -1;
        for (int i = 0; i < order; i++) out[i] = bits_signed(f, wide);
        int precision = (int)bits(f, 4) + 1, shift = bits_signed(f, 5);
        if (precision == 16 || shift < 0) return -1;
        for (int i = 0; i < order; i++) by[i] = bits_signed(f, precision);
        if (rest_of(f, out, order, n)) return -1;
        for (int i = order; i < n; i++) {
            i64 sum = 0;
            for (int j = 0; j < order; j++) sum += (i64)by[j] * out[i - 1 - j];
            out[i] = (int)((unsigned)out[i] + (unsigned)(sum >> shift));
        }
    } else return -1;
    if (waste)
        for (int i = 0; i < n; i++) out[i] = (int)((unsigned)out[i] << waste);
    return 0;
}

/* The next frame that is there, over anything damaged. */
static int next_block(Flac *f) {
    Header h;
    for (;;) {
        while (f->at + 16 < f->len && !read_header(f, f->at, &h)) {
            const unsigned char *p = memchr(f->data + f->at + 1, 0xFF, f->len - f->at - 1);
            f->at = p ? (size_t)(p - f->data) : f->len;
        }
        if (f->at + 16 >= f->len) return 0;
        size_t began = f->at;
        f->at += h.len;
        f->end = f->len;
        f->hold = 0;
        f->held = f->over = 0;
        int bad = 0;
        for (int c = 0; c < f->channels && !bad; c++) {
            int side = (h.mode == 8 && c == 1) || (h.mode == 9 && c == 0) || (h.mode == 10 && c == 1);
            bad = subframe(f, f->sound[c], h.block, f->bits + side);
        }
        if (bad || f->over) {
            f->at = began + 1;
            continue;
        }
        f->at -= (size_t)(f->held / 8); /* (what was read ahead) */
        f->at += 2;                     /* its checksum */
        int *a = f->sound[0], *b = f->sound[1];
        if (h.mode == 8) for (int i = 0; i < h.block; i++) b[i] = (int)((unsigned)a[i] - (unsigned)b[i]);
        else if (h.mode == 9) for (int i = 0; i < h.block; i++) a[i] = (int)((unsigned)a[i] + (unsigned)b[i]);
        else if (h.mode == 10)
            for (int i = 0; i < h.block; i++) {
                unsigned mid = (unsigned)a[i] << 1 | (b[i] & 1);
                a[i] = (int)(mid + (unsigned)b[i]) >> 1;
                b[i] = (int)(mid - (unsigned)b[i]) >> 1;
            }
        f->block = h.block;
        f->used = 0;
        f->position = h.first;
        return 1;
    }
}

static void flac_free(void *d) {
    Flac *f = d;
    for (int c = 0; c < MOST_CHANNELS; c++) free(f->sound[c]);
    free(f);
}

static void *flac_open(const unsigned char *data, size_t len, AudioInfo *info, const char **why) {
    Flac *f = calloc(1, sizeof(Flac));
    if (!f) return *why = "there is not enough memory", NULL;
    f->data = data;
    f->len = len;
    size_t at = 4;
    for (int last = 0; !last;) {
        if (at + 4 > len) break;
        int kind = data[at] & 127;
        size_t size = big(data + at + 1, 3);
        last = data[at] >> 7;
        at += 4;
        if (size > len - at) size = len - at;
        const unsigned char *p = data + at;
        if (kind == 0 && size >= 18) {
            f->block_most = (int)big(p + 2, 2);
            f->rate = (int)(big(p + 10, 3) >> 4);
            f->channels = (p[12] >> 1 & 7) + 1;
            f->bits = ((p[12] & 1) << 4 | p[13] >> 4) + 1;
            f->frames = (i64)(p[13] & 15) << 32 | big(p + 14, 4);
        } else if (kind == 4) audio_comments(p, size, info);
        else if (kind == 6) audio_picture_block(p, size, info);
        at += size;
    }
    f->first = f->at = at;
    *why = "this FLAC file cannot be played";
    int bad = !f->rate || f->bits < 4 || f->bits > 24 || f->block_most < 16;
    for (int c = 0; c < f->channels && !bad; c++) bad = (f->sound[c] = malloc(sizeof(int) * (size_t)(f->block_most + 1))) == NULL;
    if (bad) {
        flac_free(f);
        return NULL;
    }
    strcpy(info->kind, "FLAC");
    info->rate = f->rate;
    info->channels = f->channels;
    info->frames = f->frames;
    return f;
}

static int flac_read(void *d, float *out, int frames) {
    Flac *f = d;
    if (f->used >= f->block && !next_block(f)) return 0;
    int n = f->block - f->used;
    if (n > frames) n = frames;
    float by = 1.0f / (float)(1 << (f->bits - 1));
    const int *l = f->sound[0] + f->used, *r = f->sound[f->channels > 1] + f->used;
    if (f->channels < 3) for (int i = 0; i < n; i++) out[2 * i] = (float)l[i] * by, out[2 * i + 1] = (float)r[i] * by;
    else /* front left and right, the middle and those behind quieter in both */
        for (int i = 0; i < n; i++) {
            float a = (float)l[i], b = (float)r[i];
            for (int c = 2; c < f->channels; c++) {
                float v = (float)f->sound[c][f->used + i] * 0.7f;
                int both = c == 2 && f->channels != 4;
                if (c == 3 && f->channels >= 6) continue; /* (the lowest tones) */
                if (both || c % 2 == 0) a += v;
                if (both || c % 2 == 1) b += v;
            }
            out[2 * i] = a * by * 0.6f, out[2 * i + 1] = b * by * 0.6f;
        }
    f->used += n;
    return n;
}

/* Halve the part of the file it must be in, by the numbers in the frames'
   headers, and read on from there. */
static void flac_seek(void *d, i64 frame) {
    Flac *f = d;
    size_t low = f->first, high = f->len;
    Header h;
    while (high - low > 20000) {
        size_t half = low + (high - low) / 2, at = half;
        while (at < high && !read_header(f, at, &h)) at++;
        if (at < high && h.first <= frame) low = at;
        else high = half;
    }
    f->at = low;
    f->block = f->used = 0;
    while (next_block(f))
        if (f->position + f->block > frame) {
            if (f->position < frame) f->used = (int)(frame - f->position);
            return;
        }
}

const AudioKind AUDIO_FLAC = {flac_open, flac_read, flac_seek, flac_free};
