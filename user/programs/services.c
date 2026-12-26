/* services - runs what works in the background: started by the kernel, and
   started again if it ends (see init in src/shell.rs). The command to talk
   to it is `service`; the Control panel has a page for it, too.

   A service is described in a file NAME.service, name=value on each line:
       run=/httpd.exe 8080       the command
       about=Shows /www to the network
       after=network timesync    what has to run first (network: an address)
       restart=failure           when it ends by itself: again if it failed
                                 (this is usual), always, or never
       every=6h                  ... or again after this time (s, m, h, d)
       folder=/www               where it runs
       user=nobody               whom it works for; the system without this
       start=on                  on without being asked for
   Those files are on the boot disk, in /etc/services, and in packages that
   are installed for everybody (there the name is the package's). Which ones
   are on is in /etc/services.cfg.

   One that fails is started again after 1, 2, 4... up to 60 seconds, and
   given up after ten times in a row. What it prints is kept in memory, the
   last 16 KB (service log NAME). */
#include "accounts.h"
#include "package.h"
#include "tools.h"

#define SETTINGS "/etc/services.cfg"
#define LOG_ROOM 16384
#define MOST 48
#define CLIENTS 8

typedef enum { STOPPED, WAITING, RUNNING, STOPPING, RESTING, DONE, FAILED } State;
static const char *const STATE_NAMES[] = {"stopped", "waiting", "running", "stopping", "resting", "done", "failed"};

typedef struct {
    char name[40], run[300], about[160], after[160], folder[128], user[32], again[12];
    int every;            /* seconds; 0: no */
    int on, there;        /* wanted; its file is still there */
    int once;             /* started by hand: runs although it is off */
    int held;             /* stopped by hand: does not run although it is on */
    State state;
    int pid, out;
    int tries, code;      /* ends in a row; its last exit code */
    int anew;             /* start it again as soon as it has stopped */
    u64 since, next;      /* uptime when it started; when to go on */
    char *log;
    size_t log_len;
} Service;
static Service all[MOST];
static int count;
static volatile int leaving;

static void on_term(int signal_number) {
    (void)signal_number;
    leaving = 1;
}

/* ---------------------------------------------------------------- the descriptions */

static void note(Service *s, const char *text, size_t n) {
    if (!s->log && !(s->log = malloc(LOG_ROOM))) return;
    if (n > LOG_ROOM) text += n - LOG_ROOM, n = LOG_ROOM;
    if (s->log_len + n > LOG_ROOM) { /* (cut at a line, with some room to go on) */
        size_t cut = s->log_len + n - LOG_ROOM;
        if (cut + LOG_ROOM / 4 < s->log_len) cut += LOG_ROOM / 4;
        while (cut < s->log_len && s->log[cut - 1] != '\n') cut++;
        memmove(s->log, s->log + cut, s->log_len - cut);
        s->log_len -= cut;
    }
    memcpy(s->log + s->log_len, text, n);
    s->log_len += n;
}

static void tell(Service *s, const char *format, ...) {
    char line[300], when[20];
    va_list ap;
    format_time(local_time(), when);
    int n = snprintf(line, sizeof(line), "%s%s ", s->log_len && s->log[s->log_len - 1] != '\n' ? "\n" : "", when);
    va_start(ap, format);
    vsnprintf(line + n, sizeof(line) - (size_t)n - 2, format, ap);
    va_end(ap);
    strcat(line, "\n");
    note(s, line, strlen(line));
}

static int seconds_of(const char *s) {
    int v = atoi(s);
    char unit = s[strspn(s, "0123456789")];
    if (v < 0 || v > 1000000) return 0;
    return v * (unit == 'm' ? 60 : unit == 'h' ? 3600 : unit == 'd' ? 86400 : 1);
}

static Service *find(const char *name) {
    for (int i = 0; i < count; i++)
        if (!strcmp(all[i].name, name)) return &all[i];
    return NULL;
}

