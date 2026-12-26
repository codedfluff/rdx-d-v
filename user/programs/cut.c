/* cut - a part of every line: cut -c 1-5, or -f 2,4- with -d for what parts the fields.
   Usage: cut -c LIST | -b LIST | -f LIST [-d CHARACTER] [-s] [files]
     -s   leave out lines without that character   --complement  all but these */
#include "tools.h"

static int from[64], to[64], ranges, fields, letters, only_cut, others;

static int wanted(int n) {
    for (int i = 0; i < ranges; i++)
        if (n >= from[i] && n <= to[i]) return !others;
    return others;
}

static int read_list(const char *s) {
    while (*s && ranges < 64) {
        int a = 0, b = 0, dash = 0;
        while (*s >= '0' && *s <= '9') a = a * 10 + (*s++ - '0');
        if (*s == '-') {
            dash = 1;
            for (s++; *s >= '0' && *s <= '9'; s++) b = b * 10 + (*s - '0');
        }
        if ((!a && !dash) || (*s && *s != ',' && *s != ' ')) return -1;
        from[ranges] = a ? a : 1;
        to[ranges++] = dash ? (b ? b : 0x7FFFFFFF) : a;
        if (*s) s++;
    }
    return ranges ? 0 : -1;
}

static char *find(char *s, size_t n, const char *what, size_t size) {
    for (; n >= size; s++, n--)
        if (*s == *what && !memcmp(s, what, size)) return s;
    return NULL;
}

int main(int argc, char **argv) {
    const char *mark = "\t";
    size_t mark_size = 1;
    int i = 1, status = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        char c = argv[i][1];
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "--complement")) others = 1;
        else if (c == 's') only_cut = 1;
        else if (strchr("cbfd", c)) {
            const char *word = argv[i][2] ? argv[i] + 2 : i + 1 < argc ? argv[++i] : "";
            unsigned code;
            if (c == 'd') mark = word, mark_size = *word ? (size_t)utf8_get(word, -1, &code) : 1;
            else {
                fields = c == 'f';
                letters = c == 'c'; /* (-b: bytes) */
                if (read_list(word) != 0) {
                    eprintf("cut: %s is no list like 1,3-5\n", word);
                    return 1;
                }
            }
        } else {
            eprintf("cut: there is no option %s\n", argv[i]);
            return 1;
        }
    }
    if (!ranges) {
        eprintf("usage: cut -c LIST | -f LIST [-d CHARACTER] [-s] [files]\n");
        return 1;
    }
    for (int first = i; i < argc || i == first; i++) {
        line_reader r;
        if (lines_open(&r, i < argc ? argv[i] : NULL) != 0) {
            eprintf("cut: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        char *line;
        size_t len;
        while (lines_next(&r, &line, &len)) {
            if (!fields) {
                int n = 0;
                for (size_t k = 0; k < len;) {
                    unsigned code;
                    size_t size = letters ? (size_t)utf8_get(line + k, (i64)(len - k), &code) : 1;
                    if (wanted(++n))
                        for (size_t i = 0; i < size; i++) putchar(line[k + i]);
                    k += size;
                }
            } else if (!find(line, len, mark, mark_size)) {
                if (only_cut) continue;
                printf("%s", line);
            } else {
                int n = 1, any = 0;
                for (size_t k = 0; k <= len; n++) {
                    char *end = find(line + k, len - k, mark, mark_size);
                    size_t stop = end ? (size_t)(end - line) : len;
                    if (wanted(n)) {
                        for (size_t j = 0; any && j < mark_size; j++) putchar(mark[j]);
                        any = 1;
                        for (; k < stop; k++) putchar(line[k]);
                    }
                    k = stop + (end ? mark_size : 1);
                }
            }
            putchar('\n');
        }
        lines_close(&r);
    }
    return status;
}
