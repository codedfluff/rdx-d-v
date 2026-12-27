/* kill - send a signal to a process.
   Usage: kill [-signal] <pid>...
   The default signal, 15 (terminate), asks the program to stop: it may
   clean up first, or even refuse. -9 (kill) cannot be caught or refused.
   -2 (interrupt) is what Ctrl+C sends. -STOP stops a program for now,
   -CONT lets it go on. A process ID below 0 is a whole job. */
#include "rdx.h"

static int number_of(const char *name) {
    static const struct {
        const char *name;
        int number;
    } NAMES[] = {{"HUP", 1}, {"INT", 2}, {"KILL", 9}, {"TERM", 15}, {"CONT", 18}, {"STOP", 19}, {"TSTP", 20}};
    if (!strncmp(name, "SIG", 3)) name += 3;
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++)
        if (!strcmp(NAMES[i].name, name)) return NAMES[i].number;
    return atoi(name);
}

int main(int argc, char **argv) {
    int number = SIGTERM, failed = 0, targets = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && i == 1) {
            number = number_of(argv[i] + 1);
            if (number < 1 || number > 31) {
                eprintf("kill: %s is not a signal (use INT, TERM, KILL, STOP or CONT)\n", argv[i]);
                return 1;
            }
            continue;
        }
        targets++;
        if (kill(atoi(argv[i]), number) != 0) {
            eprintf("kill: %s: %s\n", argv[i], last_error());
            failed = 1;
        }
    }
    if (!targets) {
        eprintf("usage: kill [-signal] <pid>...   (signals: INT, TERM, KILL, STOP, CONT)\n");
        return 1;
    }
    return failed;
}
