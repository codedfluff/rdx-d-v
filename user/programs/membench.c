/* membench - how long memory takes: starting programs, starting threads,
   asking for memory without using it, using it, and page after page of a
   piece that is used only here and there. */
#include "rdx.h"

static volatile int ran; /* (what is started shows that it ran) */
static void count(void *arg) {
    (void)arg;
    ran++;
    thread_exit();
}

static u64 began;
static void start(void) { began = time_us(); }
static void done(const char *what, int times) {
    u64 us = time_us() - began;
    printf("%-34s %8llu us each\n", what, us / (u64)times);
}

int main(int argc, char **argv) {
    if (argc > 1) return argv[1][0]; /* (started by itself, below) */
    start();
    for (int i = 0; i < 100; i++) {
        int pid = spawn("membench x", 0, 1);
        if (pid <= 0) return 1;
        if (wait(pid) != 'x') {
            printf("a program did not run\n");
            return 1;
        }
    }
    done("a program, start to end", 100);
    start();
    for (int i = 0; i < 200; i++) {
        int t = thread_create(count, NULL);
        if (t <= 0) return 1;
        thread_join(t);
        if (ran != i + 1) {
            printf("a thread did not run\n");
            return 1;
        }
    }
    done("a thread, start to end", 200);
    size_t big = 64u << 20;
    start();
    char *p = malloc(big);
    if (!p) return 1;
    done("64 MiB asked for", 1);
    start();
    for (size_t i = 0; i < big; i += 4096) p[i] = 1;
    done("and every page of it used", 1);
    start();
    for (size_t i = 0; i < big; i += 4096) p[i] = 2;
    done("and used again", 1);
    start();
    int bad = 0;
    for (size_t i = 0; i < big; i += 4096) bad += p[i] != 2 || p[i + 1] != 0;
    done("and checked", 1);
    if (bad) printf("%d pages were not zero at first\n", bad);
    return bad != 0;
}
