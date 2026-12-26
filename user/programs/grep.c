/* grep - print the lines that fit a pattern.
   Usage: grep [options] <pattern> [files]
     -i ignore case        -v lines that do NOT fit
     -n line numbers       -c only how many          -l only the files' names
     -o only what fits     -w whole words            -x whole lines
     -q say nothing        -h no names in front      -H always
     -r folders too        -F plain text             -E + ? | ( ) as they are
     -e PATTERN (may be given several times)         -m N stop after N */
#include "pattern.h"
#include "tools.h"

static int any_case, invert, numbers, count_only, names_only, only_match, words, whole_lines, quiet, recursive, plain, extended, show_names = -1, most = 0x7FFFFFFF;
static pattern *patterns[64];
static int pattern_count, found_any, trouble;

static void add_pattern(const char *text) {
    /* Each line of it is one of its own. */
    while (pattern_count < 64) {
        const char *end = strchr(text, '\n');
        size_t n = end ? (size_t)(end - text) : strlen(text);
        char *one = must(malloc(2 * n + 1)), *o = one;
        for (size_t i = 0; i < n; i++) {
            if (plain && strchr("\\[].*^$", text[i])) *o++ = '\\';
            *o++ = text[i];
        }
        *o = 0;
        const char *why;
        pattern *p = pattern_new(one, (extended && !plain ? PATTERN_EXTENDED : 0) | (any_case ? PATTERN_ANY_CASE : 0), &why);
        free(one);
        if (!p) {
            eprintf("grep: %s: %s\n", text, why);
            exit(2);
        }
        patterns[pattern_count++] = p;
        if (!end) return;
        text = end + 1;
    }
}

static int word_letter(const char *s, size_t len, i64 at) {
    if (at < 0 || at >= (i64)len) return 0;
    unsigned code;
    while (at > 0 && ((unsigned char)s[at] & 0xC0) == 0x80) at--;
    utf8_get(s + at, (i64)len - at, &code);
    return code == '_' || utf8_letter(code);
}

static int find(const char *s, size_t len, size_t from, pattern_span *best) {
    int found = 0;
    for (int i = 0; i < pattern_count; i++) {
        pattern_span at[PATTERN_GROUPS];
        for (size_t start = from; pattern_find(patterns[i], s, len, start, at); start = (size_t)at[0].from + 1) {
            if ((words && (word_letter(s, len, at[0].from - 1) || word_letter(s, len, at[0].to))) ||
                (whole_lines && (at[0].from != 0 || at[0].to != (i64)len))) {
                if (at[0].from >= (i64)len) break;
                continue;
            }
            if (!found || at[0].from < best->from || (at[0].from == best->from && at[0].to > best->to)) *best = at[0];
            found = 1;
            break;
        }
    }
    return found;
}

static void search(const char *name) {
    line_reader r;
    if (name && strcmp(name, "-") && file_stat(name, NULL, NULL) == 1) {
        if (!recursive) {
            eprintf("grep: %s: is a directory (-r searches it)\n", name);
            trouble = 1;
            return;
        }
        int count;
        char **inside = folder_names(name, &count);
        for (int i = 0; i < count; i++) {
            size_t n = strlen(inside[i]);
            if (n && inside[i][n - 1] == '/') inside[i][n - 1] = 0;
            char *path = path_join(name, inside[i]);
            search(path);
            free(path);
            free(inside[i]);
        }
        free(inside);
        return;
    }
    if (lines_open(&r, name) != 0) {
        eprintf("grep: %s: no such file\n", name);
        trouble = 1;
        return;
    }
    const char *shown = name && strcmp(name, "-") ? name : "(standard input)";
    char *line;
    size_t len;
    int count = 0, binary = 0;
    for (int number = 1; count < most && lines_next(&r, &line, &len); number++) {
        pattern_span at;
        if (len != strlen(line)) binary = 1;
        if (find(line, len, 0, &at) == invert) continue;
        count++;
        found_any = 1;
        if (quiet) break;
        if (names_only) {
            puts(shown);
            break;
        }
        if (count_only) continue;
        if (binary) {
            printf("%s: has no text, but it fits\n", shown);
            break;
        }
        for (size_t from = 0;;) {
            if (only_match && (invert || !find(line, len, from, &at))) break;
            if (!only_match || at.to > at.from) {
                if (show_names) printf("%s:", shown);
                if (numbers) printf("%d:", number);
                if (only_match) printf("%.*s\n", (int)(at.to - at.from), line + at.from);
                else puts(line);
            }
            if (!only_match) break;
            from = (size_t)(at.to > at.from ? at.to : at.to + 1);
            if (from >= len) break;
        }
    }
    if (count_only && !quiet && !names_only) {
        if (show_names) printf("%s:", shown);
        printf("%d\n", count);
    }
    lines_close(&r);
}

int main(int argc, char **argv) {
    const char *given[64];
    char **files = must(calloc((size_t)argc + 1, sizeof(char *)));
    int given_count = 0, file_count = 0, no_more = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || !argv[i][1] || no_more) {
            files[file_count++] = argv[i];
            continue;
        }
        if (!strcmp(argv[i], "--")) {
            no_more = 1;
            continue;
        }
        for (const char *f = argv[i] + 1; *f; f++) {
            if (*f == 'i' || *f == 'y') any_case = 1;
            else if (*f == 'v') invert = 1;
            else if (*f == 'n') numbers = 1;
            else if (*f == 'c') count_only = 1;
            else if (*f == 'l') names_only = 1;
            else if (*f == 'o') only_match = 1;
            else if (*f == 'w') words = 1;
            else if (*f == 'x') whole_lines = 1;
            else if (*f == 'q' || *f == 's') quiet |= *f == 'q';
            else if (*f == 'h') show_names = 0;
            else if (*f == 'H') show_names = 1;
            else if (*f == 'r' || *f == 'R') recursive = 1;
            else if (*f == 'F') plain = 1;
            else if (*f == 'E') extended = 1;
            else if (*f == 'G') extended = 0;
            else if (*f == 'e' || *f == 'm') {
                const char *word = f[1] ? f + 1 : i + 1 < argc ? argv[++i] : "";
                if (*f == 'm') most = atoi(word);
                else if (given_count < 64) given[given_count++] = word;
                break;
            } else {
                eprintf("grep: there is no option -%c\n", *f);
                return 2;
            }
        }
    }
    int first = 0;
    if (!given_count && file_count) given[given_count++] = files[first++];
    if (!given_count) {
        eprintf("usage: grep [-ivnclowxqhrFE] <pattern> [files]\n");
        return 2;
    }
    for (int i = 0; i < given_count; i++) add_pattern(given[i]);
    if (show_names < 0) show_names = file_count - first > 1 || recursive;
    if (first == file_count) search(recursive ? "." : NULL);
    for (int i = first; i < file_count; i++) search(files[i]);
    return trouble && !(quiet && found_any) ? 2 : !found_any;
}
