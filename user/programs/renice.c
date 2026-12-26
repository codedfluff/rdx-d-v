/* renice - change how much a running program matters.
   Usage: renice [-n] NICENESS PID... (-20: before all others, 0: usual,
   19: only what the others leave) */
#include "rdx.h"

int main(int argc, char **argv) {
    int at = 1, failed = 0;
    if (at < argc && !strcmp(argv[at], "-n")) at++;
    if (argc - at < 2) {
        eprintf("usage: renice [-n] NICENESS PID...\n");
        return 2;
    }
    int nice = atoi(argv[at++]);
    for (; at < argc; at++) {
        int pid = atoi(argv[at]), was = pid > 0 ? proc_nice(pid) : 100;
        if (was == 100 || proc_nice_set(pid, nice)) {
            eprintf("renice: there is no program with the number %s\n", argv[at]);
            failed = 1;
        } else {
            printf("%d: %d before, %d now\n", pid, was, proc_nice(pid));
        }
    }
    return failed;
}
