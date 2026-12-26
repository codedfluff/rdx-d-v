/* timeout - stop a program that takes too long: timeout 5 ping 1.1.1.1
   The time is in seconds (1.5 too), or with s, m or h behind it. It ends
   with 124 if the program had to be stopped. -k: do not ask it first. */
#include "rdx.h"

static int pid, ask, stopped;
static u64 limit;

static void watch(void *unused) {
    (void)unused;
    sleep_ms(limit);
    stopped = 1;
    kill(pid, ask ? 15 : 9);
    sleep_ms(2000);
    kill(pid, 9);
}

int main(int argc, char **argv) {
    int from = 1;
    ask = 1;
    if (argc > 1 && !strcmp(argv[1], "-k")) ask = 0, from = 2;
    if (argc < from + 2) {
        eprintf("usage: timeout [-k] SECONDS PROGRAM [arguments]\n");
        return 125;
    }
    const char *s = argv[from];
    u64 ms = 0, part = 1000;
    for (; *s >= '0' && *s <= '9'; s++) ms = ms * 10 + (u64)(*s - '0') * 1000;
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++) ms += (u64)(*s - '0') * (part /= 10);
    if (*s == 'm') ms *= 60, s++;
    else if (*s == 'h') ms *= 3600, s++;
    else if (*s == 's') s++;
    if (*s || s == argv[from]) {
        eprintf("timeout: %s is no time\n", argv[from]);
        return 125;
    }
    pid = spawn_args(argv + from + 1, 0, 1, 2);
    if (pid < 0) {
        eprintf("timeout: %s: %s\n", argv[from + 1], pid == SPAWN_NO_PROGRAM ? "no such program" : last_error());
        return 127;
    }
    set_foreground(&pid, 1);
    limit = ms;
    if (ms) thread_create(watch, NULL);
    int code = wait(pid);
    exit(stopped ? 124 : code < 0 ? 143 : code);
}
