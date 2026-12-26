/* What the shell does itself. (Included from sh.c.) */

/* ---------------------------------------------------------------- local variables */

typedef struct Local {
    struct Local *next;
    char *name, *value;
    int was, exported, depth;
} Local;
static Local *locals;
static int local_depth;

static void locals_begin(void) { local_depth++; }

static void locals_end(void) {
    while (locals && locals->depth == local_depth) {
        Local *l = locals;
        locals = l->next;
        Var *v = find_var(l->name);
        if (v) v->readonly = 0;
        if (l->was) {
            set_var(l->name, l->value);
            if (l->exported) export_var(l->name);
        } else unset_var(l->name);
        free(l->name);
        free(l->value);
        free(l);
    }
    local_depth--;
}

/* ---------------------------------------------------------------- programs in the background */

#define MAX_JOBS 32
static struct {
    int pid;
    char name[48];
} jobs[MAX_JOBS];
static int job_count;

static int is_running(int pid) {
    proc_info info;
    for (int i = 0; proc_list(i, &info) == 0; i++)
        if ((int)info.pid == pid && info.state != 4) return 1;
    return 0;
}

static void add_job(int pid, const char *name) {
    if (job_count == MAX_JOBS) memmove(jobs, jobs + 1, sizeof(jobs[0]) * --job_count);
    jobs[job_count].pid = pid;
    snprintf(jobs[job_count++].name, sizeof(jobs[0].name), "%s", name);
}

static void remove_job(int i) { memmove(jobs + i, jobs + i + 1, sizeof(jobs[0]) * (size_t)(--job_count - i)); }

/* ---------------------------------------------------------------- the built-ins */

static int usage(const char *text) {
    complain("usage: %s", text);
    return 2;
}

/* A number, or -1 after complaining. */
static int count_of(const char *what, const char *s) {
    for (const char *p = s; *p; p++)
        if (!digit(*p)) {
            complain("%s: %s is not a number", what, s);
            return -1;
        }
    return atoi(s);
}

static int do_nothing(char **argv, int argc) { return (void)argv, (void)argc, 0; }
static int do_false(char **argv, int argc) { return (void)argv, (void)argc, 1; }

static int do_cd(char **argv, int argc) {
    char before[256], now[256];
    const char *to = argc > 1 ? argv[1] : home();
    int show = 0;
    if (!strcmp(to, "-")) {
        to = get_var("OLDPWD");
        show = 1;
        if (!to) {
            complain("cd: there is no folder to go back to");
            return 1;
        }
    }
    getcwd(before, sizeof(before));
    if (chdir(to) != 0) {
        complain("%s: no such directory", to);
        return 1;
    }
    getcwd(now, sizeof(now));
    set_var("OLDPWD", before);
    set_var("PWD", now);
    if (show) say("%s\n", now);
    return 0;
}

static int do_pwd(char **argv, int argc) {
    char path[256];
    (void)argv, (void)argc;
    getcwd(path, sizeof(path));
    say("%s\n", path);
    return 0;
}

static int do_echo(char **argv, int argc) {
    int newline = 1, escapes = 0, i = 1, stop = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *s = argv[i] + 1;
        while (*s && strchr("neE", *s)) s++;
        if (*s) break;
        for (s = argv[i] + 1; *s; s++) {
            if (*s == 'n') newline = 0;
            else escapes = *s == 'e';
        }
    }
    Text t = {0};
    for (int first = i; i < argc && !stop; i++) {
        if (i > first) text_char(&t, ' ');
        for (const char *s = argv[i]; *s && !stop;) {
            if (escapes && *s == '\\') s += 1 + escape(s + 1, &t, &stop);
            else text_char(&t, *s++);
        }
    }
    if (newline && !stop) text_char(&t, '\n');
    if (t.n) put_out(1, t.s, t.n);
    text_free(&t);
    return 0;
}

static i64 printf_number(const char *s, int *bad) {
    if ((*s == '\'' || *s == '"') && s[1]) return (unsigned char)s[1];
    if (!*s) return 0;
    const char *p = s;
    int minus = *p == '-';
    if (*p == '-' || *p == '+') p++;
    int base = 10;
    if (*p == '0') base = p[1] == 'x' || p[1] == 'X' ? 16 : 8;
    if (base == 16) p += 2;
    u64 v = 0;
    int any = 0;
    for (; *p; p++, any = 1) {
        int c = tolower(*p), d = digit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * (u64)base + (u64)d;
    }
    if (*p || !any) {
        complain("printf: %s: not a number", s);
        *bad = 1;
    }
    return minus ? (i64)(0 - v) : (i64)v;
}

