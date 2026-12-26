/* media/mp4write.c - writing an MP4 file (ISO/IEC 14496-12 and -15): first
   the pictures, one after the other, then the tables that say where each is
   and how long it is shown. */
#include "rdx.h"
#include "media/mp4write.h"

typedef unsigned char u8;
typedef unsigned u32;

typedef struct {
    u32 size, key;
    i64 when, at;
} Picture;

struct Mp4Writer {
    int fd, width, height, config_len;
    u8 config[128];
    Picture *pictures;
    int count, room;
    i64 at;
    u8 *box; /* the tables */
    size_t len, box_room;
    int failed;
};

static void add(Mp4Writer *w, const void *data, size_t n) {
    if (w->len + n > w->box_room) {
        size_t room = (w->len + n) * 2 + 1024;
        u8 *more = realloc(w->box, room);
        if (!more) {
            w->failed = 1;
            return;
        }
        w->box = more;
        w->box_room = room;
    }
    if (data) memcpy(w->box + w->len, data, n);
    else memset(w->box + w->len, 0, n);
    w->len += n;
}

static void add32(Mp4Writer *w, u32 v) {
    u8 b[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    add(w, b, 4);
}
static void add16(Mp4Writer *w, u32 v) {
    u8 b[2] = {(u8)(v >> 8), (u8)v};
    add(w, b, 2);
}

static size_t begin(Mp4Writer *w, const char *type) {
    size_t at = w->len;
    add32(w, 0);
    add(w, type, 4);
    return at;
}

static size_t begin_full(Mp4Writer *w, const char *type, u32 flags) {
    size_t at = begin(w, type);
    add32(w, flags);
    return at;
}

static void end(Mp4Writer *w, size_t at) {
    if (w->failed) return;
    u32 n = (u32)(w->len - at);
    for (int i = 0; i < 4; i++) w->box[at + (size_t)i] = (u8)(n >> (24 - 8 * i));
}

static const u8 HEAD[] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0, 'i', 's', 'o', 'm', 'a', 'v', 'c', '1',
                          0, 0, 0, 1, 'm', 'd', 'a', 't', 0, 0, 0, 0, 0, 0, 0, 0}; /* (its length comes at the end) */
#define DATA_AT 24

static int write_all(int fd, const void *data, size_t n) {
    const u8 *p = data;
    while (n) {
        i64 done = fd_write(fd, p, n > 1 << 20 ? 1 << 20 : n);
        if (done == EINTR) continue;
        if (done <= 0) return -1;
        p += done;
        n -= (size_t)done;
    }
    return 0;
}

static void let_go(Mp4Writer *w) {
    free(w->pictures);
    free(w->box);
    free(w);
}

Mp4Writer *mp4_write(const char *path, int width, int height, const unsigned char *config, int config_len) {
    Mp4Writer *w = calloc(1, sizeof(Mp4Writer));
    if (!w || config_len > (int)sizeof(w->config)) {
        free(w);
        return NULL;
    }
    memcpy(w->config, config, (size_t)config_len);
    w->config_len = config_len;
    w->width = width;
    w->height = height;
    w->fd = open(path, OPEN_WRITE);
    if (w->fd < 0 || write_all(w->fd, HEAD, sizeof(HEAD)) < 0) {
        if (w->fd >= 0) {
            file_abandon(w->fd);
            close(w->fd);
        }
        free(w);
        return NULL;
    }
    w->at = sizeof(HEAD);
    return w;
}

int mp4_write_picture(Mp4Writer *w, const void *data, size_t len, int key, i64 when) {
    if (w->failed) return -1;
    if (w->count == w->room) {
        int room = w->room * 2 + 256;
        Picture *more = realloc(w->pictures, (size_t)room * sizeof(Picture));
        if (!more) return -1;
        w->pictures = more;
        w->room = room;
    }
    if (write_all(w->fd, data, len) < 0) {
        w->failed = 1;
        return -1;
    }
    w->pictures[w->count++] = (Picture){(u32)len, (u32)key, when, w->at};
    w->at += (i64)len;
    return 0;
}

static i64 shown_for(const Mp4Writer *w, int i, i64 until) {
    i64 n = (i + 1 < w->count ? w->pictures[i + 1].when : until) - w->pictures[i].when;
    return n < 1 ? 1 : n;
}

