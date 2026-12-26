/* sed - change text as it passes: sed [-n] [-E] [-i] [-e SCRIPT] [-f FILE] [SCRIPT] [files]
     sed 's/cat/dog/g'       every cat becomes a dog      sed -n '3,5p'  lines 3 to 5
     sed '/^#/d'             without lines that begin with #    -i  change the files themselves
   Knows { } = a b c d D e(no) g G h H i l n N p P q Q r s t T w x y and #. */
#include "pattern.h"
#include "tools.h"

typedef struct {
    char *s;
    size_t n, room;
} Text;

typedef struct {
    int kind;                 /* 0 none, 'n' a line, '$' the last, '/' a pattern, '~' first~step, '+' so many more */
    i64 line, step;
    pattern *p;               /* NULL: the last one used */
} Address;

typedef struct {
    Address from, to;
    int not, in_range, name;
    i64 range_end;
    int target;               /* b t T { : where to go on */
    char *text;               /* a i c r w: label; the replacement of s */
    size_t text_len;
    pattern *p;
    int global, print, number, file;
    unsigned (*map)[2]; int mapped;       /* y */
} Command;

static Command *commands;
static int command_count;
static int quiet, extended, in_place;
static char *script;
static pattern *last_pattern;

static Text space, hold, later; /* later: what a and r add after the line */
static int out = 1;
static i64 line_number;
static int missing_newline;

static struct {
    char *name;
    int fd;
} written[20];
static int written_count;

static void fail(const char *why) {
    eprintf("sed: %s\n", why);
    exit(1);
}

static void add(Text *t, const char *s, size_t n) {
    if (t->n + n + 1 > t->room) t->s = must(realloc(t->s, t->room = 2 * (t->n + n) + 256));
    memcpy(t->s + t->n, s, n);
    t->s[t->n += n] = 0;
}

static void clear(Text *t) {
    t->n = 0;
    add(t, "", 0);
}

/* ---------------------------------------------------------------- output */

static char gathered[65536];
static size_t gathered_count;
static int gathered_for = 1;

static void push_out(void) {
    if (gathered_count) fd_write(gathered_for, gathered, gathered_count);
    gathered_count = 0;
}

static void emit(int fd, const char *s, size_t n) {
    if (fd != gathered_for) push_out(), gathered_for = fd;
    if (n > sizeof(gathered) - gathered_count) push_out();
    if (n > sizeof(gathered)) fd_write(fd, s, n);
    else memcpy(gathered + gathered_count, s, n), gathered_count += n;
}

static void emit_line(int fd, const char *s, size_t n) {
    if (missing_newline == 2 && fd == out) emit(fd, "\n", 1), missing_newline = 1;
    emit(fd, s, n);
    if (missing_newline && fd == out) missing_newline = 2; /* (as in the input: only if nothing follows) */
    else emit(fd, "\n", 1);
}

/* ---------------------------------------------------------------- reading the script */

static char *at;

static void skip_blanks(void) {
    while (*at == ' ' || *at == '\t') at++;
}

/* Up to the next `end`, which goes; \end is end itself. */
static char *read_until(char end, int is_pattern) {
    Text t = {0};
    add(&t, "", 0);
    int inside = 0;
    while (*at && (*at != end || inside)) {
        if (is_pattern && *at == '[' && !inside) {
            inside = 1;
            add(&t, at++, 1);
            if (*at == '^') add(&t, at++, 1);
            if (*at == ']') add(&t, at++, 1);
            continue;
        }
        if (inside && *at == '[' && at[1] == ':') {
            char *close = strstr(at + 2, ":]");
            if (close) {
                add(&t, at, (size_t)(close + 2 - at));
                at = close + 2;
                continue;
            }
        }
        if (inside && *at == ']') inside = 0;
        if (*at == '\\' && at[1] && !inside) {
            if (at[1] == end && end != '&') {
                at++;
                add(&t, at++, 1);
                continue;
            }
            add(&t, at, 2);
            at += 2;
            continue;
        }
        add(&t, at++, 1);
    }
    if (*at != end) fail(is_pattern ? "a pattern without its end" : "a command without its end");
    at++;
    return t.s;
}

