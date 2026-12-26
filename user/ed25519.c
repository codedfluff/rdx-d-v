/* ed25519.c - signatures as in RFC 8032 (see ed25519.h). */
#include "ed25519.h"
#include "field25519.h"
#include "x509.h"

typedef unsigned char u8;
typedef gf point[4]; /* X, Y, Z, T: x = X/Z, y = Y/Z, xy = T/Z */

static const gf D = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070, 0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
static const gf D2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0, 0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
static const gf ROOT = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43, 0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83}; /* of -1 */
static const gf BASE_X = {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c, 0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169};
static const gf BASE_Y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
/* How many times the base point can be added before it is back at zero. */
static const u64 ORDER[4] = {0x5812631a5cf5d3ed, 0x14def9dea2f79cd6, 0, 0x1000000000000000};

static void wipe(void *p, size_t n) {
    volatile u8 *v = p;
    while (n--) *v++ = 0;
}

static void set(gf o, const gf a) { memcpy(o, a, sizeof(gf)); }

static void add(point p, point q) { /* p += q, for all points alike */
    gf a, b, c, d, t, e, f, g, h;
    fsub(a, p[1], p[0]);
    fsub(t, q[1], q[0]);
    fmul(a, a, t);
    fadd(b, p[0], p[1]);
    fadd(t, q[0], q[1]);
    fmul(b, b, t);
    fmul(c, p[3], q[3]);
    fmul(c, c, D2);
    fmul(d, p[2], q[2]);
    fadd(d, d, d);
    fsub(e, b, a);
    fsub(f, d, c);
    fadd(g, d, c);
    fadd(h, b, a);
    fmul(p[0], e, f);
    fmul(p[1], h, g);
    fmul(p[2], g, f);
    fmul(p[3], e, h);
}

static void swap_points(point p, point q, int b) {
    for (int i = 0; i < 4; i++) swap_if(p[i], q[i], b);
}

/* out = s times q; q is used up. As long for one s as for another. */
static void times(point out, point q, const u8 s[32]) {
    memset(out, 0, sizeof(point));
    out[1][0] = out[2][0] = 1;
    for (int i = 255; i >= 0; i--) {
        int bit = s[i / 8] >> (i & 7) & 1;
        swap_points(out, q, bit);
        add(q, out);
        add(out, out);
        swap_points(out, q, bit);
    }
}

static void times_base(point out, const u8 s[32]) {
    point q;
    set(q[0], BASE_X);
    set(q[1], BASE_Y);
    memset(q[2], 0, sizeof(gf));
    q[2][0] = 1;
    fmul(q[3], BASE_X, BASE_Y);
    times(out, q, s);
}

static void write_point(u8 out[32], point p) {
    gf inverse, x, y;
    u8 packed[32];
    finvert(inverse, p[2]);
    fmul(x, p[0], inverse);
    fmul(y, p[1], inverse);
    pack(out, y);
    pack(packed, x);
    out[31] ^= (u8)((packed[0] & 1) << 7);
}

static int same(const gf a, const gf b) {
    u8 x[32], y[32];
    pack(x, a);
    pack(y, b);
    return !memcmp(x, y, 32);
}

/* The point 32 bytes stand for, with its x the other way round; 0, or -1. */
static int read_negative(point p, const u8 in[32]) {
    static const gf ONE = {1}, ZERO = {0};
    gf top, bottom, t, power;
    u8 packed[32];
    unpack(p[1], in);
    pack(packed, p[1]); /* (one way to write each point: no y of 2^255 - 19 or more) */
    packed[31] |= in[31] & 0x80;
    if (memcmp(packed, in, 32)) return -1;
    set(p[2], ONE);
    fsquare(top, p[1]);
    fmul(bottom, top, D);
    fsub(top, top, ONE);
    fadd(bottom, bottom, ONE); /* x^2 = top / bottom */
    /* x = top * bottom^3 * (top * bottom^7)^((p - 5) / 8) */
    fsquare(t, bottom);
    fmul(t, t, bottom);
    fmul(p[0], t, top);
    fsquare(t, t);
    fmul(t, t, bottom);
    fmul(t, t, top);
    set(power, t);
    for (int i = 250; i >= 0; i--) {
        fsquare(power, power);
        if (i != 1) fmul(power, power, t);
    }
    fmul(p[0], p[0], power);
    fsquare(t, p[0]);
    fmul(t, t, bottom);
    if (!same(t, top)) {
        fmul(p[0], p[0], ROOT);
        fsquare(t, p[0]);
        fmul(t, t, bottom);
        if (!same(t, top)) return -1;
    }
    pack(packed, p[0]);
    if (same(p[0], ZERO) && in[31] >> 7) return -1;
    if ((packed[0] & 1) == in[31] >> 7) fsub(p[0], ZERO, p[0]);
    fmul(p[3], p[0], p[1]);
    return 0;
}