static void add_matrix(Mp4Writer *w) {
    static const u32 M[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
    for (int i = 0; i < 9; i++) add32(w, M[i]);
}

/* All times are in thousandths of a second. */
static void tables(Mp4Writer *w, i64 until) {
    i64 all = 0;
    for (int i = 0; i < w->count; i++) all += shown_for(w, i, until);
    size_t moov = begin(w, "moov");
    size_t b = begin_full(w, "mvhd", 0);
    add32(w, 0);
    add32(w, 0);
    add32(w, 1000);
    add32(w, (u32)all);
    add32(w, 0x10000);
    add16(w, 0x100);
    add(w, NULL, 10);
    add_matrix(w);
    add(w, NULL, 24);
    add32(w, 2);
    end(w, b);
    size_t trak = begin(w, "trak");
    b = begin_full(w, "tkhd", 3);
    add32(w, 0);
    add32(w, 0);
    add32(w, 1);
    add32(w, 0);
    add32(w, (u32)all);
    add(w, NULL, 16);
    add_matrix(w);
    add32(w, (u32)w->width << 16);
    add32(w, (u32)w->height << 16);
    end(w, b);
    size_t mdia = begin(w, "mdia");
    b = begin_full(w, "mdhd", 0);
    add32(w, 0);
    add32(w, 0);
    add32(w, 1000);
    add32(w, (u32)all);
    add16(w, 0x55C4); /* (no language) */
    add16(w, 0);
    end(w, b);
    b = begin_full(w, "hdlr", 0);
    add32(w, 0);
    add(w, "vide", 4);
    add(w, NULL, 12);
    add(w, "Screen", 7);
    end(w, b);
    size_t minf = begin(w, "minf");
    b = begin_full(w, "vmhd", 1);
    add(w, NULL, 8);
    end(w, b);
    b = begin(w, "dinf");
    size_t dref = begin_full(w, "dref", 0);
    add32(w, 1);
    end(w, begin_full(w, "url ", 1)); /* (in this file) */
    end(w, dref);
    end(w, b);
    size_t stbl = begin(w, "stbl");
    b = begin_full(w, "stsd", 0);
    add32(w, 1);
    size_t avc1 = begin(w, "avc1");
    add(w, NULL, 6);
    add16(w, 1);
    add(w, NULL, 16);
    add16(w, (u32)w->width);
    add16(w, (u32)w->height);
    add32(w, 0x480000);
    add32(w, 0x480000);
    add32(w, 0);
    add16(w, 1);
    add(w, NULL, 32);
    add16(w, 24);
    add16(w, 0xFFFF);
    size_t avcc = begin(w, "avcC");
    add(w, w->config, (size_t)w->config_len);
    end(w, avcc);
    end(w, avc1);
    end(w, b);
    /* How long each is shown: runs of the same. */
    b = begin_full(w, "stts", 0);
    size_t count_at = w->len;
    u32 runs = 0;
    add32(w, 0);
    for (int i = 0; i < w->count;) {
        i64 n = shown_for(w, i, until);
        int k = i;
        while (k < w->count && shown_for(w, k, until) == n) k++;
        add32(w, (u32)(k - i));
        add32(w, (u32)n);
        runs++;
        i = k;
    }
    if (!w->failed)
        for (int i = 0; i < 4; i++) w->box[count_at + (size_t)i] = (u8)(runs >> (24 - 8 * i));
    end(w, b);
    b = begin_full(w, "stss", 0);
    u32 keys = 0;
    for (int i = 0; i < w->count; i++) keys += w->pictures[i].key != 0;
    add32(w, keys);
    for (int i = 0; i < w->count; i++)
        if (w->pictures[i].key) add32(w, (u32)i + 1);
    end(w, b);
    b = begin_full(w, "stsc", 0);
    add32(w, 1);
    add32(w, 1);
    add32(w, 1);
    add32(w, 1);
    end(w, b);
    b = begin_full(w, "stsz", 0);
    add32(w, 0);
    add32(w, (u32)w->count);
    for (int i = 0; i < w->count; i++) add32(w, w->pictures[i].size);
    end(w, b);
    b = begin_full(w, "co64", 0);
    add32(w, (u32)w->count);
    for (int i = 0; i < w->count; i++) {
        add32(w, (u32)(w->pictures[i].at >> 32));
        add32(w, (u32)w->pictures[i].at);
    }
    end(w, b);
    end(w, stbl);
    end(w, minf);
    end(w, mdia);
    end(w, trak);
    end(w, moov);
}

int mp4_write_end(Mp4Writer *w, i64 until) {
    if (!w->failed && w->count) tables(w, until);
    else w->failed = 1;
    if (!w->failed && write_all(w->fd, w->box, w->len) < 0) w->failed = 1;
    u64 n = (u64)(w->at - DATA_AT);
    u8 size[8];
    for (int i = 0; i < 8; i++) size[i] = (u8)(n >> (56 - 8 * i));
    if (!w->failed && (file_seek(w->fd, DATA_AT + 8, SEEK_SET) < 0 || write_all(w->fd, size, 8) < 0)) w->failed = 1;
    int bad = w->failed;
    if (bad) file_abandon(w->fd);
    if (close(w->fd) < 0) bad = 1;
    let_go(w);
    return bad ? -1 : 0;
}
