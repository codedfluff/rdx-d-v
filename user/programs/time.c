/* time - how long a program takes: time primes 1000000
   real: by the clock; busy: processor time, of all its threads. */
#include "rdx.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        eprintf("usage: time PROGRAM [arguments]\n");
        return 2;
    }
    u64 from = time_us();
    int pid = spawn_args(argv + 1, 0, 1, 2);
    if (pid < 0) {
        eprintf("time: %s: %s\n", argv[1], pid == SPAWN_NO_PROGRAM ? "no such program" : last_error());
        return 127;
    }
    set_foreground(&pid, 1);
    /* What it used is gone once it has been waited for: look until it is over. */
    u64 busy = 0;
    for (int nap = 1;; nap = nap < 5 ? nap + 1 : 5) {
        proc_info info;
        u64 sum = 0;
        int alive = 0;
        for (int i = 0; proc_list(i, &info) == 0; i++)
            if ((int)info.pid == pid) sum += info.cpu_ms, alive |= info.state != 4;
        if (sum > busy) busy = sum;
        if (!alive) break;
        sleep_ms((u64)nap);
    }
    int code = wait(pid);
    u64 took = (time_us() - from) / 1000;
    eprintf("\nreal  %llu.%03llu s\nbusy  %llu.%03llu s\n", took / 1000, took % 1000, busy / 1000, busy % 1000);
    return code < 0 ? 143 : code;
}
