/* tasks - programs that run by themselves at set times.
   Usage: tasks                          what there is, and when it is next
          tasks add WHEN COMMAND...      a new one
          tasks remove N                 the number is in the list
          tasks off N, tasks on N        for a while
          tasks run N                    now
          tasks log                      what they printed
          tasks next WHEN                the next five such times
   WHEN, in quotes: "daily 7:30", "every 15m", "hourly", "weekdays 8:00",
   "monday,friday 18:00", "monthly 9:00", "once 2026-12-31 23:59", or as in
   cron: "0,30 8-18 * * mon-fri". A task missed because the machine was off
   is done after the next start. As the system (sudo tasks ...) they are the
   system's tasks. The list is the file tasks.cfg, in the home folder. */
#include "accounts.h"
#include "gui.h"
#include "rdx.h"
#include "when.h"

#define LOG_MOST 65536

static char list[80];

static int needs_quotes(const char *s) { for (; *s; s++) if (strchr(" \t'\"\\$&|;<>()*?[]#~`{}!", *s)) return 1; return 0; } /* something the shell would take apart */

static void print_time(i64 t) {
    static const char *const D[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};
    char s[24];
    format_time((u64)t, s), s[16] = 0;
    printf("%s %s", D[t / 86400 % 7], s);
}

/* Write the file again without its n-th task, or with it changed. what: 0 away, 1 on, 2 off. */
static int change(int n, int what) {
    char *text = read_all(list, NULL);
    int lines_n, k = 0, done = 0;
    if (!text) return -1;
    size_t len = strlen(text);
    char **lines = split_lines(text, &lines_n), *out = malloc(len + 64);
    size_t at = 0;
    for (int i = 0; out && i < lines_n; i++) {
        char *s = lines[i], *bar;
        When w;
        while (*s == ' ' || *s == '#') s++;
        if ((bar = strstr(s, " | ")) && bar - s < 80) {
            char when[80];
            snprintf(when, sizeof(when), "%.*s", (int)(bar - s), s);
            if (when_read(when, &w) == 0 && ++k == n) {
                done = 1;
                if (what) at += (size_t)snprintf(out + at, len + 64 - at, "%s%s\n", what == 2 ? "#" : "", s);
                continue;
            }
        }
        at += (size_t)snprintf(out + at, len + 64 - at, "%s\n", lines[i]);
    }
    int bad = !out || !done || file_write(list, out, at) < 0;
    free(out), free(lines), free(text);
    return bad ? -1 : 0;
}

/* For cron, with the rights of whom it belongs to: do it, and keep what it prints. */
static int run(const Task *t, int show) {
    char log[80], line[600], when[24];
    int ends[2], code;
    if (pipe(ends) != 0) return 1;
    char *args[] = {"/sh.exe", "-c", (char *)t->command, NULL};
    int nothing = open("/dev/null", OPEN_READ), pid = spawn_args(args, nothing, ends[1], ends[1]);
    close(ends[1]);
    snprintf(log, sizeof(log), "%s", user_id() ? home_path("tasks.log") : "/etc/tasks.log");
    char *old = read_all(log, NULL), *all = malloc(2 * LOG_MOST + 1000);
    size_t n = old ? strlen(old) : 0, skip = n > LOG_MOST / 2 ? n - LOG_MOST / 2 : 0;
    if (!all) return 1;
    if (skip) while (old[skip] && old[skip - 1] != '\n') skip++;
    n -= skip;
    if (n) memcpy(all, old + skip, n);
    free(old);
    format_time(local_time(), when);
    n += (size_t)snprintf(all + n, 600, "%s  %s\n", when, t->command);
    size_t begin = n;
    for (i64 got; pid >= 0 && (got = read(ends[0], line, sizeof(line))) > 0;) {
        if (show) fd_write(1, line, (size_t)got);
        if (n + (size_t)got < 2 * LOG_MOST) memcpy(all + n, line, (size_t)got), n += (size_t)got;
    }
    code = pid < 0 ? 127 : wait(pid);
    if (n > begin && all[n - 1] != '\n') all[n++] = '\n';
    if (code) n += (size_t)snprintf(all + n, 200, "(it ended with code %d)\n", code);
    file_write(log, all, n), free(all);
    if (code && !show) snprintf(line, sizeof(line), "A task went wrong\n%.200s (code %d; see: tasks log)", t->command, code), gui_notify(line);
    return code;
}

