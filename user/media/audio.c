/* media/audio.c - opens sound files of every kind, and reads what they say
   about themselves (see audio.h). */
#include "libc/math.h"
#include "media/audio.h"
#include "media/mp4.h"
#include "media/aac.h"

double atof(const char *text); /* (libc.c) */

struct Audio {
    AudioInfo info;
    const AudioKind *kind;
    void *d;
};

static unsigned le(const unsigned char *p, int n) {
    unsigned v = 0;
    for (int i = 0; i < n; i++) v |= (unsigned)p[i] << (8 * i);
    return v;
}

static unsigned be(const unsigned char *p, int n) {
    unsigned v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

/* ---------------------------------------------------------------- tags */

static void text_to(char *out, size_t max, const char *s, size_t len) {
    while (len && (s[len - 1] == 0 || s[len - 1] == ' ')) len--;
    if (len >= max) len = max - 1;
    memcpy(out, s, len);
    out[len] = 0;
    utf8_trim(out);
    for (char *p = out; *p; p++)
        if ((unsigned char)*p < 32) *p = ' ';
}

void audio_tag(AudioInfo *info, const char *name, const char *value, size_t len) {
    static const struct { const char *name; int at, max; } TEXTS[] = {
#define FIELD(n, f) {n, (int)__builtin_offsetof(AudioInfo, f), (int)sizeof(((AudioInfo *)0)->f)}
        FIELD("title", title), FIELD("artist", artist), FIELD("album", album), FIELD("albumartist", album_artist), FIELD("album artist", album_artist),
        FIELD("album_artist", album_artist), FIELD("genre", genre), FIELD("date", year), FIELD("year", year)};
    char low[40], number[24];
    size_t n = 0;
    for (; name[n] && n < sizeof(low) - 1; n++) low[n] = (char)(name[n] >= 'A' && name[n] <= 'Z' ? name[n] + 32 : name[n]);
    low[n] = 0;
    for (size_t i = 0; i < sizeof(TEXTS) / sizeof(TEXTS[0]); i++)
        if (!strcmp(low, TEXTS[i].name)) {
            char *to = (char *)info + TEXTS[i].at;
            if (to[0]) return; /* the first counts */
            text_to(to, (size_t)TEXTS[i].max, value, len);
            if (to == info->year && strlen(to) > 4) to[4] = 0;
            return;
        }
    text_to(number, sizeof(number), value, len);
    if (!strcmp(low, "tracknumber") || !strcmp(low, "track")) info->track = atoi(number);
    else if (!strcmp(low, "discnumber") || !strcmp(low, "disc")) info->disc = atoi(number);
    else if (!strcmp(low, "replaygain_track_gain")) {
        float g = (float)atof(number);
        if (g > -40 && g < 40) info->gain = g;
    }
}

static void set_cover(AudioInfo *info, const unsigned char *p, size_t len) {
    if (info->cover || len < 16 || len > 32u << 20) return;
    if (!(info->cover = malloc(len))) return;
    memcpy(info->cover, p, len);
    info->cover_len = len;
}

void audio_picture_block(const unsigned char *p, size_t len, AudioInfo *info) {
    size_t at = 4;
    for (int i = 0; i < 2; i++) { /* what kind of file, and a description */
        if (at + 4 > len) return;
        size_t n = be(p + at, 4);
        if (n > len - at - 4) return;
        at += 4 + n;
    }
    if (at + 20 > len) return;
    size_t n = be(p + at + 16, 4);
    at += 20;
    if (n <= len - at) set_cover(info, p + at, n);
}

static size_t from_base64(const unsigned char *s, size_t len, unsigned char *out) {
    unsigned hold = 0;
    int bits = 0;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        int c = s[i], v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) continue;
        hold = hold << 6 | (unsigned)v;
        bits += 6;
        if (bits >= 8) bits -= 8, out[n++] = (unsigned char)(hold >> bits);
    }
    return n;
}

