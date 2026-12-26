/* tr - change, delete or squeeze characters: tr a-z A-Z, tr -d '\r', tr -s ' '
   Usage: tr [-c] [-d] [-s] SET [SET]    sets: a-z, \n, [:alpha:], abc */
#include "tools.h"

static int next_one(const char **s) {
    int c = (unsigned char)*(*s)++;
    if (c != '\\' || !**s) return c;
    c = (unsigned char)*(*s)++;
    if (c >= '0' && c <= '7') {
        int v = c - '0';
        for (int i = 0; i < 2 && **s >= '0' && **s <= '7'; i++) v = v * 8 + (*(*s)++ - '0');
        return v & 255;
    }
    const char *known = "abfnrtv", *at = strchr(known, c);
    return at ? "\a\b\f\n\r\t\v"[at - known] : c;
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

static int read_set(const char *s, unsigned char *set, int max) {
    int n = 0;
    while (*s && n < max) {
        const char *end;
        if (s[0] == '[' && s[1] == ':' && (end = strstr(s, ":]")) != NULL) {
            for (int c = 0; c < 256 && n < max; c++)
                if (in_class(s + 2, c)) set[n++] = (unsigned char)c;
            s = end + 2;
            continue;
        }
        int a = next_one(&s), b = a;
        if (s[0] == '-' && s[1]) {
            s++;
            b = next_one(&s);
            if (b < a) {
                eprintf("tr: this goes backwards: %c-%c\n", a, b);
                exit(1);
            }
        }
        for (; a <= b && n < max; a++) set[n++] = (unsigned char)a;
    }
    return n;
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
    static unsigned char a[4096], b[4096], out[65536], in[65536];
    char member[256] = {0}, squeezed[256] = {0};
    int map[256], a_count = read_set(argv[i], a, 4096), b_count = sets > 1 ? read_set(argv[i + 1], b, 4096) : 0;
    for (int k = 0; k < a_count; k++) member[a[k]] = 1;
    if (others) {
        a_count = 0;
        for (int c = 0; c < 256; c++)
            if ((member[c] = !member[c])) a[a_count++] = (unsigned char)c;
    }
    for (int c = 0; c < 256; c++) map[c] = c;
    int change = sets > 1 && !delete;
    if (change && !b_count) {
        eprintf("tr: the second set is empty\n");
        return 1;
    }
    for (int k = 0; change && k < a_count; k++) map[a[k]] = b[k < b_count ? k : b_count - 1];
    if (squeeze) {
        if (sets > 1)
            for (int k = 0; k < b_count; k++) squeezed[b[k]] = 1;
        else memcpy(squeezed, member, 256);
    }
    i64 n;
    int last = -1;
    while ((n = read(0, in, sizeof(in))) > 0) {
        size_t m = 0;
        for (i64 k = 0; k < n; k++) {
            int c = in[k];
            if (delete && member[c]) continue;
            if (change) c = map[c];
            if (squeezed[c] && c == last) continue;
            out[m++] = (unsigned char)c;
            last = c;
        }
        fd_write(1, out, m);
    }
    return 0;
}