static int do_printf(char **argv, int argc) {
    if (argc < 2) return usage("printf FORMAT [WORDS]");
    const char *format = argv[1];
    int at = 2, bad = 0, stop = 0;
    Text t = {0};
    do {
        int used = at;
        for (const char *f = format; *f && !stop;) {
            if (*f == '\\') {
                f += 1 + escape(f + 1, &t, &stop);
                continue;
            }
            if (*f != '%') {
                text_char(&t, *f++);
                continue;
            }
            if (f[1] == '%') {
                text_char(&t, '%');
                f += 2;
                continue;
            }
            char spec[64] = "%";
            size_t n = 1;
            for (f++; *f && strchr("-+ #0123456789.*", *f); f++) {
                if (*f == '*') {
                    i64 v = at < argc ? printf_number(argv[at++], &bad) : 0;
                    if (n < 40) n += (size_t)snprintf(spec + n, sizeof(spec) - n, "%d", (int)v);
                } else if (n < 40) spec[n++] = *f;
            }
            char kind = *f ? *f++ : 0;
            const char *word = at < argc ? argv[at++] : NULL;
            char small[128], *text = small;
            if (kind == 's' || kind == 'b' || kind == 'q') {
                Text w = {0};
                if (kind == 'b') {
                    for (const char *s = word ? word : ""; *s && !stop;) {
                        if (*s == '\\') s += 1 + escape(s + 1, &w, &stop);
                        else text_char(&w, *s++);
                    }
                } else if (kind == 'q') text_quoted(&w, word ? word : "");
                else text_put(&w, word ? word : "");
                strcpy(spec + n, "s");
                int size = snprintf(small, sizeof(small), spec, w.s ? w.s : "");
                if (size >= (int)sizeof(small)) {
                    text = malloc((size_t)size + 1);
                    if (!text) out_of_memory();
                    snprintf(text, (size_t)size + 1, spec, w.s);
                }
                text_free(&w);
            } else if (kind == 'c') {
                strcpy(spec + n, "s");
                char one[2] = {word ? word[0] : 0, 0};
                snprintf(small, sizeof(small), spec, one);
            } else if (kind && strchr("diouxX", kind)) {
                spec[n] = spec[n + 1] = 'l';
                spec[n + 2] = kind;
                spec[n + 3] = 0;
                snprintf(small, sizeof(small), spec, word ? printf_number(word, &bad) : 0ll);
            } else if (kind && strchr("feEgG", kind)) {
                double v = 0, scale = 1;
                const char *s = word ? word : "0";
                int minus = *s == '-', power = 0;
                if (*s == '-' || *s == '+') s++;
                for (; digit(*s); s++) v = v * 10 + (*s - '0');
                if (*s == '.')
                    for (s++; digit(*s); s++) v += (*s - '0') * (scale /= 10);
                if (*s == 'e' || *s == 'E') {
                    power = atoi(s + 1 + (s[1] == '+'));
                    for (int i = 0; i < power; i++) v *= 10;
                    for (int i = 0; i > power; i--) v /= 10;
                    s = "";
                }
                if (*s) {
                    complain("printf: %s: not a number", word);
                    bad = 1;
                }
                spec[n] = kind;
                spec[n + 1] = 0;
                snprintf(small, sizeof(small), spec, minus ? -v : v);
            } else {
                complain("printf: %%%c: no such kind", kind ? kind : '?');
                text_free(&t);
                return 1;
            }
            text_put(&t, text);
            if (text != small) free(text);
        }
        if (at == used) break; /* (nothing in the format uses words) */
    } while (at < argc && !stop);
    if (t.n) put_out(1, t.s, t.n);
    text_free(&t);
    return bad;
}

/* --- test --- */

typedef struct {
    char **argv;
    int at, count, wrong;
} Test;

static int test_or(Test *t);

static int test_file(char kind, const char *name) {
    i64 size = 0;
    int what = *name ? file_stat(name, &size, NULL) : -1;
    file_info f = {0};
    int known = *name && file_look(name, &f, kind != 'h' && kind != 'L') == 0;
    switch (kind) {
    case 'f': return what == 0;
    case 'd': return what == 1;
    case 's': return what == 1 || (what == 0 && size > 0);
    case 'x': return what == 1 || (what == 0 && ((known && f.mode & 0111) || ends_with(name, ".exe") || ends_with(name, ".sh")));
    case 'h': case 'L': return known && f.kind == KIND_LINK;
    case 'p': case 'S': case 'b': return 0;
    case 'c': return !strcmp(name, "/dev/null");
    default: return what >= 0 || !strcmp(name, "/dev/null"); /* -e -r -w */
    }
}

