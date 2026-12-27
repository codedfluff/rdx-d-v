/* media/player.c - plays video and sound (see player.h).

   Samples (a compressed picture, a piece of sound) wait in two lists, one
   for pictures and one for sound, sorted by when they are decoded. Two
   threads take from them: one decodes pictures into a short queue, in the
   size they are shown in; one decodes sound and hands it to the sound
   card, a little ahead. What time it is comes from the system's clock,
   held to what the sound card has really played. */
#include "rdx.h"
#include "media/player.h"
#include "media/mp4.h"
#include "media/aac.h"
#include "media/stretch.h"

typedef unsigned char u8;
typedef unsigned u32;

#define BUFFERS 8
#define CONFIGS 32
#define QUEUE 6                   /* pictures decoded ahead */
#define MOST_DATA (96u << 20)     /* bytes kept of pieces that were sent */
#define GAP 130000                /* a hole shorter than this does not count */
#define HOLE 1500000              /* after one longer than this, playing waits */
#define SOUND_AHEAD 250000        /* how far ahead the sound card is kept filled */
#define START (-(1ll << 60))      /* Track.done: nothing yet, find where to begin */

typedef struct {
    i64 decode, show, duration;
    i64 at;       /* in the file */
    u8 *data;     /* or here */
    u32 size;
    short config; /* what to decode it with */
    u8 key, buffer;
} Sample;

typedef struct {
    u8 *data;
    size_t len;
    int width, height;
} Config;

typedef struct {
    Sample *s;
    int n, cap;
    Config configs[CONFIGS];
    int config_count;
    int present;        /* there is such a track */
    /* its thread */
    int tid;
    int flushes;        /* the seek it has answered */
    i64 done;           /* decoded up to here (the last one's decode time) */
    i64 through;        /* what is decoded lasts until here */
    int starved;        /* has nothing to decode */
    int finished;       /* ... because that was all */
    int config;         /* in the decoder; -1: none */
} Track;

typedef struct {
    Mp4 m;
    u8 *pending;        /* sent, but not a whole box yet */
    size_t len, cap;
    i64 skip;           /* of a box that is not interesting */
    short config[MP4_TRACKS];
    int video, sound;
    int used;
} Buffer;

typedef struct {
    u32 *pixels;
    int w, h, cap;
    i64 time, end;
    int used, drawn;
} Frame;

struct Player {
    mutex_t lock;
    volatile int quit;
    Track track[2];     /* pictures, sound */
    Buffer buffers[BUFFERS];
    size_t bytes;

    PlayerRead read;
    void *ctx;
    int opener;

    /* the clock */
    i64 base;           /* the time at `since` */
    u64 since;
    int playing, waiting, speed, volume;
    int seeks;          /* counts them */
    i64 target;
    int seeking, ended;

    i64 duration;
    int known, complete;
    int width, height;
    int want_w, want_h;
    Frame queue[QUEUE];
    Frame now;
    int pictures, dropped;
    char error[160];
};

static void trouble(Player *p, const char *why) {
    mutex_lock(&p->lock);
    if (!p->error[0]) snprintf(p->error, sizeof(p->error), "%s", why ? why : "this video cannot be played");
    mutex_unlock(&p->lock);
}

/* ----------------------------------------------------------- the clock */

static i64 last_time(const Player *p) { /* where the data ends */
    i64 end = 0;
    for (int k = 0; k < 2; k++) {
        const Track *t = &p->track[k];
        for (int i = t->n - 1; i >= 0 && i >= t->n - 17; i--) /* (pictures are not in the order they are shown) */
            if (t->s[i].show + t->s[i].duration > end) end = t->s[i].show + t->s[i].duration;
    }
    return end;
}

static i64 play_time(const Player *p) {
    if (!p->playing || p->waiting || p->seeking) return p->base;
    return p->base + (i64)(uptime_ms() - p->since) * 10 * p->speed;
}

static void clock_set(Player *p, i64 time) {
    p->base = time;
    p->since = uptime_ms();
}

static int track_over(const Player *p, const Track *t) { return !t->present || (p->complete && t->finished); }

/* Hold the clock, or let it go on (called often, with the lock held). */
static void clock_check(Player *p) {
    if (p->seeking || !p->known) return;
    i64 now = play_time(p), end = p->complete ? last_time(p) : 0;
    if (p->complete && now >= end - 1000 && track_over(p, &p->track[0]) && track_over(p, &p->track[1])) {
        if (!p->ended && p->playing) {
            clock_set(p, p->duration > 0 ? p->duration : end);
            p->ended = 1;
            p->playing = 0;
        }
        return;
    }
    int hold = 0;
    for (int k = 0; k < 2; k++) { /* (once held, wait until there is a bit more) */
        const Track *t = &p->track[k];
        if (t->present && t->starved && !track_over(p, t) && t->through <= now + (p->waiting ? 300000 : 20000)) hold = 1;
    }
    if (hold != p->waiting) {
        p->waiting = 0;
        clock_set(p, now);
        p->waiting = hold;
    }
}

/* ------------------------------------------------------------- samples */