/* 1 on, 0 off, -1: nothing is said about it. */
static int setting(const char *settings, const char *name) {
    size_t n = strlen(name);
    for (const char *line = settings; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
        if (!strncmp(line, name, n) && line[n] == '=') return !strncmp(line + n + 1, "on", 2);
    return -1;
}

static void describe(const char *name, const char *path, const char *folder, int package, const char *settings) {
    char *text = read_all(path, NULL);
    if (!text || !name[0] || strlen(name) >= sizeof(all[0].name)) return free(text);
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) return free(text);
    Service *s = find(name);
    if (!s) {
        if (count == MOST) return free(text);
        s = &all[count++];
        memset(s, 0, sizeof(*s));
        strcpy(s->name, name);
        s->out = -1;
    } else if (s->there) return free(text); /* (another place said it already) */
    s->there = 1;
    struct {
        const char *name;
        char *to;
        size_t room;
    } fields[] = {{"run", s->run, sizeof(s->run)}, {"about", s->about, sizeof(s->about)}, {"after", s->after, sizeof(s->after)},
                  {"folder", s->folder, sizeof(s->folder)}, {"user", s->user, sizeof(s->user)}, {"restart", s->again, sizeof(s->again)}};
    for (int i = 0; i < 6; i++) fields[i].to[0] = 0;
    s->every = 0;
    int on = 0, n;
    char **lines = split_lines(text, &n);
    for (int i = 0; i < n; i++) {
        char *is = strchr(lines[i], '=');
        if (!is || lines[i][0] == '#') continue;
        *is++ = 0;
        size_t len = strlen(is);
        while (len && ((unsigned char)is[len - 1] <= 32)) is[--len] = 0;
        for (char *c = is; *c; c++)
            if ((unsigned char)*c < 32) *c = ' ';
        for (int k = 0; k < 6; k++)
            if (!strcmp(lines[i], fields[k].name)) snprintf(fields[k].to, fields[k].room, "%s", is);
        if (!strcmp(lines[i], "every")) s->every = seconds_of(is);
        if (!strcmp(lines[i], "start")) on = !strcmp(is, "on");
    }
    free(lines);
    free(text);
    if (!s->folder[0]) snprintf(s->folder, sizeof(s->folder), "%s", folder);
    int said = setting(settings, name);
    s->on = said >= 0 ? said : on && !package; /* (a package does not start by itself) */
}

static void from_folder(const char *folder, const char *settings) {
    int n;
    if (file_stat(folder, NULL, NULL) != 1) return;
    char **names = folder_names(folder, &n);
    for (int i = 0; names && i < n; i++) {
        size_t k = strlen(names[i]);
        if (k > 8 && !strcmp(names[i] + k - 8, ".service")) {
            char *path = path_join(folder, names[i]);
            names[i][k - 8] = 0;
            describe(names[i], path, "/", 0, settings);
            free(path);
        }
        free(names[i]);
    }
    free(names);
}

static void halt(Service *s);

static void load(void) {
    char *settings = read_all(SETTINGS, NULL);
    package *packages;
    for (int i = 0; i < count; i++) all[i].there = 0;
    from_folder("/etc/services", settings);
    from_folder("/", settings);
    int n = packages_installed(&packages);
    for (int i = 0; i < n; i++) {
        if (!packages[i].service[0] || !packages[i].all) continue;
        char *path = path_join(packages[i].folder, packages[i].service);
        describe(packages[i].name, path, packages[i].folder, 1, settings);
        free(path);
    }
    free(packages);
    free(settings);
    for (int i = 0; i < count; i++)
        if (!all[i].there) all[i].on = all[i].once = 0, halt(&all[i]);
}

static int save(void) {
    char text[MOST * 48], *old = read_all(SETTINGS, NULL);
    size_t at = 0;
    for (char *line = old; line && *line;) { /* (what is said of services that are not here now stays) */
        char *end = strchr(line, '\n'), name[48];
        size_t n = strcspn(line, "=\n");
        snprintf(name, sizeof(name), "%.*s", (int)(n < 47 ? n : 47), line);
        if (line[n] == '=' && !find(name) && at + 60 < sizeof(text)) at += (size_t)snprintf(text + at, sizeof(text) - at, "%s=%s\n", name, line[n + 2] == 'n' ? "on" : "off");
        line = end ? end + 1 : NULL;
    }
    free(old);
    for (int i = 0; i < count && at + 60 < sizeof(text); i++)
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%s=%s\n", all[i].name, all[i].on ? "on" : "off");
    if (file_stat("/etc", NULL, NULL) != 1) mkdir("/etc");
    return file_write(SETTINGS, text, at) < 0 ? -1 : 0;
}

