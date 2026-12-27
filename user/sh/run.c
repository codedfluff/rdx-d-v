/* Running commands. (Included from sh.c.) */

/* The shell's own descriptors 0-9: which of the kernel's each one is. A
   program is given the first three. */
static int fd_of[10] = {0, 1, 2, -1, -1, -1, -1, -1, -1, -1};
#define CAPTURE (-100)      /* what the built-ins write goes into `captured` */
static Text captured;

static int interactive;     /* commands are typed at this shell */
static int in_background;   /* started with &: Ctrl+C is not for it */
static volatile int interrupted; /* Ctrl+C: everything that runs stops */
static int depth;           /* of functions and scripts */

enum { GOING, BREAKING, CONTINUING, RETURNING };
static int leaving, leave_count; /* break, continue and return on their way out */
static int loops;           /* around the command that runs now */
static int tested;          /* in the condition of an if, && ...: set -e does not count */

static char *traps[33];     /* what to run at a signal; 0: when the shell ends */
static volatile int signalled[33];

static const Node *front_node; /* the command that is being run: its text names the job */

static int run(Node *n);
static int run_text(const char *source, int typed);
static int run_file(const char *path);
static void leave_shell(int status);

/* ---------------------------------------------------------------- output */

static void put_out(int fd, const char *s, size_t n) {
    int to = fd_of[fd];
    if (to == CAPTURE) {
        text_add(&captured, s, n);
        return;
    }
    if (to < 0 || !n) return;
    flush();
    if (fd_write(to, s, n) < 0 && !last_status) last_status = 1;
}

static void say(const char *fmt, ...) {
    char small[1024], *s = small;
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    int n = vsnprintf(small, sizeof(small), fmt, ap);
    if (n >= (int)sizeof(small)) {
        s = malloc((size_t)n + 1);
        if (!s) out_of_memory();
        vsnprintf(s, (size_t)n + 1, fmt, again);
    }
    va_end(ap);
    va_end(again);
    put_out(1, s, (size_t)n);
    if (s != small) free(s);
}

/* Something is wrong: said on standard error, in red where there are colours. */
static void complain(const char *fmt, ...) {
    char text[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text) - 1, fmt, ap);
    va_end(ap);
    last_status = 1;
    if (interactive && fd_of[2] == 2 && isatty(2)) {
        screen_color(RED);
        printf("%s\n", text);
        screen_color(COLOR_DEFAULT);
        flush();
        return;
    }
    strcat(text, "\n");
    put_out(2, text, strlen(text));
}

/* ---------------------------------------------------------------- redirection */

typedef struct Undo {
    int fd, was, opened;
    struct Undo *next;
} Undo;

/* Do what > and < ask for. What was there before is noted in *undo. Returns
   0, or -1 after complaining. */
static int redirect(Redirect *r, Undo **undo) {
    for (; r; r = r->next) {
        int to = -1, opened = 1;
        char *word = r->kind == HERE || r->kind == HERE_WHOLE ? expand_one(r->word, 0) : NULL;
        if (!word) {
            char *raws[] = {r->word};
            Words w = expand_words(raws, 1);
            if (!expand_failed && w.count != 1) {
                complain("%s: is not one file", r->word);
                return -1;
            }
            word = expand_failed ? NULL : w.words[0];
        }
        if (expand_failed) return -1;
        if (r->kind == SAME) {
            opened = 0;
            if (!strcmp(word, "-")) to = -1;
            else if (digit(word[0]) && !word[1] && fd_of[word[0] - '0'] != -1) to = fd_of[word[0] - '0'];
            else {
                complain("%s: no such descriptor", word);
                return -1;
            }
        } else if (r->kind == HERE || r->kind == HERE_WHOLE) {
            /* Through a file: a pipe holds only so much. */
            char name[64], *home = getenv("HOME");
            static int number;
            snprintf(name, sizeof(name), "%.40s/.sh-%d-%d", home && strcmp(home, "/") ? home : "", getpid(), number++);
            int out = open(name, OPEN_WRITE);
            if (out >= 0) {
                fd_write(out, word, strlen(word));
                if (r->kind == HERE) fd_write(out, "\n", 1);
                close(out);
                to = open(name, OPEN_READ);
                file_delete(name);
            }
            if (to < 0) {
                complain("cannot keep the text after <<: %s", last_error());
                return -1;
            }
        } else {
            if (r->kind == TO && option.noclobber && file_stat(word, NULL, NULL) == 0) {
                complain("%s: is there already (set -C)", word);
                return -1;
            }
            to = open(word, r->kind == TO ? OPEN_WRITE : r->kind == ONTO ? OPEN_APPEND : r->kind == BOTH ? OPEN_CHANGE : OPEN_READ);
            if (to < 0) {
                if (r->kind == FROM) complain("%s: no such file", word);
                else complain("%s: %s", word, last_error());
                return -1;
            }
        }
        Undo *u = take(&temp, sizeof(Undo));
        *u = (Undo){r->fd, fd_of[r->fd], opened, *undo};
        *undo = u;
        fd_of[r->fd] = to;
    }
    return 0;
}

