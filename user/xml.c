/* xml.c - see xml.h */
#include "xml.h"

static int space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

void xml_begin(Xml *x, const void *data, size_t len) {
    memset(x, 0, sizeof(*x));
    x->at = data, x->end = x->at + len;
    if (len >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) x->at += 3;
}

static const char *find(const char *p, const char *end, const char *what) {
    size_t n = strlen(what);
    for (; (size_t)(end - p) >= n; p++) if (*p == *what && !memcmp(p, what, n)) return p;
    return NULL;
}

int xml_next(Xml *x) {
    if (x->empty) return x->empty = 0, x->depth--, XML_CLOSE;
    while (x->at < x->end) {
        const char *p = x->at;
        if (*p != '<') {
            while (x->at < x->end && *x->at != '<') x->at++;
            x->text = p, x->text_len = (size_t)(x->at - p);
            return XML_TEXT;
        }
        if (x->end - p > 9 && !memcmp(p, "<![CDATA[", 9)) { /* (its & stand for themselves: rare, and taken as they are) */
            const char *e = find(p, x->end, "]]>");
            x->text = p + 9, x->text_len = (size_t)((e ? e : x->end) - x->text);
            x->at = e ? e + 3 : x->end;
            return XML_TEXT;
        }
        if (p + 1 < x->end && (p[1] == '!' || p[1] == '?')) {
            int note = x->end - p > 4 && !memcmp(p, "<!--", 4);
            const char *e = find(p + 2, x->end, note ? "-->" : ">");
            x->at = e ? e + (note ? 3 : 1) : x->end;
            continue;
        }
        int close = p + 1 < x->end && p[1] == '/';
        p += 1 + close;
        const char *name = p;
        while (p < x->end && *p != '>' && *p != '/' && !space(*p)) if (*p++ == ':') name = p;
        size_t n = (size_t)(p - name);
        if (n > sizeof(x->name) - 1) n = sizeof(x->name) - 1;
        memcpy(x->name, name, n), x->name[n] = 0;
        x->attributes = p;
        char quote = 0;
        while (p < x->end && (quote || *p != '>')) {
            if (quote ? *p == quote : *p == '"' || *p == '\'') quote = quote ? 0 : *p;
            p++;
        }
        x->attributes_end = p;
        x->at = p < x->end ? p + 1 : x->end;
        if (close) return x->depth--, XML_CLOSE;
        x->empty = p > x->attributes && p[-1] == '/';
        x->depth++;
        return XML_OPEN;
    }
    return XML_END;
}

int xml_is(const Xml *x, const char *name) { return !strcmp(x->name, name); }

size_t xml_plain(const char *in, size_t len, char *out) {
    size_t k = 0;
    for (size_t i = 0; i < len; i++) {
        if (in[i] == '\r') { if (i + 1 >= len || in[i + 1] != '\n') out[k++] = '\n'; continue; }
        if (in[i] != '&') { out[k++] = in[i]; continue; }
        size_t e = i + 1;
        while (e < len && e < i + 12 && in[e] != ';') e++;
        if (e >= len || in[e] != ';') { out[k++] = '&'; continue; }
        const char *n = in + i + 1;
        size_t m = e - i - 1;
        unsigned c = 0;
        if (m == 3 && !memcmp(n, "amp", 3)) c = '&';
        else if (m == 2 && !memcmp(n, "lt", 2)) c = '<';
        else if (m == 2 && !memcmp(n, "gt", 2)) c = '>';
        else if (m == 4 && !memcmp(n, "quot", 4)) c = '"';
        else if (m == 4 && !memcmp(n, "apos", 4)) c = '\'';
        else if (m > 1 && n[0] == '#') {
            int hex = n[1] == 'x' || n[1] == 'X';
            for (size_t j = hex ? 2 : 1; j < m && c < 0x110000; j++) {
                int d = n[j] >= '0' && n[j] <= '9' ? n[j] - '0' : (n[j] | 32) >= 'a' && (n[j] | 32) <= 'f' && hex ? (n[j] | 32) - 'a' + 10 : -1;
                if (d < 0) { c = 0; break; }
                c = c * (hex ? 16 : 10) + (unsigned)d;
            }
        }
        if (!c || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) { out[k++] = '&'; continue; }
        if (c < 0x80) out[k++] = (char)c;
        else if (c < 0x800) out[k++] = (char)(0xC0 | c >> 6), out[k++] = (char)(0x80 | (c & 63));
        else if (c < 0x10000) out[k++] = (char)(0xE0 | c >> 12), out[k++] = (char)(0x80 | (c >> 6 & 63)), out[k++] = (char)(0x80 | (c & 63));
        else out[k++] = (char)(0xF0 | c >> 18), out[k++] = (char)(0x80 | (c >> 12 & 63)), out[k++] = (char)(0x80 | (c >> 6 & 63)), out[k++] = (char)(0x80 | (c & 63));
        i = e;
    }
    out[k] = 0;
    return k;
}

