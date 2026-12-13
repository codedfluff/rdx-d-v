/* media/mp4.c - reading MP4 files (ISO/IEC 14496-12, -14 and -15).

   A file is a tree of boxes: 4 bytes of length, 4 letters of type, then
   what is in it. "moov" describes the tracks; in a whole file it also has
   tables that say where each sample (a picture, a piece of sound) is. In a
   stream those come bit by bit, in a "moof" before each piece of data. */
#include "rdx.h"
#include "media/mp4.h"

typedef unsigned char u8;
typedef unsigned u32;

static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 be64(const u8 *p) { return (u64)be32(p) << 32 | be32(p + 4); }

i64 mp4_box(const unsigned char *p, size_t len, char type[5]) {
    if (len < 8) return 0;
    u64 size = be32(p);
    memcpy(type, p + 4, 4);
    type[4] = 0;
    for (int i = 0; i < 4; i++)
        if (type[i] < 32 && (u8)type[i] != 0xA9) return -1;
    if (size == 1) {
        if (len < 16) return 0;
        size = be64(p + 8);
        if (size < 16) return -1;
    } else if (size == 0) {
        size = 1ull << 62;
    } else if (size < 8) {
        return -1;
    }
    return size > 1ull << 62 ? -1 : (i64)size;
}

typedef struct {
    const u8 *p; /* its contents */
    size_t len;
    char type[5];
} Box;

/* The next box in [*at, end): 1, or 0 when there are no more. */
static int next_box(const u8 **at, const u8 *end, Box *b) {
    size_t left = (size_t)(end - *at);
    i64 size = mp4_box(*at, left, b->type);
    if (size <= 0) return 0;
    size_t head = be32(*at) == 1 ? 16 : 8;
    if ((u64)size > left) size = (i64)left;
    b->p = *at + head;
    b->len = (size_t)size - head;
    *at += size;
    return 1;
}

static int find_box(const u8 *p, size_t len, const char *type, Box *b) {
    const u8 *at = p;
    while (next_box(&at, p + len, b))
        if (!memcmp(b->type, type, 4)) return 1;
    b->p = NULL;
    b->len = 0;
    return 0;
}

static i64 micros(i64 t, u32 scale) { /* (without overflowing) */
    i64 s = scale ? scale : 1;
    return t / s * 1000000 + t % s * 1000000 / s;
}

static void config_set(Mp4Track *t, const u8 *p, size_t len) {
    free(t->config);
    t->config = malloc(len + 1);
    t->config_len = t->config ? len : 0;
    if (t->config) memcpy(t->config, p, len);
}

/* A descriptor in an esds box: its tag, and where its contents are. */
static int descriptor(const u8 **p, const u8 *end, const u8 **body, size_t *len) {
    if (*p >= end) return -1;
    int tag = *(*p)++;
    size_t n = 0;
    for (int i = 0; i < 4 && *p < end; i++) {
        u8 c = *(*p)++;
        n = n << 7 | (c & 127);
        if (!(c & 128)) break;
    }
    if (n > (size_t)(end - *p)) n = (size_t)(end - *p);
    *body = *p;
    *len = n;
    *p += n;
    return tag;
}

static void read_esds(Mp4Track *t, const Box *b) {
    if (b->len < 4) return;
    const u8 *p = b->p + 4, *end = b->p + b->len, *body;
    size_t len;
    if (descriptor(&p, end, &body, &len) != 3 || len < 3) return; /* ES_Descriptor */
    const u8 *q = body + 3, *stop = body + len;
    int flags = body[2];
    if (flags & 0x80) q += 2;
    if (flags & 0x40 && q < stop) q += 1 + q[0];
    if (flags & 0x20) q += 2;
    while (q < stop) {
        const u8 *sub;
        size_t n;
        int tag = descriptor(&q, stop, &sub, &n);
        if (tag != 4 || n < 13) continue; /* DecoderConfigDescriptor */
        int object = sub[0];
        const u8 *r = sub + 13, *last = sub + n;
        while (r < last) {
            const u8 *info;
            size_t k;
            if (descriptor(&r, last, &info, &k) == 5) {
                config_set(t, info, k);
                if (object == 0x40 || (object >= 0x66 && object <= 0x68)) t->kind = MP4_AAC;
            }
        }
    }
}