void audio_comments(const unsigned char *p, size_t len, AudioInfo *info) {
    if (len < 8) return;
    size_t at = le(p, 4);
    if (at > len - 8) return;
    unsigned count = le(p + 4 + at, 4);
    at += 8;
    for (; count && at + 4 <= len; count--) {
        size_t n = le(p + at, 4);
        at += 4;
        if (n > len - at) return;
        const unsigned char *eq = memchr(p + at, '=', n);
        char name[40];
        if (eq && eq - (p + at) < (long long)sizeof(name)) {
            size_t k = (size_t)(eq - (p + at)), rest = n - k - 1;
            memcpy(name, p + at, k);
            name[k] = 0;
            if (!strncasecmp(name, "METADATA_BLOCK_PICTURE", 23)) {
                unsigned char *raw = info->cover ? NULL : malloc(rest + 4);
                if (raw) audio_picture_block(raw, from_base64(eq + 1, rest, raw), info);
                free(raw);
            } else audio_tag(info, name, (const char *)eq + 1, rest);
        }
        at += n;
    }
}

/* A piece of text of an ID3 tag as UTF-8, up to its end. */
static size_t id3_text(int how, const unsigned char *p, size_t len, char *out, size_t max) {
    size_t n = 0;
    if (how == 0 || how == 3) {
        for (size_t i = 0; i < len && p[i] && n + 5 < max; i++) {
            if (how == 3) out[n++] = (char)p[i];
            else n += (size_t)utf8_put(out + n, p[i]);
        }
    } else {
        int little = 0;
        for (size_t i = 0; i + 1 < len && n + 5 < max; i += 2) {
            unsigned c = little ? le(p + i, 2) : be(p + i, 2);
            if (!i && how == 1 && (c == 0xFFFE || c == 0xFEFF)) {
                little = c == 0xFFFE;
                continue;
            }
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < len) {
                unsigned d = little ? le(p + i + 2, 2) : be(p + i + 2, 2);
                if (d >= 0xDC00 && d < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00), i += 2;
            }
            n += (size_t)utf8_put(out + n, c);
        }
    }
    out[n] = 0;
    return n;
}

static const char *const GENRES[] = {"Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap", "Reggae", "Rock", "Techno", "Industrial",
                                     "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House", "Game"};

static unsigned sevens(const unsigned char *p) { return (unsigned)(p[0] & 127) << 21 | (unsigned)(p[1] & 127) << 14 | (unsigned)(p[2] & 127) << 7 | (p[3] & 127); }

/* How long the ID3 tag at the start is (0: there is none). */
static size_t id3_size(const unsigned char *p, size_t len) {
    if (len < 10 || memcmp(p, "ID3", 3) || p[3] > 4) return 0;
    return 10 + (size_t)sevens(p + 6) + (p[5] & 16 ? 10 : 0);
}