static int sample_after(const Track *t, i64 decode) { /* the first one decoded later than that */
    int lo = 0, hi = t->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (t->s[mid].decode > decode) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

static void samples_drop(Player *p, Track *t, int from, int to) {
    if (from >= to) return;
    for (int i = from; i < to; i++) {
        if (t->s[i].data) p->bytes -= t->s[i].size;
        free(t->s[i].data);
    }
    memmove(t->s + from, t->s + to, sizeof(Sample) * (size_t)(t->n - to));
    t->n -= to - from;
}

static int config_number(Track *t, const Mp4Track *m) {
    for (int i = 0; i < t->config_count; i++)
        if (t->configs[i].len == m->config_len && !memcmp(t->configs[i].data, m->config, m->config_len)) return i;
    if (t->config_count >= CONFIGS) return -1;
    Config *c = &t->configs[t->config_count];
    c->data = malloc(m->config_len + 8);
    if (!c->data) return -1;
    memset(c->data, 0, m->config_len + 8);
    memcpy(c->data, m->config, m->config_len);
    c->len = m->config_len;
    c->width = m->width;
    c->height = m->height;
    return t->config_count++;
}

/* What tracks a file or stream has: take the first of each kind that can
   be played. Called with the lock held. */
static int tracks_found(Player *p, Buffer *b) {
    const char *other = NULL;
    b->video = b->sound = 0;
    for (int i = 0; i < b->m.count; i++) {
        const Mp4Track *m = &b->m.tracks[i];
        b->config[i] = -1;
        int kind = m->kind == MP4_H264 && !b->video ? 0 : m->kind == MP4_AAC && !b->sound ? 1 : -1;
        if (kind < 0) {
            if (m->kind == MP4_OTHER && m->format[0]) other = m->format;
            continue;
        }
        b->config[i] = (short)config_number(&p->track[kind], m);
        if (b->config[i] < 0) return -1;
        p->track[kind].present = 1;
        if (kind) b->sound = 1;
        else b->video = 1;
        if (!kind && !p->width) {
            p->width = m->width;
            p->height = m->height;
        }
    }
    if (b->video || b->sound) return 0;
    if (!p->error[0]) snprintf(p->error, sizeof(p->error), "RDX cannot play this kind of video%s%s%s", other ? " (" : "", other ? other : "", other ? ")" : "");
    return -1;
}

typedef struct { /* the samples of a moov or moof box, as they are found */
    Player *p;
    Buffer *b;
    Sample *s[2];
    int n[2], cap[2];
    const u8 *data; /* pieces: the box, and the data after it */
    size_t len;
    i64 offset, from, to;
    int bad;
} Collect;

static int collect(void *ctx, const Mp4Sample *s) {
    Collect *c = ctx;
    const Mp4Track *m = &c->b->m.tracks[s->track];
    int kind = m->kind == MP4_H264 ? 0 : m->kind == MP4_AAC ? 1 : -1;
    if (kind < 0 || (c->data && c->b->config[s->track] < 0)) return 0;
    Sample n;
    memset(&n, 0, sizeof(n));
    n.decode = s->decode + c->offset;
    n.show = s->show + c->offset;
    n.duration = s->duration;
    n.at = s->at;
    n.size = s->size;
    n.config = (short)(c->data ? c->b->config[s->track] : s->track); /* (a file's: made a number later) */
    n.key = (u8)(kind || s->key);
    if (c->n[kind] == c->cap[kind]) {
        int cap = c->cap[kind] ? c->cap[kind] * 2 : 256;
        Sample *more = realloc(c->s[kind], sizeof(Sample) * (size_t)cap);
        if (!more) return -1;
        c->s[kind] = more;
        c->cap[kind] = cap;
    }
    if (c->data) {
        if (n.show < c->from || n.show >= c->to) return 0;
        if (s->at < 0 || (u64)s->at > c->len || s->size > c->len - (size_t)s->at) {
            c->bad = 1;
            return 0;
        }
        n.data = malloc(s->size + 1);
        if (!n.data) return -1;
        memcpy(n.data, c->data + s->at, s->size);
        n.buffer = (u8)(c->b - c->p->buffers);
    }
    c->s[kind][c->n[kind]++] = n;
    return 0;
}

/* ----------------------------------------------------------- whole files */

static int read_whole(Player *p, i64 at, void *buf, size_t len) {
    size_t got = 0;
    while (got < len && !p->quit) {
        i64 n = p->read(p->ctx, at + (i64)got, (u8 *)buf + got, len - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    return (int)got;
}

static void opener(void *arg) { /* a thread: what is in the file? */
    Player *p = arg;
    Buffer *b = &p->buffers[0];
    Collect c;
    memset(&c, 0, sizeof(c));
    c.p = p;
    c.b = b;
    i64 at = 0;
    int found = 0;
    for (int boxes = 0; !p->quit && boxes < 100000; boxes++) {
        u8 head[16];
        char type[5];
        int got = read_whole(p, at, head, 16);
        if (got < 8) break;
        i64 size = mp4_box(head, (size_t)got, type);
        if (size <= 0 || (!boxes && strcmp(type, "ftyp") && strcmp(type, "moov") && strcmp(type, "free") && strcmp(type, "mdat") && strcmp(type, "wide"))) {
            if (!found) trouble(p, boxes ? "this video file is damaged" : "RDX can only play MP4 files");
            break;
        }
        int moov = !strcmp(type, "moov");
        if (moov || (!strcmp(type, "moof") && found)) {
            u8 *box = size < 64 << 20 ? malloc((size_t)size) : NULL;
            size_t n = box ? (size_t)read_whole(p, at, box, (size_t)size) : 0;
            int bad = !box || (moov ? mp4_moov(&b->m, box, n, collect, &c) : mp4_moof(&b->m, box, n, at, collect, &c));
            free(box);
            if (bad) {
                if (!p->quit) trouble(p, b->m.error ? b->m.error : "this video file is damaged");
                break;
            }
            if (moov) {
                found = 1;
                if (c.n[0] || c.n[1]) break; /* (all of them: not a file in fragments) */
            }
        }
        if (size >= 1ll << 62) break;
        at += size;
    }
    mutex_lock(&p->lock);
    if (!found && !p->error[0] && !p->quit) snprintf(p->error, sizeof(p->error), "%s", "the video could not be loaded");
    if (found && !tracks_found(p, b)) {
        for (int k = 0; k < 2; k++) {
            Track *t = &p->track[k];
            int n = 0;
            for (int i = 0; i < c.n[k]; i++) /* (not those of a second track of the same kind) */
                if (b->config[c.s[k][i].config] >= 0) {
                    c.s[k][n] = c.s[k][i];
                    c.s[k][n].config = b->config[c.s[k][i].config];
                    n++;
                }
            t->s = c.s[k];
            t->n = n;
            t->cap = c.cap[k];
            c.s[k] = NULL;
        }
        p->complete = 1;
        p->duration = b->m.duration > 0 ? b->m.duration : last_time(p);
        p->known = 1;
    }
    mutex_unlock(&p->lock);
    free(c.s[0]);
    free(c.s[1]);
}

/* -------------------------------------------------------------- pieces */

/* Put new samples of a track in their place: what was there at that time
   before goes away. */
static int samples_add(Player *p, Track *t, const Sample *s, int n) {
    if (!n) return 0;
    if (t->cap < t->n + n) {
        int cap = t->cap ? t->cap * 2 : 256;
        while (cap < t->n + n) cap *= 2;
        Sample *more = realloc(t->s, sizeof(Sample) * (size_t)cap);
        if (!more) return -1;
        t->s = more;
        t->cap = cap;
    }
    i64 from = s[0].show, to = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].show < from) from = s[i].show;
        if (s[i].show + s[i].duration > to) to = s[i].show + s[i].duration;
    }
    for (int i = 0; i < t->n; i++)
        if (t->s[i].show >= from && t->s[i].show < to) {
            int end = i + 1;
            while (end < t->n && ((t->s[end].show >= from && t->s[end].show < to) || !t->s[end].key)) end++; /* (and what builds on it) */
            samples_drop(p, t, i, end);
            i--;
        }
    int at = sample_after(t, s[0].decode);
    memmove(t->s + at + n, t->s + at, sizeof(Sample) * (size_t)(t->n - at));
    memcpy(t->s + at, s, sizeof(Sample) * (size_t)n);
    t->n += n;
    for (int i = 0; i < n; i++) p->bytes += s[i].size;
    return 0;
}