static void read_stsd(Mp4Track *t, const Box *b) { /* what the samples are */
    if (b->len < 16) return;
    const u8 *at = b->p + 8;
    Box e, c;
    if (!next_box(&at, b->p + b->len, &e)) return;
    memcpy(t->format, e.type, 5);
    if (t->video) {
        if (e.len < 78) return;
        t->width = (int)be16(e.p + 24);
        t->height = (int)be16(e.p + 26);
        if (!memcmp(e.type, "avc1", 4) || !memcmp(e.type, "avc3", 4))
            if (find_box(e.p + 78, e.len - 78, "avcC", &c)) {
                config_set(t, c.p, c.len);
                t->kind = MP4_H264;
            }
    } else if (!memcmp(e.type, "mp4a", 4) && e.len >= 28) {
        u32 version = be16(e.p + 8); /* (QuickTime's longer forms) */
        size_t head = version == 1 ? 44 : version == 2 ? 64 : 28;
        if (e.len < head) return;
        if (find_box(e.p + head, e.len - head, "esds", &c)) {
            read_esds(t, &c);
        } else if (find_box(e.p + head, e.len - head, "wave", &c)) {
            Box inner;
            if (find_box(c.p, c.len, "esds", &inner)) read_esds(t, &inner);
        }
    }
}

/* The sample tables of a track: one call of `each` for each sample. */
static int read_tables(const Mp4Track *t, int number, const Box *stbl, Mp4Each each, void *ctx) {
    Box stts, ctts, stsc, stsz, stco, stss;
    find_box(stbl->p, stbl->len, "stts", &stts);
    find_box(stbl->p, stbl->len, "ctts", &ctts);
    find_box(stbl->p, stbl->len, "stsc", &stsc);
    find_box(stbl->p, stbl->len, "stsz", &stsz);
    int wide = !find_box(stbl->p, stbl->len, "stco", &stco);
    if (wide) find_box(stbl->p, stbl->len, "co64", &stco);
    int all_keys = !find_box(stbl->p, stbl->len, "stss", &stss);
    if (stsz.len < 12 || stco.len < 8 || stsc.len < 8 || stts.len < 8) return 0;
    u32 same = be32(stsz.p + 4), count = be32(stsz.p + 8), chunks = be32(stco.p + 4), runs = be32(stsc.p + 4);
    u32 times = be32(stts.p + 4), shifts = ctts.len >= 8 ? be32(ctts.p + 4) : 0, keys = stss.len >= 8 ? be32(stss.p + 4) : 0;
    if (!same && count > (stsz.len - 12) / 4) count = (u32)((stsz.len - 12) / 4);
    if (count > 1u << 24) count = 1u << 24;
    if (chunks > (stco.len - 8) / (wide ? 8 : 4)) chunks = (u32)((stco.len - 8) / (wide ? 8 : 4));
    if (runs > (stsc.len - 8) / 12) runs = (u32)((stsc.len - 8) / 12);
    if (times > (stts.len - 8) / 8) times = (u32)((stts.len - 8) / 8);
    if (shifts && shifts > (ctts.len - 8) / 8) shifts = (u32)((ctts.len - 8) / 8);
    if (keys && keys > (stss.len - 8) / 4) keys = (u32)((stss.len - 8) / 4);
    u32 i = 0, run = 0, time_run = 0, time_left = times ? be32(stts.p + 8) : 0, shift_run = 0, shift_left = shifts ? be32(ctts.p + 8) : 0, key = 0;
    i64 now = 0;
    for (u32 c = 0; c < chunks && i < count; c++) {
        while (run + 1 < runs && be32(stsc.p + 8 + 12 * (run + 1)) <= c + 1) run++;
        if (run >= runs) break;
        u32 n = be32(stsc.p + 8 + 12 * run + 4);
        u64 at = wide ? be64(stco.p + 8 + 8 * c) : be32(stco.p + 8 + 4 * c);
        for (u32 k = 0; k < n && i < count; k++, i++) {
            while (!time_left && time_run + 1 < times) time_left = be32(stts.p + 8 + 8 * ++time_run);
            while (!shift_left && shift_run + 1 < shifts) shift_left = be32(ctts.p + 8 + 8 * ++shift_run);
            while (key < keys && be32(stss.p + 8 + 4 * key) < i + 1) key++;
            u32 size = same ? same : be32(stsz.p + 12 + 4 * i), lasts = time_left ? be32(stts.p + 12 + 8 * time_run) : 0;
            i64 shift = shift_left ? (int)be32(ctts.p + 12 + 8 * shift_run) : 0;
            Mp4Sample s;
            s.track = number;
            s.decode = micros(now - t->shift, t->scale);
            s.show = micros(now + shift - t->shift, t->scale);
            s.duration = micros(lasts, t->scale);
            s.at = (i64)at;
            s.size = size;
            s.key = all_keys || (key < keys && be32(stss.p + 8 + 4 * key) == i + 1);
            if (each(ctx, &s)) return -1;
            at += size;
            now += lasts;
            if (time_left) time_left--;
            if (shift_left) shift_left--;
        }
    }
    return 0;
}