static void put_back(Undo *u) {
    for (; u; u = u->next) {
        if (u->opened && fd_of[u->fd] >= 0) close(fd_of[u->fd]);
        fd_of[u->fd] = u->was;
    }
}

/* ---------------------------------------------------------------- programs */

/* Ctrl+C goes to this shell (and with it to what it runs next). */
static void to_foreground(const int *pids, int count) {
    if (in_background) return;
    int me = getpid();
    if (count) set_foreground(pids, count);
    else set_foreground(&me, 1);
}

static int null_fd(void) {
    static int fd = -1;
    if (fd < 0) fd = open("/dev/null", OPEN_CHANGE);
    return fd;
}

/* The program's name as it is shown: ls.exe */
static void label_of(const char *name, char *label, size_t size) {
    snprintf(label, size, "%s%s", name, ends_with(name, ".exe") ? "" : ".exe");
}

/* Is there a file of commands with this name? Its path, or NULL. */
static char *find_script(const char *name) {
    char *path = take(&temp, 600);
    if (strchr(name, '/')) {
        if (ends_with(name, ".exe") || file_stat(name, NULL, NULL) != 0) return NULL;
        return strcpy(path, name);
    }
    const char *dirs = get_var("PATH");
    for (const char *d = dirs ? dirs : "/"; *d;) {
        size_t n = 0;
        while (d[n] && d[n] != ':') n++;
        if (n && n < 300) {
            snprintf(path, 600, "%.*s%s%s.sh", (int)n, d, d[n - 1] == '/' ? "" : "/", name);
            if (file_stat(path, NULL, NULL) == 0) return path;
            path[strlen(path) - 3] = 0;
            if (!ends_with(path, ".exe") && file_stat(path, NULL, NULL) == 0) {
                char first[3] = "";
                file_read(path, first, 2);
                if (!strcmp(first, "#!")) return path;
            }
        }
        d += n + (d[n] == ':');
    }
    return NULL;
}

/* Start a program with these arguments; its process ID, or -1 after
   complaining (last_status then says 126 or 127). */
static int start(char **argv, int in, int out, int errors) {
    if (in < 0) in = null_fd();
    if (out < 0) out = null_fd();
    if (errors < 0) errors = null_fd();
    flush();
    int pid = spawn_args(argv, in, out, errors);
    if (pid > 0) return pid;
    const char *why = last_error();
    char *script = pid == SPAWN_NO_PROGRAM ? find_script(argv[0]) : NULL;
    if (script) {
        int n = 0;
        while (argv[n]) n++;
        char **more = take(&temp, (size_t)(n + 2) * sizeof(char *));
        more[0] = "sh";
        more[1] = script;
        for (int i = 1; i < n; i++) more[i + 1] = argv[i];
        pid = spawn_args(more, in, out, errors);
        if (pid > 0) return pid;
        why = last_error();
    }
    char label[80];
    label_of(argv[0], label, sizeof(label));
    if (pid == SPAWN_NO_PROGRAM) complain("unknown command or program: %s", argv[0]);
    else complain("cannot run %s: %s", label, why);
    last_status = pid == SPAWN_NO_PROGRAM ? 127 : 126;
    return -1;
}

/* Its exit code. stops: WAIT_STOPPED if it does not run for now. */
static int wait_for(int pid, int stops) {
    int status;
    while ((status = stops ? wait_or_stop(pid) : wait(pid)) == EINTR) {}
    return status;
}

static void resume_job(struct Job *j);