static pattern *make_pattern(const char *text, int flags) {
    if (!*text) return NULL;
    const char *why;
    pattern *p = pattern_new(text, flags | (extended ? PATTERN_EXTENDED : 0), &why);
    if (!p) {
        eprintf("sed: %s: %s\n", text, why);
        exit(1);
    }
    return p;
}

static i64 read_number(void) {
    i64 n = 0;
    while (*at >= '0' && *at <= '9') n = n * 10 + (*at++ - '0');
    return n;
}

static Address read_address(void) {
    Address a = {0};
    skip_blanks();
    if (*at >= '0' && *at <= '9') {
        a.kind = 'n';
        a.line = read_number();
        if (*at == '~') {
            at++;
            a.kind = '~';
            a.step = read_number();
        }
    } else if (*at == '$') {
        at++;
        a.kind = '$';
    } else if (*at == '/' || *at == '\\') {
        if (*at == '\\') at++;
        char end = *at++;
        char *text = read_until(end, 1);
        int flags = 0;
        for (; *at == 'I' || *at == 'M'; at++) flags |= *at == 'I' ? PATTERN_ANY_CASE : 0;
        a.kind = '/';
        a.p = make_pattern(text, flags);
        free(text);
    }
    return a;
}

/* The text of a, i and c: after "a\" and a new line, or on the same one. */
static char *read_text(size_t *len) {
    Text t = {0};
    skip_blanks();
    if (*at == '\\') {
        at++;
        skip_blanks();
        if (*at == '\n') at++;
    }
    while (*at && *at != '\n') {
        if (*at == '\\' && at[1]) at++;
        add(&t, at++, 1);
    }
    add(&t, "\n", 1);
    *len = t.n;
    return t.s;
}

static char *read_word(const char *ends) {
    skip_blanks();
    size_t n = 0;
    while (at[n] && !strchr(ends, at[n])) n++;
    char *word = must(malloc(n + 1));
    memcpy(word, at, n);
    word[n] = 0;
    at += n;
    while (n && (word[n - 1] == ' ' || word[n - 1] == '\t')) word[--n] = 0;
    return word;
}

static int file_to_write(const char *name) {
    if (!strcmp(name, "/dev/stdout")) return 1;
    if (!strcmp(name, "/dev/stderr")) return 2;
    for (int i = 0; i < written_count; i++)
        if (!strcmp(written[i].name, name)) return written[i].fd;
    int fd = open(name, OPEN_WRITE);
    if (fd < 0 || written_count == 20) fail("cannot write the file of w");
    written[written_count].name = (char *)name;
    return written[written_count++].fd = fd;
}

