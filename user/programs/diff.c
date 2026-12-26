/* diff - what changed between two files, or in two folders.
   Usage: diff [-u] [-U N] [-r] [-q] [-i] [-b] [-w] [-N] OLD NEW
     -u  with 3 lines around each change, as patch likes it     -q  only whether
     -r  folders within folders too    -N  a missing file counts as an empty one
     -i  upper and lower case are the same   -b, -w  spaces do not matter
   Ends with 0 if there is no difference, 1 if there is one, 2 if it went wrong. */
#include "tools.h"

typedef struct {
    char *data, **lines;
    int count, open_end;      /* open_end: the last line has no newline */
} File;

static int around = -1, folders, brief, any_case, few_spaces, no_spaces, missing_is_empty;

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static int same_line(const char *a, const char *b) {
    if (!any_case && !few_spaces && !no_spaces) return !strcmp(a, b);
    for (;;) {
        if (no_spaces) {
            while (is_space(*a)) a++;
            while (is_space(*b)) b++;
        } else if (few_spaces && (is_space(*a) || !*a) && (is_space(*b) || !*b)) {
            while (is_space(*a)) a++;
            while (is_space(*b)) b++;
            if (!*a || !*b) return !*a && !*b;
        }
        if (any_case && (*a & *b & 0x80)) {
            unsigned x, y;
            a += utf8_get(a, -1, &x);
            b += utf8_get(b, -1, &y);
            if (utf8_lower(x) != utf8_lower(y)) return 0;
            continue;
        }
        if (any_case ? tolower(*a) != tolower(*b) : *a != *b) return 0;
        if (!*a) return 1;
        a++, b++;
    }
}

static int load(const char *name, File *f, size_t *size) {
    memset(f, 0, sizeof(*f));
    i64 bytes;
    if (strcmp(name, "-") && file_stat(name, &bytes, NULL) != 0) {
        if (!missing_is_empty) return -1;
        f->data = must(calloc(1, 1));
        *size = 0;
    } else {
        f->data = read_all(strcmp(name, "-") ? name : NULL, size);
        if (!f->data) return -1;
    }
    f->open_end = *size && f->data[*size - 1] != '\n';
    return 0;
}

/* Which lines stay: the shortest way from one file to the other (Myers),
   looked for from both ends at once so that it needs little memory. */
static File a_file, b_file;
static char *a_gone, *b_new;
static int *forward, *backward;

static int same(int i, int j) {
    if (!same_line(a_file.lines[i], b_file.lines[j])) return 0;
    /* A last line without its newline is another line than one with. */
    if (few_spaces || no_spaces) return 1;
    int a_open = a_file.open_end && i == a_file.count - 1, b_open = b_file.open_end && j == b_file.count - 1;
    return a_open == b_open;
}

static void compare(int a0, int a1, int b0, int b1) {
    while (a0 < a1 && b0 < b1 && same(a0, b0)) a0++, b0++;
    while (a0 < a1 && b0 < b1 && same(a1 - 1, b1 - 1)) a1--, b1--;
    if (a0 == a1 || b0 == b1) {
        while (a0 < a1) a_gone[a0++] = 1;
        while (b0 < b1) b_new[b0++] = 1;
        return;
    }
    int n = a1 - a0, m = b1 - b0, delta = n - m, odd = delta & 1, most = (n + m + 1) / 2, zero = most + 1;
    /* (the arrays are as long as the files together, and a bit) */
    forward[zero + 1] = 0;
    backward[zero + 1] = 0;
    for (int d = 0; d <= most; d++) {
        for (int k = -d; k <= d; k += 2) {
            int x = k == -d || (k != d && forward[zero + k - 1] < forward[zero + k + 1]) ? forward[zero + k + 1] : forward[zero + k - 1] + 1, y = x - k;
            int from = x;
            while (x < n && y < m && y >= 0 && same(a0 + x, b0 + y)) x++, y++;
            forward[zero + k] = x;
            if (odd && k - delta >= -(d - 1) && k - delta <= d - 1 && x + backward[zero - (k - delta)] >= n) {
                (void)from;
                if (x < 0 || y < 0 || x > n || y > m) continue;
                compare(a0, a0 + x, b0, b0 + y);
                compare(a0 + x, a1, b0 + y, b1);
                return;
            }
        }
        for (int k = -d; k <= d; k += 2) {
            int x = k == -d || (k != d && backward[zero + k - 1] < backward[zero + k + 1]) ? backward[zero + k + 1] : backward[zero + k - 1] + 1, y = x - k;
            while (x < n && y < m && y >= 0 && same(a1 - 1 - x, b1 - 1 - y)) x++, y++;
            backward[zero + k] = x;
            if (!odd && -k + delta >= -d && -k + delta <= d && x + forward[zero - k + delta] >= n) {
                if (x < 0 || y < 0 || x > n || y > m) continue;
                compare(a0, a1 - x, b0, b1 - y);
                compare(a1 - x, a1, b1 - y, b1);
                return;
            }
        }
    }
}

