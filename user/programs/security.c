/* security - who logged in, what sudo was used for, whose password or account
   was changed, what was refused, and which settings of the system changed.
   Usage: sudo security            all of it, the newest at the end
          sudo security NAME       only what one person did
          sudo security --refused  only what was refused
   Logins, sudo, passwords and accounts are in /etc/security.log (when it is
   longer than 256 KB it becomes security.log.old, and a new one begins). The
   files that were refused and the settings are only kept until RDX is started
   again. A refused file is mostly harmless: "du" or "find" looking into a
   folder that is somebody else's. */
#include "accounts.h"

typedef struct { char *text; u64 order; } entry;
static entry *all;
static int count, room;

static void add(const char *line, u64 order) {
    if (count == room) {
        entry *more = realloc(all, sizeof(entry) * (size_t)(room ? room * 2 : 256));
        if (!more) return;
        all = more, room = room ? room * 2 : 256;
    }
    if ((all[count].text = malloc(strlen(line) + 1)) == NULL) return;
    strcpy(all[count].text, line);
    all[count++].order = order;
}
static u64 number(char **p) {
    u64 n = 0;
    while (**p >= '0' && **p <= '9') n = n * 10 + (u64)(*(*p)++ - '0');
    while (**p == ' ') (*p)++;
    return n;
}
/* (from "2026-12-27 21:03:11": only for the order, so months may all have 31 days) */
static u64 rank(const char *t) {
    u64 v[6] = {0};
    for (int i = 0; i < 6 && *t; i++, t += *t != 0) for (; *t >= '0' && *t <= '9'; t++) v[i] = v[i] * 10 + (u64)(*t - '0');
    return ((((v[0] * 12 + v[1]) * 31 + v[2]) * 24 + v[3]) * 60 + v[4]) * 60 + v[5];
}
static void logged(const char *path) {
    char *text = read_all(path, NULL);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (strlen(line) > 20) add(line, rank(line));
        line = end ? end + 1 : NULL;
    }
    free(text);
}

int main(int argc, char **argv) {
    if (user_id() != 0) return eprintf("security: only the system can see this (sudo security)\n"), 1;
    int refused = argc > 1 && !strcmp(argv[1], "--refused");
    const char *who = argc > 1 && !refused ? argv[1] : NULL;
    logged(SECURITY_LOG ".old");
    logged(SECURITY_LOG);
    char *text = read_all("/proc/refused", NULL);
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n'), *p = line, name[32], now[24], out[700];
        if (end) *end = 0;
        u64 when = number(&p), times = number(&p), user = number(&p);
        char *kind = p, *program = strchr(p, ' '), *what = program ? strchr(program + 1, ' ') : NULL;
        if (what) {
            *program++ = 0, *what++ = 0;
            format_time(when, now);
            snprintf(out, sizeof(out), strcmp(kind, "file") ? "%s %s setting: %s (%s)" : "%s %s refused: %s (%s)", now, account_name((int)user, name), what, program);
            if (times > 1) snprintf(out + strlen(out), sizeof(out) - strlen(out), ", %d times", (int)times);
            add(out, rank(now));
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    for (int gap = count / 2; gap; gap /= 2) /* by time */
        for (int i = gap; i < count; i++)
            for (int k = i; k >= gap && all[k].order < all[k - gap].order; k -= gap) {
                entry t = all[k];
                all[k] = all[k - gap], all[k - gap] = t;
            }
    int shown = 0;
    for (int i = 0; i < count; i++) {
        const char *name = all[i].text + 20;
        size_t n = who ? strlen(who) : 0;
        if (who && (strncmp(name, who, n) || name[n] != ' ')) continue;
        if (refused && !strstr(name, " refused: ") && !strstr(name, "wrong password")) continue;
        printf("%s\n", all[i].text), shown++;
    }
    if (!shown) printf("There is nothing.\n");
    return 0;
}