/* ---------------------------------------------------------------- starting and stopping */

static int wanted(const Service *s) { return (s->on || s->once) && !s->held; }

static int have_address(void) {
    unsigned char net[16];
    return net_info(net) == 0;
}

/* Is all there that it has to come after? What is off is not waited for. */
static int may_start(const Service *s) {
    for (const char *p = s->after; *p;) {
        char name[40];
        size_t n = strcspn(p, " ,");
        snprintf(name, sizeof(name), "%.*s", (int)(n < 39 ? n : 39), p);
        p += n;
        p += strspn(p, " ,");
        if (!name[0]) continue;
        if (!strcmp(name, "network")) {
            if (!have_address()) return 0;
            continue;
        }
        const Service *first = find(name);
        if (first && first != s && wanted(first) && first->state != RUNNING && first->state != DONE && first->state != FAILED && first->state != RESTING) return 0;
    }
    return 1;
}

/* The processes started, in memory that outlives this program: should it
   crash, the next one ends them before it starts its own. */
static int *started;

static void write_leftovers(void) {
    for (int i = 0; i < count && started; i++) started[i] = all[i].pid;
}

static void end_leftovers(void) {
    proc_info p;
    started = shm_open("services", MOST * sizeof(int));
    for (int i = 0; i < MOST && started; i++) {
        for (int k = 0; started[i] && proc_list(k, &p) == 0; k++) {
            if ((int)p.pid != started[i] || !p.user || (int)p.pid == getpid()) continue;
            kill(started[i], SIGKILL);
            break;
        }
        started[i] = 0;
    }
}

static void ended_badly(Service *s) {
    s->tries++;
    if (s->tries >= 10) {
        s->state = FAILED;
        s->once = 0;
        tell(s, "given up after %d times", s->tries);
        return;
    }
    int wait_s = s->tries > 6 ? 60 : 1 << (s->tries - 1);
    s->state = RESTING;
    s->next = uptime_ms() + (u64)wait_s * 1000;
    tell(s, "it is started again in %d s", wait_s);
}

static void begin(Service *s) {
    int ends[2];
    char line[400];
    s->anew = 0;
    if (file_stat(s->folder, NULL, NULL) < 0) make_folders_for(s->folder), mkdir(s->folder);
    if (!s->run[0] || pipe(ends) != 0) {
        tell(s, "it cannot be started: %s", s->run[0] ? last_error() : "its file has no run=");
        s->state = FAILED;
        return;
    }
    int nothing = open("/dev/null", OPEN_READ);
    chdir(s->folder);
    if (s->user[0]) snprintf(line, sizeof(line), "/service.exe --as %s %s", s->user, s->run);
    else snprintf(line, sizeof(line), "%s", s->run);
    int pid = spawn_fds(line, nothing, ends[1], ends[1]);
    const char *why = pid < 0 ? last_error() : "";
    chdir("/");
    close(ends[1]);
    if (nothing >= 0) close(nothing);
    if (pid < 0) {
        close(ends[0]);
        tell(s, "it cannot be started: %s", why);
        ended_badly(s);
        return;
    }
    s->pid = pid;
    s->out = ends[0];
    s->since = uptime_ms();
    s->state = RUNNING;
    tell(s, "started (process %d)", pid);
    write_leftovers();
}

static void halt(Service *s) {
    if (s->state == RUNNING) {
        kill(s->pid, SIGTERM);
        s->state = STOPPING;
        s->next = uptime_ms() + 5000;
    } else if (s->state != STOPPING) s->state = STOPPED;
}

static void drain(Service *s) {
    char buf[1024];
    pollfd p = {s->out, POLLIN, 0};
    for (int i = 0; i < 64 && s->out >= 0; i++) { /* (one that never stops talking does not keep the others waiting) */
        p.revents = 0;
        if (poll(&p, 1, 0) <= 0 || !p.revents) break;
        i64 n = read(s->out, buf, sizeof(buf));
        if (n > 0) note(s, buf, (size_t)n);
        else if (n == 0 || n != EINTR) close(s->out), s->out = -1;
    }
}