static void put_line(char mark, const File *f, int i) {
    putchar(mark);
    if (around < 0) putchar(' ');
    printf("%s\n", f->lines[i]);
    if (f->open_end && i == f->count - 1) printf("\\ No newline at end of file\n");
}

static void range(int from, int count) { /* as in 3,5c3 */
    if (count > 1) printf("%d,%d", from + 1, from + count);
    else printf("%d", count ? from + 1 : from);
}

static void unified_range(char mark, int from, int count) {
    printf("%c%d", mark, count ? from + 1 : from);
    if (count != 1) printf(",%d", count);
}

static void file_line(const char *mark, const char *name) {
    u64 when = 0;
    char text[20] = "1970-01-01 00:00:00";
    file_stat(name, NULL, &when);
    if (when) format_time(when, text);
    printf("%s %s\t%s\n", mark, name, text);
}

/* 0 the same, 1 different, 2 trouble */
static int two_files(const char *a, const char *b, const char *command) {
    size_t a_size, b_size;
    if (load(a, &a_file, &a_size) != 0 || load(b, &b_file, &b_size) != 0) {
        flush();
        eprintf("diff: %s: no such file\n", !a_file.data ? a : b);
        return 2;
    }
    int result = 0;
    if (a_size == b_size && !memcmp(a_file.data, b_file.data, a_size)) goto done;
    result = 1;
    if (memchr(a_file.data, 0, a_size) || memchr(b_file.data, 0, b_size)) {
        if (command && !brief) puts(command);
        printf(brief ? "Files %s and %s differ\n" : "Binary files %s and %s differ\n", a, b);
        goto done;
    }
    a_file.lines = split_lines(a_file.data, &a_file.count);
    b_file.lines = split_lines(b_file.data, &b_file.count);
    int n = a_file.count, m = b_file.count;
    a_gone = must(calloc((size_t)n + 1, 1)), b_new = must(calloc((size_t)m + 1, 1));
    forward = must(malloc((size_t)(n + m + 8) * 2 * sizeof(int))), backward = must(malloc((size_t)(n + m + 8) * 2 * sizeof(int)));
    compare(0, n, 0, m);
    free(forward), free(backward);
    result = (n && memchr(a_gone, 1, (size_t)n)) || (m && memchr(b_new, 1, (size_t)m));
    if (result && brief) printf("Files %s and %s differ\n", a, b);
    else if (result) {
        if (command) puts(command);
        if (around >= 0) file_line("---", a), file_line("+++", b);
        for (int i = 0, j = 0; i < n || j < m;) {
            if (!(i < n && a_gone[i]) && !(j < m && b_new[j])) {
                i++, j++;
                continue;
            }
            if (around < 0) {
                int gone = 0, new = 0;
                while (i + gone < n && a_gone[i + gone]) gone++;
                while (j + new < m && b_new[j + new]) new++;
                range(i, gone);
                putchar(!gone ? 'a' : !new ? 'd' : 'c');
                range(j, new);
                putchar('\n');
                for (int k = 0; k < gone; k++) put_line('<', &a_file, i + k);
                if (gone && new) puts("---");
                for (int k = 0; k < new; k++) put_line('>', &b_file, j + k);
                i += gone, j += new;
                continue;
            }
            /* As many changes as are close enough to share the lines around them. */
            int before = i < around ? i : around;
            if (before > j) before = j;
            int i0 = i - before, j0 = j - before, i1 = i, j1 = j, quiet = 0;
            for (int x = i, y = j; x < n || y < m;) {
                if ((x < n && a_gone[x]) || (y < m && b_new[y])) {
                    if (x < n && a_gone[x]) x++;
                    else y++;
                    i1 = x, j1 = y, quiet = 0;
                } else {
                    if (++quiet > 2 * around) break;
                    x++, y++;
                }
            }
            int after = n - i1 < around ? n - i1 : around;
            printf("@@ ");
            unified_range('-', i0, i1 + after - i0);
            putchar(' ');
            unified_range('+', j0, j1 + after - j0);
            printf(" @@\n");
            for (int x = i0, y = j0; x < i1 + after || y < j1 + after;) {
                if (x < n && a_gone[x]) put_line('-', &a_file, x++);
                else if (y < m && b_new[y]) put_line('+', &b_file, y++);
                else put_line(' ', &a_file, x++), y++;
            }
            i = i1 + after, j = j1 + after;
        }
    }
    free(a_gone), free(b_new);
    free(a_file.lines), free(b_file.lines);
done:
    free(a_file.data), free(b_file.data);
    return result;
}

