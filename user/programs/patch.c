/* patch - make the changes that diff wrote down: diff -u old new > p; patch old p
   Usage: patch [-p N] [-R] [-s] [--dry-run] [-i PATCH] [FILE [PATCH]]
     -p N  take N folders off the front of the names in the patch (a/src/x.c: -p1)
     -R    backwards: undo it      --dry-run  only say whether it would work
   Reads unified (-u) and plain diffs. A place that has moved is looked for
   nearby. What does not fit goes to FILE.rej, and the old file to FILE.orig. */
#include "tools.h"

typedef struct {
    int old_from, old_count, new_from, new_count;
    char **lines;             /* each with its mark: ' ', '-' or '+' */
    int count, room;
    int old_open, new_open;   /* that side ends without a newline */
} Hunk;

static int strip = -1, backwards, silent, only_try;
static const char *wanted_file;
static int trouble;

static void add(Hunk *h, char mark, const char *text) {
    if (h->count == h->room) h->lines = must(realloc(h->lines, (size_t)(h->room = 2 * h->room + 16) * sizeof(char *)));
    char *line = must(malloc(strlen(text) + 2));
    line[0] = mark;
    strcpy(line + 1, text);
    h->lines[h->count++] = line;
}

static void turn(Hunk *h) {
    int t = h->old_from;
    h->old_from = h->new_from, h->new_from = t;
    t = h->old_count, h->old_count = h->new_count, h->new_count = t;
    t = h->old_open, h->old_open = h->new_open, h->new_open = t;
    for (int i = 0; i < h->count; i++) h->lines[i][0] = (char)(h->lines[i][0] == '-' ? '+' : h->lines[i][0] == '+' ? '-' : ' ');
    /* (- before +, as it should be) */
    for (int i = 0; i < h->count;) {
        int j = i, plus = 0, minus = 0;
        while (j < h->count && h->lines[j][0] != ' ') plus += h->lines[j][0] == '+', minus += h->lines[j++][0] == '-';
        if (plus && minus) {
            char **some = must(malloc((size_t)(j - i) * sizeof(char *)));
            int m = 0, p = minus;
            for (int k = i; k < j; k++) some[h->lines[k][0] == '-' ? m++ : p++] = h->lines[k];
            memcpy(h->lines + i, some, (size_t)(j - i) * sizeof(char *));
            free(some);
        }
        i = j + 1;
    }
}

/* Does the old side of h stand at line `at`? `loose` lines at its ends may differ. */
static int fits(const Hunk *h, char **lines, int count, int at, int loose) {
    int before = 0, after = 0, first = 0, last = h->count;
    while (before < loose && first < last && h->lines[first][0] == ' ') first++, before++;
    while (after < loose && last > first && h->lines[last - 1][0] == ' ') last--, after++;
    if (at < 0) return 0;
    at += before;
    for (int i = first; i < last; i++) {
        if (h->lines[i][0] == '+') continue;
        if (at >= count || strcmp(lines[at], h->lines[i] + 1)) return 0;
        at++;
    }
    return 1;
}