static int read_trak(Mp4 *m, const Box *trak, u32 movie_scale, Mp4Each each, void *ctx) {
    if (m->count >= MP4_TRACKS) return 0;
    Mp4Track *t = &m->tracks[m->count];
    memset(t, 0, sizeof(*t));
    Box tkhd, mdia, mdhd, hdlr, minf, stbl, stsd, edts, elst;
    if (!find_box(trak->p, trak->len, "tkhd", &tkhd) || tkhd.len < 24 || !find_box(trak->p, trak->len, "mdia", &mdia)) return 0;
    if (!find_box(mdia.p, mdia.len, "mdhd", &mdhd) || mdhd.len < 24 || !find_box(mdia.p, mdia.len, "hdlr", &hdlr) || hdlr.len < 12) return 0;
    if (!find_box(mdia.p, mdia.len, "minf", &minf) || !find_box(minf.p, minf.len, "stbl", &stbl)) return 0;
    t->id = (int)be32(tkhd.p + (tkhd.p[0] ? 20 : 12));
    t->scale = be32(mdhd.p + (mdhd.p[0] ? 20 : 12));
    u64 lasts = mdhd.p[0] && mdhd.len >= 32 ? be64(mdhd.p + 24) : mdhd.p[0] ? 0 : be32(mdhd.p + 16);
    if (!t->scale) return 0;
    if (lasts < 1ull << 50 && lasts != 0xFFFFFFFF && micros((i64)lasts, t->scale) > m->duration) m->duration = micros((i64)lasts, t->scale);
    t->video = !memcmp(hdlr.p + 8, "vide", 4);
    if (find_box(trak->p, trak->len, "edts", &edts) && find_box(edts.p, edts.len, "elst", &elst) && elst.len >= 8) {
        u32 n = be32(elst.p + 4);
        size_t each_len = elst.p[0] ? 20 : 12;
        i64 wait = 0;
        for (u32 i = 0; i < n && 8 + (i + 1) * each_len <= elst.len; i++) { /* empty time first, then where the media starts */
            const u8 *e = elst.p + 8 + i * each_len;
            i64 length = elst.p[0] ? (i64)be64(e) : be32(e), start = elst.p[0] ? (i64)be64(e + 8) : (int)be32(e + 4);
            if (start >= 0) {
                t->shift = start - wait;
                break;
            }
            if (length < 1ll << 40) wait += length * t->scale / (movie_scale ? movie_scale : 1);
        }
    }
    if (find_box(stbl.p, stbl.len, "stsd", &stsd)) read_stsd(t, &stsd);
    int number = m->count++;
    return read_tables(t, number, &stbl, each, ctx);
}