static i64 test_number(Test *t, const char *s) {
    const char *p = s;
    while (*p == ' ') p++;
    int minus = *p == '-';
    if (*p == '-' || *p == '+') p++;
    i64 v = 0;
    if (!digit(*p)) t->wrong = 1;
    while (digit(*p)) v = v * 10 + (*p++ - '0');
    while (*p == ' ') p++;
    if (*p) t->wrong = 1;
    if (t->wrong == 1) {
        complain("test: %s: not a number", s);
        t->wrong = 2;
    }
    return minus ? -v : v;
}

/* a = b, a -lt b...: the answer, or -1 if `op` is nothing of the kind. */
static int test_two(Test *t, const char *a, const char *op, const char *b) {
    if (!strcmp(op, "=") || !strcmp(op, "==")) return !strcmp(a, b);
    if (!strcmp(op, "!=")) return strcmp(a, b) != 0;
    if (!strcmp(op, "<")) return strcmp(a, b) < 0;
    if (!strcmp(op, ">")) return strcmp(a, b) > 0;
    static const char *const OPS[] = {"-eq", "-ne", "-lt", "-le", "-gt", "-ge", NULL};
    for (int i = 0; OPS[i]; i++) {
        if (strcmp(op, OPS[i])) continue;
        i64 x = test_number(t, a), y = t->wrong ? 0 : test_number(t, b);
        int r[] = {x == y, x != y, x < y, x <= y, x > y, x >= y};
        return r[i];
    }
    if (!strcmp(op, "-nt") || !strcmp(op, "-ot")) {
        u64 x = 0, y = 0;
        int have_x = file_stat(a, NULL, &x) >= 0, have_y = file_stat(b, NULL, &y) >= 0;
        if (op[1] == 'o') return have_y && (!have_x || x < y);
        return have_x && (!have_y || x > y);
    }
    return -1;
}

static int test_one(Test *t) {
    int left = t->count - t->at;
    if (left <= 0) {
        t->wrong = 1;
        return 0;
    }
    char **w = t->argv + t->at;
    if (left >= 3) {
        int r = test_two(t, w[0], w[1], w[2]);
        if (r >= 0) {
            t->at += 3;
            return r;
        }
    }
    if (!strcmp(w[0], "!") && left > 1) {
        t->at++;
        return !test_one(t);
    }
    if (!strcmp(w[0], "(") && left > 2) {
        t->at++;
        int r = test_or(t);
        if (t->at < t->count && !strcmp(t->argv[t->at], ")")) t->at++;
        else t->wrong = 1;
        return r;
    }
    if (w[0][0] == '-' && w[0][1] && !w[0][2] && left > 1) {
        char c = w[0][1];
        if (strchr("nz", c)) {
            t->at += 2;
            return (c == 'n') == (w[1][0] != 0);
        }
        if (c == 't') {
            t->at += 2;
            return digit(w[1][0]) && !w[1][1] && fd_of[w[1][0] - '0'] >= 0 && isatty(fd_of[w[1][0] - '0']);
        }
        if (strchr("efdsrwxhLpSbc", c)) {
            t->at += 2;
            return test_file(c, w[1]);
        }
    }
    t->at++;
    return w[0][0] != 0;
}

static int test_and(Test *t) {
    int r = test_one(t);
    while (t->at < t->count && !strcmp(t->argv[t->at], "-a")) {
        t->at++;
        r &= test_one(t);
    }
    return r;
}

static int test_or(Test *t) {
    int r = test_and(t);
    while (t->at < t->count && !strcmp(t->argv[t->at], "-o")) {
        t->at++;
        r |= test_and(t);
    }
    return r;
}

static int do_test(char **argv, int argc) {
    if (!strcmp(argv[0], "[")) {
        if (strcmp(argv[argc - 1], "]")) {
            complain("[: there is no ]");
            return 2;
        }
        argc--;
    }
    if (argc == 1) return 1;
    if (argc == 2) return argv[1][0] == 0;
    Test t = {argv, 1, argc, 0};
    int r = test_or(&t);
    if (t.wrong || t.at < argc) {
        if (t.wrong != 2) complain("%s: this makes no sense: %s", argv[0], t.at < argc ? argv[t.at] : argv[argc - 1]);
        return 2;
    }
    return !r;
}

/* --- variables --- */

