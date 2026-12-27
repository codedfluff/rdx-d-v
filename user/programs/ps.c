/* ps - list the tasks the kernel is running: programs and its own threads.
   Usage: ps [-l]
   -l also says what each one waits for: a key, a pipe or connection, a
   program (or thread) to end, the network, the disk, several things at once,
   or a lock another thread has. */
#include "rdx.h"

int main(int argc, char **argv) {
    static const char *const states[] = TASK_STATES, *const waits[] = WAIT_NAMES;
    int more = argc > 1 && !strcmp(argv[1], "-l");
    proc_info p;
    if (argc > 1 && !more) { eprintf("usage: ps [-l]\n"); return 2; }
    printf(" PID  TID  STATE     CORE  RING  CPU(s)  %sNAME\n", more ? "WAITS FOR       " : "");
    for (int i = 0; proc_list(i, &p) == 0; i++) {
        printf("%4u %4u  %-8s", p.pid, p.tid, states[p.state > 5 ? 4 : p.state]);
        if (p.cpu >= 0) printf("  %4d", p.cpu);
        else printf("     -");
        printf("  %4d  %3llu.%02llu  ", p.user ? 3 : 0, p.cpu_ms / 1000, p.cpu_ms % 1000 / 10);
        if (more) printf("%-16s", p.waits < sizeof(waits) / sizeof(waits[0]) ? waits[p.waits] : "");
        printf("%s\n", p.name);
    }
    return 0;
}