static void apply(const char *name, Hunk *hunks, int hunk_count, int is_new, int is_gone) {
    size_t size = 0;
    char *data = file_stat(name, NULL, NULL) == 0 ? read_all(name, &size) : NULL;
    if (!data && !is_new) {
        eprintf("patch: %s: no such file\n", name);
        trouble = 2;
        return;
    }
    char *old = must(malloc(size + 1));
    if (data) memcpy(old, data, size);
    int open_end = size && data[size - 1] != '\n', count = 0, room = 0, made_count = 0;
    char **lines = data ? split_lines(data, &count) : NULL, **made = NULL;
#define PUT(line) do { if (made_count == room) made = must(realloc(made, (size_t)(room = 2 * room + 64) * sizeof(char *))); made[made_count++] = (line); } while (0)
    if (!silent) printf("%s %s\n", only_try ? "checking" : "patching", name);
    int at = 0, moved = 0, failed = 0;
    char *rejects = NULL;
    size_t reject_len = 0;
    for (int i = 0; i < hunk_count; i++) {
        Hunk *h = &hunks[i];
        int should = (h->old_count ? h->old_from - 1 : h->old_from) + moved, found = -1, loose = 0;
        for (; loose < 3 && found < 0; loose++)
            for (int far = 0; far <= count && found < 0; far++) {
                if (should + far >= at && should + far <= count && fits(h, lines, count, should + far, loose)) found = should + far;
                else if (far && should - far >= at && fits(h, lines, count, should - far, loose)) found = should - far;
            }
        if (found < 0) {
            failed++;
            if (!silent) printf("  change %d of %d does not fit (line %d)\n", i + 1, hunk_count, h->old_from);
            char head[100];
            snprintf(head, sizeof(head), "@@ -%d,%d +%d,%d @@\n", h->old_from, h->old_count, h->new_from, h->new_count);
            size_t more = strlen(head) + 1;
            for (int k = 0; k < h->count; k++) more += strlen(h->lines[k]) + 1;
            rejects = must(realloc(rejects, reject_len + more));
            strcpy(rejects + reject_len, head);
            for (int k = 0; k < h->count; k++) strcat(strcat(rejects + reject_len, h->lines[k]), "\n");
            reject_len += strlen(rejects + reject_len);
            continue;
        }
        if (!silent && (found != should || loose > 1)) printf("  change %d went to line %d%s\n", i + 1, found + 1, loose > 1 ? ", with other lines around it" : "");
        moved += found - should;
        while (at < found) PUT(lines[at++]);
        for (int k = 0; k < h->count; k++) {
            if (h->lines[k][0] == '+') PUT(h->lines[k] + 1);
            else {
                if (h->lines[k][0] == ' ' && at < count) PUT(lines[at]);
                at++;
            }
        }
        if (at >= count && (h->old_open || h->new_open)) open_end = h->new_open;
        else if (at >= count && h->count && h->lines[h->count - 1][0] == '+') open_end = 0;
    }
    while (at < count) PUT(lines[at++]);
    if (failed) trouble = trouble > 1 ? trouble : 1;
    if (!only_try) {
        size_t n = 0;
        for (int i = 0; i < made_count; i++) n += strlen(made[i]) + 1;
        char *all = must(malloc(n + 1)), *o = all;
        for (int i = 0; i < made_count; i++) {
            strcpy(o, made[i]);
            o += strlen(o);
            *o++ = '\n';
        }
        if (open_end && o > all) o--;
        char *other = must(malloc(strlen(name) + 8));
        if (failed) {
            file_write(strcat(strcpy(other, name), ".orig"), old, size);
            file_write(strcat(strcpy(other, name), ".rej"), rejects, reject_len);
        }
        int bad;
        if (is_gone && !made_count) bad = file_delete(name);
        else {
            make_folders_for(name);
            bad = file_write(name, all, (size_t)(o - all)) < 0;
        }
        if (bad) {
            eprintf("patch: %s: %s\n", name, last_error());
            trouble = 2;
        }
        free(other), free(all);
    }
    free(old), free(data), free(lines), free(made), free(rejects);
}

/* The name in "--- a/src/x.c\t2027-..." without its first folders. */
static char *name_in(const char *s) {
    size_t n = 0;
    while (s[n] && s[n] != '\t') n++;
    char *name = must(malloc(n + 1));
    memcpy(name, s, n);
    name[n] = 0;
    if (!strcmp(name, "/dev/null")) return name;
    char *p = name;
    if (strip < 0) { /* not said: the name alone if the whole path is not there */
        if (file_stat(name, NULL, NULL) == 0) return name;
        char *slash = strrchr(name, '/');
        return slash ? slash + 1 : name;
    }
    for (int i = 0; i < strip; i++) {
        char *slash = strchr(p, '/');
        if (!slash) break;
        p = slash + 1;
    }
    return p;
}

static int read_range(const char **s, int *from, int *count) {
    if (**s < '0' || **s > '9') return 0;
    *from = atoi(*s);
    while (**s >= '0' && **s <= '9') ++*s;
    *count = 1;
    if (**s == ',') {
        ++*s;
        *count = atoi(*s);
        while (**s >= '0' && **s <= '9') ++*s;
    }
    return 1;
}