/* What a program's end says to the person who started it. */
static void tell_end(const char *name, int status) {
    if (!interactive || depth || status == 0) return;
    char label[80];
    label_of(name, label, sizeof(label));
    screen_color(DIM);
    if (status == -1) printf("[%s was terminated]\n", label);
    else if (status == CRASHED) printf("[%s crashed: there is a report in /crashes]\n", label);
    else printf("[%s exited with code %d]\n", label, status);
    screen_color(COLOR_DEFAULT);
}

/* Wait for programs that have the terminal; the last one's exit code.
   again: this job had it before, and goes on now. */
static int wait_with(const int *pids, int count, const char *name, struct Job *again) {
    int titled = interactive && !depth && getenv("TERM_WINDOW") != NULL;
    if (titled) { /* what is running, in the window's title bar */
        char label[80];
        label_of(name, label, sizeof(label));
        printf("\x1b]0;%s\x07", label);
        flush();
    }
    int status = 0, worst = 0, at = 0;
    if (again) resume_job(again);
    else to_foreground(pids, count);
    for (; at < count; at++) {
        status = wait_for(pids[at], interactive);
        if (status == WAIT_STOPPED) break;
        if (status) worst = status;
    }
    if (status == WAIT_STOPPED) status = stopped_in_front(pids + at, count - at, again);
    else if (option.pipefail && !status) status = worst;
    to_foreground(NULL, 0);
    if (titled) {
        printf("\x1b]0;\x07");
        flush();
    }
    if (interactive) { /* undo what a full-screen program left behind */
        screen_mirror(1);
        screen_color(COLOR_DEFAULT);
        flush();
    }
    if (at == count) tell_end(name, status);
    if (status == -1) {
        interrupted = 1; /* (stopped with Ctrl+C: the rest too) */
        status = 130;
    }
    return status;
}

static int wait_in_front(const int *pids, int count, const char *name) { return wait_with(pids, count, name, NULL); }

/* Another shell that goes on like this one and runs `n`: RDX has no fork. */
static int start_shell(const Node *n, int in, int out, int errors, int behind) {
    Text t = {0};
    state_text(&t);
    unparse(&t, n);
    text_char(&t, '\n');
    char *argv[] = {"sh", behind ? "--behind" : "--like", (char *)shell_name, t.s, NULL};
    int pid = start(argv, in, out, errors);
    text_free(&t);
    return pid;
}

/* ---------------------------------------------------------------- commands */

typedef int (*Builtin)(char **argv, int argc);
static Builtin find_builtin(const char *name);
static int is_quiet_builtin(const char *name);

static void trace(char **words, int count) {
    if (!option.xtrace) return;
    Text t = {0};
    text_char(&t, '+');
    for (int i = 0; i < count; i++) {
        text_char(&t, ' ');
        text_quoted(&t, words[i]);
    }
    text_char(&t, '\n');
    put_out(2, t.s, t.n);
    text_free(&t);
}

/* NAME=word or NAME+=word */
static int assign(const char *raw) {
    size_t n = name_length(raw);
    char *name = take_text(&temp, raw, n);
    int more = raw[n] == '+';
    char *value = expand_one(raw + n + 1 + more, 1);
    if (expand_failed) return -1;
    if (more) {
        const char *old = get_var(name);
        char *both = take(&temp, strlen(old ? old : "") + strlen(value) + 1);
        strcpy(both, old ? old : "");
        value = strcat(both, value);
    }
    if (option.xtrace) {
        char *t = take(&temp, n + strlen(value) + 2);
        snprintf(t, n + strlen(value) + 2, "%s=%s", name, value);
        trace(&t, 1);
    }
    return set_var(name, value);
}

static int call_function(Function *f, char **argv, int argc) {
    if (depth > 200) {
        complain("%s: calls itself too often", f->name);
        return 1;
    }
    char **old = params;
    int old_count = param_count, old_loops = loops;
    params = NULL;
    param_count = loops = 0;
    set_params(argv + 1, argc - 1);
    locals_begin();
    depth++;
    int status = run(f->body);
    depth--;
    locals_end();
    if (leaving == RETURNING) leaving = GOING;
    set_params(NULL, 0);
    free(params);
    params = old;
    param_count = old_count;
    loops = old_loops;
    return status;
}

static int failed_expansion(void) {
    int fatal = expand_failed == 2;
    expand_failed = 0;
    last_status = 1;
    if (fatal && !interactive) leave_shell(1); /* (${x?}, set -u) */
    return 1;
}