int xml_attribute(const Xml *x, const char *name, char *out, size_t max) {
    size_t n = strlen(name);
    int whole = strchr(name, ':') != NULL;
    out[0] = 0;
    for (const char *p = x->attributes, *end = x->attributes_end; p && p < end;) {
        while (p < end && (space(*p) || *p == '/')) p++;
        const char *a = p, *b;
        while (p < end && *p != '=' && !space(*p)) if (*p++ == ':' && !whole) a = p;
        b = p;
        while (p < end && *p != '"' && *p != '\'') p++;
        if (p >= end) return 0;
        char quote = *p++;
        const char *v = p;
        while (p < end && *p != quote) p++;
        if ((size_t)(b - a) == n && !memcmp(a, name, n)) {
            size_t len = (size_t)(p - v);
            if (len >= max) len = max - 1;
            while (len && ((unsigned char)v[len] & 0xC0) == 0x80 && len < (size_t)(p - v)) len--; /* (no half letters) */
            xml_plain(v, len, out);
            return 1;
        }
        p++;
    }
    return 0;
}

int xml_number(const Xml *x, const char *name, int otherwise) {
    char v[32];
    return xml_attribute(x, name, v, sizeof(v)) && v[0] ? atoi(v) : otherwise;
}

void xml_skip(Xml *x) {
    int depth = x->depth;
    for (int k; (k = xml_next(x)) != XML_END;) if (k == XML_CLOSE && x->depth < depth) return;
}

/* ---------------------------------------------------------------- writing */

static int room_for(XmlOut *o, size_t n) {
    if (o->failed) return 0;
    if (o->len + n + 1 > o->room) {
        size_t bigger = (o->len + n) * 3 / 2 + 4096;
        char *p = realloc(o->s, bigger);
        if (!p) return o->failed = 1, 0;
        o->s = p, o->room = bigger;
    }
    return 1;
}

void xml_put(XmlOut *o, const char *format, ...) {
    va_list args;
    char small[600];
    va_start(args, format);
    int n = vsnprintf(small, sizeof(small), format, args);
    va_end(args);
    if (n < 0 || !room_for(o, (size_t)n)) return;
    if (n < (int)sizeof(small)) memcpy(o->s + o->len, small, (size_t)n + 1);
    else {
        va_start(args, format);
        vsnprintf(o->s + o->len, (size_t)n + 1, format, args);
        va_end(args);
    }
    o->len += (size_t)n;
}

void xml_escaped(XmlOut *o, const char *text) {
    if (!room_for(o, strlen(text) * 6)) return;
    char *to = o->s + o->len;
    for (const char *p = text; *p; p++) {
        const char *as = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : *p == '"' ? "&quot;" : *p == '\n' ? "&#10;" : NULL;
        if (as) while (*as) *to++ = *as++;
        else if ((unsigned char)*p >= 32 || *p == '\t') *to++ = *p; /* (others may not be in XML) */
    }
    *to = 0;
    o->len = (size_t)(to - o->s);
}