static void has_ended(Service *s) {
    drain(s);
    if (s->out >= 0) close(s->out), s->out = -1;
    s->code = wait(s->pid);
    s->pid = 0;
    write_leftovers();
    if (s->state == STOPPING) {
        s->state = STOPPED;
        tell(s, "stopped");
        return;
    }
    if (s->code < 0) tell(s, "it was ended or crashed");
    else tell(s, "it ended with code %d", s->code);
    int fine = s->code == 0;
    if (uptime_ms() - s->since > 60000) s->tries = 0;
    if (s->every) {
        s->tries = 0;
        s->state = RESTING;
        s->next = uptime_ms() + (u64)(fine || s->every < 300 ? s->every : 300) * 1000; /* (failed: sooner) */
    } else if (!strcmp(s->again, "never") || (fine && strcmp(s->again, "always"))) {
        s->state = fine ? DONE : FAILED;
        s->once = 0;
    } else ended_badly(s);
}

/* What is to be done now. When to look again, in ms; -1: when something happens. */
static int go_on(void) {
    i64 soon = -1, now = (i64)uptime_ms();
    for (int turn = 0; turn < 2; turn++) /* (one that starts may let another start) */
        for (int i = 0; i < count; i++) {
            Service *s = &all[i];
            if (s->state == STOPPED && wanted(s)) s->state = WAITING;
            if (s->state == RESTING && now >= (i64)s->next) s->state = WAITING;
            if (s->state == WAITING && !wanted(s)) s->state = STOPPED;
            if (s->state == WAITING && may_start(s)) begin(s);
            if (s->state == STOPPING && now >= (i64)s->next) {
                kill(s->pid, SIGKILL);
                s->next = (u64)now + 1000;
            }
        }
    for (int i = 0; i < count; i++) {
        i64 at = all[i].state == RESTING || all[i].state == STOPPING ? (i64)all[i].next - now : all[i].state == WAITING ? 500 : -1;
        if (at >= 0 && (soon < 0 || at < soon)) soon = at;
    }
    return soon < 0 ? -1 : (int)(soon < 5 ? 5 : soon > 3600000 ? 3600000 : soon);
}

/* ---------------------------------------------------------------- answering */

static void reply(int fd, const char *format, ...) {
    char text[700];
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    fd_write(fd, text, strlen(text));
}

/* One line asks for one thing; the first letter of the answer is + or -. */
static void answer(int fd, char *line) {
    char *name = strchr(line, ' ');
    if (name) *name++ = 0;
    if (!strcmp(line, "table")) { /* name, state, on, process, seconds, about: tabs between them */
        reply(fd, "+");
        for (int i = 0; i < count; i++) {
            const Service *s = &all[i];
            if (!s->there) continue;
            reply(fd, "%s\t%s\t%s\t%d\t%llu\t%s\n", s->name, STATE_NAMES[s->state], s->on ? "on" : "off", s->pid,
                  s->state == RUNNING ? (uptime_ms() - s->since) / 1000 : 0, s->about);
        }
        return;
    }
    if (!strcmp(line, "reload") && local_peer(fd) == 0) {
        load();
        return reply(fd, "+%d services are known\n", count);
    }
    Service *s = name ? find(name) : NULL;
    if (!s || !s->there) return reply(fd, "-there is no service %.40s\n", name ? name : "without a name");
    if (!strcmp(line, "log") || !strcmp(line, "status")) {
        if (local_peer(fd) != 0 && !strcmp(line, "log")) return reply(fd, "-only the system can read that (sudo service log %s)\n", s->name);
        reply(fd, "+");
        if (line[0] == 's')
            return reply(fd, "%s: %s%s, %s\n  about:   %s\n  runs:    %s\n  folder:  %s\n  for:     %s\n", s->name, STATE_NAMES[s->state],
                         s->state == RUNNING ? "" : s->code ? " (its last run failed)" : "", s->on ? "on" : "off", s->about, s->run, s->folder, s->user[0] ? s->user : "the system");
        if (s->log_len) fd_write(fd, s->log, s->log_len);
        return;
    }
    if (local_peer(fd) != 0) return reply(fd, "-only the system can do that (sudo service %.10s %s)\n", line, s->name);
    int on = s->on;
    if (!strcmp(line, "start") || !strcmp(line, "on")) {
        if (line[1] == 'n') s->on = 1;
        else s->once = 1;
        s->tries = s->held = 0;
        if (s->state == STOPPING) s->anew = 1;
        else if (s->state != RUNNING) s->state = WAITING;
    } else if (!strcmp(line, "stop") || !strcmp(line, "off")) {
        if (line[1] == 'f') s->on = 0;
        s->once = s->anew = 0;
        s->held = 1;
        halt(s);
    } else if (!strcmp(line, "restart")) {
        s->tries = s->held = 0;
        if (!s->on) s->once = 1;
        if (s->state == RUNNING) halt(s);
        else if (s->state != STOPPING) s->state = WAITING;
        s->anew = 1;
    } else return reply(fd, "-what is \"%.20s\"?\n", line);
    if (on != s->on && save() != 0) return reply(fd, "-%s: %s\n", SETTINGS, last_error());
    go_on();
    reply(fd, "+%s: %s, %s\n", s->name, STATE_NAMES[s->state], s->on ? "on" : "off");
}