/* Every NAME, or NAME=value, among the arguments. */
static int each_name(char **argv, int argc, int from, void (*what)(const char *name)) {
    int status = 0;
    for (int i = from; i < argc; i++) {
        size_t n = name_length(argv[i]);
        if (!n || (argv[i][n] && argv[i][n] != '=')) {
            complain("%s: %s: not a name", argv[0], argv[i]);
            status = 1;
            continue;
        }
        char *name = take_text(&temp, argv[i], n);
        if (argv[i][n] == '=' && set_var(name, argv[i] + n + 1) != 0) status = 1;
        else what(name);
    }
    return status;
}

static void make_readonly(const char *name) { make_var(name)->readonly = 1; }

static void show_vars(const char *before, int which) {
    int count;
    Var **all = sorted_vars(&count);
    for (int i = 0; i < count; i++) {
        if ((which == 1 && !all[i]->exported) || (which == 2 && !all[i]->readonly)) continue;
        Text t = {0};
        text_put(&t, before);
        text_put(&t, all[i]->name);
        if (all[i]->value) {
            text_char(&t, '=');
            text_quoted(&t, all[i]->value);
        } else if (!which) {
            text_free(&t);
            continue;
        }
        text_char(&t, '\n');
        put_out(1, t.s, t.n);
        text_free(&t);
    }
    free(all);
}

static int do_export(char **argv, int argc) {
    int from = 1;
    if (argc > 1 && !strcmp(argv[1], "-n")) {
        for (int i = 2; i < argc; i++) {
            Var *v = find_var(argv[i]);
            if (v && v->exported) {
                v->exported = 0;
                unsetenv(argv[i]);
            }
        }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "-p")) from++;
    if (from == argc) return show_vars("export ", 1), 0;
    return each_name(argv, argc, from, export_var);
}

static int do_readonly(char **argv, int argc) {
    int from = argc > 1 && !strcmp(argv[1], "-p") ? 2 : 1;
    if (from == argc) return show_vars("readonly ", 2), 0;
    int status = 0;
    for (int i = from; i < argc; i++) { /* (one by one: each is set before it is closed) */
        char *one[] = {argv[0], argv[i], NULL};
        status |= each_name(one, 2, 1, make_readonly);
    }
    return status;
}

static int do_unset(char **argv, int argc) {
    int status = 0, function = 0, from = 1;
    if (argc > 1 && argv[1][0] == '-') function = argv[1][1] == 'f', from = 2;
    if (argc == from) return usage("unset NAME");
    for (int i = from; i < argc; i++) {
        if (function || (!find_var(argv[i]) && from == 1)) remove_function(argv[i]);
        else if (unset_var(argv[i]) != 0) status = 1;
    }
    return status;
}

static int do_local(char **argv, int argc) {
    if (!local_depth) {
        complain("local: only in a function");
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        size_t n = name_length(argv[i]);
        if (!n || (argv[i][n] && argv[i][n] != '=')) {
            complain("local: %s: not a name", argv[i]);
            status = 1;
            continue;
        }
        Local *l = calloc(1, sizeof(Local));
        if (!l) out_of_memory();
        l->name = malloc(n + 1);
        if (!l->name) out_of_memory();
        memcpy(l->name, argv[i], n);
        l->name[n] = 0;
        Var *v = find_var(l->name);
        l->was = v != NULL;
        l->exported = v && v->exported;
        l->value = v && v->value ? keep_text(v->value) : NULL;
        l->depth = local_depth;
        l->next = locals;
        locals = l;
        if (argv[i][n] == '=') status |= set_var(l->name, argv[i] + n + 1) != 0;
    }
    return status;
}

static int set_options(char **argv, int argc, int from, int *end) {
    int i = from;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) {
            *end = i + 1;
            return 1;
        }
        if ((a[0] != '-' && a[0] != '+') || !a[1]) break;
        for (const char *c = a + 1; *c; c++) {
            const char *name = NULL;
            if (*c == 'o') {
                name = i + 1 < argc ? argv[++i] : NULL;
                if (!name) {
                    for (int k = 0; OPTIONS[k].name; k++) say("%-10s %s\n", OPTIONS[k].name, *OPTIONS[k].on ? "on" : "off");
                    break;
                }
            }
            int k = 0;
            while (OPTIONS[k].name && (name ? strcmp(OPTIONS[k].name, name) : OPTIONS[k].letter != *c)) k++;
            if (!OPTIONS[k].name) {
                if (name && (!strcmp(name, "posix") || !strcmp(name, "monitor") || !strcmp(name, "vi") || !strcmp(name, "emacs"))) break;
                complain("set: no such option: %s", name ? name : a);
                return -1;
            }
            *OPTIONS[k].on = a[0] == '-';
            if (name) break;
        }
    }
    *end = i;
    return 0;
}

