/* find - look for files, in this folder and all below it.
     find name '*.txt'...    find . -name '*.txt' -size +1M
     find somewords          files that have these words in them
   Tests: -name -iname -path PATTERN, -type f|d|l, -size [+-]N[c|k|M|G], -empty, -mtime [+-]DAYS,
     -mmin [+-]MINUTES, -newer FILE, -maxdepth N, -mindepth N, ! and -not, -a, -o, ( )
   What to do: -print, -print0, -delete, -prune, -exec PROGRAM {} ; (or {} + for many at once) */
#include "tools.h"

typedef struct {
    const char *path, *name;
    int is_folder, is_link, depth, prune;
    i64 size;
    u64 changed;
} Item;

static char **word;
static int word_count, at, most_depth = 0x7FFFFFFF, least_depth, folders_last, acts, status, hits;
static u64 now;

static int fits(const char *p, const char *s, int any_case) { /* * ? [a-z] */
    for (unsigned x, y; *p; p++, s += utf8_get(s, -1, &x)) {
        if (*p == '*') {
            while (*p == '*') p++;
            if (!*p) return 1;
            for (; *s; s += utf8_get(s, -1, &x))
                if (fits(p, s, any_case)) return 1;
            return 0;
        }
        if (!*s) return 0;
        if (*p == '?') continue;
        if (*p == '[') {
            const char *q = p + 1;
            int not = *q == '!' || *q == '^', in = 0;
            if (not) q++;
            utf8_get(s, -1, &x);
            for (int first = 1; *q && (first || *q != ']'); first = 0) {
                unsigned low, high;
                q += utf8_get(q, -1, &low);
                high = low;
                if (*q == '-' && q[1] && q[1] != ']') q += 1 + utf8_get(q + 1, -1, &high);
                in |= x >= low && x <= high;
            }
            if (*q) {
                if (in == not) return 0;
                p = q;
                continue;
            }
        }
        if (*p == '\\' && p[1]) p++;
        p += utf8_get(p, -1, &y) - 1;
        utf8_get(s, -1, &x);
        if (any_case ? utf8_lower(x) != utf8_lower(y) : x != y) return 0;
    }
    return !*s;
}

static void fail(const char *why, const char *what) {
    eprintf("find: %s%s%s\n", why, what ? " " : "", what ? what : "");
    exit(1);
}

static const char *next_word(const char *behind) {
    if (at >= word_count) fail("something is missing behind", behind);
    return word[at++];
}

/* +5: more than 5; -5: less; 5: exactly that many. */
static int fits_number(const char *s, i64 v, int is_size) {
    char how = *s;
    if (how == '+' || how == '-') s++;
    i64 n = 0;
    if (*s < '0' || *s > '9') fail("this is no number:", s);
    for (; *s >= '0' && *s <= '9'; s++) n = n * 10 + (*s - '0');
    if (is_size) {
        i64 unit = *s == 'c' ? 1 : *s == 'k' ? 1024 : *s == 'M' ? 1 << 20 : *s == 'G' ? 1 << 30 : 512;
        v = (v + unit - 1) / unit;
    }
    return how == '+' ? v > n : how == '-' ? v < n : v == n;
}

static int run(char **args) {
    flush();
    int pid = spawn_args(args, 0, 1, 2);
    if (pid < 0) fail(pid == SPAWN_NO_PROGRAM ? "there is no program" : last_error(), args[0]);
    set_foreground(&pid, 1);
    return wait(pid);
}

static char *with(const char *text, const char *path) {
    size_t n = strlen(text) + 1;
    for (const char *p = text; (p = strstr(p, "{}")) != NULL; p += 2) n += strlen(path);
    char *all = must(malloc(n)), *o = all;
    while (*text) {
        if (text[0] == '{' && text[1] == '}') {
            strcpy(o, path);
            o += strlen(o);
            text += 2;
        } else *o++ = *text++;
    }
    *o = 0;
    return all;
}

/* -exec ... {} +: gathered, each such place in the command by itself. */
static struct {
    int where, count, room;
    size_t bytes;
    char **args;
} many[8];
static int many_count;

