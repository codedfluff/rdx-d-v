/* media/flacwrite.c - writing FLAC (RFC 9639): each block is guessed from the
   samples before by the best of five simple rules, and what the guess is off
   is written in Rice codes. */
#include "media/flacwrite.h"

#define BLOCK 4096
#define HEAD_ROOM 512

typedef unsigned char u8;

struct FlacWriter {
    int fd, rate, channels, bad;
    short in[BLOCK * 2];
    int have;
    unsigned number;         /* of the next block */
    i64 frames;
    unsigned least, most;    /* the sizes of the blocks */
    int chan[3][BLOCK];      /* left, right (or half the sum), the difference */
    unsigned rest[5][BLOCK]; /* what each rule is off, made positive */
    /* the bits of the block being written */
    u8 out[BLOCK * 2 * 3 + 256];
    size_t len;
    u64 hold;
    int held;
};

static unsigned crc(const u8 *p, size_t n, int wide) { /* 8 bits: x^8+x^2+x+1, 16 bits: x^16+x^15+x^2+1 */
    unsigned c = 0, top = wide ? 0x8000 : 0x80;
    while (n--) {
        c ^= wide ? (unsigned)*p++ << 8 : *p++;
        for (int i = 0; i < 8; i++) c = c & top ? c << 1 ^ (wide ? 0x8005 : 7) : c << 1;
    }
    return c & (wide ? 0xFFFF : 0xFF);
}

static void put(FlacWriter *w, unsigned v, int n) { /* up to 32 bits */
    if (!n) return;
    w->hold = w->hold << n | (n < 32 ? v & ((1u << n) - 1) : v);
    w->held += n;
    while (w->held >= 8 && w->len < sizeof(w->out)) w->out[w->len++] = (u8)(w->hold >> (w->held -= 8));
}

/* The best parameter for n numbers with this sum, and how many bits that takes. */
static int rice_for(u64 sum, int n, u64 *bits) {
    int best = 0;
    *bits = ~0ull;
    for (int k = 0; k < 15; k++) {
        u64 b = (u64)n * (u64)(k + 1) + (sum >> k); /* (a little more than it will be) */
        if (b < *bits) *bits = b, best = k;
    }
    return best;
}

typedef struct {
    int order, parts;        /* -1: all samples are the same, -2: as they are; parts: 2^parts of them */
    int k[16];
    u64 bits;
} Plan;

static Plan plan(FlacWriter *w, const int *s, int n, int depth) {
    Plan best = {-2, 0, {0}, (u64)n * (u64)depth};
    int same = 1;
    for (int i = 1; i < n && same; i++) same = s[i] == s[0];
    if (same) return (Plan){-1, 0, {0}, (u64)depth};
    for (int order = 0; order <= 4 && order < n; order++) {
        unsigned *r = w->rest[order];
        for (int i = order; i < n; i++) {
            int v = order == 0 ? s[i] : order == 1 ? s[i] - s[i - 1] : order == 2 ? s[i] - 2 * s[i - 1] + s[i - 2]
                  : order == 3 ? s[i] - 3 * s[i - 1] + 3 * s[i - 2] - s[i - 3] : s[i] - 4 * s[i - 1] + 6 * s[i - 2] - 4 * s[i - 3] + s[i - 4];
            r[i] = (unsigned)v << 1 ^ (unsigned)(v >> 31);
        }
        for (int parts = 0; parts <= 4; parts++) {
            int each = n >> parts;
            if (each << parts != n || each <= order) break;
            Plan p = {order, parts, {0}, (u64)(order * depth)};
            for (int j = 0; j < 1 << parts; j++) {
                u64 sum = 0, bits;
                int from = j ? j * each : order, to = (j + 1) * each;
                for (int i = from; i < to; i++) sum += r[i];
                p.k[j] = rice_for(sum, to - from, &bits);
                p.bits += bits + 4;
            }
            if (p.bits < best.bits) best = p;
        }
    }
    return best;
}

static void put_channel(FlacWriter *w, const int *s, int n, int depth) {
    Plan p = plan(w, s, n, depth);
    put(w, p.order == -1 ? 0 : p.order == -2 ? 2 : (unsigned)(8 + p.order) << 1, 8);
    int plain = p.order == -1 ? 1 : p.order == -2 ? n : p.order;
    for (int i = 0; i < plain; i++) put(w, (unsigned)s[i], depth);
    if (p.order < 0) return;
    put(w, (unsigned)p.parts, 6); /* (4-bit parameters) */
    int each = n >> p.parts;
    for (int j = 0; j < 1 << p.parts; j++) {
        int k = p.k[j];
        put(w, (unsigned)k, 4);
        for (int i = j ? j * each : p.order; i < (j + 1) * each; i++) {
            unsigned v = w->rest[p.order][i], q = v >> k;
            for (; q >= 24; q -= 24) put(w, 0, 24);
            put(w, 1, (int)q + 1);
            put(w, v, k);
        }
    }
}