static void read_id3(const unsigned char *file, size_t len, AudioInfo *info) {
    size_t size = id3_size(file, len);
    if (!size) return;
    if (size > len) size = len;
    int version = file[3], flags = file[5];
    unsigned char *copy = NULL;
    const unsigned char *p = file;
    if (flags & 128 && version < 4) { /* FF 00 stands for FF everywhere */
        if (!(copy = malloc(size))) return;
        size_t n = 0;
        for (size_t i = 0; i < size; i++) {
            copy[n++] = file[i];
            if (i >= 10 && file[i] == 0xFF && i + 1 < size && !file[i + 1]) i++;
        }
        size = n;
        p = copy;
    }
    size_t at = 10;
    if (flags & 64 && version > 2 && at + 4 <= size) at += version == 4 ? sevens(p + at) : 4 + (size_t)be(p + at, 4);
    int head = version == 2 ? 6 : 10;
    while (at < size && at + (size_t)head <= size && p[at]) {
        char id[5] = {0};
        memcpy(id, p + at, version == 2 ? 3 : 4);
        size_t n = version == 2 ? be(p + at + 3, 3) : version == 4 ? sevens(p + at + 4) : be(p + at + 4, 4);
        int extra = version == 4 && p[at + 9] & 1 ? 4 : 0;
        at += (size_t)head;
        if (n > size - at) break;
        const unsigned char *body = p + at;
        at += n;
        if (n < 2 + (size_t)extra) continue;
        body += extra, n -= (size_t)extra;
        static const char *const NAMES[][3] = {{"TIT2", "TT2", "title"}, {"TPE1", "TP1", "artist"}, {"TALB", "TAL", "album"}, {"TPE2", "TP2", "albumartist"}, {"TCON", "TCO", "genre"},
                                               {"TRCK", "TRK", "track"}, {"TPOS", "TPA", "disc"}, {"TDRC", "TDR", "date"}, {"TYER", "TYE", "date"}};
        char text[400];
        for (int i = 0; i < 9; i++)
            if (!strcmp(id, NAMES[i][version == 2])) {
                size_t k = id3_text(body[0], body + 1, n - 1, text, sizeof(text));
                if (i == 4) { /* "(17)" or "17": a number from the old list */
                    int number = atoi(text + (text[0] == '('));
                    if ((text[0] == '(' || (text[0] >= '0' && text[0] <= '9')) && number < (int)(sizeof(GENRES) / sizeof(GENRES[0]))) k = (size_t)snprintf(text, sizeof(text), "%s", GENRES[number]);
                }
                if (k) audio_tag(info, NAMES[i][2], text, k);
            }
        if (!strcmp(id, "TXXX")) {
            char name[80];
            size_t wide = body[0] == 1 || body[0] == 2 ? 2 : 1, k = 1;
            id3_text(body[0], body + 1, n - 1, name, sizeof(name));
            while (k + wide <= n && (body[k] || (wide == 2 && body[k + 1]))) k += wide;
            k += wide;
            if (k < n) audio_tag(info, name, text, id3_text(body[0], body + k, n - k, text, sizeof(text)));
        } else if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
            size_t k = 1;
            if (version == 2) k += 3;
            else {
                while (k < n && body[k]) k++;
                k++;
            }
            k++; /* what it shows */
            size_t wide = body[0] == 1 || body[0] == 2 ? 2 : 1;
            while (k + wide <= n && (body[k] || (wide == 2 && body[k + 1]))) k += wide;
            k += wide;
            if (k < n) set_cover(info, body + k, n - k);
        }
    }
    free(copy);
}

/* The 128 bytes at the end of old MP3 files. */
static void read_id3_old(const unsigned char *p, AudioInfo *info) {
    static const struct { const char *name; int at, len; } PARTS[] = {{"title", 3, 30}, {"artist", 33, 30}, {"album", 63, 30}, {"date", 93, 4}};
    char text[80];
    if (memcmp(p, "TAG", 3)) return;
    for (int i = 0; i < 4; i++) {
        size_t n = id3_text(0, p + PARTS[i].at, (size_t)PARTS[i].len, text, sizeof(text));
        while (n && text[n - 1] == ' ') n--;
        if (n) audio_tag(info, PARTS[i].name, text, n);
    }
    if (!p[125] && p[126] && !info->track) info->track = p[126];
    if (!info->genre[0] && p[127] < sizeof(GENRES) / sizeof(GENRES[0])) audio_tag(info, "genre", GENRES[p[127]], strlen(GENRES[p[127]]));
}

/* ---------------------------------------------------------------- WAV */

typedef struct {
    const unsigned char *sound;
    int channels, bits, real; /* real: floating point */
    i64 frames, at;
} Wav;

static void *wav_open(const unsigned char *data, size_t len, AudioInfo *info, const char **why) {
    Wav *w = calloc(1, sizeof(Wav));
    int kind = 0;
    if (!w) return *why = "there is not enough memory", NULL;
    *why = "there is no sound in it";
    for (size_t at = 12; at + 8 <= len;) {
        size_t size = le(data + at + 4, 4), room = len - at - 8;
        const unsigned char *body = data + at + 8;
        if (!memcmp(data + at, "fmt ", 4) && size >= 16 && room >= 16) {
            kind = (int)le(body, 2);
            w->channels = (int)le(body + 2, 2);
            info->rate = (int)le(body + 4, 4);
            w->bits = (int)le(body + 14, 2);
            if (kind == 0xFFFE && size >= 26 && room >= 26) kind = (int)le(body + 24, 2);
        } else if (!memcmp(data + at, "data", 4)) {
            w->real = kind == 3;
            if ((kind != 1 && !(kind == 3 && w->bits == 32)) || !w->channels || info->rate < 1 || (w->bits != 8 && w->bits != 16 && w->bits != 24 && w->bits != 32)) {
                *why = "its sound is stored in a way that is not known here";
                break;
            }
            w->sound = body;
            w->frames = (i64)((size < room ? size : room) / ((size_t)w->bits / 8 * (size_t)w->channels));
        } else if (!memcmp(data + at, "LIST", 4) && size >= 4 && size <= room && !memcmp(body, "INFO", 4)) {
            for (size_t k = 4; k + 8 <= size;) {
                size_t n = le(body + k + 4, 4);
                if (n > size - k - 8) break;
                static const char *const NAMES[][2] = {{"INAM", "title"}, {"IART", "artist"}, {"IPRD", "album"}, {"ICRD", "date"}, {"IGNR", "genre"}, {"ITRK", "track"}};
                for (int i = 0; i < 6; i++)
                    if (!memcmp(body + k, NAMES[i][0], 4)) audio_tag(info, NAMES[i][1], (const char *)body + k + 8, n);
                k += 8 + n + (n & 1);
            }
        }
        if (size > room) break;
        at += 8 + size + (size & 1);
    }
    if (!w->sound) return free(w), NULL;
    strcpy(info->kind, "WAV");
    info->channels = w->channels;
    info->frames = w->frames;
    return w;
}