static void make_space(Player *p, size_t more) { /* what was played a while ago can go */
    i64 before = play_time(p) - 15000000;
    for (int k = 0; k < 2 && p->bytes + more > MOST_DATA; k++) {
        Track *t = &p->track[k];
        int key = 0;
        for (int i = 0; i < t->n && t->s[i].show < before; i++)
            if (t->s[i].key) key = i;
        samples_drop(p, t, 0, key);
    }
}

int player_buffer(Player *p) {
    for (int i = 0; i < BUFFERS; i++)
        if (!p->buffers[i].used) {
            p->buffers[i].used = 1;
            return i;
        }
    return -1;
}

/* A whole moov box of a buffer. Lock held. */
static int new_tracks(Player *p, Buffer *b, const u8 *box, size_t size) {
    Collect none;
    memset(&none, 0, sizeof(none));
    none.p = p;
    none.b = b;
    none.data = box; /* (a list of samples in it means nothing here: no track has a config yet) */
    memset(b->config, -1, sizeof(b->config));
    if (mp4_moov(&b->m, box, size, collect, &none) || tracks_found(p, b)) return -1;
    p->known = 1;
    return 0;
}

/* A moof box with the mdat box after it. Lock held. */
static int new_samples(Player *p, Buffer *b, const u8 *box, size_t moof, size_t all, i64 offset, i64 from, i64 to) {
    Collect c;
    memset(&c, 0, sizeof(c));
    c.p = p;
    c.b = b;
    c.data = box;
    c.len = all;
    c.offset = offset;
    c.from = from;
    c.to = to;
    int bad = mp4_moof(&b->m, box, moof, 0, collect, &c) || c.bad;
    for (int k = 0; k < 2; k++) {
        if (bad || samples_add(p, &p->track[k], c.s[k], c.n[k])) {
            for (int i = 0; i < c.n[k]; i++) free(c.s[k][i].data);
            bad = 1;
        }
        free(c.s[k]);
        p->track[k].finished = 0;
    }
    p->complete = 0;
    p->ended = 0;
    i64 end = last_time(p);
    if (p->duration >= 0 && end > p->duration) p->duration = end;
    return bad ? -1 : 0;
}

