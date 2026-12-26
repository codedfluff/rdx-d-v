/* nice - run a program that matters less, or more, than the others.
   Usage: nice [-n NICENESS] PROGRAM [arguments]   (10 if none is given)
   -20: before all others, 0: usual, 19: only what the others leave. On its
   own it says how much this shell matters. */
#include "rdx.h"

int main(int argc, char **argv) {
    int nice = 10, at = 1;
    if (argc == 1) {
        printf("%d\n", proc_nice(0));
        return 0;
    }
    if (!strncmp(argv[at], "-n", 2)) {
        const char *s = argv[at][2] ? argv[at] + 2 : at + 1 < argc ? argv[++at] : "";
        const char *digits = *s == '-' || *s == '+' ? s + 1 : s;
        if (*digits < '0' || *digits > '9') {
            eprintf("nice: -n wants a number, -20 to 19\n");
            return 125;
        }
        nice = atoi(*s == '+' ? digits : s);
        at++;
    }
    if (at >= argc) {
        eprintf("usage: nice [-n NICENESS] PROGRAM [arguments]\n");
        return 125;
    }
    /* What is less important starts like that; the rest is said afterwards
       (a program does not inherit being important). */
    proc_nice_set(0, nice);
    int pid = spawn_args(argv + at, 0, 1, 2);
    if (pid < 0) {
        eprintf("nice: %s: %s\n", argv[at], pid == SPAWN_NO_PROGRAM ? "no such program" : last_error());
        return pid == SPAWN_NO_PROGRAM ? 127 : 126;
    }
    proc_nice_set(pid, nice);
    return wait(pid);
}