static int run_simple(Node *n) {
    last_substitution = -1;
    Words w = expand_words(n->words, n->count);
    if (expand_failed) return failed_expansion();
    Undo *undo = NULL;
    int status;
    char **argv = w.words;
    if (!w.count) { /* only x=... or > file */
        status = 0;
        if (redirect(n->redirects, &undo) != 0) status = expand_failed ? failed_expansion() : 1;
        for (int i = 0; i < n->assign_count && !status; i++)
            if (assign(n->assigns[i]) != 0) {
                status = expand_failed ? failed_expansion() : 1;
                if (!interactive) leave_shell(status); /* (a readonly one: a script does not go on) */
            }
        put_back(undo);
        return status ? status : last_substitution > 0 ? last_substitution : 0;
    }
    Function *f = find_function(argv[0]);
    Builtin b = f ? NULL : find_builtin(argv[0]);

    /* x=1 command: the variable is only for the command. */
    struct {
        char *value;
        int was, exported;
    } *saved = NULL;
    if (n->assign_count) {
        saved = take(&temp, (size_t)n->assign_count * sizeof(*saved));
        for (int i = 0; i < n->assign_count; i++) {
            char *name = take_text(&temp, n->assigns[i], name_length(n->assigns[i]));
            Var *v = find_var(name);
            saved[i].was = v != NULL;
            saved[i].exported = v && v->exported;
            saved[i].value = v && v->value ? take_text(&temp, v->value, strlen(v->value)) : NULL;
            if (assign(n->assigns[i]) != 0) {
                if (expand_failed) failed_expansion();
                return 1;
            }
            export_var(name);
        }
    }
    trace(argv, w.count);
    if (redirect(n->redirects, &undo) != 0) {
        if (expand_failed) failed_expansion();
        status = 1;
    } else if (f) {
        status = call_function(f, argv, w.count);
    } else if (b) {
        last_substitution = -1;
        status = b(argv, w.count);
        if (w.count == 1 && !strcmp(argv[0], "exec")) { /* (exec > file: from now on) */
            for (; undo; undo = undo->next) {
                int used = undo->was < 3;
                for (int i = 0; i < 10; i++) used |= fd_of[i] == undo->was;
                if (!used) close(undo->was);
            }
        }
    } else {
        int pid = start(argv, fd_of[0], fd_of[1], fd_of[2]);
        status = pid < 0 ? last_status : wait_in_front(&pid, 1, argv[0]);
    }
    put_back(undo);
    for (int i = n->assign_count - 1; i >= 0; i--) {
        char *name = take_text(&temp, n->assigns[i], name_length(n->assigns[i]));
        Var *v = find_var(name);
        if (v && v->readonly) continue;
        if (!saved[i].was) unset_var(name);
        else {
            if (v && !saved[i].exported) {
                v->exported = 0;
                unsetenv(name);
            }
            set_var(name, saved[i].value);
        }
    }
    return status;
}

/* write FILE TEXT: only the variables in it are filled in. */
static int run_as_typed(Node *n) {
    Letters l = {0};
    for (const char *s = n->name; *s && !expand_failed;) {
        if (*s == '$' && (name_start(s[1]) || s[1] == '{' || s[1] == '?' || digit(s[1]))) s = expand_dollar(&l, s, LITERAL, 1);
        else put_letter(&l, *s++, QUOTED);
    }
    if (expand_failed) {
        letters_free(&l);
        return failed_expansion();
    }
    size_t end = l.text.n;
    while (end && strchr(" \t\r", l.text.s[end - 1])) end--;
    l.text.s[end] = 0;
    flush();
    int pid = spawn_fds(l.text.s, fd_of[0] < 0 ? null_fd() : fd_of[0], fd_of[1] < 0 ? null_fd() : fd_of[1], fd_of[2] < 0 ? null_fd() : fd_of[2]);
    letters_free(&l);
    if (pid < 0) {
        complain("cannot run write.exe: %s", last_error());
        return 126;
    }
    return wait_in_front(&pid, 1, "write");
}

/* Can this command be a program of its own, or does it need a shell? */
static int needs_shell(const Node *n, Words *w) {
    if (n->kind != SIMPLE || !n->count || n->assign_count) return 1;
    *w = expand_words(n->words, n->count);
    if (expand_failed || !w->count) return 1;
    if (find_function(w->words[0])) return 1;
    return find_builtin(w->words[0]) != NULL;
}