int player_append(Player *p, int buffer, const unsigned char *data, size_t len, i64 offset, i64 from, i64 to) {
    Buffer *b = &p->buffers[buffer];
    if (p->bytes + len > MOST_DATA) {
        mutex_lock(&p->lock);
        make_space(p, len);
        mutex_unlock(&p->lock);
        if (p->bytes + len > MOST_DATA) return -2;
    }
    if (b->skip) {
        size_t n = (u64)b->skip < len ? (size_t)b->skip : len;
        data += n;
        len -= n;
        b->skip -= (i64)n;
    }
    if (b->len + len > b->cap) {
        size_t cap = (b->len + len) * 3 / 2 + 1024;
        u8 *q = realloc(b->pending, cap);
        if (!q) return -2;
        b->pending = q;
        b->cap = cap;
    }
    memcpy(b->pending + b->len, data, len);
    b->len += len;
    size_t at = 0;
    int bad = 0;
    while (at < b->len && !bad) {
        char type[5], next[5];
        const u8 *box = b->pending + at;
        u64 have = b->len - at;
        i64 size = mp4_box(box, (size_t)have, type);
        if (!size) break; /* (more must come first) */
        if (size < 0) {
            bad = 1;
        } else if (!strcmp(type, "moov")) {
            if ((u64)size > have) break;
            mutex_lock(&p->lock);
            bad = new_tracks(p, b, box, (size_t)size);
            mutex_unlock(&p->lock);
        } else if (!strcmp(type, "moof")) {
            if ((u64)size + 8 > have) break;
            i64 more = mp4_box(box + size, (size_t)(have - (u64)size), next);
            if (!more || (more > 0 && (u64)(size + more) > have)) break;
            if (more < 0 || strcmp(next, "mdat") || !p->known) {
                bad = 1;
            } else {
                mutex_lock(&p->lock);
                bad = new_samples(p, b, box, (size_t)size, (size_t)(size + more), offset, from, to);
                mutex_unlock(&p->lock);
                size += more;
            }
        } else if ((u64)size > have) { /* (not needed: its rest will be passed over) */
            b->skip = size - (i64)have;
            size = (i64)have;
        }
        if (!bad) at += (size_t)size;
    }
    if (bad) at = b->len;
    memmove(b->pending, b->pending + at, b->len - at);
    b->len -= at;
    return bad ? -1 : 0;
}

void player_buffer_reset(Player *p, int buffer) {
    p->buffers[buffer].len = 0;
    p->buffers[buffer].skip = 0;
}

void player_buffer_kinds(Player *p, int buffer, int *video, int *has_sound) {
    *video = p->buffers[buffer].video;
    *has_sound = p->buffers[buffer].sound;
}

void player_remove(Player *p, int buffer, i64 from, i64 to) {
    mutex_lock(&p->lock);
    for (int k = 0; k < 2; k++) {
        Track *t = &p->track[k];
        for (int i = 0; i < t->n; i++)
            if (t->s[i].buffer == buffer && t->s[i].show >= from && t->s[i].show < to) {
                int end = i + 1;
                while (end < t->n && ((t->s[end].show >= from && t->s[end].show < to) || !t->s[end].key)) end++;
                samples_drop(p, t, i, end);
                i--;
            }
    }
    mutex_unlock(&p->lock);
}

void player_complete(Player *p, int complete) {
    mutex_lock(&p->lock);
    p->complete = complete;
    if (complete) {
        i64 end = last_time(p);
        if (end > 0) p->duration = end;
    }
    mutex_unlock(&p->lock);
}

void player_set_duration(Player *p, i64 duration) {
    mutex_lock(&p->lock);
    p->duration = duration;
    mutex_unlock(&p->lock);
}

static int track_ranges(const Track *t, int buffer, i64 (*out)[2], int max) {
    int n = 0;
    for (int i = 0; i < t->n; i++) {
        const Sample *s = &t->s[i];
        if (buffer >= 0 && s->buffer != buffer) continue;
        i64 end = s->show + s->duration;
        if (n && s->show <= out[n - 1][1] + GAP && end >= out[n - 1][0] - GAP) {
            if (end > out[n - 1][1]) out[n - 1][1] = end;
            if (s->show < out[n - 1][0]) out[n - 1][0] = s->show;
            continue;
        }
        if (n == max) break;
        out[n][0] = s->show;
        out[n][1] = end;
        n++;
    }
    return n;
}

static int ranges(const Player *p, int buffer, i64 (*out)[2], int max) {
    i64 a[2][32][2];
    int n[2], any = 0;
    if (!max) return 0;
    if (p->read) {
        if (!p->known) return 0;
        out[0][0] = 0;
        out[0][1] = p->duration;
        return 1;
    }
    for (int k = 0; k < 2; k++) {
        int wanted = buffer < 0 ? p->track[k].present : k ? p->buffers[buffer].sound : p->buffers[buffer].video;
        n[k] = wanted ? track_ranges(&p->track[k], buffer, a[k], 32) : -1;
        any += wanted != 0;
    }
    if (!any) return 0;
    int count = 0;
    if (any == 1) {
        int k = n[0] < 0;
        for (; count < n[k] && count < max; count++) out[count][0] = a[k][count][0], out[count][1] = a[k][count][1];
        return count;
    }
    for (int i = 0, j = 0; i < n[0] && j < n[1] && count < max;) { /* where both have something */
        i64 from = a[0][i][0] > a[1][j][0] ? a[0][i][0] : a[1][j][0], e0 = a[0][i][1], e1 = a[1][j][1];
        if (p->complete && i == n[0] - 1 && j == n[1] - 1) e0 = e1 = last_time(p); /* (at the very end, either) */
        i64 to = e0 < e1 ? e0 : e1;
        if (to > from) out[count][0] = from, out[count][1] = to, count++;
        if (e0 < e1) i++;
        else j++;
    }
    return count;
}

int player_ranges(Player *p, int buffer, i64 (*out)[2], int max) {
    mutex_lock(&p->lock);
    int n = ranges(p, buffer, out, max);
    mutex_unlock(&p->lock);
    return n;
}

/* ---------------------------------------------------- pictures to pixels */

static inline u32 clip8(int v) { return (unsigned)v > 255 ? (v < 0 ? 0 : 255) : (u32)v; }

static void row_pixels(u32 *restrict out, const u8 *restrict y, const u8 *restrict u, const u8 *restrict v, int w, int hd) {
    int rv = hd ? 459 : 409, gu = hd ? 55 : 100, gv = hd ? 136 : 208, bu = hd ? 541 : 516; /* (BT.709 for big pictures, else BT.601) */
    for (int x = 0; x < w; x++) {
        int c = 298 * (y[x] - 16) + 128, d = u[x] - 128, e = v[x] - 128;
        out[x] = clip8((c + rv * e) >> 8) << 16 | clip8((c - gu * d - gv * e) >> 8) << 8 | clip8((c + bu * d) >> 8);
    }
}