static void read_script(void) {
    int open_at[64], open_count = 0, room = 0;
    at = script;
    if (at[0] == '#' && at[1] == 'n' && (at[2] == '\n' || !at[2])) quiet = 1;
    for (;;) {
        while (*at == ' ' || *at == '\t' || *at == '\n' || *at == ';') at++;
        if (!*at) break;
        if (*at == '#') {
            while (*at && *at != '\n') at++;
            continue;
        }
        if (command_count == room) commands = must(realloc(commands, (size_t)(room = 2 * room + 32) * sizeof(Command)));
        Command *c = &commands[command_count];
        memset(c, 0, sizeof(*c));
        c->from = read_address();
        skip_blanks();
        if (c->from.kind && *at == ',') {
            at++;
            skip_blanks();
            if (*at == '+') {
                at++;
                c->to.kind = '+';
                c->to.line = read_number();
            } else c->to = read_address();
            if (!c->to.kind) fail("after the , there should be an address");
        }
        for (skip_blanks(); *at == '!' || *at == ' '; at++) c->not |= *at == '!';
        c->name = *at ? *at++ : 0;
        switch (c->name) {
        case '{':
            if (open_count == 64) fail("too many {");
            open_at[open_count++] = command_count;
            break;
        case '}':
            if (!open_count) fail("a } without its {");
            commands[open_at[--open_count]].target = command_count;
            break;
        case 'a': case 'i': case 'c': c->text = read_text(&c->text_len); break;
        case ':': c->text = read_word("\n;"); break;
        case 'b': case 't': case 'T': c->text = read_word("\n;}"); break;
        case 'r': c->text = read_word("\n"); break;
        case 'w': c->file = file_to_write(read_word("\n")); break;
        case 'q': case 'Q':
            skip_blanks();
            c->number = (int)read_number();
            break;
        case 's': {
            char end = *at++;
            char *text = read_until(end, 1);
            c->text = read_until(end, 0);
            c->text_len = strlen(c->text);
            int flags = 0;
            for (;; at++) {
                if (*at == 'g') c->global = 1;
                else if (*at == 'p') c->print = 1;
                else if (*at == 'i' || *at == 'I') flags |= PATTERN_ANY_CASE;
                else if (*at == 'm' || *at == 'M') ;
                else if (*at >= '1' && *at <= '9') c->number = (int)read_number(), at--;
                else break;
            }
            if (*at == 'w') {
                at++;
                c->file = file_to_write(read_word("\n"));
            }
            c->p = make_pattern(text, flags);
            free(text);
            break;
        }
        case 'y': {
            char end = *at++;
            char *from = read_until(end, 0), *to = read_until(end, 0);
            c->map = must(malloc((strlen(from) + 1) * sizeof(*c->map)));
            while (*from && *to) {
                unsigned a, b;
                from += utf8_get(from, -1, &a);
                to += utf8_get(to, -1, &b);
                if (a == '\\' && *from) from += utf8_get(from, -1, &a), a = a == 'n' ? '\n' : a;
                if (b == '\\' && *to) to += utf8_get(to, -1, &b), b = b == 'n' ? '\n' : b;
                c->map[c->mapped][0] = a;
                c->map[c->mapped++][1] = b;
            }
            if (*from || *to) fail("y: the two sides are not of the same length");
            break;
        }
        case '=': case 'd': case 'D': case 'g': case 'G': case 'h': case 'H': case 'l': case 'n': case 'N': case 'p': case 'P': case 'x': break;
        case 0: fail("a command is missing"); break;
        default: eprintf("sed: there is no command %c\n", c->name); exit(1);
        }
        command_count++;
        skip_blanks();
        if (*at && !strchr("\n;}#", *at) && c->name != '{' && c->name != '}') {
            eprintf("sed: after %c there is something it does not know: %s\n", c->name, at);
            exit(1);
        }
    }
    if (open_count) fail("a { without its }");
    for (int i = 0; i < command_count; i++) {
        Command *c = &commands[i];
        if (c->name != 'b' && c->name != 't' && c->name != 'T') continue;
        c->target = command_count;
        if (!*c->text) continue;
        int k = 0;
        while (k < command_count && (commands[k].name != ':' || strcmp(commands[k].text, c->text))) k++;
        if (k == command_count) {
            eprintf("sed: there is no label %s\n", c->text);
            exit(1);
        }
        c->target = k;
    }
}

/* ---------------------------------------------------------------- input: always one line ahead, for $ */

static char **files;
static int file_count, file_at;
static line_reader input;
static int input_open, status;
static Text ahead;
static int have_ahead; /* what lines_next said */

static int next_from_files(void) {
    for (;;) {
        if (!input_open) {
            if (file_at >= (file_count ? file_count : 1)) return 0;
            const char *name = file_count ? files[file_at] : NULL;
            file_at++;
            if ((name && strcmp(name, "-") && file_stat(name, NULL, NULL) != 0) || lines_open(&input, name) != 0) {
                eprintf("sed: %s: no such file\n", name);
                status = 2;
                continue;
            }
            input_open = 1;
        }
        char *line;
        size_t len;
        int r = lines_next(&input, &line, &len);
        if (r) {
            clear(&ahead);
            add(&ahead, line, len);
            return r;
        }
        lines_close(&input);
        input_open = 0;
        if (in_place) return 0;
    }
}

static int read_line(int append) {
    if (!have_ahead) return 0;
    if (append) add(&space, "\n", 1);
    else clear(&space);
    add(&space, ahead.s, ahead.n);
    int whole = have_ahead == 1;
    line_number++;
    have_ahead = next_from_files();
    missing_newline = !whole && !have_ahead;
    return 1;
}

