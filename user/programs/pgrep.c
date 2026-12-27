/* pgrep - the numbers of the running programs whose names fit a pattern.
   pkill (the same program under its other name) ends them.
   Usage: pgrep [-l] [-x] PATTERN     -l names too   -x the whole name
          pkill [-9] [-x] PATTERN */
#include "pattern.h"

int main(int argc, char **argv) {
    int ends = !strcmp(program_name(), "pkill"), names = 0, whole = 0, number = 15, found = 0;
    const char *text = NULL, *why;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) names = 1;
        else if (!strcmp(argv[i], "-x")) whole = 1;
        else if (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9') number = atoi(argv[i] + 1);
        else text = argv[i];
    }
    if (!text) {
        eprintf("usage: %s [-x] PATTERN\n", program_name());
        return 2;
    }
    pattern *p = pattern_new(text, PATTERN_EXTENDED, &why);
    if (!p) {
        eprintf("%s: %s: %s\n", program_name(), text, why);
        return 2;
    }
    /* All of them first: one that is ended may be started again at once, and
       that new one is not meant. */
    static proc_info all[2048];
    int count = 0;
    while (count < 2048 && proc_list(count, &all[count]) == 0) count++;
    unsigned last = 0;
    for (int i = 0; i < count; i++) {
        proc_info info = all[i];
        if (!info.user || info.state == 4 || info.pid == last || (int)info.pid == getpid()) continue;
        char name[28];
        strcpy(name, info.name);
        size_t n = strlen(name);
        if (n > 4 && !strcmp(name + n - 4, ".exe")) name[n -= 4] = 0;
        pattern_span at[PATTERN_GROUPS];
        if (!pattern_find(p, name, n, 0, at) || (whole && (at[0].from || at[0].to != (i64)n))) continue;
        last = info.pid;
        if (ends) found |= kill((int)info.pid, number) == 0;
        else {
            found = 1;
            printf(names ? "%u %s\n" : "%u\n", info.pid, name);
        }
    }
    return !found;
}
