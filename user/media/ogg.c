/* media/ogg.c - the packets of an Ogg file. */
#include "media/audio.h"

#ifdef RDX_FUZZ
#define NO_SUMS 1 /* (else nothing that was changed would be looked at) */
#else
#define NO_SUMS 0
#endif

static unsigned le32(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24; }

static unsigned page_sum(const unsigned char *p, size_t len) { /* (with its own field as 0) */
    static unsigned table[256];
    if (!table[1])
        for (unsigned i = 0; i < 256; i++) {
            unsigned v = i << 24;
            for (int k = 0; k < 8; k++) v = v << 1 ^ (v >> 31 ? 0x04C11DB7 : 0);
            table[i] = v;
        }
    unsigned v = 0;
    for (size_t i = 0; i < len; i++) v = v << 8 ^ table[v >> 24 ^ (i >= 22 && i < 26 ? 0 : p[i])];
    return v;
}

/* The size of the page at `at`; 0: there is none (that is whole). */
static size_t page_at(const Ogg *o, size_t at) {
    const unsigned char *p = o->data + at;
    if (at + 27 > o->len || memcmp(p, "OggS", 4) || p[4] || at + 27 + p[26] > o->len) return 0;
    size_t size = 27u + p[26];
    for (int i = 0; i < p[26]; i++) size += p[27 + i];
    return at + size <= o->len && (NO_SUMS || page_sum(p, size) == le32(p + 22)) ? size : 0;
}

/* The first page from `at` on of this sound. */
static size_t find_page(const Ogg *o, size_t at, size_t *size) {
    while (at + 27 <= o->len) {
        const unsigned char *p = memchr(o->data + at, 'O', o->len - at);
        if (!p) break;
        at = (size_t)(p - o->data);
        *size = page_at(o, at);
        if (!*size) at++;
        else if (o->started && le32(o->data + at + 14) != o->serial) at += *size;
        else return at;
    }
    return o->len;
}

void ogg_open(Ogg *o, const unsigned char *data, size_t len) {
    memset(o, 0, sizeof(*o));
    o->data = data;
    o->len = len;
}

static i64 granule_of(const unsigned char *page) { return (i64)((u64)le32(page + 6) | (u64)le32(page + 10) << 32); }

static int next_page(Ogg *o) {
    size_t size, at = find_page(o, o->at, &size);
    if (at >= o->len) return 0;
    const unsigned char *p = o->data + at;
    if (!o->started) o->started = 1, o->serial = le32(p + 14);
    o->at = at + size;
    o->segments = p[26];
    o->segment = 0;
    memcpy(o->lacing, p + 27, (size_t)o->segments);
    o->body = p + 27 + o->segments;
    o->granule = granule_of(p);
    o->last_page = p[5] >> 2 & 1;
    if (!(p[5] & 1)) o->joined_len = 0, o->continued = 0;
    else if (!o->continued) { /* the rest of a packet whose beginning is not known */
        while (o->segment < o->segments) {
            int n = o->lacing[o->segment++];
            o->body += n;
            if (n < 255) break;
        }
    }
    return 1;
}

int ogg_packet(Ogg *o, const unsigned char **packet, size_t *len, i64 *granule) {
    for (;;) {
        if (o->segment >= o->segments) {
            if (!next_page(o)) return 0;
            continue;
        }
        size_t n = 0;
        int whole = 0;
        const unsigned char *body = o->body;
        while (o->segment < o->segments && !whole) {
            int k = o->lacing[o->segment++];
            n += (size_t)k;
            whole = k < 255;
        }
        o->body += n;
        if (whole && !o->continued) *packet = body, *len = n;
        else {
            if (o->joined_len + n > 1 << 24) return 0;
            if (o->joined_len + n > o->joined_room) {
                size_t room = (o->joined_len + n) * 2;
                unsigned char *more = realloc(o->joined, room);
                if (!more) return 0;
                o->joined = more;
                o->joined_room = room;
            }
            memcpy(o->joined + o->joined_len, body, n);
            o->joined_len += n;
            o->continued = !whole;
            if (!whole) continue;
            *packet = o->joined;
            *len = o->joined_len;
            o->joined_len = 0;
        }
        /* Does another one end on this page? */
        int more = 0;
        for (int i = o->segment; i < o->segments; i++) more |= o->lacing[i] < 255;
        *granule = more ? -1 : o->granule;
        return 1;
    }
}

void ogg_seek(Ogg *o, i64 granule) {
    size_t low = 0, high = o->len, size;
    while (high - low > 8192) {
        size_t half = low + (high - low) / 2, at = find_page(o, half, &size);
        /* (pages on which nothing ends say -1) */
        while (at < high && granule_of(o->data + at) == -1) at = find_page(o, at + size, &size);
        if (at >= high || granule_of(o->data + at) >= granule) high = half;
        else low = at;
    }
    o->at = low;
    size_t last = low;
    for (size_t at = find_page(o, low, &size); at < o->len; at = find_page(o, at + size, &size)) {
        i64 g = granule_of(o->data + at);
        if (g == -1) continue;
        if (g >= granule) break;
        last = at;
    }
    o->at = last;
    o->segments = o->segment = 0;
    o->joined_len = 0;
    o->continued = 0;
}

i64 ogg_end(const Ogg *o) {
    size_t from = o->len, size;
    i64 end = 0;
    while (from > 0) {
        from = from > 70000 ? from - 70000 : 0;
        for (size_t at = find_page(o, from, &size); at < o->len; at = find_page(o, at + size, &size))
            if (granule_of(o->data + at) > end) end = granule_of(o->data + at);
        if (end) break;
    }
    return end;
}

void ogg_close(Ogg *o) {
    free(o->joined);
    o->joined = NULL;
}
