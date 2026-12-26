/* tr - change, delete or squeeze characters: tr a-z A-Z, tr -d '\r', tr -s ' '
   Usage: tr [-c] [-d] [-s] SET [SET]    sets: a-z, \n, [:alpha:], abc */
#include "tools.h"

/* Characters are UTF-8; a byte that is not part of one counts as this and
   the byte, and goes through as it is. */
#define RAW_BYTE 0x110000
#define MOST 0x20000

static unsigned decode(const char *s, i64 len, int *size) {
    unsigned code;
    *size = utf8_get(s, len, &code);
    return *size == 1 && (unsigned char)*s >= 0x80 ? RAW_BYTE | (unsigned char)*s : code;
}

static unsigned next_one(const char **s) {
    int size;
    unsigned c = decode(*s, -1, &size);
    *s += size;
    if (c != '\\' || !**s) return c;
    c = decode(*s, -1, &size);
    *s += size;
    if (c >= '0' && c <= '7') {
        unsigned v = c - '0';
        for (int i = 0; i < 2 && **s >= '0' && **s <= '7'; i++) v = v * 8 + (unsigned)(*(*s)++ - '0');
        return v < 128 ? v : RAW_BYTE | (v & 255);
    }
    const char *known = "abfnrtv", *at = c < 128 ? strchr(known, (int)c) : NULL;
    return at ? (unsigned)"\a\b\f\n\r\t\v"[at - known] : c;
}

static int in_class(const char *name, int c) {
    int upper = c >= 'A' && c <= 'Z', low = c >= 'a' && c <= 'z', number = c >= '0' && c <= '9';
    if (!strncmp(name, "alpha", 5)) return upper || low;
    if (!strncmp(name, "digit", 5)) return number;
    if (!strncmp(name, "alnum", 5)) return upper || low || number;
    if (!strncmp(name, "upper", 5)) return upper;
    if (!strncmp(name, "lower", 5)) return low;
    if (!strncmp(name, "space", 5)) return c == ' ' || (c >= 9 && c <= 13);
    if (!strncmp(name, "blank", 5)) return c == ' ' || c == 9;
    if (!strncmp(name, "punct", 5)) return c > 32 && c < 127 && !upper && !low && !number;
    if (!strncmp(name, "print", 5)) return c >= 32 && c < 127;
    if (!strncmp(name, "graph", 5)) return c > 32 && c < 127;
    if (!strncmp(name, "cntrl", 5)) return c < 32 || c == 127;
    return 0;
}

static int read_set(const char *s, unsigned *set) {
    int n = 0;
    while (*s && n < MOST) {
        const char *end;
        if (s[0] == '[' && s[1] == ':' && (end = strstr(s, ":]")) != NULL) {
            for (int c = 0; c < 128 && n < MOST; c++)
                if (in_class(s + 2, c)) set[n++] = (unsigned)c;
            int upper = !strncmp(s + 2, "upper", 5), low = !strncmp(s + 2, "lower", 5), all = !strncmp(s + 2, "al", 2);
            /* (capitals and small letters in the same order, so that one can become the other) */
            for (unsigned c = 128; c < 0x1E944 && n < MOST; c++) {
                unsigned small = utf8_lower(c);
                if (all ? utf8_letter(c) : (upper || low) && small != c && utf8_upper(small) == c) set[n++] = low ? small : c;
            }
            s = end + 2;
            continue;
        }
        unsigned a = next_one(&s), b = a;
        if (s[0] == '-' && s[1]) {
            s++;
            b = next_one(&s);
            if (b < a) {
                eprintf("tr: a range goes backwards\n");
                exit(1);
            }
        }
        for (; a <= b && n < MOST; a++) set[n++] = a;
    }
    return n;
}

/* Is it in the set? Where (the last place counts); -1: no. For the first
   128 characters this is worked out beforehand. */
typedef struct {
    unsigned *is;
    int count, place[128];
} Members;

static void get_ready(Members *m) {
    for (int i = 0; i < 128; i++) m->place[i] = -1;
    for (int i = 0; i < m->count; i++)
        if (m->is[i] < 128) m->place[m->is[i]] = i;
}

static int find(const Members *m, unsigned c) {
    if (c < 128) return m->place[c];
    for (int i = m->count - 1; i >= 0; i--)
        if (m->is[i] == c) return i;
    return -1;
}

int main(int argc, char **argv) {
    int others = 0, delete = 0, squeeze = 0, i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'c' || *f == 'C') others = 1;
            else if (*f == 'd') delete = 1;
            else if (*f == 's') squeeze = 1;
            else {
                eprintf("tr: there is no option -%c\n", *f);
                return 1;
            }
        }
    }
    int sets = argc - i;
    if (sets < 1 || (sets < 2 && !delete && !squeeze)) {
        eprintf("usage: tr [-c] [-d] [-s] SET [SET]\n");
        return 1;
    }
    static unsigned a[MOST], b[MOST];
    static char in[65536], out[3 * 65536 + 16]; /* (a character may become longer) */
    Members first = {a, read_set(argv[i], a), {0}}, second = {b, sets > 1 ? read_set(argv[i + 1], b) : 0, {0}};
    get_ready(&first);
    get_ready(&second);
    int change = sets > 1 && !delete;
    if (change && !second.count) {
        eprintf("tr: the second set is empty\n");
        return 1;
    }
    i64 n, have = 0;
    unsigned last = ~0u;
    while ((n = read(0, in + have, sizeof(in) - (size_t)have)) > 0 || have) {
        size_t m = 0;
        i64 at = 0;
        have += n > 0 ? n : 0;
        while (at < have) {
            int size = 1;
            unsigned c = (unsigned char)in[at];
            if (c >= 0x80) {
                if (c >= 0xC2 && have - at < (c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4) && n > 0) break; /* (the rest comes with the next piece) */
                c = decode(in + at, have - at, &size);
            }
            at += size;
            int where = find(&first, c);
            if (others) where = where < 0 ? second.count : -1; /* (all others become the last of the second set) */
            if (delete && where >= 0) continue;
            unsigned to = change && where >= 0 ? b[where < second.count ? where : second.count - 1] : c;
            if (squeeze && to == last && (sets > 1 ? find(&second, to) >= 0 : where >= 0)) continue;
            if (to >= RAW_BYTE) out[m++] = (char)to;
            else m += (size_t)utf8_put(out + m, to);
            last = to;
        }
        have -= at;
        memmove(in, in + at, (size_t)have);
        fd_write(1, out, m);
        if (n <= 0) break;
    }
    return 0;
}
