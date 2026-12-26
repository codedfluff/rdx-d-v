/* sort - put lines in order.
   Usage: sort [-r] [-n] [-f] [-u] [-c] [-t CHARACTER] [-k FROM[,TO]] [-o FILE] [files]
     -r backwards   -n as numbers   -f upper and lower case alike   -u each only once
     -k 2,3  by fields 2 to 3 (-k 2n: as numbers; -k 1.3: from the 3rd letter); -t: what parts them
     -c only say whether it is in order */
#include "tools.h"

double strtod(const char *text, char **end);

typedef struct {
    int from, from_char, to, to_char;
    int numeric, reverse, fold, blanks;
} Key;

static Key keys[8], all;
static int key_count, mark = -1, unique;

/* Where field n begins (or, with `end`, ends). Without -t a field has the blanks before it. */
static const char *field(const char *s, int n, int end) {
    for (int i = 1;; i++) {
        const char *begin = s;
        if (mark >= 0) {
            while (*s && *s != mark) s++;
        } else {
            while (*s == ' ' || *s == '\t') s++;
            while (*s && *s != ' ' && *s != '\t') s++;
        }
        if (i == n) return end ? s : begin;
        if (!*s) return s;
        if (mark >= 0) s++;
    }
}

static void cut(const char *line, const Key *k, const char **from, const char **to) {
    if (!k->from) {
        *from = line;
        *to = line + strlen(line);
    } else {
        *from = field(line, k->from, 0);
        *to = k->to ? field(line, k->to, k->to_char == 0) : line + strlen(line);
        if (k->to && k->to_char)
            for (int i = 0; i < k->to_char && **to; i++) ++*to;
    }
    if (k->blanks || k->numeric)
        while (*from < *to && (**from == ' ' || **from == '\t')) ++*from;
    for (int i = 1; i < k->from_char && *from < *to; i++) ++*from;
    if (*to < *from) *to = *from;
}

static int compare_by(const char *a, const char *b, const Key *k) {
    const char *a_end, *b_end;
    int c = 0;
    cut(a, k, &a, &a_end);
    cut(b, k, &b, &b_end);
    if (k->numeric) {
        double x = a < a_end ? strtod(a, NULL) : 0, y = b < b_end ? strtod(b, NULL) : 0;
        c = (x > y) - (x < y);
    } else {
        while (!c && a < a_end && b < b_end) {
            unsigned x = (unsigned char)*a, y = (unsigned char)*b;
            if (k->fold && (x | y) >= 0x80) { /* (whole characters) */
                a += utf8_get(a, a_end - a, &x);
                b += utf8_get(b, b_end - b, &y);
                x = utf8_upper(x), y = utf8_upper(y);
            } else {
                a++, b++;
                if (k->fold) x = (unsigned)toupper((int)x), y = (unsigned)toupper((int)y);
            }
            c = (x > y) - (x < y);
        }
        if (!c) c = (a < a_end) - (b < b_end);
    }
    return k->reverse ? -c : c;
}

static int compare(const char *a, const char *b) {
    int c = key_count ? 0 : compare_by(a, b, &all);
    for (int i = 0; i < key_count && !c; i++) c = compare_by(a, b, &keys[i]);
    return c;
}

static int before(const char *a, const char *b) {
    int c = compare(a, b);
    if (!c && !unique) c = all.reverse ? -strcmp(a, b) : strcmp(a, b); /* (what is alike stays in a fixed order) */
    return c < 0;
}

/* Merge sort: stable, and fast on any input. */
static void merge_sort(char **lines, char **scratch, int n) {
    if (n < 2) return;
    int half = n / 2;
    merge_sort(lines, scratch, half);
    merge_sort(lines + half, scratch, n - half);
    int i = 0, j = half, k = 0;
    while (i < half && j < n) scratch[k++] = before(lines[j], lines[i]) ? lines[j++] : lines[i++];
    while (i < half) scratch[k++] = lines[i++];
    while (j < n) scratch[k++] = lines[j++];
    memcpy(lines, scratch, sizeof(char *) * (size_t)n);
}

