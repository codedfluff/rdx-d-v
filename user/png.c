/* png.c - writing PNG files (see png.h).

   Each row is stored as its difference from the row above (or from the
   pixel to the left, whichever looks simpler), then squeezed with deflate:
   repeats are found with a table of where each three bytes were last seen,
   and written in deflate's fixed code. Screens, which are mostly flat
   colour, come out at a small part of their size. */
#include "png.h"

typedef struct {
    unsigned char *data;
    size_t len, max;
    unsigned bits;
    int count;
} Out;

static void byte(Out *o, unsigned v) {
    if (o->len < o->max) o->data[o->len] = (unsigned char)v;
    o->len++;
}

static void big4(Out *o, unsigned v) {
    for (int shift = 24; shift >= 0; shift -= 8) byte(o, v >> shift & 255);
}

/* `n` bits, lowest first. */
static void put(Out *o, unsigned v, int n) {
    o->bits |= v << o->count;
    o->count += n;
    while (o->count >= 8) {
        byte(o, o->bits & 255);
        o->bits >>= 8;
        o->count -= 8;
    }
}

/* A Huffman code: highest bit first. */
static void code(Out *o, unsigned v, int n) {
    unsigned turned = 0;
    for (int i = 0; i < n; i++) turned |= (v >> i & 1) << (n - 1 - i);
    put(o, turned, n);
}

/* A literal byte or a length code, in deflate's fixed code. */
static void symbol(Out *o, int s) {
    if (s < 144) code(o, (unsigned)(0x30 + s), 8);
    else if (s < 256) code(o, (unsigned)(0x190 + s - 144), 9);
    else if (s < 280) code(o, (unsigned)(s - 256), 7);
    else code(o, (unsigned)(0xC0 + s - 280), 8);
}

static void repeat(Out *o, int length, int distance) {
    static const short LENGTH[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const char LENGTH_BITS[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short DISTANCE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    int i = 28;
    while (LENGTH[i] > length) i--;
    symbol(o, 257 + i);
    put(o, (unsigned)(length - LENGTH[i]), LENGTH_BITS[i]);
    i = 29;
    while (DISTANCE[i] > distance) i--;
    code(o, (unsigned)i, 5);
    put(o, (unsigned)(distance - DISTANCE[i]), i < 4 ? 0 : i / 2 - 1);
}

static void squeeze(Out *o, const unsigned char *in, int len, int *last) {
    byte(o, 0x78);
    byte(o, 0x01);
    put(o, 3, 3); /* one block, the last, in the fixed code */
    for (int i = 0; i < 1 << 15; i++) last[i] = -1;
    for (int at = 0; at < len;) {
        int best = 0, from = -1;
        if (at + 3 <= len) {
            unsigned h = ((unsigned)in[at] | (unsigned)in[at + 1] << 8 | (unsigned)in[at + 2] << 16) * 2654435761u >> 17;
            from = last[h];
            last[h] = at;
            if (from >= 0 && at - from <= 32768) {
                int most = len - at < 258 ? len - at : 258;
                while (best < most && in[from + best] == in[at + best]) best++;
            }
        }
        if (best >= 4) {
            repeat(o, best, at - from);
            at += best;
        } else {
            symbol(o, in[at++]);
        }
    }
    symbol(o, 256);
    if (o->count) put(o, 0, 8 - o->count);
    unsigned a = 1, b = 0;
    for (int i = 0; i < len; i++) {
        a = (a + in[i]) % 65521;
        b = (b + a) % 65521;
    }
    big4(o, b << 16 | a);
}

/* Start a chunk; its length is filled in by chunk_end. */
static size_t chunk(Out *o, const char *name) {
    big4(o, 0);
    for (int i = 0; i < 4; i++) byte(o, (unsigned char)name[i]);
    return o->len;
}

static void chunk_end(Out *o, size_t start) {
    if (o->len > o->max) return;
    unsigned n = (unsigned)(o->len - start), crc = ~0u;
    for (int i = 0; i < 4; i++) o->data[start - 8 + (size_t)i] = (unsigned char)(n >> (24 - 8 * i));
    for (size_t i = start - 4; i < o->len; i++) {
        crc ^= o->data[i];
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    big4(o, ~crc);
}

unsigned char *png_encode(const unsigned *px, int w, int h, int stride, int alpha, size_t *len) {
    size_t row = (size_t)w * (alpha ? 4 : 3) + 1, size = row * (size_t)h;
    if (w <= 0 || h <= 0 || size > 0x70000000) return NULL;
    unsigned char *raw = malloc(size);
    Out o = {0};
    o.max = size + size / 8 + 1024; /* (the fixed code's worst case: 9 bits a byte) */
    o.data = malloc(o.max);
    int *last = malloc(sizeof(int) << 15), done = 0;
    if (raw && o.data && last) {
        unsigned char *p = raw;
        for (int j = 0; j < h; j++) {
            const unsigned *now = px + (size_t)j * (size_t)stride, *up = j ? now - stride : NULL;
            int same_up = 0, same_left = 0;
            for (int i = 1; i < w; i++) {
                same_up += up && now[i] == up[i];
                same_left += now[i] == now[i - 1];
            }
            int filter = up && same_up >= same_left ? 2 : 1;
            *p++ = (unsigned char)filter;
            for (int i = 0; i < w; i++) {
                unsigned v = now[i], base = filter == 2 ? up[i] : i ? now[i - 1] : 0;
                for (int shift = 16; shift >= 0; shift -= 8) *p++ = (unsigned char)((v >> shift & 255) - (base >> shift & 255));
                if (alpha) *p++ = (unsigned char)((v >> 24) - (base >> 24));
            }
        }
        static const unsigned char SIGNATURE[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        for (int i = 0; i < 8; i++) byte(&o, SIGNATURE[i]);
        size_t start = chunk(&o, "IHDR");
        big4(&o, (unsigned)w);
        big4(&o, (unsigned)h);
        byte(&o, 8);
        byte(&o, alpha ? 6 : 2); /* red, green, blue (and alpha) */
        byte(&o, 0);
        byte(&o, 0);
        byte(&o, 0);
        chunk_end(&o, start);
        start = chunk(&o, "IDAT");
        squeeze(&o, raw, (int)size, last);
        chunk_end(&o, start);
        chunk_end(&o, chunk(&o, "IEND"));
        done = o.len <= o.max;
    }
    free(raw);
    free(last);
    if (!done) {
        free(o.data);
        return NULL;
    }
    *len = o.len;
    return o.data;
}

int png_save(const char *path, const canvas *c, int x, int y, int w, int h) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (w > c->width - x) w = c->width - x;
    if (h > c->height - y) h = c->height - y;
    if (w <= 0 || h <= 0) return -1;
    size_t len;
    unsigned char *file = png_encode(c->pixels + (size_t)y * (size_t)c->stride + x, w, h, c->stride, 0, &len);
    int result = file && file_write(path, (const char *)file, len) == 0 ? 0 : -1;
    free(file);
    return result;
}