/* Start one part of a pipeline, or a command with &. */
static int start_part(Node *n, int in, int out, int errors, int behind, const char **name) {
    Words w = {0};
    *name = "sh";
    int keep[3] = {fd_of[0], fd_of[1], fd_of[2]};
    fd_of[0] = in;
    fd_of[1] = out;
    fd_of[2] = errors;
    int pid = -1;
    int shell = needs_shell(n, &w);
    if (expand_failed) {
        failed_expansion();
    } else if (shell) {
        pid = start_shell(n, in, out, errors, behind);
    } else {
        Undo *undo = NULL;
        *name = w.words[0];
        trace(w.words, w.count);
        if (redirect(n->redirects, &undo) == 0) pid = start(w.words, fd_of[0], fd_of[1], fd_of[2]);
        else if (expand_failed) failed_expansion();
        put_back(undo);
    }
    memcpy(fd_of, keep, sizeof(keep));
    return pid;
}

static int run_pipeline(Node *n) {
    int *pids = take(&temp, (size_t)n->count * sizeof(int)), started = 0, previous = -1, failed = 0;
    const char *name = "sh";
    for (Node *c = n->a; c; c = c->next) {
        int ends[2] = {-1, -1}, out = fd_of[1];
        if (c->next) {
            if (pipe(ends) != 0) {
                complain("cannot make a pipe: %s", last_error());
                failed = 1;
                break;
            }
            out = ends[1];
        }
        int pid = start_part(c, c == n->a ? fd_of[0] : previous, out, fd_of[2], in_background, &name);
        /* The shell keeps no copies of the pipe ends it handed over, so each
           pipe closes as soon as its programs finish. */
        if (previous >= 0) close(previous);
        if (ends[1] >= 0) close(ends[1]);
        previous = ends[0];
        if (pid > 0) pids[started++] = pid;
        else failed = !c->next || interactive;
        if (failed) break;
    }
    if (failed) {
        int status = last_status ? last_status : 127;
        if (previous >= 0) close(previous);
        for (int i = 0; i < started; i++) kill(pids[i], SIGKILL); /* (no half pipelines) */
        for (int i = 0; i < started; i++) wait_for(pids[i], 0);
        return status;
    }
    return wait_in_front(pids, started, name);
}

static int run_behind(Node *n) {
    const char *name;
    int was = n->background;
    Node *next = n->next;
    n->background = 0; /* (or the other shell would do the same again) */
    n->next = NULL;
    int in = interactive ? fd_of[0] : null_fd();
    int pid = start_part(n, in, fd_of[1], fd_of[2], 1, &name);
    n->background = was;
    n->next = next;
    if (pid < 0) return last_status;
    last_background = pid;
    int number = job_number(add_job(&pid, 1, n));
    if (interactive && !depth) {
        screen_color(DIM);
        printf("[%d: running in the background as process %d]\n", number, pid);
        screen_color(COLOR_DEFAULT);
    }
    return 0;
}