int main(int argc, char **argv) {
    snprintf(list, sizeof(list), "%s", user_id() ? home_path("tasks.cfg") : TASKS_FILE);
    account *people;
    int accounts = accounts_read(&people);
    if (accounts) free(people);
    if (!user_id() && !accounts) snprintf(list, sizeof(list), "/tasks.cfg");
    Task *all;
    int n = tasks_read(list, &all), pick = argc > 2 ? atoi(argv[2]) : 0;
    i64 now = (i64)local_time();
    When w;
    if (argc < 2) {
        for (int i = 0; i < n; i++) {
            when_read(all[i].when, &w);
            i64 next = when_next(&w, now);
            printf("%2d  ", i + 1);
            if (all[i].off) printf("%-20s", "off");
            else if (next < 0) printf("%-20s", "over");
            else print_time(next);
            printf("  %-22s  %s\n", all[i].when, all[i].command);
        }
        if (!n) printf("There are no tasks. For example: tasks add \"daily 7:30\" notify \"Good morning\"\n");
        return 0;
    }
    if (!strcmp(argv[1], "--run") && argc > 2) {
        char id[12];
        for (int k = 0; k < 2; k++) { /* (the system without accounts has two lists) */
            for (int i = 0; i < n; i++) if (snprintf(id, sizeof(id), "%x", all[i].id) && !strcmp(id, argv[2])) return run(&all[i], 0);
            free(all), all = NULL, n = user_id() ? 0 : tasks_read(TASKS_FILE, &all);
        }
        return 1;
    }
    if (!strcmp(argv[1], "add") && argc > 3) {
        char line[600] = "";
        if (when_read(argv[2], &w) != 0) { eprintf("tasks: \"%s\" is no time I understand (see: tasks --help)\n", argv[2]); return 1; }
        for (int i = 3; i < argc; i++) { /* the command as it was meant */
            int quote = !argv[i][0] || (argc > 4 && needs_quotes(argv[i]));
            if (strlen(line) + 2 * strlen(argv[i]) + 8 > 390) { eprintf("tasks: this command is too long\n"); return 1; }
            if (i > 3) strcat(line, " ");
            char *o = line + strlen(line);
            if (quote) *o++ = '\'';
            for (const char *s = argv[i]; *s; s++) {
                if (*s == '\n') { eprintf("tasks: a command is one line\n"); return 1; }
                if (quote && *s == '\'') memcpy(o, "'\\''", 4), o += 4;
                else *o++ = *s;
            }
            if (quote) *o++ = '\'';
            *o = 0;
        }
        char *text = read_all(list, NULL);
        size_t len = text ? strlen(text) : 0, room = len + 700;
        char *more = malloc(room);
        int bad = !more || file_write(list, more, (size_t)snprintf(more, room, "%s%s%s | %s\n", text ? text : "", len && text[len - 1] != '\n' ? "\n" : "", argv[2], line)) < 0;
        if (bad) { eprintf("tasks: %s\n", last_error()); return 1; }
        i64 next = when_next(&w, now);
        if (next < 0) printf("This time is over: it will never run.\n");
        else printf("The next time: "), print_time(next), printf("\n");
        return 0;
    }
    if (!strcmp(argv[1], "next") && argc > 2) {
        if (when_read(argv[2], &w) != 0) { eprintf("tasks: \"%s\" is no time I understand (see: tasks --help)\n", argv[2]); return 1; }
        for (int i = 0; i < 5 && (now = when_next(&w, now)) > 0; i++) print_time(now), printf("\n");
        return 0;
    }
    if (!strcmp(argv[1], "log")) {
        char *t = read_all(user_id() ? home_path("tasks.log") : "/etc/tasks.log", NULL);
        if (t) fd_write(1, t, strlen(t));
        else printf("Nothing has run yet.\n");
        return 0;
    }
    int what = !strcmp(argv[1], "remove") ? 0 : !strcmp(argv[1], "on") ? 1 : !strcmp(argv[1], "off") ? 2 : !strcmp(argv[1], "run") ? 3 : -1;
    if (what < 0) { eprintf("usage: tasks, tasks add WHEN COMMAND, tasks remove | on | off | run N, tasks log, tasks next WHEN\nWHEN: \"daily 7:30\", \"every 15m\", \"weekdays 8:00\", \"0,30 8-18 * * mon-fri\", ...\n"); return 2; }
    if (pick < 1 || pick > n) { eprintf("tasks: there is no task %s\n", argc > 2 ? argv[2] : ""); return 1; }
    if (what == 3) return run(&all[pick - 1], 1);
    if (change(pick, what) != 0) { eprintf("tasks: %s\n", last_error()); return 1; }
    return 0;
}
