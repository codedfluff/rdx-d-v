/* media/captions.c - see captions.h. */
#include "media/captions.h"

void captions_free(Captions *c) {
    for (int i = 0; i < c->count; i++) free(c->list[i].text);
    free(c->list);
    c->list = NULL, c->count = 0;
}

/* "01:02:03,456" or "02:03.456": where it ends, or NULL. */
static const char *read_time(const char *p, long long *out) {
    long long part = 0, all = 0;
    int digits = 0;
    while (*p == ' ' || *p == '\t') p++;
    for (;; p++) {
        if (*p >= '0' && *p <= '9' && digits < 9) part = part * 10 + (*p - '0'), digits++;
        else if (*p == ':' && digits) all = (all + part) * 60, part = 0, digits = 0;
        else break;
    }
    if (!digits || (*p != ',' && *p != '.')) return NULL;
    all = (all + part) * 1000000;
    p++;
    for (long long unit = 100000; *p >= '0' && *p <= '9'; p++, unit /= 10) all += (*p - '0') * unit;
    *out = all;
    return p;
}

/* A line without its marks (<i>, {\an8}) and with the signs for signs; an
   old file that is not UTF-8 is taken as Latin letters. */
static char *put_line(char *o, const char *p, const char *end, int latin) {
    static const struct { const char *name, *is; } SIGNS[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}, {"&lrm;", ""}, {"&rlm;", ""}};
    while (p < end) {
        if (*p == '<' || (*p == '{' && p[1] == '\\')) {
            const char *q = p, close = *p == '<' ? '>' : '}';
            while (q < end && *q != close) q++;
            if (q < end) { p = q + 1; continue; }
        }
        int k = 0;
        if (*p == '&')
            for (; k < 6; k++) {
                size_t n = strlen(SIGNS[k].name);
                if ((size_t)(end - p) >= n && !strncmp(p, SIGNS[k].name, n)) {
                    strcpy(o, SIGNS[k].is), o += strlen(o), p += n;
                    break;
                }
            }
        else k = 6;
        if (k < 6) continue;
        unsigned char c = (unsigned char)*p++;
        if (latin && c >= 0x80) *o++ = (char)(0xC0 | c >> 6), *o++ = (char)(0x80 | (c & 63));
        else *o++ = (char)c;
    }
    return o;
}

static int is_utf8(const char *text) {
    for (const unsigned char *p = (const unsigned char *)text; *p;) {
        int more = *p < 0x80 ? 0 : *p >= 0xC2 && *p < 0xE0 ? 1 : *p >= 0xE0 && *p < 0xF0 ? 2 : *p >= 0xF0 && *p < 0xF5 ? 3 : -1;
        if (more < 0) return 0;
        for (p++; more; more--, p++) if ((*p & 0xC0) != 0x80) return 0;
    }
    return 1;
}

int captions_read(Captions *c, const char *text) {
    int room = 0, latin = !is_utf8(text);
    memset(c, 0, sizeof(*c));
    for (const char *p = text; *p;) {
        size_t len = strcspn(p, "\r\n");
        const char *next = p + len, *q;
        if (*next == '\r') next++;
        if (*next == '\n') next++;
        long long from, to;
        q = read_time(p, &from);
        if (q) while (*q == ' ' || *q == '\t') q++;
        if (!q || strncmp(q, "-->", 3) || !read_time(q + 3, &to)) { p = next; continue; }
        /* its lines, up to an empty one */
        const char *end = next;
        while (*end && *end != '\r' && *end != '\n') {
            end += strcspn(end, "\r\n");
            if (*end == '\r') end++;
            if (*end == '\n') end++;
        }
        char *say = malloc((size_t)(end - next) * 2 + 1), *o = say;
        if (!say) break;
        for (p = next; p < end;) {
            size_t n = strcspn(p, "\r\n");
            if (o > say) *o++ = '\n';
            o = put_line(o, p, p + n, latin);
            p += n;
            if (*p == '\r') p++;
            if (*p == '\n') p++;
        }
        *o = 0;
        if (c->count == room) {
            Caption *more = realloc(c->list, (size_t)(room ? room * 2 : 256) * sizeof(Caption));
            if (!more) { free(say); break; }
            c->list = more, room = room ? room * 2 : 256;
        }
        c->list[c->count++] = (Caption){from, to, say};
    }
    return c->count;
}

const char *captions_at(const Captions *c, long long time) {
    const char *say = NULL;
    for (int i = 0; i < c->count; i++) if (time >= c->list[i].from && time < c->list[i].to && c->list[i].text[0]) say = c->list[i].text; /* (the latest one, if two overlap) */
    return say;
}

int captions_for(Captions *c, const char *video) {
    char name[128], found[128] = "";
    const char *dot = strrchr(video, '.');
    size_t stem = dot ? (size_t)(dot - video) : strlen(video), best = sizeof(found);
    i64 size;
    memset(c, 0, sizeof(*c));
    for (int i = 0; (size = file_list(i, name, sizeof(name))) != -1; i++) {
        size_t n = strlen(name);
        if (size < 0 || n < stem + 4 || strncasecmp(name, video, stem) || name[stem] != '.') continue;
        if (strncasecmp(name + n - 4, ".srt", 4) && strncasecmp(name + n - 4, ".vtt", 4)) continue;
        if (n < best) best = n, strcpy(found, name); /* (the one without a language first) */
    }
    size_t len;
    char *text = found[0] ? read_all(found, &len) : NULL;
    if (!text) return 0;
    captions_read(c, text);
    free(text);
    return c->count > 0;
}