/* $(...): what it prints. */
static char *run_substitution(const char *source) {
    Arena own = {0};
    Parser p = {.arena = &own, .s = source, .line = 1};
    Node *list = parse_list(&p, NULL);
    Text t = {0};
    int status = 0;
    if (p.problem) {
        complain("%s, in $(%s)", p.problem, source);
        expand_failed = 1;
    } else if (list) {
        Node *one = list->a;
        int single = !one->next && !one->background && one->kind == SIMPLE;
        if (single && !one->count && !one->assign_count && one->redirects && !one->redirects->next && one->redirects->kind == FROM) {
            char *name = expand_one(one->redirects->word, 0); /* $(< file) */
            size_t n;
            char *all = read_all(name, &n);
            if (all) text_add(&t, all, n);
            else {
                complain("%s: no such file", name);
                status = 1;
            }
            free(all);
        } else if (single && one->count && !one->assign_count && is_quiet_builtin(one->words[0]) && !find_function(one->words[0])) {
            /* Quick: without another shell. */
            Text outer = captured;
            int keep = fd_of[1];
            captured = (Text){0};
            fd_of[1] = CAPTURE;
            int before = last_status;
            status = run(one);
            last_status = before;
            fd_of[1] = keep;
            t = captured;
            captured = outer;
        } else {
            int ends[2];
            if (pipe(ends) != 0) {
                complain("cannot make a pipe: %s", last_error());
                expand_failed = 1;
            } else {
                const char *name;
                int before = last_status;
                Node *what = list->a->next || list->a->background ? list : list->a;
                if (interactive) job_lead(0); /* (Ctrl+Z is not for it: its reader could not go on) */
                int pid = start_part(what, fd_of[0], ends[1], fd_of[2], in_background, &name);
                if (interactive) job_lead(1);
                close(ends[1]);
                if (pid > 0) {
                    to_foreground(&pid, 1);
                    char piece[4096];
                    i64 n;
                    while ((n = read(ends[0], piece, sizeof(piece))) > 0 || n == EINTR)
                        if (n > 0) text_add(&t, piece, (size_t)n);
                    status = wait_for(pid, 0);
                    to_foreground(NULL, 0);
                    if (status == -1) interrupted = 1, status = 130;
                    last_status = before;
                } else status = last_status;
                close(ends[0]);
            }
        }
    }
    back_to(&own, (Mark){0});
    last_substitution = status;
    while (t.n && t.s[t.n - 1] == '\n') t.n--;
    char *result = take(&temp, t.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < t.n; i++)
        if (t.s[i]) result[n++] = t.s[i];
    text_free(&t);
    return result;
}

static void run_traps(void) {
    static int busy;
    if (busy) return;
    busy = 1;
    for (int i = 1; i <= 32; i++) {
        if (!signalled[i]) continue;
        signalled[i] = 0;
        if (!traps[i]) continue;
        int before = last_status;
        char *text = keep_text(traps[i]);
        run_text(text, 0);
        free(text);
        last_status = before;
    }
    busy = 0;
}

/* Is it time to stop what is being run? */
static int stopping(void) {
    run_traps();
    return leaving || interrupted;
}

/* A loop's body has run: go on (0) or leave the loop (1)? */
static int loop_ends(void) {
    if (interrupted) return 1;
    if (leaving == RETURNING) return 1;
    if (leaving) {
        if (--leave_count > 0) return 1; /* (for a loop further out) */
        int breaks = leaving == BREAKING;
        leaving = GOING;
        return breaks;
    }
    return 0;
}

static int run_node(Node *n) {
    int status = 0;
    if (n->kind == SIMPLE || n->kind == PIPELINE || n->kind == SUBSHELL || n->kind == AS_TYPED) front_node = n;
    switch (n->kind) {
    case SIMPLE: return run_simple(n);
    case AS_TYPED: return run_as_typed(n);
    case PIPELINE: return run_pipeline(n);
    case FUNCTION:
        define_function(n);
        return 0;
    case NOT:
        tested++;
        status = !run(n->a);
        tested--;
        return status;
    case AND:
    case OR:
        tested++;
        status = run(n->a);
        tested--;
        if (stopping() || (status == 0) != (n->kind == AND)) return status;
        return run(n->b);
    case LIST:
        status = last_status;
        for (Node *c = n->a; c && !stopping(); c = c->next) status = c->background ? run_behind(c) : run(c), last_status = status;
        return status;
    case GROUP: return run(n->a);
    case SUBSHELL: {
        const char *name;
        int pid = start_shell(n->a, fd_of[0], fd_of[1], fd_of[2], in_background);
        (void)name;
        return pid < 0 ? last_status : wait_in_front(&pid, 1, "sh");
    }
    case IF:
        tested++;
        status = run(n->a);
        tested--;
        if (stopping()) return status;
        return status == 0 ? run(n->b) : n->c ? run(n->c) : 0;
    case WHILE:
    case UNTIL:
        loops++;
        for (;;) {
            Mark m = mark_of(&temp);
            tested++;
            int c = run(n->a);
            tested--;
            if (stopping()) {
                if (loop_ends()) break;
                continue;
            }
            if ((c == 0) != (n->kind == WHILE)) break;
            status = run(n->b);
            back_to(&temp, m);
            if (loop_ends()) break;
        }
        loops--;
        return status;
    case FOR: {
        Words w = {0};
        if (n->count >= 0) {
            w = expand_words(n->words, n->count);
            if (expand_failed) return failed_expansion();
        } else {
            for (int i = 0; i < param_count; i++) add_field(&w, take_text(&temp, params[i], strlen(params[i])));
        }
        loops++;
        for (int i = 0; i < w.count; i++) {
            Mark m = mark_of(&temp);
            if (set_var(n->name, w.words[i]) != 0) {
                status = 1;
                break;
            }
            status = run(n->b);
            back_to(&temp, m);
            if (loop_ends()) break;
        }
        loops--;
        return status;
    }
    case CASE: {
        char *word = expand_one(n->name, 0);
        if (expand_failed) return failed_expansion();
        int found = 0;
        for (Node *c = n->a; c; c = c->next) {
            for (int i = 0; i < c->count && !found; i++) {
                found = matches(expand_pattern(c->words[i]), word);
                if (expand_failed) return failed_expansion();
            }
            if (!found) continue;
            if (c->a) status = run(c->a);
            if (!c->background || stopping()) break;
        }
        return status;
    }
    }
    return 0;
}