/* ---------------------------------------------------------------- running it */

static int find(pattern *p, const char *s, size_t len, size_t from, pattern_span *spans) {
    if (p) last_pattern = p;
    else p = last_pattern;
    if (!p) fail("an empty pattern, and there was none before");
    return pattern_find(p, s, len, from, spans);
}

static int fits(const Address *a) {
    switch (a->kind) {
    case 'n': return line_number == a->line;
    case '~': return a->step ? line_number >= a->line && (line_number - a->line) % a->step == 0 : line_number == a->line;
    case '$': return !have_ahead;
    case '/': return find(a->p, space.s, space.n, 0, NULL);
    default: return 1;
    }
}

static int selected(Command *c) {
    if (!c->to.kind) return fits(&c->from);
    if (!c->in_range) {
        if (!fits(&c->from)) return 0;
        if (c->to.kind == 'n' && c->to.line <= line_number) return 1;
        if (c->to.kind == '+' && !c->to.line) return 1;
        c->range_end = c->to.kind == '+' ? line_number + c->to.line : c->to.line;
        c->in_range = !(c->to.kind == '$' && !have_ahead);
        return 1;
    }
    if (c->to.kind == 'n' || c->to.kind == '+') {
        if (line_number >= c->range_end) c->in_range = 0;
        return line_number <= c->range_end;
    }
    if (fits(&c->to)) c->in_range = 0;
    return 1;
}

/* The replacement of s: & and \1, and \U \L \u \l \E for the case. */
/* Capitals or small letters from one place to the other. */
static void change_case(Text *t, size_t from, size_t to, int upper) {
    i64 n;
    char *changed = must(text_to_case(t->s + from, (i64)(to - from), upper, &n)), *rest = must(malloc(t->n - to + 1));
    size_t left = t->n - to;
    memcpy(rest, t->s + to, left);
    t->n = from;
    add(t, changed, (size_t)n);
    add(t, rest, left);
    free(changed);
    free(rest);
}

/* y */
static void exchange(const Command *c) {
    static Text made;
    clear(&made);
    for (size_t k = 0; k < space.n;) {
        unsigned code;
        int size = utf8_get(space.s + k, (i64)(space.n - k), &code), i = 0;
        char other[4];
        while (i < c->mapped && (c->map[i][0] != code || (code == 0xFFFD && size == 1))) i++;
        if (i < c->mapped) add(&made, other, (size_t)utf8_put(other, c->map[i][1]));
        else add(&made, space.s + k, (size_t)size);
        k += (size_t)size;
    }
    Text t = space;
    space = made;
    made = t;
}

static void add_replacement(Text *t, const Command *c, const char *s, const pattern_span *spans) {
    int how = 0, once = 0;
    for (size_t i = 0; i < c->text_len; i++) {
        char ch = c->text[i];
        const char *from = &ch;
        size_t n = 1;
        if (ch == '&') from = s + spans[0].from, n = (size_t)(spans[0].to - spans[0].from);
        else if (ch == '\\' && i + 1 < c->text_len) {
            ch = c->text[++i];
            if (ch >= '0' && ch <= '9') {
                pattern_span g = spans[ch - '0'];
                from = s + g.from;
                n = g.from < 0 ? 0 : (size_t)(g.to - g.from);
            } else if (strchr("ULE", ch)) {
                how = ch == 'E' ? 0 : ch;
                continue;
            } else if (ch == 'u' || ch == 'l') {
                once = ch;
                continue;
            } else if (ch == 'n') ch = '\n';
            else if (ch == 't') ch = '\t';
            else if (ch == 'r') ch = '\r';
        }
        size_t begin = t->n;
        add(t, from, n);
        if (how)
            change_case(t, begin, t->n, how == 'U');
        if (once && t->n > begin) {
            unsigned code;
            change_case(t, begin, begin + (size_t)utf8_get(t->s + begin, (i64)(t->n - begin), &code), once == 'u');
            once = 0;
        }
    }
}