/* ---- numbers modulo ORDER ---- */

static void reduce(u8 out[32], const u64 in[8]) {
    u64 r[4] = {0};
    for (int i = 511; i >= 0; i--) {
        for (int k = 3; k > 0; k--) r[k] = r[k] << 1 | r[k - 1] >> 63;
        r[0] = r[0] << 1 | (in[i / 64] >> (i & 63) & 1);
        u64 less[4], borrow = 0;
        for (int k = 0; k < 4; k++) {
            unsigned __int128 v = (unsigned __int128)r[k] - ORDER[k] - borrow;
            less[k] = (u64)v;
            borrow = (u64)(v >> 64) & 1;
        }
        for (int k = 0; k < 4; k++) r[k] = (r[k] & (0 - borrow)) | (less[k] & (borrow - 1));
    }
    memcpy(out, r, 32);
}

static void hash_number(u8 out[32], const u8 *a, size_t a_len, const u8 *b, const void *data, size_t len) {
    sha512_ctx c;
    u8 h[64];
    u64 wide[8];
    sha512_init(&c);
    sha512_update(&c, a, a_len);
    if (b) sha512_update(&c, b, 32);
    sha512_update(&c, data, len);
    sha512_final(&c, h);
    memcpy(wide, h, 64);
    reduce(out, wide);
}

/* ---- what others call ---- */

static void secrets(u8 h[64], const u8 seed[32]) {
    sha512(seed, 32, h);
    h[0] &= 248;
    h[31] = (u8)((h[31] & 127) | 64);
}

void ed25519_public(u8 out[32], const u8 seed[32]) {
    u8 h[64];
    point p;
    secrets(h, seed);
    times_base(p, h);
    write_point(out, p);
    wipe(h, sizeof(h));
}

void ed25519_sign(u8 out[64], const void *data, size_t len, const u8 seed[32]) {
    u8 h[64], pub[32], r[32], k[32], ahead[64];
    point p;
    ed25519_public(pub, seed);
    secrets(h, seed);
    hash_number(r, h + 32, 32, NULL, data, len);
    times_base(p, r);
    write_point(ahead, p);
    memcpy(ahead + 32, pub, 32);
    hash_number(k, ahead, 64, NULL, data, len);
    /* S = r + k * secret */
    u64 x[4], y[4], z[4], wide[8] = {0};
    memcpy(x, k, 32);
    memcpy(y, h, 32);
    memcpy(z, r, 32);
    for (int i = 0; i < 4; i++) {
        u64 over = 0;
        for (int j = 0; j < 4; j++) {
            unsigned __int128 v = (unsigned __int128)x[i] * y[j] + wide[i + j] + over;
            wide[i + j] = (u64)v;
            over = (u64)(v >> 64);
        }
        wide[i + 4] = over;
    }
    u64 over = 0;
    for (int i = 0; i < 8; i++) {
        unsigned __int128 v = (unsigned __int128)wide[i] + (i < 4 ? z[i] : 0) + over;
        wide[i] = (u64)v;
        over = (u64)(v >> 64);
    }
    memcpy(out, ahead, 32);
    reduce(out + 32, wide);
    wipe(h, sizeof(h));
    wipe(r, sizeof(r));
    wipe(y, sizeof(y));
    wipe(z, sizeof(z));
    wipe(wide, sizeof(wide));
}

int ed25519_verify(const u8 sig[64], const void *data, size_t len, const u8 pub[32]) {
    u64 s[4];
    memcpy(s, sig + 32, 32);
    int below = 0; /* (one signature, one way to write it) */
    for (int i = 3; i >= 0 && !below; i--) {
        if (s[i] > ORDER[i]) return -1;
        below = s[i] < ORDER[i];
    }
    if (!below) return -1;
    point a, p, q;
    if (read_negative(a, pub) != 0) return -1;
    u8 k[32], r[32];
    hash_number(k, sig, 32, pub, data, len);
    times(p, a, k);
    times_base(q, sig + 32);
    add(p, q);
    write_point(r, p);
    return memcmp(r, sig, 32) ? -1 : 0;
}