static int do_set(char **argv, int argc) {
    if (argc == 1) return show_vars("", 0), 0;
    /* `set NAME=value`: how RDX sets a variable for all programs. */
    size_t n = name_length(argv[1]);
    if (n && (argv[1][n] == '=' || (!argv[1][n] && argc > 2 && argv[2][0] == '='))) {
        Text t = {0};
        for (int i = 1; i < argc; i++) {
            if (i > 1) text_char(&t, ' ');
            text_put(&t, argv[i]);
        }
        char *value = strchr(t.s, '=') + 1;
        while (*value == ' ') value++;
        char *name = take_text(&temp, t.s, n);
        int status = set_var(name, value) != 0;
        if (!status) export_var(name);
        text_free(&t);
        return status;
    }
    int end = 1, r = set_options(argv, argc, 1, &end);
    if (r < 0) return 2;
    if (r || end < argc) set_params(argv + end, argc - end);
    return 0;
}

static int do_shift(char **argv, int argc) {
    int n = argc > 1 ? count_of("shift", argv[1]) : 1;
    if (n < 0) return 1;
    if (n > param_count) {
        complain("shift: there are only %d", param_count);
        return 1;
    }
    char **rest = take(&temp, (size_t)(param_count - n + 1) * sizeof(char *));
    for (int i = n; i < param_count; i++) rest[i - n] = params[i];
    set_params(rest, param_count - n);
    return 0;
}

static int read_line_from(int fd, Text *t) {
    if (isatty(fd) && fd == 0) {
        char line[1024];
        flush();
        int n = readline(line, sizeof(line));
        if (n < 0) return 0;
        text_add(t, line, (size_t)n);
        return 1;
    }
    for (;;) { /* (byte by byte: what comes after the line is for others) */
        char c;
        i64 n = read(fd, &c, 1);
        if (n == EINTR) {
            if (interrupted) return 0;
            continue;
        }
        if (n <= 0) return 0;
        if (c == '\n') return 1;
        if (c) text_char(t, c);
    }
}

static int do_read(char **argv, int argc) {
    int raw = 0, from = 1;
    for (; from < argc && argv[from][0] == '-' && argv[from][1]; from++) {
        if (!strcmp(argv[from], "--")) {
            from++;
            break;
        }
        for (const char *c = argv[from] + 1; *c; c++) {
            if (*c == 'r') raw = 1;
            else if (*c == 'p') {
                if (from + 1 < argc) put_out(2, argv[from + 1], strlen(argv[from + 1])), from++;
                break;
            } else return usage("read [-r] [-p TEXT] NAMES");
        }
    }
    if (fd_of[0] < 0) return 1;
    /* What was behind a \ is noted: it is not cut there. */
    Text t = {0}, plain = {0}, mark = {0};
    int whole;
    for (;;) {
        t.n = 0;
        whole = read_line_from(fd_of[0], &t);
        int more = 0;
        for (size_t i = 0; i < t.n; i++) {
            if (t.s[i] == '\\' && !raw) {
                if (++i == t.n) {
                    more = 1;
                    break;
                }
                text_char(&plain, t.s[i]);
                text_char(&mark, QUOTED);
            } else {
                text_char(&plain, t.s[i]);
                text_char(&mark, VALUE);
            }
        }
        if (!more || !whole) break;
    }
    const char *ifs = get_var("IFS");
    if (!ifs) ifs = " \t\n";
    size_t at = 0, n = plain.n;
    int status = whole ? 0 : 1;
#define IS_IFS(i) (mark.s[i] == VALUE && strchr(ifs, plain.s[i]))
#define IS_SPACE(i) (IS_IFS(i) && strchr(" \t\n", plain.s[i]))
    int names = argc - from;
    char *reply[] = {"REPLY"};
    char **list = names ? argv + from : reply;
    if (!names) names = 1;
    if (argc > from)
        while (at < n && IS_SPACE(at)) at++;
    for (int i = 0; i < names; i++) {
        size_t begin = at, end;
        if (i == names - 1) {
            end = n;
            if (argc > from) {
                while (end > begin && IS_SPACE(end - 1)) end--;
                /* One separator at the very end goes too, if it is the only one. */
                if (end > begin && IS_IFS(end - 1) && !IS_SPACE(end - 1)) {
                    size_t k = begin;
                    while (k < end - 1 && !IS_IFS(k)) k++;
                    if (k == end - 1) end--;
                }
            }
        } else {
            while (at < n && !IS_IFS(at)) at++;
            end = at;
            while (at < n && IS_SPACE(at)) at++;
            if (at < n && IS_IFS(at) && !IS_SPACE(at)) {
                at++;
                while (at < n && IS_SPACE(at)) at++;
            }
        }
        if (set_var(list[i], take_text(&temp, plain.s ? plain.s + begin : "", end - begin)) != 0) status = 1;
    }
    text_free(&t);
    text_free(&plain);
    text_free(&mark);
    return status;
}

