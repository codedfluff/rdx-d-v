/* argon2.c - Argon2id (RFC 9106) and BLAKE2b (RFC 7693) under it.

   The hash fills much memory with blocks that depend on others all over it:
   whoever wants to try many passwords needs that memory for each of them. */
#include "argon2.h"

typedef unsigned long long word;

/* ---- BLAKE2b ---- */

typedef struct {
    word h[8], count;
    unsigned char block[128];
    size_t have, out_len;
} Blake;

static const word START[8] = {0x6A09E667F3BCC908, 0xBB67AE8584CAA73B, 0x3C6EF372FE94F82B, 0xA54FF53A5F1D36F1,
                              0x510E527FADE682D1, 0x9B05688C2B3E6C1F, 0x1F83D9ABFB41BD6B, 0x5BE0CD19137E2179};
static const unsigned char ORDER[10][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4}, {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13}, {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11}, {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5}, {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0}};

static word turn(word v, int n) { return v >> n | v << (64 - n); }

static void blake_block(Blake *b, int last) {
    word v[16], m[16];
    memcpy(m, b->block, 128);
    memcpy(v, b->h, 64);
    memcpy(v + 8, START, 64);
    v[12] ^= b->count;
    if (last) v[14] = ~v[14];
#define MIX(a, b, c, d, x, y) \
    (a += b + (x), d = turn(d ^ a, 32), c += d, b = turn(b ^ c, 24), a += b + (y), d = turn(d ^ a, 16), c += d, b = turn(b ^ c, 63))
    for (int r = 0; r < 12; r++) {
        const unsigned char *o = ORDER[r % 10];
        MIX(v[0], v[4], v[8], v[12], m[o[0]], m[o[1]]);
        MIX(v[1], v[5], v[9], v[13], m[o[2]], m[o[3]]);
        MIX(v[2], v[6], v[10], v[14], m[o[4]], m[o[5]]);
        MIX(v[3], v[7], v[11], v[15], m[o[6]], m[o[7]]);
        MIX(v[0], v[5], v[10], v[15], m[o[8]], m[o[9]]);
        MIX(v[1], v[6], v[11], v[12], m[o[10]], m[o[11]]);
        MIX(v[2], v[7], v[8], v[13], m[o[12]], m[o[13]]);
        MIX(v[3], v[4], v[9], v[14], m[o[14]], m[o[15]]);
    }
    for (int i = 0; i < 8; i++) b->h[i] ^= v[i] ^ v[i + 8];
}

static void blake_start(Blake *b, size_t out_len) {
    memset(b, 0, sizeof(*b));
    memcpy(b->h, START, 64);
    b->h[0] ^= 0x01010000 ^ out_len;
    b->out_len = out_len;
}

static void blake_add(Blake *b, const void *data, size_t len) {
    const unsigned char *d = data;
    while (len) {
        if (b->have == 128) { /* (a full one is only worked in when more comes: the last is special) */
            b->count += 128;
            blake_block(b, 0);
            b->have = 0;
        }
        size_t n = 128 - b->have < len ? 128 - b->have : len;
        memcpy(b->block + b->have, d, n);
        b->have += n, d += n, len -= n;
    }
}

static void blake_end(Blake *b, unsigned char *out) {
    b->count += b->have;
    memset(b->block + b->have, 0, 128 - b->have);
    blake_block(b, 1);
    memcpy(out, b->h, b->out_len);
}

void blake2b(const void *data, size_t len, unsigned char *out, size_t out_len) {
    Blake b;
    blake_start(&b, out_len);
    blake_add(&b, data, len);
    blake_end(&b, out);
}

/* ---- Argon2 ---- */

typedef struct {
    word v[128];
} Block;

static void add_number(Blake *b, unsigned v) { blake_add(b, &v, 4); }

/* A hash of any length, from ones of 64 bytes. */
static void long_hash(const unsigned char *data, size_t len, unsigned char *out, size_t out_len) {
    Blake b;
    unsigned char v[64];
    blake_start(&b, out_len < 64 ? out_len : 64);
    add_number(&b, (unsigned)out_len);
    blake_add(&b, data, len);
    if (out_len <= 64) {
        blake_end(&b, out);
        return;
    }
    blake_end(&b, v);
    for (;;) {
        memcpy(out, v, 32);
        out += 32, out_len -= 32;
        if (out_len <= 64) break;
        blake2b(v, 64, v, 64);
    }
    blake2b(v, 64, out, out_len);
}

