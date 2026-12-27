/* Jobs: programs in the background, and those stopped with Ctrl+Z.
   (Included from sh.c.)

   Every program an interactive shell starts is a job of its own for the
   kernel, together with all that it starts in turn; for the shell a job is
   all the parts of a pipeline. */

#define MAX_JOBS 64
#define STOPPED_STATUS 148 /* 128 + SIGTSTP */

enum { RUNS, STOPS, ENDED };

typedef struct Job {
    int number;      /* %1, %2 ... */
    int *pids, count;
    int fore[32], fore_count; /* whom Ctrl+C went to when it was stopped */
    int behind;      /* it was running without the terminal */
    unsigned order;  /* the one touched last is the one fg takes */
    char *text;
} Job;

static int usage(const char *text) {
    complain("usage: %s", text);
    return 2;
}

static Job jobs[MAX_JOBS];
static int job_count;
static unsigned job_order;
static int leave_warned; /* "there are stopped programs" has just been said */

static int state_of(const int *pids, int count) {
    proc_info info;
    int alive = 0, stopped = 0;
    for (int i = 0; proc_list(i, &info) == 0; i++) {
        if (info.state == TASK_DEAD) continue;
        for (int k = 0; k < count; k++) {
            if ((int)info.pid != pids[k]) continue;
            alive = 1;
            stopped |= info.state == TASK_STOPPED;
        }
    }
    return !alive ? ENDED : stopped ? STOPS : RUNS;
}

static void remove_job(int i) {
    free(jobs[i].pids);
    free(jobs[i].text);
    memmove(jobs + i, jobs + i + 1, sizeof(jobs[0]) * (size_t)(--job_count - i));
}

static Job *add_job(const int *pids, int count, const Node *n) {
    if (job_count == MAX_JOBS) {
        int old = 0; /* (one that has ended, if there is one) */
        for (int i = job_count - 1; i >= 0; i--)
            if (state_of(jobs[i].pids, jobs[i].count) == ENDED) old = i;
        remove_job(old);
    }
    Job *j = &jobs[job_count];
    memset(j, 0, sizeof(*j));
    j->pids = malloc(sizeof(int) * (size_t)count);
    if (!j->pids) out_of_memory();
    memcpy(j->pids, pids, sizeof(int) * (size_t)count);
    j->count = count;
    for (int i = 0; i < job_count; i++)
        if (jobs[i].number > j->number) j->number = jobs[i].number;
    j->number++;
    j->order = ++job_order;
    Text t = {0};
    if (n) unparse(&t, n);
    size_t kept = 0; /* (it is written with a space after each word) */
    for (size_t i = 0; i < t.n; i++) {
        char c = t.s[i] == '\n' ? ' ' : t.s[i];
        if (kept > 1 && c != ' ' && strchr("|;&)", c) && t.s[kept - 1] == ' ' && t.s[kept - 2] == ' ') kept--;
        t.s[kept++] = c;
    }
    t.n = kept;
    while (t.n && t.s[t.n - 1] == ' ') t.n--;
    if (t.n > 100) { /* (as much as fits on a line) */
        t.n = (size_t)utf8_prev(t.s, 97);
        text_put(&t, "...");
    }
    text_char(&t, 0);
    j->text = keep_text(t.s);
    text_free(&t);
    job_count++;
    return j;
}

/* The job fg takes (+), or the one after it (-). NULL if there is none. */
static Job *latest_job(int second) {
    Job *best = NULL, *next = NULL;
    for (int i = 0; i < job_count; i++) {
        Job *j = &jobs[i];
        /* (stopped ones first) */
        if (!best || j->behind < best->behind || (j->behind == best->behind && j->order > best->order)) next = best, best = j;
        else if (!next || j->behind < next->behind || (j->behind == next->behind && j->order > next->order)) next = j;
    }
    return second ? next : best;
}

/* %1, 1, %+, %%, %-, %name, or a process ID. NULL after complaining. */
static Job *find_job(const char *who, const char *text) {
    Job *found = NULL;
    const char *s = text + (text[0] == '%');
    if (!*s || !strcmp(s, "+") || !strcmp(s, "%")) found = latest_job(0);
    else if (!strcmp(s, "-")) found = latest_job(1);
    else if (digit(*s)) {
        for (int i = 0; i < job_count && !found; i++)
            if (jobs[i].number == atoi(s)) found = &jobs[i];
        for (int i = 0; i < job_count && !found && text[0] != '%'; i++)
            for (int k = 0; k < jobs[i].count; k++)
                if (jobs[i].pids[k] == atoi(s)) found = &jobs[i];
    } else {
        for (int i = 0; i < job_count; i++)
            if (starts_with(jobs[i].text, s) && (!found || jobs[i].order > found->order)) found = &jobs[i];
    }
    if (!found) complain(*s ? "%s: %s: no such job" : "%s: there are no jobs", who, text);
    return found;
}