void picture_pixels(const VideoPicture *v, u32 *out, int w, int h) {
    if (w < 1 || h < 1) return;
    int hd = v->height >= 720, last = v->width - 1;
    /* one block: a row of each colour part, then where each pixel comes from
       (between which two of the picture's, and how much of the second) */
    u8 *row = malloc((size_t)w * 8 + 16);
    if (!row) return;
    unsigned short *at = (unsigned short *)(void *)(row + (((size_t)w * 4 + 1) & ~(size_t)1));
    u8 *part = row + (size_t)w * 3;
    for (int x = 0; x < w; x++) {
        int s = (int)(((2ll * x + 1) * v->width * 128) / w) - 128;
        if (s < 0) s = 0;
        if (s > last * 256) s = last * 256;
        at[x] = (unsigned short)(s >> 8);
        part[x] = (u8)s;
        at[w + x] = (unsigned short)((long long)x * ((v->width + 1) / 2) / w);
    }
    for (int j = 0; j < h; j++) {
        int s = (int)(((2ll * j + 1) * v->height * 128) / h) - 128;
        if (s < 0) s = 0;
        if (s > (v->height - 1) * 256) s = (v->height - 1) * 256;
        int y0 = s >> 8, f = s & 255, cy = (int)((long long)j * ((v->height + 1) / 2) / h);
        const u8 *a = v->y + y0 * v->y_stride, *b = y0 + 1 < v->height ? a + v->y_stride : a;
        const u8 *u = v->u + cy * v->uv_stride, *vv = v->v + cy * v->uv_stride, *y = row;
        if (w == v->width && !f) {
            y = a;
        } else if (w == v->width) {
            for (int x = 0; x < w; x++) row[x] = (u8)((a[x] * (256 - f) + b[x] * f + 128) >> 8);
        } else {
            for (int x = 0; x < w; x++) {
                int i = at[x], k = i < last ? i + 1 : i, g = part[x];
                row[x] = (u8)(((a[i] * (256 - g) + a[k] * g) * (256 - f) + (b[i] * (256 - g) + b[k] * g) * f + 32768) >> 16);
            }
        }
        for (int x = 0; x < w; x++) {
            row[w + x] = u[at[w + x]];
            row[2 * w + x] = vv[at[w + x]];
        }
        row_pixels(out + (size_t)j * (size_t)w, y, row + w, row + 2 * w, w, hd);
    }
    free(row);
}

/* -------------------------------------------------- the picture thread */

typedef struct {
    u8 *data;
    size_t cap;
    Sample s;
} Taken;

/* The next sample a thread should decode, copied (its data may go at any
   time). 1, or 0: there is none now. *drop: what is shown before that time
   is only decoded for what comes after. Called with the lock held; lets go
   of it to read from the file. */
static int take(Player *p, Track *t, Taken *k, i64 *drop) {
    int at = sample_after(t, t->done), seeks = p->seeks;
    if (t->done == START) { /* after a seek: the last key picture before it */
        int key = -1;
        for (int i = 0; i < t->n; i++) {
            if (t->s[i].key && (key < 0 || t->s[i].show <= p->target)) key = i;
            if (t->s[i].decode > p->target && key >= 0) break;
        }
        if (key < 0 || (!p->read && t->s[key].show > p->target + HOLE)) { /* (the data for this time is not here yet) */
            t->starved = 1;
            t->finished = p->complete;
            return 0;
        }
        if (t == &p->track[1] && key) key--; /* (sound builds on the piece before) */
        at = key;
        *drop = p->target;
    } else if (at >= t->n || (!p->read && t->s[at].show > t->through + HOLE)) {
        t->starved = 1;
        t->finished = at >= t->n && p->complete;
        return 0;
    } else if (t->s[at].config != t->config && !t->s[at].key) { /* other data took its place: begin at its key picture */
        while (at > 0 && !t->s[at].key) at--;
        if (t->through > *drop) *drop = t->through;
    }
    k->s = t->s[at];
    if (k->cap < (size_t)k->s.size + 64) {
        free(k->data);
        k->cap = (size_t)k->s.size * 2 + 4096;
        k->data = malloc(k->cap);
        if (!k->data) {
            k->cap = 0;
            return 0;
        }
    }
    if (k->s.data) {
        memcpy(k->data, k->s.data, k->s.size);
    } else {
        t->starved = 1; /* (until it is there) */
        mutex_unlock(&p->lock);
        int got = read_whole(p, k->s.at, k->data, k->s.size);
        mutex_lock(&p->lock);
        if (p->quit || seeks != p->seeks) return 0;
        if (got < (int)k->s.size) {
            if (!p->error[0]) snprintf(p->error, sizeof(p->error), "%s", "the video could not be loaded");
            return 0;
        }
    }
    t->starved = t->finished = 0;
    t->done = k->s.decode;
    return 1;
}

/* Does nothing else build on this picture? (Its slices say so.) */
static int spare(const u8 *d, size_t len, int length_size) {
    for (size_t at = 0; at + (size_t)length_size < len;) {
        size_t n = 0;
        for (int i = 0; i < length_size; i++) n = n << 8 | d[at++];
        int type = d[at] & 31;
        if (type >= 1 && type <= 5) return !(d[at] & 0x60);
        if (n > len - at) break;
        at += n;
    }
    return 0;
}