static void run_many(int k) {
    if (!many[k].count) return;
    int fixed = 0;
    while (strcmp(word[many[k].where + fixed], "{}")) fixed++;
    char **all = must(malloc((size_t)(fixed + many[k].count + 1) * sizeof(char *)));
    memcpy(all, word + many[k].where, (size_t)fixed * sizeof(char *));
    memcpy(all + fixed, many[k].args, (size_t)many[k].count * sizeof(char *));
    all[fixed + many[k].count] = NULL;
    if (run(all) != 0) status = 1;
    for (int i = 0; i < many[k].count; i++) free(many[k].args[i]);
    many[k].count = 0;
    many[k].bytes = 0;
    free(all);
}

static int exec(Item *f, int go) {
    int from = at, end = at;
    while (end < word_count && strcmp(word[end], ";") && !(end > from && !strcmp(word[end], "+") && !strcmp(word[end - 1], "{}"))) end++;
    if (end >= word_count || end == from) fail("-exec ends with ';' (in quotes) or with {} +", NULL);
    at = end + 1;
    if (*word[end] == '+') {
        int k = 0;
        while (k < many_count && many[k].where != from) k++;
        if (k == many_count) {
            if (k == 8) fail("too many -exec", NULL);
            many[many_count++].where = from;
        }
        if (!go) return 1;
        if (many[k].bytes > 60000) run_many(k);
        if (many[k].count == many[k].room) many[k].args = must(realloc(many[k].args, (size_t)(many[k].room = 2 * many[k].room + 32) * sizeof(char *)));
        many[k].bytes += strlen(f->path) + 1;
        many[k].args[many[k].count++] = with("{}", f->path);
        return 1;
    }
    if (!go) return 1;
    char **args = must(calloc((size_t)(end - from) + 1, sizeof(char *)));
    for (int i = from; i < end; i++) args[i - from] = with(word[i], f->path);
    int code = run(args);
    for (int i = 0; i < end - from; i++) free(args[i]);
    free(args);
    return code == 0;
}

static int either(Item *f, int go);

static int one(Item *f, int go) { /* go 0: only read over it */
    const char *w = next_word("the tests");
    if (!strcmp(w, "!") || !strcmp(w, "-not")) return !one(f, go);
    if (!strcmp(w, "(")) {
        int r = either(f, go);
        if (at >= word_count || strcmp(word[at], ")")) fail("a ( without its )", NULL);
        at++;
        return r;
    }
    if (!strcmp(w, "-name")) return w = next_word(w), !go || fits(w, f->name, 0);
    if (!strcmp(w, "-iname")) return w = next_word(w), !go || fits(w, f->name, 1);
    if (!strcmp(w, "-path")) return w = next_word(w), !go || fits(w, f->path, 0);
    if (!strcmp(w, "-type")) return w = next_word(w), !go || *w == (f->is_folder ? 'd' : f->is_link ? 'l' : 'f');
    if (!strcmp(w, "-size")) return w = next_word(w), !go || fits_number(w, f->size, 1);
    if (!strcmp(w, "-mtime")) return w = next_word(w), !go || fits_number(w, (i64)(now - f->changed) / 86400, 0);
    if (!strcmp(w, "-mmin")) return w = next_word(w), !go || fits_number(w, (i64)(now - f->changed) / 60, 0);
    if (!strcmp(w, "-newer")) {
        u64 other = 0;
        w = next_word(w);
        if (file_stat(w, NULL, &other) < 0) fail("there is no file", w);
        return f->changed > other;
    }
    if (!strcmp(w, "-empty")) {
        if (!go) return 1;
        if (!f->is_folder) return !f->size;
        int count;
        char **names = folder_names(f->path, &count);
        for (int i = 0; names && i < count; i++) free(names[i]);
        free(names);
        return !count;
    }
    if (!strcmp(w, "-maxdepth") || !strcmp(w, "-mindepth")) {
        int n = atoi(next_word(w));
        if (w[2] == 'a') most_depth = n;
        else least_depth = n;
        return 1;
    }
    if (!strcmp(w, "-depth")) return folders_last = 1;
    if (!strcmp(w, "-true")) return 1;
    if (!strcmp(w, "-false")) return 0;
    if (!strcmp(w, "-prune")) return go ? f->prune = 1 : 1;
    acts = 1;
    if (!strcmp(w, "-print")) return go ? puts(f->path), 1 : 1;
    if (!strcmp(w, "-print0")) return go ? printf("%s", f->path), putchar(0), 1 : 1;
    if (!strcmp(w, "-exec")) return exec(f, go);
    if (!strcmp(w, "-delete")) {
        folders_last = 1;
        if (!go || !strcmp(f->path, ".")) return 1;
        if ((f->is_folder ? rmdir(f->path) : file_delete(f->path)) == 0) return 1;
        eprintf("find: %s: %s\n", f->path, last_error());
        status = 1;
        return 0;
    }
    fail("there is no test", w);
    return 0;
}

