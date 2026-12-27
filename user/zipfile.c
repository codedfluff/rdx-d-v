/* zipfile.c - see zipfile.h */
#include "zipfile.h"
#include "deflate.h"
#include "inflate.h"
#include "tools.h"

static unsigned get2(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned get4(const unsigned char *p) { return get2(p) | get2(p + 2) << 16; }

/* The end of the archive says where the list of its files is. */
static const unsigned char *list_of(const unsigned char *zip, size_t len, int *count, size_t *room) {
    for (size_t back = 22; back <= len && back < 22 + 65536; back++) {
        const unsigned char *e = zip + len - back;
        if (get4(e) != 0x06054b50) continue;
        size_t size = get4(e + 12), at = get4(e + 16);
        if (at > len || size > len - at) return NULL;
        *count = (int)get2(e + 10), *room = size;
        return zip + at;
    }
    return NULL;
}
/* Entry i of the list: its 46 bytes, the name after them. */
static const unsigned char *entry(const unsigned char *zip, size_t len, int i) {
    int count = 0;
    size_t room = 0;
    const unsigned char *p = list_of(zip, len, &count, &room);
    if (!p || i < 0 || i >= count) return NULL;
    for (;; i--) {
        if (room < 46 || get4(p) != 0x02014b50) return NULL;
        size_t n = 46 + get2(p + 28) + get2(p + 30) + get2(p + 32);
        if (n > room) return NULL;
        if (!i) return p;
        p += n, room -= n;
    }
}

int zip_count(const unsigned char *zip, size_t len) {
    int count = 0;
    size_t room;
    return list_of(zip, len, &count, &room) ? count : -1;
}

int zip_name(const unsigned char *zip, size_t len, int i, char name[256]) {
    const unsigned char *e = entry(zip, len, i);
    unsigned n = e ? get2(e + 28) : 0;
    if (!e || n > 255) return -1;
    memcpy(name, e + 46, n), name[n] = 0;
    return 0;
}

unsigned char *zip_get(const unsigned char *zip, size_t len, const char *name, size_t *size, size_t most) {
    int count = 0;
    size_t room = 0, want = strlen(name);
    const unsigned char *p = list_of(zip, len, &count, &room);
    if (!most) most = 256u << 20;
    for (int i = 0; p && i < count; i++) {
        if (room < 46 || get4(p) != 0x02014b50) return NULL;
        size_t n = 46 + get2(p + 28) + get2(p + 30) + get2(p + 32);
        if (n > room) return NULL;
        if (get2(p + 28) == want && !strncasecmp((const char *)p + 46, name, want)) {
            size_t packed = get4(p + 20), whole = get4(p + 24), at = get4(p + 42);
            int how = (int)get2(p + 10);
            if (at > len || len - at < 30 || get4(zip + at) != 0x04034b50 || whole > most || get2(p + 8) & 1) return NULL; /* (& 1: it is encrypted) */
            at += 30 + get2(zip + at + 26) + get2(zip + at + 28);
            if (at > len || packed > len - at) return NULL;
            unsigned char *out = NULL;
            *size = whole;
            if (how == 0) {
                if (packed != whole || !(out = malloc(whole + 1))) return NULL;
                memcpy(out, zip + at, whole), out[whole] = 0;
            } else if (how != 8 || inflate_raw(zip + at, packed, &out, size, whole ? whole : 1) != 0) return NULL;
            if (*size != whole || crc32_of(0, out, whole) != get4(p + 16)) return free(out), NULL;
            return out;
        }
        p += n, room -= n;
    }
    return NULL;
}

/* ---------------------------------------------------------------- making one */

static void more(ZipOut *z, unsigned char **to, size_t *len, size_t *room, const void *data, size_t n) {
    if (*len + n > *room) {
        size_t bigger = (*len + n) * 3 / 2 + 1024;
        unsigned char *p = realloc(*to, bigger);
        if (!p) { z->failed = 1; return; }
        *to = p, *room = bigger;
    }
    memcpy(*to + *len, data, n);
    *len += n;
}
static void set2(unsigned char *p, unsigned v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8); }
static void set4(unsigned char *p, unsigned v) { set2(p, v), set2(p + 2, v >> 16); }

void zip_put(ZipOut *z, const char *name, const void *data, size_t len) {
    size_t packed = 0, n = strlen(name), at = z->len;
    unsigned char *small = len > 64 ? deflate_raw(data, len, 6, &packed) : NULL, head[46] = {0};
    if (small && packed >= len) free(small), small = NULL;
    if (!small) packed = len;
    /* (both kinds of head have the same 26 bytes in the middle; no time is noted) */
    set4(head, 0x02014b50), set2(head + 4, 20), set2(head + 6, 20), set2(head + 8, 0x800), set2(head + 10, small ? 8 : 0), set2(head + 14, 0x21);
    set4(head + 16, crc32_of(0, data, len)), set4(head + 20, (unsigned)packed), set4(head + 24, (unsigned)len), set2(head + 28, (unsigned)n), set4(head + 42, (unsigned)at);
    more(z, &z->data, &z->len, &z->room, "PK\3\4", 4);
    more(z, &z->data, &z->len, &z->room, head + 6, 24);
    unsigned char none[2] = {0, 0};
    more(z, &z->data, &z->len, &z->room, none, 2);
    more(z, &z->data, &z->len, &z->room, name, n);
    more(z, &z->data, &z->len, &z->room, small ? small : data, packed);
    more(z, &z->list, &z->list_len, &z->list_room, head, 46);
    more(z, &z->list, &z->list_len, &z->list_room, name, n);
    z->count++;
    free(small);
}

unsigned char *zip_done(ZipOut *z, size_t *len) {
    unsigned char end[22] = {0}, *out = NULL;
    size_t at = z->len;
    set4(end, 0x06054b50), set2(end + 8, (unsigned)z->count), set2(end + 10, (unsigned)z->count), set4(end + 12, (unsigned)z->list_len), set4(end + 16, (unsigned)at);
    if (!z->failed && z->list) more(z, &z->data, &z->len, &z->room, z->list, z->list_len), more(z, &z->data, &z->len, &z->room, end, 22);
    if (!z->failed) out = z->data, *len = z->len;
    else free(z->data);
    free(z->list);
    memset(z, 0, sizeof(*z));
    return out;
}