static Frame *free_frame(Player *p) {
    for (int i = 0; i < QUEUE; i++)
        if (!p->queue[i].used) return &p->queue[i];
    return NULL;
}

/* A seek since this thread looked last? Start over. Lock held. */
static int seek_seen(Player *p, Track *t) {
    if (t->flushes == p->seeks) return 0;
    t->flushes = p->seeks;
    t->done = START;
    t->through = p->target;
    t->finished = t->starved = 0;
    return 1;
}

static void reach(Player *p, Track *t, i64 time) { /* decoded (or left out) up to there */
    mutex_lock(&p->lock);
    if (t->flushes == p->seeks && time > t->through) t->through = time;
    mutex_unlock(&p->lock);
}

/* A decoded picture into the queue, waiting for a place in it. 0: a seek
   came between. */
static int show_later(Player *p, Track *t, const VideoPicture *v, i64 lasts) {
    Frame *f;
    i64 now;
    for (;;) {
        mutex_lock(&p->lock);
        int stop = p->quit || p->seeks != t->flushes;
        f = free_frame(p);
        now = play_time(p);
        p->width = v->width;
        p->height = v->height;
        mutex_unlock(&p->lock);
        if (stop) return 0;
        if (f) break;
        sleep_ms(3);
    }
    if (p->playing && !p->seeking && v->time + lasts < now - 20000) { /* too late to be seen */
        p->dropped++;
        reach(p, t, v->time + lasts);
        return 1;
    }
    int w = p->want_w > 0 ? p->want_w : v->width, h = p->want_h > 0 ? p->want_h : v->height;
    if (f->cap < w * h) { /* (only this thread touches frames that are not in use) */
        free(f->pixels);
        f->pixels = malloc((size_t)w * (size_t)h * 4);
        f->cap = f->pixels ? w * h : 0;
        if (!f->pixels) {
            trouble(p, "not enough memory for this video");
            return 0;
        }
    }
    f->w = w;
    f->h = h;
    picture_pixels(v, f->pixels, w, h);
    mutex_lock(&p->lock);
    if (p->seeks == t->flushes) {
        f->time = v->time;
        f->end = v->time + lasts;
        f->used = 1;
        if (f->end > t->through) t->through = f->end;
    }
    mutex_unlock(&p->lock);
    return 1;
}

static void pictures(void *arg) {
    Player *p = arg;
    Track *t = &p->track[0];
    H264 *d = NULL;
    Taken k = {0};
    VideoPicture v;
    i64 drop = START, lasts = 33333;
    int flushed = 1, errors = 0;
    while (!p->quit) {
        mutex_lock(&p->lock);
        if (seek_seen(p, t)) {
            for (int i = 0; i < QUEUE; i++) p->queue[i].used = 0;
            if (d) h264_reset(d);
            flushed = 1;
        }
        if (!p->known || !t->present || p->error[0] || !free_frame(p)) {
            mutex_unlock(&p->lock);
            sleep_ms(p->known && !t->present ? 40 : 4);
            continue;
        }
        int got = take(p, t, &k, &drop), all = t->finished && !got;
        i64 now = play_time(p);
        Config c = {0};
        if (got && (k.s.config != t->config || !d)) c = t->configs[k.s.config];
        mutex_unlock(&p->lock);
        if (!got) {
            if (all && !flushed) { /* the end: the last pictures out of the decoder */
                flushed = 1;
                while (!p->quit && h264_picture(d, &v, 1)) {
                    p->pictures++;
                    if (v.time + lasts > drop && !show_later(p, t, &v, lasts)) break;
                }
            } else {
                sleep_ms(5);
            }
            continue;
        }
        if (k.s.duration > 0) lasts = k.s.duration;
        if (c.data) { /* another quality: a decoder for it, once the old one's pictures are out */
            while (d && !flushed && !p->quit && h264_picture(d, &v, 1))
                if (v.time + lasts > drop && !show_later(p, t, &v, lasts)) break;
            h264_free(d);
            d = h264_new();
            if (!d || h264_config(d, c.data, c.len)) {
                trouble(p, d ? h264_error(d) : "not enough memory for this video");
                continue;
            }
            t->config = k.s.config;
        }
        int late = p->playing && !p->seeking && k.s.show < now - 60000;
        if (late && now - k.s.show > 1500000) { /* hopeless: go on from a later key picture, if there is one */
            mutex_lock(&p->lock);
            int at = sample_after(t, t->done), key = -1;
            for (int i = at; i < t->n && t->s[i].show <= now + 500000; i++)
                if (t->s[i].key) key = i;
            if (key >= 0 && t->flushes == p->seeks) {
                t->done = t->s[key].decode - 1;
                t->through = t->s[key].show;
                p->dropped += key - at + 1;
            }
            mutex_unlock(&p->lock);
            if (key >= 0) {
                h264_reset(d);
                continue;
            }
        }
        if (late && spare(k.data, k.s.size, (t->configs[k.s.config].data[4] & 3) + 1)) {
            p->dropped++;
            reach(p, t, k.s.show + lasts);
            continue;
        }
        if (h264_decode(d, k.data, k.s.size, k.s.show) && ++errors > 60 && !p->pictures) trouble(p, h264_error(d));
        flushed = 0;
        while (!p->quit && h264_picture(d, &v, 0)) {
            p->pictures++;
            if (v.time + lasts <= drop) continue; /* (before where it should start) */
            if (!show_later(p, t, &v, lasts)) break;
        }
    }
    h264_free(d);
    free(k.data);
}

/* ----------------------------------------------------- the sound thread */

