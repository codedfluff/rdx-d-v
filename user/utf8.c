/* utf8.c - text that is more than ASCII. */
#include "rdx.h"
#include "cells.inc"

int utf8_get(const char *s, i64 len, unsigned *code) {
    const unsigned char *p = (const unsigned char *)s;
    unsigned c = p[0];
    int n = c < 0x80 ? 1 : c < 0xC2 ? 0 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF5 ? 4 : 0;
    if (n > 1) {
        c &= 0x7Fu >> n;
        for (int i = 1; i < n; i++) {
            if ((len >= 0 && i >= len) || (p[i] & 0xC0) != 0x80) {
                n = 0;
                break;
            }
            c = c << 6 | (p[i] & 0x3F);
        }
        /* (nothing longer than it has to be, no halves of UTF-16) */
        if ((n == 3 && (c < 0x800 || (c >= 0xD800 && c < 0xE000))) || (n == 4 && (c < 0x10000 || c > 0x10FFFF))) n = 0;
    }
    *code = n ? c : 0xFFFD;
    return n ? n : 1;
}

int utf8_put(char *out, unsigned code) {
    if (code < 0x80) {
        out[0] = (char)code;
        return 1;
    }
    if (code > 0x10FFFF || (code >= 0xD800 && code < 0xE000)) code = 0xFFFD;
    int n = code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, code >>= 6) out[i] = (char)(0x80 | (code & 0x3F));
    out[0] = (char)((n == 2 ? 0xC0 : n == 3 ? 0xE0 : 0xF0) | code);
    return n;
}

static int within(const unsigned (*ranges)[2], int count, unsigned code) {
    int low = 0, high = count;
    while (low < high) {
        int middle = (low + high) / 2;
        if (ranges[middle][1] < code) low = middle + 1;
        else high = middle;
    }
    return low < count && ranges[low][0] <= code;
}

int utf8_cells(unsigned code) {
    if (code < 0x300) return 1;
    if (within(NO_CELL, sizeof(NO_CELL) / sizeof(NO_CELL[0]), code)) return 0;
    return within(TWO_CELLS, sizeof(TWO_CELLS) / sizeof(TWO_CELLS[0]), code) ? 2 : 1;
}

i64 utf8_next(const char *s, i64 len, i64 at) {
    if (len < 0) len = (i64)strlen(s);
    if (at >= len) return len;
    unsigned code, last;
    at += utf8_get(s + at, len - at, &code);
    if (code < 0x80 && (at >= len || (unsigned char)s[at] < 0x80)) return at;
    int flag = code >= 0x1F1E6 && code <= 0x1F1FF;
    last = code;
    while (at < len && (unsigned char)s[at] >= 0x80) {
        int n = utf8_get(s + at, len - at, &code);
        if (flag && code >= 0x1F1E6 && code <= 0x1F1FF) flag = 0; /* (two letters are a flag) */
        else if (last != 0x200D && utf8_cells(code)) break; /* (joined, or with its accents or colour) */
        last = code;
        at += n;
    }
    return at;
}

i64 utf8_prev(const char *s, i64 at) {
    if (at <= 0) return 0;
    /* From where a character certainly begins, forward. */
    i64 from = at - 1;
    while (from > 0 && at - from < 64 && (unsigned char)s[from] >= 0x80) from--;
    while (from > 0 && from < at && ((unsigned char)s[from] & 0xC0) == 0x80) from++;
    if (from >= at) return at - 1;
    for (;;) {
        i64 next = utf8_next(s, at, from);
        if (next >= at) return from;
        from = next;
    }
}

int text_cells(const char *s, i64 len) {
    int cells = 0;
    if (len < 0) len = (i64)strlen(s);
    for (i64 at = 0; at < len;) {
        if ((unsigned char)s[at] < 0x80) {
            cells++;
            at++;
            continue;
        }
        unsigned code;
        at += utf8_get(s + at, len - at, &code);
        cells += utf8_cells(code);
    }
    return cells;
}

i64 text_fit(const char *s, i64 len, int room) {
    i64 at = 0;
    if (len < 0) len = (i64)strlen(s);
    while (at < len) {
        i64 next = utf8_next(s, len, at);
        room -= text_cells(s + at, next - at);
        if (room < 0) break;
        at = next;
    }
    return at;
}

i64 text_length(const char *s, i64 len) {
    i64 count = 0;
    unsigned code;
    if (len < 0) len = (i64)strlen(s);
    for (i64 at = 0; at < len; count++) at += utf8_get(s + at, len - at, &code);
    return count;
}

unsigned utf8_upper(unsigned c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    for (unsigned i = 0; i < sizeof(TO_UPPER) / sizeof(TO_UPPER[0]) && (int)c >= TO_UPPER[i].first; i++)
        if ((int)c <= TO_UPPER[i].last && ((int)c - TO_UPPER[i].first) % TO_UPPER[i].step == 0) return c + (unsigned)TO_UPPER[i].add;
    return c;
}

unsigned utf8_lower(unsigned c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    for (unsigned i = 0; i < sizeof(TO_LOWER) / sizeof(TO_LOWER[0]) && (int)c >= TO_LOWER[i].first; i++)
        if ((int)c <= TO_LOWER[i].last && ((int)c - TO_LOWER[i].first) % TO_LOWER[i].step == 0) return c + (unsigned)TO_LOWER[i].add;
    return c;
}

int utf8_letter(unsigned c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return within(LETTERS, sizeof(LETTERS) / sizeof(LETTERS[0]), c);
}