static int signal_programs(const Job *j, int number) {
    int some = 0;
    for (int i = 0; i < j->count; i++) /* (whole jobs, if this shell makes such) */
        some |= kill(-j->pids[i], number) == 0 || kill(j->pids[i], number) == 0;
    return some ? 0 : -1;
}

static void job_line(const Job *j, const char *state, int with_pid) {
    char mark = j == latest_job(0) ? '+' : j == latest_job(1) ? '-' : ' ';
    if (with_pid) say("[%d]%c %-8s %5d  %s%s\n", j->number, mark, state, j->pids[0], j->text, !strcmp(state, "running") ? " &" : "");
    else printf("[%d]%c %-8s  %s\n", j->number, mark, state, j->text);
}

static const char *ended_how(const Job *j) {
    static char how[24];
    int status = wait(j->pids[j->count - 1]);
    if (!status) return "done";
    if (status == -1) return "ended";
    if (status == CRASHED) return "crashed";
    snprintf(how, sizeof(how), "exit %d", status);
    return how;
}

/* Before the prompt: say which have ended since the last one. */
static void tell_jobs(void) {
    for (int i = 0; i < job_count; i++) {
        if (state_of(jobs[i].pids, jobs[i].count) != ENDED) continue;
        screen_color(DIM);
        job_line(&jobs[i], ended_how(&jobs[i]), 0);
        screen_color(COLOR_DEFAULT);
        remove_job(i--);
    }
}

/* The programs that had the terminal were stopped with Ctrl+Z (or kill). */
static int stopped_in_front(const int *pids, int count, Job *again) {
    int fore[32], fores = get_foreground(fore, 32);
    Job *j = again ? again : add_job(pids, count, front_node);
    j->order = ++job_order;
    j->behind = 0;
    j->fore_count = fores > 0 ? fores : 0;
    memcpy(j->fore, fore, sizeof(int) * (size_t)j->fore_count);
    screen_color(COLOR_DEFAULT);
    printf("\n");
    screen_color(DIM);
    job_line(j, "stopped", 0);
    screen_color(COLOR_DEFAULT);
    flush();
    if (loops || depth) interrupted = 1; /* (the rest of it cannot go on by itself) */
    return STOPPED_STATUS;
}

static int job_number(const Job *j) { return j->number; }

static int do_jobs(char **argv, int argc) {
    int only_pids = argc > 1 && !strcmp(argv[1], "-p");
    for (int i = 0; i < job_count; i++) {
        int state = state_of(jobs[i].pids, jobs[i].count);
        if (only_pids) say("%d\n", jobs[i].pids[0]);
        else job_line(&jobs[i], state == RUNS ? "running" : state == STOPS ? "stopped" : ended_how(&jobs[i]), 1);
        if (state == ENDED && fd_of[1] != CAPTURE) remove_job(i--);
    }
    return 0;
}

static int no_jobs(const char *who) {
    if (interactive) return 0;
    complain("%s: only at the prompt", who);
    return 1;
}

/* Give it the terminal, just as it had it, and let it go on. */
static void resume_job(Job *j) {
    int alive = 0;
    for (int i = 0; i < j->fore_count; i++) alive |= state_of(&j->fore[i], 1) != ENDED;
    if (alive) to_foreground(j->fore, j->fore_count);
    else to_foreground(j->pids, j->count);
    signal_programs(j, SIGCONT);
}

/* fg [JOB], or only %JOB. */
static int do_fg(char **argv, int argc) {
    if (no_jobs("fg")) return 1;
    Job *j = find_job("fg", argv[0][0] == '%' ? argv[0] : argc > 1 ? argv[1] : "%+");
    if (!j) return 1;
    if (state_of(j->pids, j->count) == ENDED) {
        job_line(j, ended_how(j), 0);
        remove_job((int)(j - jobs));
        return 1;
    }
    printf("%s\n", j->text);
    flush();
    j->order = ++job_order;
    char name[64];
    size_t n = strcspn(j->text, " ");
    snprintf(name, sizeof(name), "%.*s", (int)(n < 60 ? n : 60), j->text);
    int number = j->number, status = wait_with(j->pids, j->count, name, j);
    for (int i = 0; i < job_count && status != STOPPED_STATUS; i++)
        if (jobs[i].number == number) remove_job(i--);
    return status;
}