static int wav_read(void *d, float *out, int frames) {
    Wav *w = d;
    size_t wide = (size_t)w->bits / 8, frame = wide * (size_t)w->channels;
    if (frames > w->frames - w->at) frames = (int)(w->frames - w->at);
    const unsigned char *p = w->sound + (size_t)w->at * frame;
    for (int i = 0; i < frames; i++, p += frame)
        for (int side = 0; side < 2; side++) {
            const unsigned char *s = p + (side && w->channels > 1 ? wide : 0);
            unsigned raw = le(s, (int)wide);
            union { unsigned u; float f; } real = {raw};
            out[2 * i + side] = w->real ? (real.f == real.f && real.f < 8 && real.f > -8 ? real.f : 0) : w->bits == 8 ? (float)((int)raw - 128) / 128 : (float)(int)(raw << (32 - w->bits)) / 2147483648.0f;
        }
    w->at += frames;
    return frames;
}

static void wav_seek(void *d, i64 to) {
    Wav *w = d;
    w->at = to < 0 ? 0 : to > w->frames ? w->frames : to;
}

static const AudioKind AUDIO_WAV = {wav_open, wav_read, wav_seek, free};

/* ---------------------------------------------------------------- M4A */

typedef struct { i64 at, start; unsigned size; } Piece;

typedef struct {
    const unsigned char *data;
    size_t len;
    Mp4 m;
    Aac *aac;
    int track, warm;
    Piece *pieces;
    int count, room, now;
    i64 position, want, total;
    short ready[2048];
    int used;
} M4a;

static int m4a_sample(void *ctx, const Mp4Sample *s) {
    M4a *m = ctx;
    if (s->track != m->track) return 0;
    if (m->count == m->room) {
        int room = m->room ? m->room * 2 : 4096;
        Piece *more = realloc(m->pieces, sizeof(Piece) * (size_t)room);
        if (!more) return 1;
        m->pieces = more;
        m->room = room;
    }
    m->pieces[m->count++] = (Piece){s->at, s->show, s->size};
    return 0;
}

/* What iTunes and others write: moov/udta/meta/ilst. */
static void m4a_tags(const unsigned char *p, size_t len, AudioInfo *info, int depth) {
    static const char *const NAMES[][2] = {{"\251nam", "title"}, {"\251ART", "artist"}, {"\251alb", "album"}, {"aART", "albumartist"}, {"\251gen", "genre"}, {"\251day", "date"}};
    for (size_t at = 0; at + 8 <= len;) {
        size_t n = be(p + at, 4);
        const unsigned char *type = p + at + 4, *body = p + at + 8;
        if (n < 8 || n > len - at) return;
        size_t in = n - 8;
        at += n;
        if (depth < 4 && (!memcmp(type, "moov", 4) || !memcmp(type, "udta", 4) || !memcmp(type, "ilst", 4))) m4a_tags(body, in, info, depth + 1);
        else if (!memcmp(type, "meta", 4) && in > 4) m4a_tags(body + 4, in - 4, info, depth + 1);
        else if (in > 16 && !memcmp(body + 4, "data", 4)) {
            size_t k = be(body, 4);
            if (k > in || k < 16) continue;
            for (int i = 0; i < 6; i++)
                if (!memcmp(type, NAMES[i][0], 4)) audio_tag(info, NAMES[i][1], (const char *)body + 16, k - 16);
            if (!memcmp(type, "trkn", 4) && k >= 20) info->track = (int)be(body + 18, 2);
            if (!memcmp(type, "disk", 4) && k >= 20) info->disc = (int)be(body + 18, 2);
            if (!memcmp(type, "covr", 4)) set_cover(info, body + 16, k - 16);
        }
    }
}