static int do_getopts(char **argv, int argc) {
    static int inside; /* (how far in -abc) */
    if (argc < 3) return usage("getopts LETTERS NAME [WORDS]");
    char **words = argc > 3 ? argv + 3 : params;
    int count = argc > 3 ? argc - 3 : param_count;
    const char *letters = argv[1], *index = get_var("OPTIND");
    int at = index ? atoi(index) : 1, quiet = *letters == ':';
    if (at < 1) at = 1;
    if (at == 1 && inside && (at > count || !words[0][inside])) inside = 0;
    char found[2] = "?";
    int status = 0;
    unset_var("OPTARG");
    if (!inside && (at > count || words[at - 1][0] != '-' || !words[at - 1][1])) status = 1;
    else if (!inside && !strcmp(words[at - 1], "--")) at++, status = 1;
    else {
        if (!inside) inside = 1;
        const char *word = words[at - 1];
        char c = word[inside++];
        const char *known = c != ':' ? strchr(letters + quiet, c) : NULL;
        char text[2] = {c, 0};
        if (!known) {
            if (quiet) set_var("OPTARG", text);
            else complain("%s: no such option: -%c", shell_name, c);
        } else {
            found[0] = c;
            if (known[1] == ':') {
                if (word[inside]) set_var("OPTARG", word + inside);
                else if (at < count) set_var("OPTARG", words[at++]);
                else {
                    found[0] = quiet ? ':' : '?';
                    if (quiet) set_var("OPTARG", text);
                    else complain("%s: -%c needs a word after it", shell_name, c);
                }
                inside = 0;
                at++;
            }
        }
        if (inside && !word[inside]) inside = 0, at++;
    }
    if (status) inside = 0;
    set_var("OPTIND", number_text(at));
    set_var(argv[2], found);
    return status;
}

/* --- where it goes on --- */

static int do_break(char **argv, int argc) {
    int n = argc > 1 ? count_of(argv[0], argv[1]) : 1;
    if (n < 1) return 1;
    if (!loops) return 0;
    leaving = argv[0][0] == 'b' ? BREAKING : CONTINUING;
    leave_count = n < loops ? n : loops;
    return 0;
}

static int do_return(char **argv, int argc) {
    int status = argc > 1 ? atoi(argv[1]) & 255 : last_status;
    if (!depth) return status;
    leaving = RETURNING;
    return status;
}

static int do_exit(char **argv, int argc) {
    leave_shell(argc > 1 ? atoi(argv[1]) : last_status);
    return 0;
}

static int do_eval(char **argv, int argc) {
    Text t = {0};
    for (int i = 1; i < argc; i++) {
        if (i > 1) text_char(&t, ' ');
        text_put(&t, argv[i]);
    }
    int status = t.n ? run_text(t.s, 0) : 0;
    text_free(&t);
    return status;
}

static int do_source(char **argv, int argc) {
    if (argc < 2) return usage("source FILE [WORDS]");
    char **old = params;
    int old_count = param_count;
    if (argc > 2) {
        params = NULL;
        param_count = 0;
        set_params(argv + 2, argc - 2);
    }
    int status = run_file(argv[1]);
    if (argc > 2) {
        set_params(NULL, 0);
        free(params);
        params = old;
        param_count = old_count;
    }
    if (status == -1) {
        complain("%s: no such file", argv[1]);
        return 1;
    }
    return status;
}

static int run_program(char **argv) {
    int pid = start(argv, fd_of[0], fd_of[1], fd_of[2]);
    return pid < 0 ? last_status : wait_in_front(&pid, 1, argv[0]);
}

static int do_exec(char **argv, int argc) {
    if (argc == 1) return 0; /* (exec > file: see below) */
    int status = run_program(argv + 1);
    leave_shell(status);
    return status;
}

static int do_wait(char **argv, int argc) {
    int status = 0;
    if (argc == 1) {
        while (job_count && !interrupted) {
            wait_for(jobs[0].pid);
            remove_job(0);
        }
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        int pid = argv[i][0] == '%' ? (atoi(argv[i] + 1) >= 1 && atoi(argv[i] + 1) <= job_count ? jobs[atoi(argv[i] + 1) - 1].pid : 0) : atoi(argv[i]);
        status = pid > 0 ? wait_for(pid) : 127;
        if (status == -1) status = 143;
        for (int k = 0; k < job_count; k++)
            if (jobs[k].pid == pid) remove_job(k--);
    }
    return status;
}