static inline word mul_add(word a, word b) { return a + b + 2 * (word)(unsigned)a * (unsigned)b; }

#define STEP(a, b, c, d) \
    (a = mul_add(a, b), d = turn(d ^ a, 32), c = mul_add(c, d), b = turn(b ^ c, 24), a = mul_add(a, b), d = turn(d ^ a, 16), c = mul_add(c, d), b = turn(b ^ c, 63))
#define ROUND(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) \
    (STEP(a, e, i, m), STEP(b, f, j, n), STEP(c, g, k, o), STEP(d, h, l, p), STEP(a, f, k, p), STEP(b, g, l, m), STEP(c, h, i, n), STEP(d, e, j, o))

/* to = (to, if `more`) ^ mixed(a ^ b) */
static void compress(const Block *a, const Block *b, Block *to, int more) {
    Block r, z;
    for (int i = 0; i < 128; i++) r.v[i] = a->v[i] ^ b->v[i];
    z = r;
    if (more)
        for (int i = 0; i < 128; i++) r.v[i] ^= to->v[i];
    for (word *v = z.v; v < z.v + 128; v += 16)
        ROUND(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
    for (word *v = z.v; v < z.v + 16; v += 2)
        ROUND(v[0], v[1], v[16], v[17], v[32], v[33], v[48], v[49], v[64], v[65], v[80], v[81], v[96], v[97], v[112], v[113]);
    for (int i = 0; i < 128; i++) to->v[i] = r.v[i] ^ z.v[i];
}

int argon2id(const void *password, size_t password_len, const void *salt, size_t salt_len, unsigned memory, unsigned times, unsigned lanes,
             const void *secret, size_t secret_len, const void *extra, size_t extra_len, unsigned char *out, size_t out_len) {
    if (!lanes || !times || memory < 8 * lanes || out_len < 4) return -1;
    unsigned part = memory / (4 * lanes), length = 4 * part; /* a lane has four parts, of blocks of 1 KiB */
    /* As much as it takes and no more (malloc makes powers of two), kept for
       the next time: whoever runs for long lets another program do this. */
    static Block *all;
    static size_t room;
    size_t need = (size_t)length * lanes * sizeof(Block);
    if (need > room) {
        all = (Block *)proc_alloc(0, need, MEM_WRITE);
        room = all ? need : 0;
    }
    if (!all) return -1;

    unsigned char first[72];
    Blake b;
    blake_start(&b, 64);
    add_number(&b, lanes), add_number(&b, (unsigned)out_len), add_number(&b, memory), add_number(&b, times);
    add_number(&b, 0x13), add_number(&b, 2);
    add_number(&b, (unsigned)password_len), blake_add(&b, password, password_len);
    add_number(&b, (unsigned)salt_len), blake_add(&b, salt, salt_len);
    add_number(&b, (unsigned)secret_len), blake_add(&b, secret, secret_len);
    add_number(&b, (unsigned)extra_len), blake_add(&b, extra, extra_len);
    blake_end(&b, first);
    for (unsigned lane = 0; lane < lanes; lane++)
        for (unsigned i = 0; i < 2; i++) {
            memcpy(first + 64, &i, 4);
            memcpy(first + 68, &lane, 4);
            long_hash(first, 72, (unsigned char *)&all[(size_t)lane * length + i], 1024);
        }

    static const Block NONE;
    for (unsigned pass = 0; pass < times; pass++)
        for (unsigned quarter = 0; quarter < 4; quarter++)
            for (unsigned lane = 0; lane < lanes; lane++) {
                /* In the first half of the first pass the places do not depend
                   on the password (nobody can read it off them); then they do. */
                int fixed = pass == 0 && quarter < 2;
                Block input = {{pass, lane, quarter, (word)length * lanes, times, 2}}, places = {{0}};
                Block *row = all + (size_t)lane * length;
                for (unsigned i = pass == 0 && quarter == 0 ? 2 : 0; i < part; i++) {
                    unsigned at = quarter * part + i, before = at ? at - 1 : length - 1;
                    if (fixed && (i % 128 == 0 || (i == 2 && quarter == 0))) {
                        input.v[6]++;
                        compress(&NONE, &input, &places, 0);
                        compress(&NONE, &places, &places, 0);
                    }
                    word r = fixed ? places.v[i % 128] : row[before].v[0];
                    unsigned other = pass == 0 && quarter == 0 ? lane : (unsigned)(r >> 32) % lanes;
                    /* What may be used: all that is finished, and of this lane also what this part has so far. */
                    unsigned done = pass == 0 ? quarter * part : length - part;
                    unsigned usable = other == lane ? done + i - 1 : done - (i == 0);
                    word x = r & 0xFFFFFFFF;
                    unsigned back = usable - 1 - (unsigned)((usable * (x * x >> 32)) >> 32);
                    unsigned start = pass == 0 || quarter == 3 ? 0 : (quarter + 1) * part;
                    const Block *from = &all[(size_t)other * length + (start + back) % length];
                    compress(&row[before], from, &row[at], pass > 0);
                }
            }

    Block last = all[length - 1];
    for (unsigned lane = 1; lane < lanes; lane++)
        for (int i = 0; i < 128; i++) last.v[i] ^= all[(size_t)lane * length + length - 1].v[i];
    long_hash((unsigned char *)&last, 1024, out, out_len);
    memset(all, 0, need);
    return 0;
}

/* ---- passwords as text ---- */

static const char DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *to_text(char *o, const unsigned char *d, size_t len) { /* base64 without the = */
    unsigned bits = 0, have = 0;
    for (size_t i = 0; i < len; i++) {
        bits = bits << 8 | d[i];
        for (have += 8; have >= 6; have -= 6) *o++ = DIGITS[bits >> (have - 6) & 63];
    }
    if (have) *o++ = DIGITS[bits << (6 - have) & 63];
    *o = 0;
    return o;
}

static int from_text(const char **s, unsigned char *out, size_t room) {
    unsigned bits = 0, have = 0;
    size_t n = 0;
    for (const char *at; **s && (at = strchr(DIGITS, **s)) != NULL; ++*s) {
        bits = bits << 6 | (unsigned)(at - DIGITS);
        if ((have += 6) < 8) continue;
        have -= 8;
        if (n == room) return -1;
        out[n++] = (unsigned char)(bits >> have);
    }
    return (int)n;
}

int password_hash(const char *password, char out[PASSWORD_ROOM]) {
    unsigned char salt[16], hash[32];
    getrandom(salt, sizeof(salt));
    if (argon2id(password, strlen(password), salt, sizeof(salt), 19456, 3, 1, NULL, 0, NULL, 0, hash, sizeof(hash)) != 0) return -1;
    char *o = out + snprintf(out, PASSWORD_ROOM, "$argon2id$v=19$m=19456,t=3,p=1$");
    o = to_text(o, salt, sizeof(salt));
    *o++ = '$';
    to_text(o, hash, sizeof(hash));
    return 0;
}

static unsigned number_after(const char **s, const char *what) {
    size_t n = strlen(what);
    if (strncmp(*s, what, n)) return 0;
    *s += n;
    unsigned v = 0;
    for (; **s >= '0' && **s <= '9' && v < 100000000; ++*s) v = v * 10 + (unsigned)(**s - '0');
    return v;
}

int password_fits(const char *password, const char *kept) {
    unsigned char salt[64], hash[64], now[64];
    if (number_after(&kept, "$argon2id$v=") != 19) return 0;
    unsigned memory = number_after(&kept, "$m="), times = number_after(&kept, ",t="), lanes = number_after(&kept, ",p=");
    if (*kept++ != '$' || memory > 1 << 20 || times > 100 || lanes > 16) return 0;
    int salt_len = from_text(&kept, salt, sizeof(salt));
    if (salt_len < 8 || *kept++ != '$') return 0;
    int len = from_text(&kept, hash, sizeof(hash));
    if (len < 16 || argon2id(password, strlen(password), salt, (size_t)salt_len, memory, times, lanes, NULL, 0, NULL, 0, now, (size_t)len) != 0) return 0;
    int differ = 0;
    for (int i = 0; i < len; i++) differ |= hash[i] ^ now[i];
    return !differ;
}