static const char *read_place(const char *s, int *n, int *c) {
    for (*n = 0; *s >= '0' && *s <= '9'; s++) *n = *n * 10 + (*s - '0');
    *c = 0;
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++) *c = *c * 10 + (*s - '0');
    return s;
}

static int set_letter(Key *k, char c) {
    if (c == 'n' || c == 'g') k->numeric = 1;
    else if (c == 'r') k->reverse = 1;
    else if (c == 'f') k->fold = 1;
    else if (c == 'b') k->blanks = 1;
    else return 0;
    return 1;
}

int main(int argc, char **argv) {
    const char *output = NULL;
    int check = 0, file_count = 0;
    char **files = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            files[file_count++] = argv[i];
            continue;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (set_letter(&all, *f)) continue;
            if (*f == 'u') unique = 1;
            else if (*f == 's') ;
            else if (*f == 'c') check = 1;
            else if (strchr("tko", *f) && (f[1] || i + 1 < argc)) {
                const char *word = f[1] ? f + 1 : argv[++i];
                if (*f == 't') mark = !strcmp(word, "\\t") ? '\t' : (unsigned char)word[0];
                else if (*f == 'o') output = word;
                else if (key_count < 8) {
                    Key *k = &keys[key_count++];
                    const char *s = read_place(word, &k->from, &k->from_char);
                    while (set_letter(k, *s)) s++;
                    if (*s == ',') {
                        s = read_place(s + 1, &k->to, &k->to_char);
                        while (set_letter(k, *s)) s++;
                    }
                    if (*s || !k->from) {
                        eprintf("sort: %s is no place like 2,3 or 1.4n\n", word);
                        return 2;
                    }
                }
                break;
            } else {
                eprintf("sort: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    for (int i = 0; i < key_count; i++) {
        Key *k = &keys[i];
        if (!k->numeric && !k->reverse && !k->fold && !k->blanks) k->numeric = all.numeric, k->reverse = all.reverse, k->fold = all.fold, k->blanks = all.blanks;
    }
    char **lines = NULL;
    int count = 0, room = 0;
    for (int i = 0; i < file_count || !i; i++) {
        size_t len;
        char *data = read_all(i < file_count && strcmp(files[i], "-") ? files[i] : NULL, &len);
        if (!data) {
            eprintf("sort: %s: no such file\n", files[i]);
            return 2;
        }
        int more;
        char **some = split_lines(data, &more);
        if (count + more >= room) lines = must(realloc(lines, (size_t)(room = 2 * (count + more) + 16) * sizeof(char *)));
        memcpy(lines + count, some, (size_t)more * sizeof(char *));
        count += more;
        free(some);
    }
    if (check) {
        for (int i = 1; i < count; i++) {
            if (!before(lines[i], lines[i - 1]) && !(unique && !compare(lines[i], lines[i - 1]))) continue;
            eprintf("sort: line %d is out of order: %s\n", i + 1, lines[i]);
            return 1;
        }
        return 0;
    }
    merge_sort(lines, must(malloc(sizeof(char *) * (size_t)(count + 1))), count);
    int out = 1;
    if (output && (out = open(output, OPEN_WRITE)) < 0) {
        eprintf("sort: %s: %s\n", output, last_error());
        return 2;
    }
    static char gathered[65536];
    size_t n = 0;
    for (int i = 0; i < count; i++) {
        if (unique && i && !compare(lines[i], lines[i - 1])) continue;
        size_t len = strlen(lines[i]);
        if (n + len + 1 > sizeof(gathered)) fd_write(out, gathered, n), n = 0;
        if (len + 1 > sizeof(gathered)) fd_write(out, lines[i], len), len = 0;
        else memcpy(gathered + n, lines[i], len);
        n += len;
        gathered[n++] = '\n';
    }
    fd_write(out, gathered, n);
    if (output && close(out) != 0) {
        eprintf("sort: %s: %s\n", output, last_error());
        return 2;
    }
    return 0;
}