static int do_bg(char **argv, int argc) {
    if (no_jobs("bg")) return 1;
    int status = 0;
    for (int i = 1; i < argc || i == 1; i++) {
        Job *j = find_job("bg", argc > 1 ? argv[i] : "%+");
        if (!j) {
            status = 1;
            continue;
        }
        if (signal_programs(j, SIGCONT) != 0) {
            job_line(j, ended_how(j), 0);
            remove_job((int)(j - jobs));
            status = 1;
            continue;
        }
        j->behind = 1;
        j->order = ++job_order;
        last_background = j->pids[j->count - 1];
        screen_color(DIM);
        printf("[%d]+ %s &\n", j->number, j->text);
        screen_color(COLOR_DEFAULT);
    }
    return status;
}

static int do_wait(char **argv, int argc) {
    int status = 0;
    if (argc == 1) {
        for (int i = 0; i < job_count && !interrupted;) {
            Job *j = &jobs[i];
            if (state_of(j->pids, j->count) == STOPS) { /* (it would take for ever) */
                i++;
                continue;
            }
            for (int k = 0; k < j->count; k++) status = wait_for(j->pids[k], interactive);
            if (status != WAIT_STOPPED) remove_job(i);
        }
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        Job *j = argv[i][0] == '%' ? find_job("wait", argv[i]) : NULL;
        int pid = j ? j->pids[j->count - 1] : argv[i][0] == '%' ? 0 : atoi(argv[i]);
        status = pid > 0 ? wait_for(pid, interactive) : 127;
        if (status == WAIT_STOPPED) {
            status = STOPPED_STATUS;
            continue;
        }
        if (status == -1) status = 143;
        for (int k = 0; k < job_count; k++)
            if (jobs[k].pids[jobs[k].count - 1] == pid) remove_job(k--);
    }
    return status;
}

static const struct {
    int number;
    const char *name;
} SIGNALS[] = {{0, "EXIT"}, {1, "HUP"}, {2, "INT"}, {9, "KILL"}, {15, "TERM"}, {18, "CONT"}, {19, "STOP"}, {20, "TSTP"}, {-1, NULL}};

/* 15, TERM or SIGTERM; -1 if there is no such signal. */
static int signal_number(const char *name) {
    if (digit(name[0])) return atoi(name) < 32 ? atoi(name) : -1;
    if (starts_with(name, "SIG")) name += 3;
    for (int k = 0; SIGNALS[k].name; k++)
        if (!strcmp(SIGNALS[k].name, name)) return SIGNALS[k].number;
    return -1;
}

/* Like the program kill, but it knows %1 as well. */
static int do_kill(char **argv, int argc) {
    int number = SIGTERM, at = 1, status = 0;
    if (argc > 1 && !strcmp(argv[1], "-l")) {
        for (int k = 1; SIGNALS[k].name; k++) say("%2d %s\n", SIGNALS[k].number, SIGNALS[k].name);
        return 0;
    }
    if (at < argc && argv[at][0] == '-' && argv[at][1] && strcmp(argv[at], "--")) {
        const char *name = argv[at++] + 1;
        if (!strcmp(name, "s") && at < argc) name = argv[at++];
        number = signal_number(name);
        if (number < 1) {
            complain("kill: %s: no such signal (kill -l lists them)", name);
            return 1;
        }
    }
    if (at < argc && !strcmp(argv[at], "--")) at++;
    if (at >= argc) return usage("kill [-SIGNAL] PROCESS or %JOB...");
    for (; at < argc; at++) {
        if (argv[at][0] == '%') {
            Job *j = find_job("kill", argv[at]);
            if (!j) status = 1;
            else {
                if (signal_programs(j, number) != 0) status = 1;
                /* A stopped program could not even notice. */
                if (number == SIGTERM || number == SIGHUP || number == SIGINT) signal_programs(j, SIGCONT);
            }
        } else if (kill(atoi(argv[at]), number) != 0) {
            complain("kill: %s: %s", argv[at], last_error());
            status = 1;
        }
    }
    return status;
}

/* The person wants to leave: not without a word if programs are stopped. */
static int may_leave(void) {
    int stopped = 0;
    for (int i = 0; interactive && i < job_count; i++) stopped += state_of(jobs[i].pids, jobs[i].count) == STOPS;
    if (!stopped || leave_warned) return 1;
    leave_warned = 2; /* (for this line and the next) */
    printf("There %s stopped (see jobs). Leave once more to end %s.\n", stopped == 1 ? "is a program" : "are programs", stopped == 1 ? "it" : "them");
    return 0;
}

static void end_stopped_jobs(void) {
    for (int i = 0; interactive && i < job_count; i++) {
        if (state_of(jobs[i].pids, jobs[i].count) != STOPS) continue;
        signal_programs(&jobs[i], SIGHUP);
        signal_programs(&jobs[i], SIGCONT);
    }
}