static void sounds(void *arg) {
    Player *p = arg;
    Track *t = &p->track[1];
    Aac *a = NULL;
    Taken k = {0};
    short plain[2048], *out = malloc(STRETCH_MOST * 4);
    Stretch *other = malloc(sizeof(Stretch)); /* (faster or slower) */
    int speed = 100;
    i64 drop = START, written = 0;      /* written: the time of what the card gets next */
    int card = -1, rate = 0, paused = 0, tried = 0;
    int left = 0, at = 0;               /* samples of `out` the card has not taken yet */
    while (!p->quit) {
        mutex_lock(&p->lock);
        if (seek_seen(p, t)) {
            left = 0;
            if (a) aac_reset(a);
            if (other) stretch_reset(other);
            if (card >= 0) sound_clear(card);
        }
        i64 now = play_time(p);
        int running = p->playing && !p->waiting && !p->seeking, idle = !p->known || !t->present || p->error[0];
        if (card >= 0 && paused != !running) {
            paused = !running;
            sound_pause(card, paused);
        }
        if (idle || (!left && t->through > now + SOUND_AHEAD * (p->speed > 100 ? p->speed : 100) / 100)) {
            mutex_unlock(&p->lock);
            sleep_ms(p->known && !t->present ? 40 : 6);
            continue;
        }
        if (!left) {
            int got = take(p, t, &k, &drop);
            Config c = {0};
            if (got && (k.s.config != t->config || !a)) c = t->configs[k.s.config];
            mutex_unlock(&p->lock);
            if (!got) {
                sleep_ms(6);
                continue;
            }
            if (c.data) {
                const char *why = NULL;
                aac_free(a);
                a = aac_new(c.data, c.len, &why);
                if (!a) {
                    trouble(p, why);
                    continue;
                }
                t->config = k.s.config;
                if (aac_rate(a) != rate) {
                    if (card >= 0) sound_close(card);
                    card = -1;
                    tried = 0;
                    rate = aac_rate(a);
                }
            }
            aac_decode(a, k.data, k.s.size, plain);
            reach(p, t, k.s.show + k.s.duration);
            if (k.s.show + k.s.duration <= drop || !out) continue;
            if (tried && card < 0) continue; /* (no sound card: only keep time) */
            int volume = p->volume;
            if (speed != p->speed) {
                speed = p->speed;
                if (other) stretch_reset(other);
            }
            for (int i = 0; i < 2048; i++) plain[i] = (short)(plain[i] * volume / 100);
            at = 0;
            if (speed == 100) {
                memcpy(out, plain, sizeof(plain));
                left = 1024;
                written = k.s.show;
            } else {
                if (!other || speed < 25) continue; /* (that slow: without sound) */
                left = stretch(other, plain, 1024, speed, out);
                if (!left) continue;
                written = k.s.show + (i64)(1024 - stretch_held(other)) * 1000000 / rate - (i64)left * speed * 10000 / rate;
            }
        } else {
            mutex_unlock(&p->lock);
        }
        if (card < 0) {
            if (!running && !tried) { /* (a stream of the card only once it plays) */
                sleep_ms(8);
                continue;
            }
            if (!tried) card = sound_open(rate);
            tried = 1;
            paused = 0;
            if (card < 0) {
                left = 0;
                continue;
            }
        }
        int n = sound_write(card, out + at * 2, left);
        if (n < 0) {
            sound_close(card);
            card = -1;
            left = 0;
            continue;
        }
        at += n;
        left -= n;
        written += (i64)n * speed * 10000 / rate;
        if (running) { /* the card's clock is what counts: pictures follow the sound */
            i64 heard = written - (i64)sound_waiting(card) * speed * 10000 / rate;
            mutex_lock(&p->lock);
            i64 off = heard - play_time(p);
            if (t->flushes == p->seeks && p->playing && !p->waiting && !p->seeking && (off > 40000 || off < -40000))
                clock_set(p, play_time(p) + (off > 500000 || off < -500000 ? off : off / 4));
            mutex_unlock(&p->lock);
        }
        if (left) sleep_ms(8);
    }
    if (card >= 0) sound_close(card);
    aac_free(a);
    free(out), free(other);
    free(k.data);
}

/* ------------------------------------------------------------- controls */

Player *player_new(void) {
    Player *p = calloc(1, sizeof(Player));
    if (!p) return NULL;
    p->duration = -1;
    p->speed = p->volume = 100;
    p->seeks = 1; /* (the threads start as after a seek to 0) */
    p->seeking = 1;
    p->track[0].config = p->track[1].config = -1;
    p->opener = -1;
    p->track[0].tid = thread_create(pictures, p);
    p->track[1].tid = thread_create(sounds, p);
    return p;
}

void player_open(Player *p, PlayerRead read, void *ctx) {
    p->read = read;
    p->ctx = ctx;
    p->buffers[0].used = 1;
    p->opener = thread_create(opener, p);
    if (p->opener < 0) trouble(p, "could not start a thread for the video");
}

void player_free(Player *p) {
    if (!p) return;
    p->quit = 1;
    if (p->opener >= 0) thread_join(p->opener);
    for (int k = 0; k < 2; k++)
        if (p->track[k].tid >= 0) thread_join(p->track[k].tid);
    for (int k = 0; k < 2; k++) {
        Track *t = &p->track[k];
        samples_drop(p, t, 0, t->n);
        free(t->s);
        for (int i = 0; i < t->config_count; i++) free(t->configs[i].data);
    }
    for (int i = 0; i < BUFFERS; i++) {
        mp4_free(&p->buffers[i].m);
        free(p->buffers[i].pending);
    }
    for (int i = 0; i < QUEUE; i++) free(p->queue[i].pixels);
    free(p->now.pixels);
    free(p);
}