static int substitute(Command *c) {
    static Text made;
    pattern_span spans[PATTERN_GROUPS];
    size_t from = 0, copied = 0;
    int count = 0, done = 0;
    i64 last_end = -1;
    clear(&made);
    while (from <= space.n && find(c->p, space.s, space.n, from, spans)) {
        size_t a = (size_t)spans[0].from, b = (size_t)spans[0].to;
        if (a == b && (i64)a == last_end) { /* nothing, right behind the last one: not again */
            from = a + 1;
            continue;
        }
        last_end = (i64)b;
        if (++count >= (c->number ? c->number : 1)) {
            add(&made, space.s + copied, a - copied);
            add_replacement(&made, c, space.s, spans);
            copied = b;
            done = 1;
            if (!c->global) break;
        }
        from = a == b ? b + 1 : b;
    }
    if (!done) return 0;
    add(&made, space.s + copied, space.n - copied);
    Text t = space;
    space = made;
    made = t;
    return 1;
}

static void list_line(void) {
    char line[80];
    int n = 0;
    for (size_t i = 0; i <= space.n; i++) {
        char one[8];
        unsigned char c = (unsigned char)space.s[i];
        if (i == space.n) strcpy(one, "$");
        else if (c == '\\') strcpy(one, "\\\\");
        else if (c == '\n') strcpy(one, "\\n");
        else if (c == '\t') strcpy(one, "\\t");
        else if (c < 32 || c > 126) snprintf(one, sizeof(one), "\\%03o", c);
        else one[0] = (char)c, one[1] = 0;
        if (n + (int)strlen(one) > 69 && i < space.n) {
            line[n++] = '\\';
            line[n++] = '\n';
            emit(out, line, (size_t)n);
            n = 0;
        }
        strcpy(line + n, one);
        n += (int)strlen(one);
    }
    line[n++] = '\n';
    emit(out, line, (size_t)n);
}

static void end_of_line(void) {
    if (!quiet) emit_line(out, space.s, space.n);
    if (later.n) {
        if (missing_newline == 2) emit(out, "\n", 1), missing_newline = 0;
        emit(out, later.s, later.n);
    }
    clear(&later);
}

/* Everything, up to the end of the input. The code to exit with, or -1. */
static int run(void) {
    int again = 0; /* D: once more, without reading */
    for (;;) {
        if (!again && !read_line(0)) return -1;
        again = 0;
        int changed = 0, i = 0, deleted = 0;
        while (i < command_count) {
            Command *c = &commands[i];
            if (c->name == '}' || c->name == ':') {
                i++;
                continue;
            }
            if ((c->from.kind ? selected(c) : 1) == c->not) {
                i = c->name == '{' ? c->target : i + 1;
                continue;
            }
            i++;
            char *newline;
            switch (c->name) {
            case '=': {
                char text[24];
                snprintf(text, sizeof(text), "%lld\n", line_number);
                emit(out, text, strlen(text));
                break;
            }
            case 'a': add(&later, c->text, c->text_len); break;
            case 'i': emit(out, c->text, c->text_len); break;
            case 'c':
                if (!c->to.kind || !c->in_range || c->not) emit(out, c->text, c->text_len);
                deleted = 1;
                break;
            case 'd': deleted = 1; break;
            case 'D':
                newline = memchr(space.s, '\n', space.n);
                deleted = 1;
                if (newline) {
                    size_t n = (size_t)(newline + 1 - space.s);
                    memmove(space.s, space.s + n, space.n - n + 1);
                    space.n -= n;
                    again = 1;
                }
                break;
            case 'g': clear(&space); add(&space, hold.s, hold.n); break;
            case 'G': add(&space, "\n", 1); add(&space, hold.s, hold.n); break;
            case 'h': clear(&hold); add(&hold, space.s, space.n); break;
            case 'H': add(&hold, "\n", 1); add(&hold, space.s, space.n); break;
            case 'x': {
                Text t = space;
                space = hold;
                hold = t;
                break;
            }
            case 'l': list_line(); break;
            case 'n':
                if (!have_ahead) {
                    end_of_line();
                    return -1;
                }
                end_of_line();
                read_line(0);
                break;
            case 'N':
                if (!have_ahead) {
                    end_of_line();
                    return -1;
                }
                if (later.n) emit(out, later.s, later.n), clear(&later);
                read_line(1);
                break;
            case 'p': emit_line(out, space.s, space.n); break;
            case 'P':
                newline = memchr(space.s, '\n', space.n);
                emit_line(out, space.s, newline ? (size_t)(newline - space.s) : space.n);
                break;
            case 'q': end_of_line(); return c->number;
            case 'Q': return c->number;
            case 'r': {
                size_t len;
                char *text = file_stat(c->text, NULL, NULL) == 0 ? read_all(c->text, &len) : NULL;
                if (text) add(&later, text, len);
                free(text);
                break;
            }
            case 's':
                if (!substitute(c)) break;
                changed = 1;
                if (c->print) emit_line(out, space.s, space.n);
                if (c->file) emit_line(c->file, space.s, space.n);
                break;
            case 'b': i = c->target; break;
            case 't': if (changed) changed = 0, i = c->target; break;
            case 'T': if (!changed) i = c->target; changed = 0; break;
            case 'w': emit_line(c->file, space.s, space.n); break;
            case 'y':
                exchange(c);
                break;
            }
            if (deleted) break;
        }
        if (!deleted) end_of_line();
        else if (later.n) emit(out, later.s, later.n), clear(&later);
        if (in_place != 2 && isatty(1) && isatty(0)) push_out();
    }
}

