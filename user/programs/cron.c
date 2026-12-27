/* cron - starts tasks at their times (see tasks, which changes them). It is
   a service: there is no need to start it.

   Everybody's tasks.cfg in their home and /etc/tasks.cfg (the system's) are
   looked at every minute. What fell into a time in which the machine was
   off is done once, soon after the start. A task that still runs is not
   started a second time. */
#include "accounts.h"
#include "rdx.h"
#include "when.h"

#define MOST 64
static struct { int pid, user; unsigned id; } runs[MOST];
static volatile int leaving;
static int tasks, began;       /* in this round: how many there are, how many were started */
static void on_term(int n) { (void)n, leaving = 1; }

static void look_back(void) { /* which have ended? */
    for (int i = 0; i < MOST; i++) {
        if (!runs[i].pid) continue;
        pollfd p = {runs[i].pid, POLLPROC, 0};
        if (poll(&p, 1, 0) > 0) wait(runs[i].pid), runs[i].pid = 0;
    }
}

static void begin(const char *name, int user, const char *home, const Task *t) {
    char id[12];
    int spot = -1;
    look_back();
    for (int i = 0; i < MOST; i++) {
        if (runs[i].pid && runs[i].user == user && runs[i].id == t->id) { printf("still running: %s\n", t->command); return; }
        if (!runs[i].pid) spot = i;
    }
    if (spot < 0) { printf("too many run already: %s\n", t->command); return; }
    snprintf(id, sizeof(id), "%x", t->id);
    char *own[] = {"/tasks.exe", "--run", id, NULL}, *others[] = {"/service.exe", "--as", (char *)name, "/tasks.exe", "--run", id, NULL};
    chdir(home);
    int pid = spawn_args(user ? others : own, 0, 1, 2);
    chdir("/");
    printf("%s%s%s\n", user ? name : "", user ? ": " : "", t->command);
    if (pid < 0) printf("it cannot be started: %s\n", last_error());
    else runs[spot].pid = pid, runs[spot].user = user, runs[spot].id = t->id, began++;
}

static void look_at(const char *path, const char *name, int user, const char *home, i64 from, i64 to) {
    Task *all;
    int n = tasks_read(path, &all);
    tasks += n;
    for (int i = 0; i < n; i++) {
        When w;
        if (all[i].off || when_read(all[i].when, &w) != 0) continue;
        i64 next = when_next(&w, from);
        if (next > 0 && next <= to) begin(name, user, home, &all[i]);
    }
    free(all);
}

static void remember(i64 now) {
    char s[24];
    file_write(TASKS_LAST, s, (size_t)snprintf(s, sizeof(s), "%lld\n", (long long)now));
}

int main(void) {
    if (user_id()) { eprintf("cron: this is for the system (it runs already: service status cron)\n"); return 1; }
    signal(SIGTERM, on_term);
    char *s = read_all(TASKS_LAST, NULL);
    i64 now = (i64)local_time(), last = 0, written = 0;
    for (const char *p = s; p && *p >= '0' && *p <= '9'; p++) last = last * 10 + *p - '0';
    free(s);
    if (last > now || last <= 0) last = now;
    while (!leaving) {
        account *people;
        int count = accounts_read(&people);
        tasks = began = 0;
        look_at(TASKS_FILE, "", 0, "/", last, now);
        if (!count) look_at("/tasks.cfg", "", 0, "/", last, now); /* (without accounts there is one home) */
        for (int i = 0; i < count; i++) {
            char home[64], path[80];
            if (people[i].kind == GUEST) continue;
            account_home(&people[i], home), snprintf(path, sizeof(path), "%s/tasks.cfg", home);
            look_at(path, people[i].name, people[i].user, home, last, now);
        }
        if (count) free(people);
        last = now;
        if (tasks && (began || now - written >= 3600)) remember(now), written = now; /* (nobody uses it: nothing is written) */
        now = (i64)local_time();
        poll(NULL, 0, (int)(60 - now % 60) * 1000 + 300);
        look_back();
        now = (i64)local_time();
        if (now < last) last = now; /* (the clock was set back) */
    }
    if (tasks) remember((i64)local_time());
    return 0;
}