static void m4a_free(void *d) {
    M4a *m = d;
    if (m->aac) aac_free(m->aac);
    mp4_free(&m->m);
    free(m->pieces);
    free(m);
}

static int no_sample(void *ctx, const Mp4Sample *s) {
    (void)ctx, (void)s;
    return 0;
}

/* Which track has the sound, or -1; with what the file says. */
static int m4a_describe(M4a *m, const unsigned char *moov, size_t len, AudioInfo *info, const char **why) {
    /* (Twice: which track it is comes first.) */
    m->track = -1;
    if (mp4_moov(&m->m, moov, len, no_sample, NULL)) return *why = m->m.error ? m->m.error : "this file is damaged", -1;
    for (int i = 0; i < m->m.count && m->track < 0; i++)
        if (m->m.tracks[i].kind == MP4_AAC) m->track = i;
    if (m->track < 0) return *why = "its sound is of a kind that is not known here", -1;
    Mp4Track *t = &m->m.tracks[m->track];
    m->aac = aac_new(t->config, t->config_len, why);
    if (!m->aac) return -1;
    strcpy(info->kind, "AAC");
    info->rate = aac_rate(m->aac);
    info->channels = 2;
    info->frames = (m->m.duration * info->rate + 500000) / 1000000;
    m4a_tags(moov, len, info, 0);
    return 0;
}

static void *m4a_open(const unsigned char *data, size_t len, AudioInfo *info, const char **why) {
    M4a *m = calloc(1, sizeof(M4a));
    if (!m) return *why = "there is not enough memory", NULL;
    m->data = data;
    m->len = len;
    *why = "there is no sound in it";
    for (size_t at = 0; at + 8 <= len;) {
        char type[5];
        long long n = mp4_box(data + at, len - at, type);
        if (n <= 0) break;
        if (n > (long long)(len - at)) n = (long long)(len - at);
        if (!strcmp(type, "moov")) {
            if (m4a_describe(m, data + at, (size_t)n, info, why)) break;
            Mp4 again;
            memset(&again, 0, sizeof(again));
            mp4_moov(&again, data + at, (size_t)n, m4a_sample, m);
            mp4_free(&again);
            break;
        }
        at += (size_t)n;
    }
    if (!m->count) return m4a_free(m), NULL;
    m->used = 1024;
    m->total = info->frames;
    return m;
}

/* The number of a piece's first sample (the times are in microseconds). */
static i64 first_of(const M4a *m, int piece) { return ((m->pieces[piece].start + 10000000) * aac_rate(m->aac) + 500000) / 1000000 - 10 * (i64)aac_rate(m->aac); }

static int m4a_read(void *d, float *out, int frames) {
    M4a *m = d;
    while (m->used >= 1024) {
        if (m->now >= m->count) return 0;
        Piece *p = &m->pieces[m->now++];
        if (p->at < 0 || (size_t)p->at > m->len || p->size > m->len - (size_t)p->at) return 0;
        aac_decode(m->aac, m->data + p->at, p->size, m->ready);
        m->used = 0;
        if (m->warm) {
            m->warm--;
            m->used = 1024;
            continue;
        }
        i64 start = first_of(m, m->now - 1);
        if (start < m->want) m->used = m->want - start < 1024 ? (int)(m->want - start) : 1024;
        m->position = start + m->used;
    }
    int n = 1024 - m->used;
    if (n > frames) n = frames;
    if (m->total && n > m->total - m->position) n = m->total > m->position ? (int)(m->total - m->position) : 0;
    m->position += n;
    for (int i = 0; i < 2 * n; i++) out[i] = (float)m->ready[2 * m->used + i] / 32768;
    m->used += n;
    return n;
}