int main(int argc, char **argv) {
    Text all = {0};
    int have_script = 0, no_more = 0;
    files = must(calloc((size_t)argc + 1, sizeof(char *)));
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        if (a[0] != '-' || !a[1] || no_more) {
            files[file_count++] = a;
            continue;
        }
        if (!strcmp(a, "--")) {
            no_more = 1;
            continue;
        }
        for (a++; *a; a++) {
            if (*a == 'n') quiet = 1;
            else if (*a == 'E' || *a == 'r') extended = 1;
            else if (*a == 'i') in_place = 1;
            else if (*a == 's' || *a == 'u') ;
            else if (*a == 'e' || *a == 'f') {
                char *word = a[1] ? a + 1 : i + 1 < argc ? argv[++i] : NULL;
                if (!word) fail("after -e and -f there should be a script");
                if (*a == 'f') {
                    size_t len;
                    char *text = read_all(word, &len);
                    if (!text) fail("there is no such script");
                    word = text;
                }
                if (have_script) add(&all, "\n", 1);
                add(&all, word, strlen(word));
                have_script = 1;
                break;
            } else {
                eprintf("sed: there is no option -%c\n", *a);
                return 1;
            }
        }
    }
    if (!have_script) {
        if (!file_count) {
            eprintf("usage: sed [-n] [-E] [-i] [-e SCRIPT] [-f FILE] [SCRIPT] [files]\n");
            return 1;
        }
        add(&all, files[0], strlen(files[0]));
        file_count--;
        files++;
    }
    script = all.s;
    read_script();
    clear(&space), clear(&hold), clear(&later);
    int code = -1;
    if (!in_place) {
        have_ahead = next_from_files();
        code = run();
    } else {
        for (int i = 0; i < file_count && code < 0; i++) {
            if (file_stat(files[i], NULL, NULL) != 0) {
                eprintf("sed: %s: no such file\n", files[i]);
                status = 2;
                continue;
            }
            file_at = i;
            line_number = 0;
            have_ahead = next_from_files();
            push_out();
            out = open(files[i], OPEN_WRITE); /* (the old one stays until this is closed) */
            if (out < 0) fail(last_error());
            code = run();
            while (code >= 0 && have_ahead) { /* (q: the rest stays as it is) */
                emit(out, ahead.s, ahead.n);
                if (have_ahead == 1) emit(out, "\n", 1);
                have_ahead = next_from_files();
            }
            push_out();
            if (close(out) != 0) fail(last_error());
            missing_newline = 0;
            out = gathered_for = 1;
        }
    }
    push_out();
    for (int i = 0; i < written_count; i++) close(written[i].fd);
    return code > 0 ? code : status;
}
