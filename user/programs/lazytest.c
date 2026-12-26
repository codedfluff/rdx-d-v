/* lazytest - memory that comes when it is first touched: is it all there,
   all zeros, once, whoever touches it first? (For the tests.) */
#include "rdx.h"

#define PIECE ((size_t)7 << 20)
#define THREADS 8

static int bad;
static void check(int ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "WRONG", what);
    bad += !ok;
}

static char *shared;
static volatile int go, not_zero;

/* All of them go through the same pages at the same time; each has its own
   byte in every page. A page given twice would lose somebody's. */
static void toucher(void *arg) {
    int me = (int)(i64)arg;
    while (!go) yield();
    for (size_t at = 0; at < PIECE; at += 4096) {
        if (shared[at + 100 + (size_t)me]) __atomic_fetch_add(&not_zero, 1, __ATOMIC_RELAXED);
        shared[at + 100 + (size_t)me] = (char)(me + 1);
    }
    thread_exit();
}

static int deep(int n) { /* 3 KiB of stack for each */
    volatile char room[3000];
    room[0] = (char)n;
    return n ? deep(n - 1) + (room[0] == (char)n) : 0;
}

static volatile int deep_ok;
static void deep_thread(void *arg) {
    (void)arg;
    deep_ok = deep(250) == 250; /* (750 KiB) */
    thread_exit();
}

static char zeros[3 << 20]; /* what the program's file has no bytes for */

int main(int argc, char **argv) {
    if (argc > 1) { /* take all there is, and use all of it */
        size_t got = 0;
        char *p;
        static char *all[4096];
        int n = 0;
        while (n < 4096 && (p = malloc(((size_t)1 << 20) - 64))) all[n++] = p, got++;
        for (int i = 0; i < n; i++)
            for (size_t at = 0; at < ((size_t)1 << 20) - 64; at += 4096) all[i][at] = argv[1][0];
        printf("used all of %llu MiB\n", (u64)got);
        return got > 20 ? 0 : 1;
    }
    for (int round = 0; round < 4; round++) {
        shared = malloc(PIECE); /* (more each time: nothing is given back) */
        if (!shared) {
            printf("too little memory for this test\n");
            return 1;
        }
        int ids[THREADS];
        go = 0;
        for (int i = 0; i < THREADS; i++) ids[i] = thread_create(toucher, (void *)(i64)i);
        go = 1;
        for (int i = 0; i < THREADS; i++) thread_join(ids[i]);
        for (size_t at = 0; at < PIECE; at += 4096)
            for (int i = 0; i < THREADS; i++) not_zero += shared[at + 100 + (size_t)i] != i + 1;
    }
    check(!not_zero, "eight threads touch the same new pages");

    int fds[2];
    char *fresh = malloc((size_t)5 << 20);
    if (!fresh || pipe(fds)) return 1;
    fd_write(fds[1], "through the kernel", 18);
    int n = read(fds[0], fresh + ((size_t)3 << 20) + 4090, 18); /* (over the edge of a page) */
    check(n == 18 && !memcmp(fresh + ((size_t)3 << 20) + 4090, "through the kernel", 18), "the kernel is the first to write");
    check(fd_write(fds[1], fresh + ((size_t)4 << 20), 5000) == 5000, "the kernel is the first to read");
    n = read(fds[0], fresh, 5000);
    int zero = n == 5000;
    for (int i = 0; i < n; i++) zero &= !fresh[i];
    check(zero, "and finds zeros");

    size_t sum = 0;
    for (size_t i = 0; i < sizeof(zeros); i++) sum += (size_t)zeros[i];
    zeros[sizeof(zeros) - 1] = 1;
    check(!sum && zeros[sizeof(zeros) - 1] == 1, "the program's own zeros");

    check(deep(2000) == 2000, "6 MB of the first stack");
    thread_join(thread_create(deep_thread, NULL));
    check(deep_ok, "750 KB of a thread's stack");

    check(wait(spawn("lazytest a", 0, 1)) == 0, "all the memory there is, used to the last byte");
    check(wait(spawn("lazytest b", 0, 1)) == 0, "and once more");
    int one = spawn("lazytest c", 0, 1), two = spawn("lazytest d", 0, 1);
    one = wait(one), two = wait(two);
    check(one >= 0 && two >= 0 && (!one || !two), "two programs at once take what there is");
    printf(bad ? "%d of them WRONG\n" : "all memory checks passed\n", bad);
    return bad != 0;
}