static int two_folders(const char *a, const char *b, const char *options) {
    int n, m, result = 0;
    char **x = folder_names(a, &n), **y = folder_names(b, &m);
    for (int i = 0, j = 0; i < n || j < m;) {
        int c = i == n ? 1 : j == m ? -1 : strcmp(x[i], y[j]);
        const char *name = c <= 0 ? x[i] : y[j];
        size_t len = strlen(name);
        int is_folder = name[len - 1] == '/';
        char *mine = path_join(a, name), *theirs = path_join(b, name);
        if (is_folder) mine[strlen(mine) - 1] = theirs[strlen(theirs) - 1] = 0;
        int one = 0;
        if (c && !(missing_is_empty && !is_folder)) {
            printf("Only in %s: %.*s\n", c < 0 ? a : b, (int)(len - (size_t)is_folder), name);
            one = 1;
        } else if (is_folder) {
            if (folders) one = two_folders(mine, theirs, options);
            else printf("Common subdirectories: %s and %s\n", mine, theirs);
        } else {
            char *command = must(malloc(strlen(mine) + strlen(theirs) + strlen(options) + 16));
            strcpy(command, "diff ");
            strcat(command, options);
            strcat(strcat(strcat(command, mine), " "), theirs);
            one = two_files(mine, theirs, command);
            free(command);
        }
        if (one > result) result = one;
        free(mine), free(theirs);
        i += c <= 0, j += c >= 0;
    }
    return result;
}

int main(int argc, char **argv) {
    const char *names[2] = {NULL, NULL};
    char options[200] = "";
    int count = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1]) {
            if (count < 2) names[count] = argv[i];
            count++;
            continue;
        }
        if (strlen(options) + strlen(argv[i]) < 190) strcat(strcat(options, argv[i]), " ");
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'u') around = around < 0 ? 3 : around;
            else if (*f == 'U') {
                around = atoi(f[1] ? f + 1 : i + 1 < argc ? argv[++i] : "3");
                break;
            } else if (*f == 'r') folders = 1;
            else if (*f == 'q') brief = 1;
            else if (*f == 'i') any_case = 1;
            else if (*f == 'b') few_spaces = 1;
            else if (*f == 'w') no_spaces = 1;
            else if (*f == 'N') missing_is_empty = 1;
            else if (*f == 'a') ;
            else {
                eprintf("diff: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    if (count != 2) {
        eprintf("usage: diff [-u] [-U N] [-r] [-q] [-i] [-b] [-w] [-N] OLD NEW\n");
        return 2;
    }
    int a = strcmp(names[0], "-") ? file_stat(names[0], NULL, NULL) : 0, b = strcmp(names[1], "-") ? file_stat(names[1], NULL, NULL) : 0;
    if (a == 1 && b == 1) return two_folders(names[0], names[1], options);
    /* A folder and a file: the file of that name in the folder. */
    if (a == 1 || b == 1) {
        const char *file = names[a == 1], *slash = strrchr(file, '/');
        names[a != 1] = path_join(names[a != 1], slash ? slash + 1 : file);
    }
    return two_files(names[0], names[1], NULL);
}