int main(void) {
    if (user_id() != 0) return eprintf("services: this is for the system (see: service)\n"), 1;
    int door = local_listen("services");
    for (int i = 0; door < 0 && i < 100; i++) { /* (one that was just killed may not have let go of it yet) */
        sleep_ms(50);
        door = local_listen("services");
    }
    if (door < 0) return eprintf("services: it runs already\n"), 1;
    signal(SIGTERM, on_term);
    signal(SIGINT, SIG_IGN);
    end_leftovers();
    if (file_stat("/Apps", NULL, NULL) == 1) { /* (an installation that the last switching off cut in two) */
        char *args[] = {"/pkg.exe", "tidy", NULL};
        int fd = open("/dev/null", OPEN_WRITE), pid = spawn_args(args, -1, fd, fd);
        if (fd >= 0) close(fd);
        if (pid > 0) wait(pid);
    }
    load();
    struct {
        int fd;
        size_t len;
        char line[128];
    } clients[CLIENTS];
    for (int i = 0; i < CLIENTS; i++) clients[i].fd = -1;
    while (!leaving) {
        pollfd p[1 + CLIENTS + 2 * MOST];
        int n = 0, sooner = go_on();
        p[n++] = (pollfd){door, POLLIN, 0};
        for (int i = 0; i < CLIENTS; i++) p[n++] = (pollfd){clients[i].fd, POLLIN, 0};
        for (int i = 0; i < count; i++) {
            p[n++] = (pollfd){all[i].out, POLLIN, 0};
            p[n++] = (pollfd){all[i].pid ? all[i].pid : -1, POLLPROC, 0};
        }
        int services = count;
        if (poll(p, n, sooner) == EINTR) continue;
        for (int i = 0; i < services; i++) {
            if (p[1 + CLIENTS + 2 * i].revents) drain(&all[i]);
            if (p[2 + CLIENTS + 2 * i].revents && all[i].pid) {
                int anew = all[i].anew;
                has_ended(&all[i]);
                if (anew && wanted(&all[i])) all[i].state = WAITING;
            }
        }
        for (int i = 0; i < CLIENTS; i++) {
            if (clients[i].fd < 0 || !p[1 + i].revents) continue;
            i64 got = read(clients[i].fd, clients[i].line + clients[i].len, sizeof(clients[i].line) - 1 - clients[i].len);
            if (got > 0) clients[i].len += (size_t)got;
            clients[i].line[clients[i].len] = 0;
            char *end = strchr(clients[i].line, '\n');
            if (got > 0 && !end && clients[i].len < sizeof(clients[i].line) - 1) continue;
            if (end) *end = 0, answer(clients[i].fd, clients[i].line);
            close(clients[i].fd);
            clients[i].fd = -1;
        }
        if (p[0].revents) {
            int fd = local_accept(door), at = 0;
            while (at < CLIENTS && clients[at].fd >= 0) at++;
            if (fd >= 0 && at == CLIENTS) close(clients[at = 0].fd); /* (the one that has been silent longest, or nearly) */
            if (fd >= 0) clients[at].fd = fd, clients[at].len = 0;
        }
    }
    /* RDX is switched off: they have been asked to end, too. */
    for (int i = 0; i < count; i++)
        if (all[i].pid) kill(all[i].pid, SIGTERM);
    return 0;
}