static void m4a_seek(void *d, i64 to) {
    M4a *m = d;
    int k = 0;
    while (k + 1 < m->count && first_of(m, k + 1) <= to) k++;
    m->warm = k > 0;
    m->now = k - m->warm;
    m->want = to;
    m->used = 1024;
    aac_reset(m->aac);
}

static const AudioKind AUDIO_M4A = {m4a_open, m4a_read, m4a_seek, m4a_free};

/* ---------------------------------------------------------------- all of them */

static const AudioKind *kind_of(const unsigned char *p, size_t len, const char **why) {
    size_t tag = id3_size(p, len);
    *why = "this is not a sound file that is known here";
    if (len < 16) return NULL;
    if (!memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVE", 4)) return &AUDIO_WAV;
    if (!memcmp(p, "fLaC", 4)) return &AUDIO_FLAC;
    if (!memcmp(p + 4, "ftyp", 4)) return &AUDIO_M4A;
    if (!memcmp(p, "OggS", 4) && len > 64) {
        const unsigned char *body = p + 27 + p[26];
        if (27 + (size_t)p[26] + 8 <= len) {
            if (!memcmp(body, "\1vorbis", 7)) return &AUDIO_VORBIS;
            if (!memcmp(body, "OpusHead", 8)) return *why = "Opus files cannot be played yet", NULL;
        }
        return NULL;
    }
    if (tag || (p[0] == 0xFF && (p[1] & 0xE0) == 0xE0)) return &AUDIO_MP3;
    return NULL;
}

Audio *audio_open(const unsigned char *data, size_t len, const char **why) {
    const char *reason = "there is not enough memory";
    Audio *a = calloc(1, sizeof(Audio));
    if (!why) why = &reason;
    *why = reason;
    if (!a) return NULL;
    size_t tag = id3_size(data, len);
    if (tag > len) tag = len;
    a->kind = kind_of(data, len, why);
    if (a->kind) {
        if (a->kind == &AUDIO_MP3) {
            read_id3(data, len, &a->info);
            if (len > 128) read_id3_old(data + len - 128, &a->info);
            data += tag, len -= tag;
            if (len > 4 && !memcmp(data, "fLaC", 4)) a->kind = &AUDIO_FLAC;
        }
        a->d = a->kind->open(data, len, &a->info, why);
        if (a->d) return a;
    }
    audio_info_free(&a->info);
    free(a);
    return NULL;
}

const AudioInfo *audio_info(const Audio *a) { return &a->info; }
int audio_read(Audio *a, float *stereo, int frames) { return frames > 0 ? a->kind->read(a->d, stereo, frames) : 0; }
void audio_seek(Audio *a, i64 frame) { a->kind->seek(a->d, frame < 0 ? 0 : frame); }

void audio_free(Audio *a) {
    if (!a) return;
    a->kind->free(a->d);
    audio_info_free(&a->info);
    free(a);
}

void audio_info_free(AudioInfo *info) {
    free(info->cover);
    info->cover = NULL;
}

int audio_is_name(const char *name) {
    static const char *const TAILS[] = {".mp3", ".flac", ".ogg", ".oga", ".m4a", ".wav"};
    size_t n = strlen(name);
    for (int i = 0; i < 6; i++) {
        size_t k = strlen(TAILS[i]);
        if (n > k && !strncasecmp(name + n - k, TAILS[i], k)) return 1;
    }
    return 0;
}

/* Part of a file; shorter at its end. NULL: cannot. */
static unsigned char *part(int fd, i64 at, size_t want, size_t *got) {
    unsigned char *p = malloc(want + 1);
    if (!p) return NULL;
    *got = 0;
    if (file_seek(fd, at, SEEK_SET) < 0) return free(p), NULL;
    while (*got < want) {
        i64 n = read(fd, p + *got, want - *got);
        if (n <= 0) break;
        *got += (size_t)n;
    }
    return p;
}

int audio_look(const char *path, AudioInfo *info, int cover) {
    memset(info, 0, sizeof(*info));
    i64 size;
    if (file_stat(path, &size, NULL) != 0) return -1;
    int fd = open(path, OPEN_READ);
    if (fd < 0) return -1;
    size_t len = 0;
    int done = -1;
    const char *why;
    unsigned char *p = part(fd, 0, 65536, &len);
    const AudioKind *kind = p ? kind_of(p, len, &why) : NULL;
    if (kind == &AUDIO_FLAC) {
        i64 at = 4;
        for (int last = 0; !last && at + 4 <= size;) {
            unsigned char *b = part(fd, at, 4, &len);
            if (!b || len < 4) {
                free(b);
                break;
            }
            int what = b[0] & 127;
            size_t n = be(b + 1, 3);
            last = b[0] >> 7;
            free(b);
            if (what == 0 || what == 4 || (what == 6 && cover)) {
                if (!(b = part(fd, at + 4, n, &len))) break;
                if (what == 0 && len >= 18) {
                    strcpy(info->kind, "FLAC");
                    info->rate = (int)(be(b + 10, 3) >> 4);
                    info->channels = (b[12] >> 1 & 7) + 1;
                    info->frames = (i64)(b[13] & 15) << 32 | be(b + 14, 4);
                    done = 0;
                } else if (what == 4) audio_comments(b, len, info);
                else if (what == 6) audio_picture_block(b, len, info);
                free(b);
            }
            at += 4 + (i64)n;
        }
    } else if (kind == &AUDIO_MP3) {
        size_t tag = id3_size(p, len);
        if (tag + 16384 > len) {
            free(p);
            p = part(fd, 0, tag + 16384, &len);
        }
        if (p) read_id3(p, len, info);
        size_t old_len;
        unsigned char *old = size > 128 ? part(fd, size - 128, 128, &old_len) : NULL;
        if (old && old_len == 128) read_id3_old(old, info);
        free(old);
        void *d = p && tag < len ? AUDIO_MP3.open(p + tag, len - tag, info, &why) : NULL;
        if (d) {
            AUDIO_MP3.free(d);
            done = 0;
            info->frames = mp3_length(p + tag, len - tag, size - (i64)tag, info);
        }
    } else if (kind == &AUDIO_VORBIS) {
        /* (The third header is not needed: what it is, what it says, how long.) */
        Ogg o;
        const unsigned char *q;
        size_t n, tail_len;
        i64 granule;
        if (size > (i64)len) {
            free(p);
            p = part(fd, 0, size < 4 << 20 ? (size_t)size : 4 << 20, &len);
        }
        if (p) {
            ogg_open(&o, p, len);
            if (ogg_packet(&o, &q, &n, &granule) && n >= 30) {
                strcpy(info->kind, "Ogg Vorbis");
                info->channels = q[11];
                info->rate = (int)le(q + 12, 4);
                done = info->rate > 0 ? 0 : -1;
                if (ogg_packet(&o, &q, &n, &granule) && n > 7) audio_comments(q + 7, n - 7, info);
            }
            ogg_close(&o);
            i64 from = size > 140000 ? size - 140000 : 0;
            unsigned char *tail = part(fd, from, (size_t)(size - from), &tail_len);
            if (tail) {
                ogg_open(&o, tail, tail_len);
                info->frames = ogg_end(&o);
                free(tail);
            }
        }
    } else if (kind == &AUDIO_M4A) {
        for (i64 at = 0; at + 16 <= size;) {
            char type[5];
            unsigned char *b = part(fd, at, 16, &len);
            long long n = b && len == 16 ? mp4_box(b, len, type) : 0;
            free(b);
            if (n <= 0) break;
            if (!strcmp(type, "moov") && n < 64 << 20) {
                M4a *m = calloc(1, sizeof(M4a));
                b = part(fd, at, (size_t)n, &len);
                if (m && b) done = m4a_describe(m, b, len, info, &why);
                free(b);
                if (m) m4a_free(m);
                break;
            }
            at += n;
        }
    } else if (kind == &AUDIO_WAV) {
        void *d = AUDIO_WAV.open(p, len, info, &why);
        if (d) {
            Wav *w = d;
            i64 rest = size - (w->sound - p), each = w->bits / 8 * w->channels;
            unsigned said = le(w->sound - 4, 4);
            info->frames = (said < rest ? said : rest) / each;
            free(d);
            done = 0;
        }
    }
    free(p);
    close(fd);
    if (!cover) audio_info_free(info);
    if (done) audio_info_free(info);
    return done;
}