unsigned utf8_base(unsigned c) {
    unsigned low = 0, high = sizeof(TO_BASE) / sizeof(TO_BASE[0]);
    if (c < 0xC0 || c >= 0x2000) return c;
    while (low < high) {
        unsigned middle = (low + high) / 2;
        if (TO_BASE[middle][0] < c) low = middle + 1;
        else high = middle;
    }
    return low < sizeof(TO_BASE) / sizeof(TO_BASE[0]) && TO_BASE[low][0] == c ? TO_BASE[low][1] : c;
}

char *text_to_case(const char *s, i64 len, int upper, i64 *out_len) {
    if (len < 0) len = (i64)strlen(s);
    char *out = malloc((size_t)len * 3 + 1); /* (a letter can become longer) */
    i64 n = 0;
    if (!out) return NULL;
    for (i64 at = 0; at < len;) {
        unsigned code;
        int size = utf8_get(s + at, len - at, &code);
        unsigned to = upper ? utf8_upper(code) : utf8_lower(code);
        if (to == code) memcpy(out + n, s + at, (size_t)size), n += size; /* (wrong bytes too stay what they are) */
        else n += utf8_put(out + n, to);
        at += size;
    }
    out[n] = 0;
    if (out_len) *out_len = n;
    return out;
}

/* How names are sorted: capitals and accents count only between names that
   are the same without them. */
int text_order(const char *a, const char *b) {
    const char *s = a, *t = b;
    while (*s && *t) {
        unsigned x, y;
        s += utf8_get(s, -1, &x);
        t += utf8_get(t, -1, &y);
        x = utf8_base(utf8_lower(x));
        y = utf8_base(utf8_lower(y));
        if (x != y) return x < y ? -1 : 1;
    }
    if (*s || *t) return *s ? 1 : -1;
    int r = text_casecmp(a, b, -1);
    return r ? r : strcmp(a, b);
}

/* Is what is typed the beginning of this text? Capitals do not matter, and
   an accent only if it was typed. */
int text_begins(const char *text, const char *what) {
    while (*what) {
        unsigned x, y;
        if (!*text) return 0;
        text += utf8_get(text, -1, &x);
        what += utf8_get(what, -1, &y);
        x = utf8_lower(x);
        y = utf8_lower(y);
        if (x != y && utf8_base(x) != y) return 0;
    }
    return 1;
}

/* What two texts are like when capitals do not matter. */
int text_casecmp(const char *a, const char *b, i64 n) {
    i64 i = 0, j = 0;
    while (n < 0 || i < n) {
        if (!a[i] || !b[j]) return (unsigned char)a[i] - (unsigned char)b[j];
        unsigned x, y;
        i += utf8_get(a + i, -1, &x);
        j += utf8_get(b + j, -1, &y);
        x = utf8_lower(x);
        y = utf8_lower(y);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

char *text_find(const char *text, const char *what) {
    unsigned code;
    if (!*what) return (char *)text;
    for (; *text; text += utf8_get(text, -1, &code))
        if (text_begins(text, what)) return (char *)text;
    return NULL;
}

void utf8_trim(char *s) {
    i64 n = (i64)strlen(s), at = n;
    while (at > 0 && n - at < 3 && ((unsigned char)s[at - 1] & 0xC0) == 0x80) at--;
    if (!at) return;
    unsigned char lead = (unsigned char)s[at - 1];
    if (lead >= 0xC2 && n - at + 1 < (lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4)) s[at - 1] = 0;
}

/* ---- keys ---- */

int key_text(int key, char out[5]) {
    int n = 0;
    if ((key >= 32 && key < 127) || (key >= 0xA0 && key < KEY_SPECIAL)) n = utf8_put(out, (unsigned)key);
    out[n] = 0;
    return n;
}

int key_types(int key) {
    char text[5];
    return key_text(key, text) != 0;
}

int key_from(int byte, int (*next)(void)) {
    if (byte < 0x80) return byte;
    if (byte < 0xC0) return KEY_SPECIAL | byte;
    char s[4] = {(char)byte};
    int want = byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
    for (int i = 1; i < want; i++) {
        int b = next();
        if (b < 0) return b;
        s[i] = (char)b;
    }
    unsigned code;
    utf8_get(s, want, &code);
    return (int)code;
}

int getkey(void) { return key_from(getchar(), getchar); }

int text_insert(char *text, size_t max, int *caret, const char *s, int n) {
    int len = (int)strlen(text);
    if (n < 0) n = (int)strlen(s);
    if (len + n >= (int)max) {
        n = (int)max - 1 - len;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--; /* (no half characters) */
    }
    if (n <= 0) return 0;
    memmove(text + *caret + n, text + *caret, (size_t)(len - *caret + 1));
    memcpy(text + *caret, s, (size_t)n);
    *caret += n;
    return n;
}

int text_edit(char *text, size_t max, int *caret, int key) {
    char typed[5];
    int len = (int)strlen(text), n = key_text(key, typed);
    if (n) {
        text_insert(text, max, caret, typed, n);
    } else if (key == '\b' || key == 127) {
        int from = (int)utf8_prev(text, *caret);
        memmove(text + from, text + *caret, (size_t)(len - *caret + 1));
        *caret = from;
    } else if (key == KEY_DELETE) {
        i64 to = utf8_next(text, len, *caret);
        memmove(text + *caret, text + to, (size_t)(len - to + 1));
    } else if (key == KEY_LEFT) {
        *caret = (int)utf8_prev(text, *caret);
    } else if (key == KEY_RIGHT) {
        *caret = (int)utf8_next(text, len, *caret);
    } else if (key == KEY_HOME) {
        *caret = 0;
    } else if (key == KEY_END) {
        *caret = len;
    } else {
        return 0;
    }
    return 1;
}
