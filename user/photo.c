/* photo.c - see photo.h. */
#include "photo.h"
#include "libc/math.h"

/* ---------------------------------------------------------------- jpeg */

static const unsigned char ORDER[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
/* The tables of the standard's annex K. */
static const unsigned char ROUGH[2][64] = {
    {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99},
    {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};
static const unsigned char COUNTS[4][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1}, {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D}, {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1}, {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
static const unsigned char VALUES_DC[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const unsigned char VALUES_AC[2][162] = {
    {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
     0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
     0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA},
    {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39,
     0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
     0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA}};

typedef struct {
    unsigned char *p;
    size_t len, room;
    int failed, count;
    unsigned bits;
    unsigned short code[4][256];
    unsigned char size[4][256];
    float divide[2][64];        /* 1 / (table x what the transform leaves in) */
} Out;

static void byte_out(Out *o, unsigned b) {
    if (o->len == o->room) {
        size_t n = o->room * 2 + 65536;
        unsigned char *p = realloc(o->p, n);
        if (!p) { o->failed = 1, o->len = 0; return; }
        o->p = p, o->room = n;
    }
    o->p[o->len++] = (unsigned char)b;
}
static void word_out(Out *o, unsigned v) { byte_out(o, v >> 8), byte_out(o, v & 255); }
static void bits_out(Out *o, unsigned v, int n) {
    o->bits = o->bits << n | (v & ((1u << n) - 1)), o->count += n;
    while (o->count >= 8) {
        unsigned b = o->bits >> (o->count - 8) & 255;
        byte_out(o, b);
        if (b == 255) byte_out(o, 0);
        o->count -= 8;
    }
}

/* The cosine transform of eight numbers, by Arai, Agui and Nakajima: five
   multiplications; the results are scaled, which `divide` makes good. */
static void dct8(float *d, int s) {
    float a0 = d[0] + d[7 * s], a7 = d[0] - d[7 * s], a1 = d[s] + d[6 * s], a6 = d[s] - d[6 * s], a2 = d[2 * s] + d[5 * s], a5 = d[2 * s] - d[5 * s], a3 = d[3 * s] + d[4 * s], a4 = d[3 * s] - d[4 * s];
    float b0 = a0 + a3, b3 = a0 - a3, b1 = a1 + a2, b2 = a1 - a2;
    d[0] = b0 + b1, d[4 * s] = b0 - b1;
    float z1 = (b2 + b3) * 0.707106781f;
    d[2 * s] = b3 + z1, d[6 * s] = b3 - z1;
    b0 = a4 + a5, b1 = a5 + a6, b2 = a6 + a7;
    float z5 = (b0 - b2) * 0.382683433f, z2 = 0.541196100f * b0 + z5, z4 = 1.306562965f * b2 + z5, z3 = b1 * 0.707106781f, z11 = a7 + z3, z13 = a7 - z3;
    d[5 * s] = z13 + z2, d[3 * s] = z13 - z2, d[s] = z11 + z4, d[7 * s] = z11 - z4;
}
static void block_out(Out *o, float *d, int which, int *dc) {
    int v[64], zeros = 0, last = 0;
    for (int i = 0; i < 8; i++) dct8(d + i * 8, 1);
    for (int i = 0; i < 8; i++) dct8(d + i, 8);
    for (int i = 0; i < 64; i++) { float f = d[ORDER[i]] * o->divide[which][ORDER[i]]; if ((v[i] = (int)(f < 0 ? f - 0.5f : f + 0.5f))) last = i; }
    for (int i = 0; i <= last || i == 0; i++) {
        int n = i ? v[i] : v[0] - *dc, size = 0, table = which * 2 + (i > 0);
        if (i && !n) { zeros++; continue; }
        for (; zeros > 15; zeros -= 16) bits_out(o, o->code[table][0xF0], o->size[table][0xF0]);
        for (int m = n < 0 ? -n : n; m; m >>= 1) size++;
        bits_out(o, o->code[table][zeros << 4 | size], o->size[table][zeros << 4 | size]);
        if (size) bits_out(o, (unsigned)(n < 0 ? n - 1 : n), size);
        zeros = 0;
    }
    if (last < 63) bits_out(o, o->code[which * 2 + 1][0], o->size[which * 2 + 1][0]);
    *dc = v[0];
}

unsigned char *jpeg_encode(const unsigned *px, int w, int h, int stride, int quality, const unsigned char *exif, size_t exif_len, size_t *len) {
    static const float SCALE[8] = {1, 1.387039845f, 1.306562965f, 1.175875602f, 1, 0.785694958f, 0.541196100f, 0.275899379f};
    Out *o = calloc(1, sizeof(*o));
    if (!o || w < 1 || h < 1 || w > 65535 || h > 65535) return free(o), NULL;
    quality = quality < 1 ? 1 : quality > 100 ? 100 : quality;
    int k = quality < 50 ? 5000 / quality : 200 - quality * 2, half = quality < 93, dc[3] = {0, 0, 0}; /* half: colours in half the size */
    word_out(o, 0xFFD8);
    word_out(o, 0xFFE0), word_out(o, 16);
    for (int i = 0; i < 14; i++) byte_out(o, (unsigned char)"JFIF\0\1\1\0\0\1\0\1\0\0"[i]);
    for (size_t at = 2; exif && at + 4 < exif_len && exif[at] == 0xFF;) { /* the camera's part, upright now */
        size_t size = (size_t)exif[at + 2] << 8 | exif[at + 3];
        if (exif[at + 1] == 0xFF) { at++; continue; }
        if (exif[at + 1] == 0xDA || size < 2 || at + 2 + size > exif_len) break;
        if (exif[at + 1] == 0xE1 && size > 20 && !memcmp(exif + at + 4, "Exif\0\0", 6)) {
            size_t begin = o->len;
            for (size_t i = 0; i < size + 2; i++) byte_out(o, exif[at + i]);
            if (o->failed) break;
            unsigned char *t = o->p + begin + 10;
            size_t room = size - 8;
            int big = t[0] == 'M';
#define GET2(p) ((unsigned)(big ? (p)[0] << 8 | (p)[1] : (p)[1] << 8 | (p)[0]))
            size_t f = big ? (size_t)t[4] << 24 | (size_t)t[5] << 16 | (size_t)t[6] << 8 | t[7] : (size_t)t[7] << 24 | (size_t)t[6] << 16 | (size_t)t[5] << 8 | t[4];
            if (f + 2 < room && f + 6 + GET2(t + f) * 12 <= room) memset(t + f + 2 + GET2(t + f) * 12, 0, 4); /* (the small picture in it is the old one's) */
            if (f + 2 < room) for (unsigned i = 0, n = GET2(t + f); i < n && f + 14 + i * 12 <= room; i++) { unsigned char *e = t + f + 2 + i * 12; if (GET2(e) == 0x112) e[big ? 9 : 8] = 1, e[big ? 8 : 9] = 0; }
            break;
        }
        at += 2 + size;
    }
    for (int t = 0; t < 2; t++) {
        word_out(o, 0xFFDB), word_out(o, 67), byte_out(o, (unsigned)t);
        for (int i = 0; i < 64; i++) {
            int q = (ROUGH[t][ORDER[i]] * k + 50) / 100;
            q = q < 1 ? 1 : q > 255 ? 255 : q;
            byte_out(o, (unsigned)q);
            o->divide[t][ORDER[i]] = 1.0f / ((float)q * SCALE[ORDER[i] >> 3] * SCALE[ORDER[i] & 7] * 8);
        }
    }
    word_out(o, 0xFFC0), word_out(o, 17), byte_out(o, 8), word_out(o, (unsigned)h), word_out(o, (unsigned)w), byte_out(o, 3);
    for (unsigned i = 0; i < 3; i++) byte_out(o, i + 1), byte_out(o, i == 0 && half ? 0x22 : 0x11), byte_out(o, i > 0);
    for (unsigned t = 0; t < 4; t++) {
        const unsigned char *values = t & 1 ? VALUES_AC[t >> 1] : VALUES_DC;
        int n = t & 1 ? 162 : 12, code = 0, at = 0;
        word_out(o, 0xFFC4), word_out(o, (unsigned)(19 + n)), byte_out(o, (t & 1) << 4 | t >> 1);
        for (int i = 0; i < 16; i++) byte_out(o, COUNTS[t][i]);
        for (int i = 0; i < n; i++) byte_out(o, values[i]);
        for (int l = 0; l < 16; l++, code <<= 1) for (int i = 0; i < COUNTS[t][l]; i++, at++) o->code[t][values[at]] = (unsigned short)code++, o->size[t][values[at]] = (unsigned char)(l + 1);
    }
    word_out(o, 0xFFDA), word_out(o, 12), byte_out(o, 3), byte_out(o, 1), byte_out(o, 0), byte_out(o, 2), byte_out(o, 0x11), byte_out(o, 3), byte_out(o, 0x11), byte_out(o, 0), byte_out(o, 63), byte_out(o, 0);
    int step = half ? 16 : 8;
    for (int y = 0; y < h && !o->failed; y += step)
        for (int x = 0; x < w; x += step) {
            float part[3][256], b[64];
            for (int j = 0; j < step; j++) {
                const unsigned *row = px + (size_t)(y + j < h ? y + j : h - 1) * (size_t)stride;
                for (int i = 0; i < step; i++) {
                    unsigned c = row[x + i < w ? x + i : w - 1];
                    float r = (float)(c >> 16 & 255), g = (float)(c >> 8 & 255), l = (float)(c & 255);
                    part[0][j * step + i] = 0.299f * r + 0.587f * g + 0.114f * l - 128;
                    part[1][j * step + i] = -0.168736f * r - 0.331264f * g + 0.5f * l;
                    part[2][j * step + i] = 0.5f * r - 0.418688f * g - 0.081312f * l;
                }
            }
            for (int n = 0; n < (half ? 4 : 1); n++) {
                for (int j = 0; j < 8; j++) memcpy(b + j * 8, part[0] + ((n >> 1) * 8 + j) * step + (n & 1) * 8, 8 * sizeof(float));
                block_out(o, b, 0, &dc[0]);
            }
            for (int c = 1; c < 3; c++) {
                if (half) for (int j = 0; j < 8; j++) for (int i = 0; i < 8; i++) { const float *p = part[c] + j * 32 + i * 2; b[j * 8 + i] = (p[0] + p[1] + p[16] + p[17]) * 0.25f; }
                else memcpy(b, part[c], sizeof(b));
                block_out(o, b, 1, &dc[c]);
            }
        }
    if (o->count) bits_out(o, 127, 8 - o->count);
    word_out(o, 0xFFD9);
    unsigned char *p = o->p;
    *len = o->len;
    if (o->failed) free(p), p = NULL;
    free(o);
    return p;
}

/* ---------------------------------------------------------------- corrections */

const char *const PHOTO_STYLES[] = {"As it is", "Black and white", "Strong black and white", "Sepia", "Vivid", "Soft", "Cool", "Warm evening", "Faded", NULL};

int photo_changed(const PhotoEdit *e) { static const PhotoEdit none; return memcmp(e, &none, sizeof(none)) != 0; }

static int new_image(image *o, int w, int h) {
    o->width = w < 1 ? 1 : w, o->height = h < 1 ? 1 : h;
    return (o->pixels = malloc((size_t)o->width * (size_t)o->height * 4)) ? 0 : -1;
}

int photo_small(const image *p, int w, int h, image *o) {
    double k = 1;
    if (p->width > w) k = (double)w / p->width;
    if (p->height * k > h) k = (double)h / p->height;
    if (new_image(o, (int)(p->width * k + 0.5), (int)(p->height * k + 0.5)) != 0) return -1;
    if (o->width == p->width && o->height == p->height) { memcpy(o->pixels, p->pixels, (size_t)p->width * (size_t)p->height * 4); return 0; }
    for (int y = 0; y < o->height; y++) {
        int y0 = (int)((i64)y * p->height / o->height), y1 = (int)((i64)(y + 1) * p->height / o->height);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < o->width; x++) {
            int x0 = (int)((i64)x * p->width / o->width), x1 = (int)((i64)(x + 1) * p->width / o->width);
            if (x1 <= x0) x1 = x0 + 1;
            u64 s[4] = {0}, n = (u64)(x1 - x0) * (u64)(y1 - y0);
            for (int j = y0; j < y1; j++) { const unsigned *r = p->pixels + (size_t)j * (size_t)p->width; for (int i = x0; i < x1; i++) { unsigned c = r[i]; s[0] += c >> 24, s[1] += c >> 16 & 255, s[2] += c >> 8 & 255, s[3] += c & 255; } }
            o->pixels[(size_t)y * (size_t)o->width + (size_t)x] = (unsigned)((s[0] + n / 2) / n) << 24 | (unsigned)((s[1] + n / 2) / n) << 16 | (unsigned)((s[2] + n / 2) / n) << 8 | (unsigned)((s[3] + n / 2) / n);
        }
    }
    return 0;
}

/* Turning, straightening, cutting: from where in the picture does each pixel come? */
typedef struct { double w, h, zoom, sine, cosine, left, top, wide, high; int turn, flip; } Frame;
static Frame frame_of(const image *p, const PhotoEdit *e) {
    Frame f;
    double a = e->straighten * 3.14159265358979 / 180;
    f.turn = ((e->turn % 4) + 4) % 4, f.flip = e->flip;
    f.w = f.turn & 1 ? p->height : p->width, f.h = f.turn & 1 ? p->width : p->height;
    f.sine = sin(a), f.cosine = cos(a);
    double s = f.sine < 0 ? -f.sine : f.sine, k1 = f.cosine + s * f.h / f.w, k2 = f.cosine + s * f.w / f.h;
    f.zoom = k1 > k2 ? k1 : k2; /* (so much nearer that no empty corner shows) */
    int all = e->right <= e->left || e->bottom <= e->top;
    f.left = all ? 0 : e->left * f.w, f.top = all ? 0 : e->top * f.h, f.wide = all ? f.w : (e->right - e->left) * f.w, f.high = all ? f.h : (e->bottom - e->top) * f.h;
    f.wide = floor(f.wide + 0.5), f.high = floor(f.high + 0.5); /* whole pixels: what is only cut stays exactly as it is */
    if (f.wide < 1) f.wide = 1;
    if (f.high < 1) f.high = 1;
    f.left = floor(f.left + 0.5), f.top = floor(f.top + 0.5);
    if (f.left > f.w - f.wide) f.left = f.w - f.wide;
    if (f.top > f.h - f.high) f.top = f.h - f.high;
    return f;
}
void photo_size(const image *p, const PhotoEdit *e, int *w, int *h) {
    Frame f = frame_of(p, e);
    *w = f.wide < 1 ? 1 : (int)(f.wide + 0.5), *h = f.high < 1 ? 1 : (int)(f.high + 0.5);
}
static int reframe(const image *p, const PhotoEdit *e, int most, image *o) {
    Frame f = frame_of(p, e);
    double k = 1;
    if (most > 0 && (f.wide > most || f.high > most)) k = f.wide > f.high ? most / f.wide : most / f.high;
    if (new_image(o, (int)(f.wide * k + 0.5), (int)(f.high * k + 0.5)) != 0) return -1;
    double sx = f.wide / o->width, sy = f.high / o->height, z = 1 / f.zoom;
    int plain = f.sine == 0 && sx == 1 && sy == 1;
    for (int y = 0; y < o->height; y++)
        for (int x = 0; x < o->width; x++) {
            double u = f.left + (x + 0.5) * sx - f.w / 2, v = f.top + (y + 0.5) * sy - f.h / 2;
            double a = (u * f.cosine + v * f.sine) * z + f.w / 2, b = (v * f.cosine - u * f.sine) * z + f.h / 2, t; /* in the turned picture */
            if (f.flip) a = f.w - a;
            if (f.turn == 1) t = a, a = b, b = f.w - t;
            else if (f.turn == 2) a = f.w - a, b = f.h - b;
            else if (f.turn == 3) t = a, a = f.h - b, b = t;
            a -= 0.5, b -= 0.5;
            int i = (int)floor(plain ? a + 0.5 : a), j = (int)floor(plain ? b + 0.5 : b);
#define AT(i, j) p->pixels[(size_t)((j) < 0 ? 0 : (j) >= p->height ? p->height - 1 : (j)) * (size_t)p->width + (size_t)((i) < 0 ? 0 : (i) >= p->width ? p->width - 1 : (i))]
            unsigned c = AT(i, j);
            if (!plain) {
                unsigned fx = (unsigned)((a - i) * 256), fy = (unsigned)((b - j) * 256), c1 = AT(i + 1, j), c2 = AT(i, j + 1), c3 = AT(i + 1, j + 1), r = 0;
                for (int n = 0; n < 32; n += 8) r |= ((((c >> n & 255) * (256 - fx) + (c1 >> n & 255) * fx) * (256 - fy) + ((c2 >> n & 255) * (256 - fx) + (c3 >> n & 255) * fx) * fy + 32768) >> 16) << n;
                c = r;
            }
            o->pixels[(size_t)y * (size_t)o->width + (size_t)x] = c;
        }
    return 0;
}

static float bent(float v, const PhotoEdit *e) { /* 0 to 1: light, contrast, dark and bright parts */
    float x = v;
    if (e->light) x = powf(x, powf(2, -e->light / 70));
    if (e->shadows) { float d = 1 - x; x += e->shadows / 100 * 0.45f * d * d * d * x * 3; }
    if (e->highlights) { float b = x * x * x; x += e->highlights / 100 * 0.45f * b * (1 - x) * 3; }
    if (e->contrast) {
        float k = e->contrast / 100, s = x * x * (3 - 2 * x); /* an S, or flatter */
        x = k > 0 ? x + (s - x) * k * 1.4f : 0.5f + (x - 0.5f) * (1 + k * 0.7f);
    }
    return x < 0 ? 0 : x > 1 ? 1 : x;
}

static void colors(image *o, const PhotoEdit *user) {
    PhotoEdit e = *user;
    float grey = 0, sepia = 0, lift = 0;
    switch (e.style) {
    case 1: grey = 1; break;
    case 2: grey = 1, e.contrast += 45, e.shadows -= 15; break;
    case 3: grey = 1, sepia = 1; break;
    case 4: e.color += 38, e.contrast += 18; break;
    case 5: e.color -= 18, e.contrast -= 22, e.shadows += 22; break;
    case 6: e.warmth -= 32, e.color -= 8; break;
    case 7: e.warmth += 40, e.shadows -= 10, e.color += 12; break;
    case 8: e.color -= 32, e.contrast -= 18, lift = 0.09f, e.warmth += 8; break;
    default: break;
    }
    float curve[3][256], more[3] = {1 + e.warmth / 100 * 0.28f, 1 - e.tint / 100 * 0.18f, 1 - e.warmth / 100 * 0.28f}, full = e.color > 0 ? 1 + e.color / 60 : 1 + e.color / 100;
    int curved = e.light != 0 || e.contrast != 0 || e.highlights != 0 || e.shadows != 0 || e.warmth != 0 || e.tint != 0 || lift > 0, mixed = grey > 0 || e.color != 0, w = o->width, h = o->height;
    for (int c = 0; c < 3; c++) for (int i = 0; i < 256; i++) { float v = (float)i / 255 * more[c]; v = bent(v > 1 ? 1 : v, &e); curve[c][i] = lift + v * (1 - lift); }
    float mx = (float)w / 2, my = (float)h / 2, far = 1 / (mx * mx + my * my);
    if (curved || mixed || e.corners != 0)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                unsigned *p = &o->pixels[(size_t)y * (size_t)w + (size_t)x], q = *p;
                float r = curve[0][q >> 16 & 255], g = curve[1][q >> 8 & 255], b = curve[2][q & 255];
                if (mixed) {
                    float l = 0.299f * r + 0.587f * g + 0.114f * b;
                    if (grey > 0) r = g = b = l;
                    else r = l + (r - l) * full, g = l + (g - l) * full, b = l + (b - l) * full;
                    if (sepia > 0) r = l * 1.07f + 0.03f, g = l * 0.92f + 0.015f, b = l * 0.72f;
                }
                if (e.corners != 0) {
                    float dx = (float)x - mx, dy = (float)y - my, d = (dx * dx + dy * dy) * far, k = 1 + e.corners / 100 * 0.85f * d * d;
                    r *= k, g *= k, b *= k;
                }
                int ri = (int)(r * 255 + 0.5f), gi = (int)(g * 255 + 0.5f), bi = (int)(b * 255 + 0.5f);
#define IN(v) (unsigned)((v) < 0 ? 0 : (v) > 255 ? 255 : (v))
                *p = (q & 0xFF000000) | IN(ri) << 16 | IN(gi) << 8 | IN(bi);
            }
    if (e.sharp != 0 && w > 2 && h > 2) { /* against (or with) the mean of its neighbours */
        unsigned *rows = malloc((size_t)w * 8);
        int k = (int)(e.sharp * (e.sharp > 0 ? 3 : 2.4f));
        if (!rows) return;
        unsigned *before = rows, *now = rows + w;
        memcpy(before, o->pixels, (size_t)w * 4);
        for (int y = 1; y + 1 < h; y++) {
            unsigned *p = o->pixels + (size_t)y * (size_t)w, *next = p + w;
            memcpy(now, p, (size_t)w * 4);
            for (int x = 1; x + 1 < w; x++) {
                unsigned r = now[x] & 0xFF000000;
                for (int s = 0; s < 24; s += 8) {
#define C(q) (int)((q) >> s & 255)
                    int m = C(now[x]), mean = (C(before[x - 1]) + C(before[x + 1]) + C(next[x - 1]) + C(next[x + 1]) + 2 * (C(before[x]) + C(next[x]) + C(now[x - 1]) + C(now[x + 1])) + 4 * m + 8) >> 4;
                    int v = m + (m - mean) * k / 100;
                    r |= IN(v) << s;
                }
                p[x] = r;
            }
            unsigned *t = before;
            before = now, now = t;
        }
        free(rows);
    }
}

int photo_make(const image *from, const PhotoEdit *e, int most, image *out) {
    if (reframe(from, e, most, out) != 0) return -1;
    colors(out, e);
    return 0;
}

void photo_auto(const image *p, PhotoEdit *e) {
    u64 count[256] = {0}, sum[3] = {0}, all = 0, step = (u64)p->width * (u64)p->height / 200000 + 1, n = (u64)p->width * (u64)p->height;
    for (u64 i = 0; i < n; i += step) {
        unsigned c = p->pixels[i], r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
        count[(r * 77 + g * 150 + b * 29) >> 8]++, sum[0] += r, sum[1] += g, sum[2] += b, all++;
    }
    int low = 0, high = 255, middle = 0;
    u64 at = 0;
    for (int i = 0; i < 256; i++) { at += count[i]; if (at < all / 100) low = i; if (at < all / 2) middle = i; if (at < all - all / 100) high = i; }
    float want = (float)middle / 255, light = want > 0.02f ? (float)(log(log(0.46) / log(want > 0.98f ? 0.98 : (double)want)) / 0.693147) * -70 : 60;
    e->light = light * 0.5f > 45 ? 45 : light * 0.5f < -35 ? -35 : light * 0.5f;
    e->contrast = (float)(255 - (high - low)) * 0.35f > 45 ? 45 : (float)(255 - (high - low)) * 0.35f;
    double grey = (double)(sum[0] + sum[1] + sum[2]) / 3 + 1; /* (if one colour is everywhere, a little against it) */
    double off = ((double)sum[2] - (double)sum[0]) / grey * 60;
    e->warmth = (float)(off > 22 ? 22 : off < -22 ? -22 : off);
    e->color = 10;
}
