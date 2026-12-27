/* service - what works in the background (see services.c).
   Usage: service                       what there is
          service status NAME           about one of them
          service log NAME              what it printed
          service on | off NAME         also after the next start
          service start | stop | restart NAME
          service reload                read the descriptions again
   With accounts, changes need the system: sudo service ... */
#include "accounts.h"
#include "rdx.h"

static volatile int asked;

static void on_term(int signal_number) {
    (void)signal_number;
    asked = 1;
}

/* For services.exe: run a command for somebody with fewer rights. */
static int run_as(const char *name, char **command) {
    account a;
    int user = 65534, group = 65534; /* nobody: owns nothing */
    char home[64] = "/", path[200];
    if (strcmp(name, "nobody")) {
        if (account_find(name, &a) != 0) return eprintf("there is no account %s\n", name), 1;
        user = a.user, group = a.group;
        account_home(&a, home);
    }
    setenv("HOME", home), setenv("USER", name); /* (as when they log in: see login.c) */
    if (strcmp(name, "nobody")) snprintf(path, sizeof(path), "/:/Apps/bin:%s/Apps/bin", home), setenv("PATH", path);
    if (user_become(user, group) != 0) return eprintf("%s\n", last_error()), 1;
    signal(SIGTERM, on_term);
    int child = spawn_args(command, 0, 1, 2);
    if (child < 0) return eprintf("%s: %s\n", command[0], last_error()), 127;
    pollfd p = {child, POLLPROC, 0};
    while (poll(&p, 1, -1) == EINTR && !asked) {}
    if (asked) { /* (passed on; services.exe has less patience with us than we have here) */
        kill(child, SIGTERM);
        if (poll(&p, 1, 4000) <= 0) kill(child, SIGKILL);
    }
    int code = wait(child);
    return code < 0 ? 128 : code;
}

int main(int argc, char **argv) {
    if (argc > 3 && !strcmp(argv[1], "--as") && user_id() == 0) return run_as(argv[2], argv + 3);
    if (argc > 3 || (argc == 2 && strcmp(argv[1], "reload") && strcmp(argv[1], "list")))
        return eprintf("usage: service [status | log | on | off | start | stop | restart NAME] [reload]\n"), 2;
    int fd = -1, table = argc < 2 || !strcmp(argv[1], "list");
    for (int i = 0; i < 20 && fd < 0; i++) { /* (it may just be starting) */
        if (i) sleep_ms(100);
        fd = local_connect("services");
    }
    if (fd < 0) return eprintf("service: services.exe does not run\n"), 1;
    char line[120];
    snprintf(line, sizeof(line), "%s%s%s\n", table ? "table" : argv[1], argc > 2 ? " " : "", argc > 2 ? argv[2] : "");
    fd_write(fd, line, strlen(line));
    size_t len = 0, room = 65536;
    char *text = malloc(room + 1);
    i64 n;
    while (text && len < room && (n = read(fd, text + len, room - len)) > 0) len += (size_t)n;
    if (!text || !len) return eprintf("service: there was no answer\n"), 1;
    text[len] = 0;
    if (text[0] == '-') return eprintf("service: %s", text + 1), 1;
    if (!table) return printf("%s", text + 1), 0;
    int count;
    char **lines = split_lines(text + 1, &count);
    for (int i = 0; i < count; i++) {
        char *part[6] = {lines[i], "", "", "", "", ""};
        for (int k = 1; k < 6; k++) {
            char *tab = strchr(part[k - 1], '\t');
            if (!tab) break;
            *tab = 0;
            part[k] = tab + 1;
        }
        printf("%-14s %-9s %-4s %s\n", part[0], part[1], part[2], part[5]);
    }
    if (!count) printf("There are no services.\n");
    return 0;
}