static int do_jobs(char **argv, int argc) {
    (void)argv, (void)argc;
    for (int i = 0; i < job_count; i++) {
        int runs = is_running(jobs[i].pid);
        say("[%d] %-8s %5d  %s\n", i + 1, runs ? "running" : "done", jobs[i].pid, jobs[i].name);
        if (!runs) remove_job(i--);
    }
    return 0;
}

static const struct {
    int number;
    const char *name;
} SIGNALS[] = {{0, "EXIT"}, {1, "HUP"}, {2, "INT"}, {9, "KILL"}, {15, "TERM"}, {-1, NULL}};

static void on_signal(int number) {
    if (number == SIGINT && !traps[number]) interrupted = 1;
    else signalled[number & 31] = 1;
}

static int do_trap(char **argv, int argc) {
    if (argc == 1) {
        for (int i = 0; SIGNALS[i].name; i++) {
            if (!traps[SIGNALS[i].number]) continue;
            Text t = {0};
            text_quoted(&t, traps[SIGNALS[i].number]);
            say("trap -- %s %s\n", t.s, SIGNALS[i].name);
            text_free(&t);
        }
        return 0;
    }
    int from = !strcmp(argv[1], "--") ? 2 : 1, status = 0;
    const char *text = argv[from];
    int only = argc - from == 1; /* `trap INT` puts it back too */
    for (int i = from + !only; i < argc; i++) {
        const char *name = argv[i];
        int number = -1;
        if (digit(name[0])) number = atoi(name);
        else {
            if (starts_with(name, "SIG")) name += 3;
            for (int k = 0; SIGNALS[k].name; k++)
                if (!strcmp(SIGNALS[k].name, name)) number = SIGNALS[k].number;
        }
        if (number < 0 || number > 31) {
            complain("trap: %s: no such signal", argv[i]);
            status = 1;
            continue;
        }
        free(traps[number]);
        traps[number] = only || !strcmp(text, "-") ? NULL : keep_text(text);
        if (number && number != SIGINT) signal(number, !traps[number] ? SIG_DFL : *traps[number] ? on_signal : SIG_IGN);
        if (number == SIGINT) signal(number, traps[number] && !*traps[number] ? SIG_IGN : on_signal);
    }
    return status;
}

/* --- names --- */

static int do_alias(char **argv, int argc) {
    int status = 0;
    if (argc == 1)
        for (Alias *a = aliases; a; a = a->next) {
            Text t = {0};
            text_quoted(&t, a->text);
            say("alias %s=%s\n", a->name, t.s);
            text_free(&t);
        }
    for (int i = 1; i < argc; i++) {
        char *equals = strchr(argv[i], '=');
        size_t n = equals ? (size_t)(equals - argv[i]) : strlen(argv[i]);
        char *name = take_text(&temp, argv[i], n);
        Alias *a = aliases;
        while (a && strcmp(a->name, name)) a = a->next;
        if (!equals || equals == argv[i]) {
            if (a) {
                Text t = {0};
                text_quoted(&t, a->text);
                say("alias %s=%s\n", a->name, t.s);
                text_free(&t);
            } else {
                complain("alias: %s: there is none", name);
                status = 1;
            }
            continue;
        }
        if (!a) {
            a = calloc(1, sizeof(Alias));
            if (!a) out_of_memory();
            a->name = keep_text(name);
            Alias **at = &aliases;
            while (*at && strcmp((*at)->name, name) < 0) at = &(*at)->next;
            a->next = *at;
            *at = a;
        } /* (the old text stays: the line that is being read may be in it) */
        a->text = keep_text(equals + 1);
    }
    return status;
}

static int do_unalias(char **argv, int argc) {
    int status = 0;
    if (argc < 2) return usage("unalias NAMES   (-a: all)");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-a")) {
            aliases = NULL;
            continue;
        }
        Alias **at = &aliases;
        while (*at && strcmp((*at)->name, argv[i])) at = &(*at)->next;
        if (*at) *at = (*at)->next;
        else {
            complain("unalias: %s: there is none", argv[i]);
            status = 1;
        }
    }
    return status;
}

/* Where PATH has this program, or NULL. */
static char *find_program(const char *name) {
    char *path = take(&temp, 600);
    const char *ending = ends_with(name, ".exe") ? "" : ".exe";
    if (strchr(name, '/')) {
        snprintf(path, 600, "%s%s", name, ending);
        return file_stat(path, NULL, NULL) == 0 ? path : NULL;
    }
    const char *dirs = get_var("PATH");
    for (const char *d = dirs ? dirs : "/"; *d;) {
        size_t n = 0;
        while (d[n] && d[n] != ':') n++;
        if (n && n < 300) {
            snprintf(path, 600, "%.*s%s%s%s", (int)n, d, d[n - 1] == '/' ? "" : "/", name, ending);
            if (file_stat(path, NULL, NULL) == 0) return path;
        }
        d += n + (d[n] == ':');
    }
    return find_script(name);
}