int mp4_moov(Mp4 *m, const unsigned char *box, size_t len, Mp4Each each, void *ctx) {
    const u8 *at = box;
    Box moov, b, c;
    if (!next_box(&at, box + len, &moov)) {
        m->error = "not an MP4 file";
        return -1;
    }
    mp4_free(m);
    u32 scale = 1000;
    if (find_box(moov.p, moov.len, "mvhd", &b) && b.len >= 32) {
        scale = be32(b.p + (b.p[0] ? 20 : 12));
        u64 d = b.p[0] ? be64(b.p + 24) : be32(b.p + 16);
        if (d < 1ull << 50 && (b.p[0] || d != 0xFFFFFFFF)) m->duration = micros((i64)d, scale);
    }
    at = moov.p;
    while (next_box(&at, moov.p + moov.len, &b))
        if (!memcmp(b.type, "trak", 4) && read_trak(m, &b, scale, each, ctx)) return -1;
    if (find_box(moov.p, moov.len, "mvex", &b)) { /* a stream: what its fragments need not say */
        if (find_box(b.p, b.len, "mehd", &c) && c.len >= 8 && !m->duration) m->duration = micros((i64)(c.p[0] && c.len >= 12 ? be64(c.p + 4) : be32(c.p + 4)), scale);
        at = b.p;
        while (next_box(&at, b.p + b.len, &c))
            if (!memcmp(c.type, "trex", 4) && c.len >= 24)
                for (int i = 0; i < m->count; i++)
                    if (m->tracks[i].id == (int)be32(c.p + 4)) {
                        m->tracks[i].each_time = be32(c.p + 12);
                        m->tracks[i].each_size = be32(c.p + 16);
                        m->tracks[i].each_flags = be32(c.p + 20);
                    }
    }
    if (!m->count) {
        m->error = "there is nothing to play in this file";
        return -1;
    }
    return 0;
}

int mp4_moof(Mp4 *m, const unsigned char *box, size_t len, i64 base, Mp4Each each, void *ctx) {
    const u8 *at = box;
    Box moof, traf, b;
    if (!next_box(&at, box + len, &moof)) return -1;
    const u8 *in = moof.p;
    while (next_box(&in, moof.p + moof.len, &traf)) {
        if (memcmp(traf.type, "traf", 4) || !find_box(traf.p, traf.len, "tfhd", &b) || b.len < 8) continue;
        u32 flags = be32(b.p) & 0xFFFFFF;
        int number = -1;
        for (int i = 0; i < m->count; i++)
            if (m->tracks[i].id == (int)be32(b.p + 4)) number = i;
        if (number < 0) continue;
        Mp4Track *t = &m->tracks[number];
        u32 lasts = t->each_time, size = t->each_size, kind = t->each_flags;
        i64 from = base; /* (what the data's place counts from) */
        const u8 *p = b.p + 8, *end = b.p + b.len;
#define FIELD(bit, n, what)                        \
    if (flags & (bit)) {                           \
        if ((size_t)(end - p) < (n)) return -1;    \
        what;                                      \
        p += (n);                                  \
    }
        FIELD(1, 8, from = (i64)be64(p))
        FIELD(2, 4, (void)0)
        FIELD(8, 4, lasts = be32(p))
        FIELD(16, 4, size = be32(p))
        FIELD(32, 4, kind = be32(p))
        if (find_box(traf.p, traf.len, "tfdt", &b) && b.len >= 8) t->next = b.p[0] && b.len >= 12 ? (i64)be64(b.p + 4) : be32(b.p + 4);
        const u8 *run = traf.p;
        i64 data = from;
        while (next_box(&run, traf.p + traf.len, &b)) {
            if (memcmp(b.type, "trun", 4) || b.len < 8) continue;
            flags = be32(b.p) & 0xFFFFFF;
            u32 version = b.p[0], n = be32(b.p + 4), first = kind;
            p = b.p + 8;
            end = b.p + b.len;
            FIELD(1, 4, data = from + (int)be32(p))
            FIELD(4, 4, first = be32(p))
            for (u32 i = 0; i < n; i++) {
                u32 d = lasts, z = size, f = i || !(flags & 4) ? kind : first;
                i64 shift = 0;
                FIELD(0x100, 4, d = be32(p))
                FIELD(0x200, 4, z = be32(p))
                FIELD(0x400, 4, f = be32(p))
                FIELD(0x800, 4, shift = version ? (int)be32(p) : (i64)be32(p))
                if (!(flags & 0x700) && n > 1u << 20) return -1;
                Mp4Sample s;
                s.track = number;
                s.decode = micros(t->next - t->shift, t->scale);
                s.show = micros(t->next + shift - t->shift, t->scale);
                s.duration = micros(d, t->scale);
                s.at = data;
                s.size = z;
                s.key = !(f & 0x10000);
                if (each(ctx, &s)) return -1;
                data += z;
                t->next += d;
            }
        }
#undef FIELD
    }
    return 0;
}

void mp4_free(Mp4 *m) {
    for (int i = 0; i < m->count; i++) free(m->tracks[i].config);
    memset(m, 0, sizeof(*m));
}