static int both(Item *f, int go) {
    int r = one(f, go);
    while (at < word_count && strcmp(word[at], "-o") && strcmp(word[at], ")")) {
        if (!strcmp(word[at], "-a")) at++;
        r = one(f, go && r) && r;
    }
    return r;
}

static int either(Item *f, int go) {
    int r = both(f, go);
    while (at < word_count && !strcmp(word[at], "-o")) {
        at++;
        r = both(f, go && !r) || r;
    }
    return r;
}

static void test(Item *f) {
    if (f->depth < least_depth) return;
    at = 0;
    int r = word_count ? either(f, 1) : 1;
    if (at < word_count) fail("this does not belong here:", word[at]);
    if (r && !acts) puts(f->path);
}

static void walk(const char *path, int depth) {
    Item f = {0};
    file_info about; /* (links are not gone into, unless they are where to begin) */
    if (file_look(path, &about, !depth) != 0 && file_look(path, &about, 0) != 0) return;
    f.size = about.kind == KIND_FOLDER ? 0 : about.size;
    f.changed = about.changed;
    f.is_link = about.kind == KIND_LINK;
    const char *slash = strrchr(path, '/');
    f.path = path;
    f.name = slash && slash[1] ? slash + 1 : path;
    f.is_folder = about.kind == KIND_FOLDER;
    f.depth = depth;
    if (!folders_last) test(&f);
    if (f.is_folder && !f.prune && depth < most_depth) {
        int count;
        char **names = folder_names(path, &count);
        for (int i = 0; names && i < count; i++) {
            size_t n = strlen(names[i]);
            if (n && names[i][n - 1] == '/') names[i][n - 1] = 0;
            char *more = path_join(path, names[i]);
            walk(more, depth + 1);
            free(more);
            free(names[i]);
        }
        free(names);
    }
    if (folders_last) test(&f);
}

/* Files that have these words in them. */
static void search(const char *path, const char *needle) {
    int count;
    char **names = folder_names(path, &count);
    size_t want = strlen(needle);
    for (int pass = 0; names && pass < 2; pass++)
        for (int i = 0; i < count; i++) {
            size_t n = strlen(names[i]), len;
            int is_folder = n && names[i][n - 1] == '/';
            if (is_folder != pass) continue;
            if (is_folder) names[i][n - 1] = 0;
            char *full = strcmp(path, ".") ? path_join(path, names[i]) : names[i];
            if (is_folder) search(full, needle);
            else {
                char *data = read_all(full, &len);
                for (size_t k = 0; data && k + want <= len; k++) {
                    char *first = memchr(data + k, needle[0], len - want + 1 - k);
                    if (!first) break;
                    k = (size_t)(first - data);
                    if (memcmp(first, needle, want)) continue;
                    puts(full);
                    hits++;
                    break;
                }
                free(data);
            }
            if (full != names[i]) free(full);
        }
    for (int i = 0; names && i < count; i++) free(names[i]);
    free(names);
}

int main(int argc, char **argv) {
    int from = 1;
    if (argc < 2) {
        eprintf("usage: find <words in the files>, or find [folders] -name '*.txt' (and more tests)\n");
        return 1;
    }
    while (from < argc && argv[from][0] != '-' && strcmp(argv[from], "!") && strcmp(argv[from], "(")) from++;
    if (argc == 2 && from == 2 && argv[1][0] && file_stat(argv[1], NULL, NULL) < 0) {
        search(".", argv[1]);
        return !hits;
    }
    word = argv + from;
    word_count = argc - from;
    now = time_now();
    if (word_count) { /* once without doing anything: is it right, and are there things to do? */
        Item nothing = {.path = "", .name = ""};
        either(&nothing, 0);
        if (at < word_count) fail("this does not belong here:", word[at]);
    }
    if (from == 1) walk(".", 0);
    for (int i = 1; i < from; i++) {
        if (file_stat(argv[i], NULL, NULL) < 0) {
            eprintf("find: %s: no such file\n", argv[i]);
            status = 1;
            continue;
        }
        walk(argv[i], 0);
    }
    for (int k = 0; k < many_count; k++) run_many(k);
    return status;
}