/* What would run: for `type` (in words) and `command -v` (short). */
static int tell_what(const char *name, int words) {
    Alias *a = aliases;
    while (a && strcmp(a->name, name)) a = a->next;
    static const char *const KEYWORDS[] = {"if", "then", "else", "elif", "fi", "for", "in", "while", "until", "do", "done", "case", "esac", "{", "}", "!", "function", NULL};
    char *path;
    if (a) say(words ? "%s is an alias for %s\n" : "alias %s='%s'\n", name, a->text);
    else if (is_reserved(name, KEYWORDS)) say(words ? "%s is a word of the shell\n" : "%s\n", name);
    else if (find_function(name)) say(words ? "%s is a function\n" : "%s\n", name);
    else if (find_builtin(name)) say(words ? "%s is part of the shell\n" : "%s\n", name);
    else if ((path = find_program(name)) != NULL) {
        if (words) say("%s is %s\n", name, path);
        else say("%s\n", path);
    } else {
        if (words) complain("%s: not found", name);
        return 1;
    }
    return 0;
}

static int do_type(char **argv, int argc) {
    int status = 0;
    for (int i = 1; i < argc; i++) status |= tell_what(argv[i], 1);
    return status;
}

static int do_command(char **argv, int argc) {
    if (argc == 1) return 0;
    if (!strcmp(argv[1], "-v") || !strcmp(argv[1], "-V")) {
        int status = argc == 2;
        for (int i = 2; i < argc; i++) status |= tell_what(argv[i], argv[1][1] == 'V');
        return status;
    }
    Builtin b = find_builtin(argv[1]);
    return b ? b(argv + 1, argc - 1) : run_program(argv + 1);
}

static int do_umask(char **argv, int argc) {
    (void)argv;
    if (argc == 1) say("0022\n");
    return 0;
}

static int do_let(char **argv, int argc) {
    i64 v = 0;
    for (int i = 1; i < argc; i++) v = sum(argv[i]);
    if (expand_failed) {
        expand_failed = 0;
        return 1;
    }
    return v == 0;
}

/* (from state_text: who this shell stands in for) */
static int do_state(char **argv, int argc) {
    if (argc < 4) return 0;
    shell_pid = atoi(argv[1]);
    last_background = atoi(argv[2]);
    return atoi(argv[3]);
}

static int do_help(char **argv, int argc);

static const struct {
    const char *name;
    Builtin run;
    int quiet;   /* only prints: $(...) needs no other shell for it */
} BUILTINS[] = {
    {":", do_nothing, 1}, {".", do_source, 0}, {"[", do_test, 1}, {"alias", do_alias, 0}, {"break", do_break, 0}, {"cd", do_cd, 0}, {"command", do_command, 0},
    {"continue", do_break, 0}, {"echo", do_echo, 1}, {"eval", do_eval, 0}, {"exec", do_exec, 0}, {"exit", do_exit, 0}, {"export", do_export, 0}, {"false", do_false, 1},
    {"getopts", do_getopts, 0}, {"help", do_help, 0}, {"jobs", do_jobs, 1}, {"let", do_let, 0}, {"local", do_local, 0}, {"printf", do_printf, 1}, {"pwd", do_pwd, 1},
    {"read", do_read, 0}, {"readonly", do_readonly, 0}, {"return", do_return, 0}, {"run", do_command, 0}, {"set", do_set, 0}, {"shift", do_shift, 0},
    {"source", do_source, 0}, {"test", do_test, 1}, {"trap", do_trap, 0}, {"true", do_nothing, 1}, {"type", do_type, 1}, {"umask", do_umask, 1}, {"unalias", do_unalias, 0},
    {"unset", do_unset, 0}, {"wait", do_wait, 0}, {"__state", do_state, 0}, {NULL, NULL, 0},
};

static Builtin find_builtin(const char *name) {
    for (int i = 0; BUILTINS[i].name; i++)
        if (!strcmp(BUILTINS[i].name, name)) return BUILTINS[i].run;
    return NULL;
}

static int is_quiet_builtin(const char *name) {
    for (int i = 0; BUILTINS[i].name; i++)
        if (!strcmp(BUILTINS[i].name, name)) return BUILTINS[i].quiet;
    return 0;
}