static void block(FlacWriter *w) {
    int n = w->have, both = 0;
    w->have = 0;
    if (!n || w->bad) return;
    w->len = 0, w->hold = 0, w->held = 0;
    for (int i = 0; i < n; i++)
        for (int c = 0; c < w->channels; c++) w->chan[c][i] = w->in[i * w->channels + c];
    if (w->channels == 2) { /* half the sum and the difference, if that is shorter */
        int *l = w->chan[0], *r = w->chan[1], *d = w->chan[2];
        static const int DEPTH = 16;
        u64 plain = plan(w, l, n, DEPTH).bits + plan(w, r, n, DEPTH).bits;
        for (int i = 0; i < n; i++) d[i] = l[i] - r[i];
        u64 side = plan(w, d, n, DEPTH + 1).bits;
        for (int i = 0; i < n; i++) l[i] = (l[i] + r[i]) >> 1;
        both = side + plan(w, l, n, DEPTH).bits < plain;
        if (!both) for (int i = 0; i < n; i++) l[i] = w->in[2 * i];
    }
    put(w, 0xFFF8, 16);
    put(w, 7, 4);  /* the size follows */
    put(w, 0, 4);  /* the rate: as the file's beginning says */
    put(w, both ? 10 : (unsigned)w->channels - 1, 4);
    put(w, 8, 4);  /* 16 bits */
    unsigned f = w->number++;
    if (f < 0x80) put(w, f, 8);
    else {
        int more = f < 0x800 ? 1 : f < 0x10000 ? 2 : f < 0x200000 ? 3 : f < 0x4000000 ? 4 : 5;
        put(w, (0xFF00u >> (more + 1) & 0xFF) | f >> (6 * more), 8);
        while (more--) put(w, 0x80 | (f >> (6 * more) & 0x3F), 8);
    }
    put(w, (unsigned)n - 1, 16);
    put(w, crc(w->out, w->len, 0), 8);
    put_channel(w, w->chan[0], n, 16);
    if (w->channels == 2) put_channel(w, w->chan[both ? 2 : 1], n, both ? 17 : 16);
    if (w->held) put(w, 0, 8 - w->held);
    put(w, crc(w->out, w->len, 1), 16);
    if (fd_write(w->fd, w->out, w->len) != (i64)w->len) w->bad = 1;
    if (w->len < w->least) w->least = (unsigned)w->len;
    if (w->len > w->most) w->most = (unsigned)w->len;
    w->frames += n;
}

/* "fLaC", what the sound is, and its title. */
static size_t head(const FlacWriter *w, u8 *p, const char *title) {
    memset(p, 0, HEAD_ROOM);
    memcpy(p, "fLaC\0\0\0\x22", 8);
    u8 *s = p + 8;
    s[0] = s[2] = BLOCK >> 8;
    unsigned least = w->frames ? w->least : 0;
    s[4] = (u8)(least >> 16), s[5] = (u8)(least >> 8), s[6] = (u8)least;
    s[7] = (u8)(w->most >> 16), s[8] = (u8)(w->most >> 8), s[9] = (u8)w->most;
    u64 v = (u64)w->rate << 44 | (u64)(w->channels - 1) << 41 | (u64)15 << 36 | (u64)w->frames;
    for (int i = 0; i < 8; i++) s[10 + i] = (u8)(v >> (56 - 8 * i));
    u8 *t = s + 34; /* (the checksum of all samples stays 0: not known) */
    size_t n = title ? strlen(title) : 0, tag = n ? n + 6 : 0, len = 4 + 3 + 4 + (n ? 4 + tag : 0);
    t[0] = 0x84, t[3] = (u8)len, t[2] = (u8)(len >> 8);
    u8 *q = t + 4;
    q[0] = 3, memcpy(q + 4, "RDX", 3), q += 7;
    q[0] = n ? 1 : 0, q += 4;
    if (n) {
        q[0] = (u8)tag, q[1] = (u8)(tag >> 8), q += 4;
        memcpy(q, "TITLE=", 6), memcpy(q + 6, title, n), q += tag;
    }
    return (size_t)(q - p);
}

FlacWriter *flac_write(const char *path, int rate, int channels, const char *title) {
    char name[201];
    FlacWriter *w = calloc(1, sizeof(FlacWriter));
    if (!w) return NULL;
    w->rate = rate, w->channels = channels, w->least = ~0u;
    w->fd = open(path, OPEN_WRITE);
    snprintf(name, sizeof(name), "%s", title ? title : "");
    u8 start[HEAD_ROOM];
    size_t n = head(w, start, name);
    if (w->fd >= 0 && fd_write(w->fd, start, n) == (i64)n) return w;
    if (w->fd >= 0) file_abandon(w->fd), close(w->fd);
    free(w);
    return NULL;
}

int flac_write_samples(FlacWriter *w, const short *s, int frames) {
    while (frames > 0 && !w->bad) {
        int n = BLOCK - w->have < frames ? BLOCK - w->have : frames;
        memcpy(w->in + w->have * w->channels, s, (size_t)(n * w->channels) * sizeof(short));
        w->have += n, s += n * w->channels, frames -= n;
        if (w->have == BLOCK) block(w);
    }
    return w->bad ? -1 : 0;
}

int flac_write_end(FlacWriter *w) {
    u8 start[HEAD_ROOM];
    block(w);
    head(w, start, NULL);
    int bad = w->bad || file_seek(w->fd, 0, SEEK_SET) != 0 || fd_write(w->fd, start, 42) != 42;
    if (close(w->fd) != 0) bad = 1;
    free(w);
    return bad ? -1 : 0;
}