/* Run a command; its exit code (also in last_status). */
static int run(Node *n) {
    if (!n) return 0;
    if (option.noexec && !interactive) return 0;
    Mark m = mark_of(&temp);
    Undo *undo = NULL;
    int status, alone = n->kind == SIMPLE || n->kind == FUNCTION;
    if (!alone && n->redirects && redirect(n->redirects, &undo) != 0) status = expand_failed ? failed_expansion() : 1;
    else status = run_node(n);
    if (!alone) put_back(undo);
    back_to(&temp, m);
    last_status = status;
    int counts = n->kind == SIMPLE || n->kind == PIPELINE || n->kind == SUBSHELL || n->kind == AS_TYPED;
    if (status && option.errexit && !tested && counts && !leaving) {
        if (!interactive) leave_shell(status);
        interrupted = 1;
    }
    return status;
}

/* Run a text of commands. typed: it comes from the person at the keyboard. */
static int run_text(const char *source, int typed) {
    Arena own = {0};
    Parser p = {.arena = &own, .s = source, .line = 1};
    int any = 0;
    while (!stopping()) {
        /* One line at a time: an alias or a function it makes is there for
           the next one. */
        skip_newlines(&p);
        if (p.problem || p.kind == END) break;
        Node *first = NULL, **tail = &first;
        for (;;) {
            Node *n = parse_and_or(&p);
            if (p.problem) break;
            *tail = n;
            tail = &n->next;
            if (take_op(&p, "&")) n->background = 1;
            else if (!take_op(&p, ";")) break;
            next_token(&p);
            if (p.kind == NEWLINE || p.kind == END) break;
        }
        if (!p.problem && p.kind != NEWLINE && p.kind != END) unexpected(&p);
        if (p.problem) break;
        Node *list = new_node(&p, LIST);
        list->a = first;
        run(list);
        any = 1;
    }
    if (p.problem) {
        if (depth || !interactive) complain("%s: line %d: %s", shell_name, p.line, p.problem);
        else complain("%s", p.problem);
        last_status = 2;
    } else if (!any && !stopping() && !typed) last_status = 0;
    back_to(&own, (Mark){0});
    return last_status;
}

/* Is this only the beginning of a command (an open quote, an if without fi)? */
static int is_unfinished(const char *source) {
    Arena own = {0};
    Parser p = {.arena = &own, .s = source, .line = 1};
    parse_list(&p, NULL);
    int more = p.more;
    back_to(&own, (Mark){0});
    return more;
}

/* Run a file of commands in this shell; -1 if there is no such file. */
static int run_file(const char *path) {
    size_t n;
    char *text = file_stat(path, NULL, NULL) == 0 ? read_all(path, &n) : NULL;
    if (!text) return -1;
    if (depth > 100) {
        complain("%s: calls itself too often", path);
        free(text);
        return 1;
    }
    depth++;
    int old_loops = loops;
    loops = 0;
    int status = run_text(text, 0);
    loops = old_loops;
    depth--;
    if (leaving == RETURNING) leaving = GOING;
    free(text);
    return status;
}

static void leave_shell(int status) {
    if (traps[0]) {
        char *text = traps[0];
        traps[0] = NULL;
        leaving = GOING;
        interrupted = 0;
        last_status = status;
        run_text(text, 0);
    }
    end_stopped_jobs();
    flush();
    exit(status & 255);
}