void player_play(Player *p, int play) {
    mutex_lock(&p->lock);
    if (play && p->ended) { /* again, from the beginning */
        p->target = p->base = 0;
        p->seeks++;
        p->seeking = 1;
        p->ended = 0;
    }
    clock_set(p, play_time(p));
    p->playing = play;
    mutex_unlock(&p->lock);
}

void player_seek(Player *p, i64 time) {
    mutex_lock(&p->lock);
    if (time < 0) time = 0;
    if (p->duration > 0 && time > p->duration) time = p->duration;
    p->target = p->base = time;
    p->seeks++;
    p->seeking = 1;
    p->waiting = 0;
    p->ended = 0;
    mutex_unlock(&p->lock);
}

void player_speed(Player *p, int percent) {
    mutex_lock(&p->lock);
    clock_set(p, play_time(p));
    p->speed = percent < 10 ? 10 : percent > 400 ? 400 : percent;
    mutex_unlock(&p->lock);
}

void player_volume(Player *p, int percent) { p->volume = percent < 0 ? 0 : percent > 100 ? 100 : percent; }

void player_size(Player *p, int width, int height) {
    if (width < 1 || height < 1 || width > 4096 || height > 4096) return;
    p->want_w = width;
    p->want_h = height;
}

/* The picture to show now: the last in the queue whose time has come (after
   a seek, or before the first one: the next to come). Lock held. */
static Frame *due(Player *p) {
    if (p->track[0].flushes != p->seeks) return NULL;
    i64 now = play_time(p) + 4000;
    Frame *best = NULL, *next = NULL;
    for (int i = 0; i < QUEUE; i++) {
        Frame *f = &p->queue[i];
        if (!f->used) continue;
        if (f->time <= now ? !best || f->time > best->time : 0) best = f;
        if (f->time > now && (!next || f->time < next->time)) next = f;
    }
    return best ? best : p->seeking || !p->now.used ? next : NULL;
}

/* Put it on show; the ones before it are over. Lock held. */
static void advance(Player *p) {
    if (p->seeking && p->known) {
        const Track *v = &p->track[0], *s = &p->track[1];
        int ready = v->present ? v->flushes == p->seeks && (due(p) || track_over(p, v)) : s->flushes == p->seeks && (s->through > p->target || track_over(p, s));
        if (ready) {
            Frame *f = v->present ? due(p) : NULL;
            p->seeking = 0;
            clock_set(p, p->target);
            if (f && f->time > p->target) p->now.used = 0; /* (a little later than asked: show it all the same) */
        }
    }
    clock_check(p);
    Frame *f = due(p);
    if (!f) return;
    for (int i = 0; i < QUEUE; i++)
        if (p->queue[i].used && p->queue[i].time < f->time) p->queue[i].used = 0;
    Frame t = p->now; /* (swap: the old one's memory is used again) */
    p->now = *f;
    p->now.drawn = 0;
    *f = t;
    f->used = 0;
}

void player_state(Player *p, PlayerState *o) {
    mutex_lock(&p->lock);
    advance(p);
    memset(o, 0, sizeof(*o));
    o->known = p->known;
    o->width = p->track[0].present ? p->width : 0;
    o->height = p->track[0].present ? p->height : 0;
    o->has_sound = p->track[1].present;
    o->duration = p->duration;
    o->time = play_time(p);
    if (p->duration >= 0 && o->time > p->duration) o->time = p->duration;
    o->playing = p->playing;
    o->waiting = p->waiting;
    o->seeking = p->seeking;
    o->ended = p->ended;
    o->pictures = p->pictures;
    o->dropped = p->dropped;
    o->error = p->error[0] ? p->error : NULL;
    if (p->known && !p->seeking) {
        if (p->read) {
            o->data = p->waiting ? 1 : 3;
        } else {
            i64 r[32][2];
            int n = ranges(p, -1, r, 32);
            for (int i = 0; i < n; i++) {
                int last = p->complete && i == n - 1;
                i64 ahead = r[i][1] - o->time;
                if (o->time >= r[i][0] - GAP && (ahead > 0 || last)) o->data = last || ahead > 3000000 ? 3 : ahead > 150000 ? 2 : 1;
            }
        }
    }
    mutex_unlock(&p->lock);
}

int player_new_picture(Player *p) {
    mutex_lock(&p->lock);
    advance(p);
    int yes = p->now.used && !p->now.drawn;
    mutex_unlock(&p->lock);
    return yes;
}

int player_draw(Player *p, unsigned *pixels, int stride, int x, int y, int w, int h, int cl, int ct, int cr, int cb) {
    mutex_lock(&p->lock);
    advance(p);
    const Frame *f = &p->now;
    int ok = f->used && f->pixels && w > 0 && h > 0;
    if (ok) {
        int l = x > cl ? x : cl, r = x + w < cr ? x + w : cr, t = y > ct ? y : ct, b = y + h < cb ? y + h : cb;
        for (int j = t; j < b && l < r; j++) {
            u32 *out = pixels + (size_t)j * (size_t)stride;
            const u32 *in = f->pixels + (size_t)((long long)(j - y) * f->h / h) * (size_t)f->w;
            if (f->w == w) memcpy(out + l, in + (l - x), (size_t)(r - l) * 4);
            else
                for (int i = l; i < r; i++) out[i] = in[(long long)(i - x) * f->w / w];
        }
        p->now.drawn = 1;
    }
    mutex_unlock(&p->lock);
    return ok;
}