int main(int argc, char **argv) {
    const char *patch_name = NULL;
    int given = 0;
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        if (!strcmp(a, "--dry-run")) only_try = 1;
        else if (!strcmp(a, "-R")) backwards = 1;
        else if (!strcmp(a, "-s")) silent = 1;
        else if (!strncmp(a, "-p", 2)) strip = atoi(a[2] ? a + 2 : i + 1 < argc ? argv[++i] : "0");
        else if (!strcmp(a, "-i") && i + 1 < argc) patch_name = argv[++i];
        else if (a[0] == '-' && a[1]) {
            eprintf("usage: patch [-p N] [-R] [-s] [--dry-run] [-i PATCH] [FILE [PATCH]]\n");
            return 2;
        } else if (!given++) wanted_file = a;
        else patch_name = a;
    }
    char *text = read_all(patch_name && strcmp(patch_name, "-") ? patch_name : NULL, NULL);
    if (!text) {
        eprintf("patch: %s: no such file\n", patch_name);
        return 2;
    }
    int count, any = 0;
    char **lines = split_lines(text, &count);
    for (int i = 0; i < count; i++) {
        size_t n = strlen(lines[i]);
        if (n && lines[i][n - 1] == '\r' && lines[i][0] != '+' && lines[i][0] != '-' && lines[i][0] != ' ') lines[i][n - 1] = 0;
    }
    char *old_name = NULL, *new_name = NULL;
    for (int i = 0; i < count;) {
        const char *s = lines[i];
        int is_plain = 0, from, n;
        const char *p = s;
        if (read_range(&p, &from, &n) && (*p == 'a' || *p == 'c' || *p == 'd') && p[1] >= '0' && p[1] <= '9') is_plain = 1;
        if (!strncmp(s, "--- ", 4) && i + 1 < count && !strncmp(lines[i + 1], "+++ ", 4)) {
            old_name = name_in(s + 4);
            new_name = name_in(lines[i + 1] + 4);
            i += 2;
            continue;
        }
        if (strncmp(s, "@@ -", 4) && !is_plain) {
            i++;
            continue;
        }
        Hunk *hunks = NULL;
        int hunk_count = 0, room = 0;
        while (i < count) {
            Hunk h = {0};
            s = lines[i];
            if (!is_plain) {
                if (strncmp(s, "@@ -", 4)) break;
                p = s + 4;
                if (!read_range(&p, &h.old_from, &h.old_count) || strncmp(p, " +", 2)) break;
                p += 2;
                if (!read_range(&p, &h.new_from, &h.new_count)) break;
                i++;
                int old_left = h.old_count, new_left = h.new_count;
                while (i < count && (old_left > 0 || new_left > 0 || lines[i][0] == '\\')) {
                    char mark = lines[i][0];
                    if (mark == '\\') {
                        char last = h.count ? h.lines[h.count - 1][0] : ' ';
                        if (last != '+') h.old_open = 1;
                        if (last != '-') h.new_open = 1;
                    } else if (mark == '-') add(&h, '-', lines[i] + 1), old_left--;
                    else if (mark == '+') add(&h, '+', lines[i] + 1), new_left--;
                    else if (mark == ' ' || !mark) add(&h, ' ', mark ? lines[i] + 1 : ""), old_left--, new_left--; /* (some mailers eat the space) */
                    else break;
                    i++;
                }
                if (old_left > 0 || new_left > 0) {
                    eprintf("patch: the patch is damaged at its line %d\n", i + 1);
                    return 2;
                }
            } else {
                p = s;
                int a, a_count, b, b_count;
                if (!read_range(&p, &a, &a_count)) break;
                char kind = *p++;
                if ((kind != 'a' && kind != 'c' && kind != 'd') || !read_range(&p, &b, &b_count)) break;
                /* (in 3,5 the second number is the last line, not how many) */
                const char *comma = strchr(s, ',');
                if (comma && comma < p && a_count != 1 && comma < strchr(s, kind)) a_count = a_count - a + 1;
                if (b_count != 1) b_count = b_count - b + 1;
                h.old_from = a, h.old_count = kind == 'a' ? 0 : a_count;
                h.new_from = b, h.new_count = kind == 'd' ? 0 : b_count;
                for (i++; i < count; i++) {
                    if (!strncmp(lines[i], "< ", 2)) add(&h, '-', lines[i] + 2);
                    else if (!strncmp(lines[i], "> ", 2)) add(&h, '+', lines[i] + 2);
                    else if (lines[i][0] == '\\') {
                        if (h.count && h.lines[h.count - 1][0] == '-') h.old_open = 1;
                        else h.new_open = 1;
                    } else if (strcmp(lines[i], "---")) break;
                }
            }
            if (backwards) turn(&h);
            if (hunk_count == room) hunks = must(realloc(hunks, (size_t)(room = 2 * room + 8) * sizeof(Hunk)));
            hunks[hunk_count++] = h;
        }
        if (!hunk_count) {
            i++;
            continue;
        }
        any = 1;
        const char *from_name = backwards ? new_name : old_name, *to_name = backwards ? old_name : new_name, *name = wanted_file;
        int is_new = from_name && !strcmp(from_name, "/dev/null"), is_gone = to_name && !strcmp(to_name, "/dev/null");
        if (!name && from_name) name = is_new ? to_name : is_gone || file_stat(from_name, NULL, NULL) == 0 ? from_name : to_name;
        if (!name) {
            eprintf("patch: which file? The patch does not say (patch FILE PATCH)\n");
            return 2;
        }
        if (hunk_count == 1 && !hunks[0].old_count && !hunks[0].old_from) is_new = 1;
        apply(name, hunks, hunk_count, is_new, is_gone);
        old_name = new_name = NULL;
    }
    if (!any) {
        eprintf("patch: there are no changes in it\n");
        return 2;
    }
    return trouble;
}
