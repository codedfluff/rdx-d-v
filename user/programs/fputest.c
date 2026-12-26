/* fputest - do new programs and threads start with clean floating point
   registers? It fills its own (x87 and SSE) with numbers and ends, again
   and again; those that start on the same memory must not see any of it. */
#include "rdx.h"

static int dirty(void) { /* what is in use at the start, before anything else */
    struct { unsigned short control, status, tag, op; u64 ip, dp; unsigned mxcsr, mask; unsigned char st[128], xmm[256], rest[96]; } __attribute__((aligned(16))) now;
    __asm__ volatile("fxsave64 %0" : "=m"(now));
    int bad = 0;
    if (now.control != 0x37F) bad |= 1;
    if (now.status) bad |= 2;
    if (now.tag & 0xFF) bad |= 4;
    if ((now.mxcsr & ~0x3Fu) != 0x1F80) bad |= 8;
    return bad;
}

static void fill(void) {
    __asm__ volatile("fninit\nfld1\nfldpi\nfld1\nfldpi\nfld1\nfldpi\nfld1\nfldpi\n");
    for (int i = 0; i < 3; i++) yield(); /* (so that it is on the kernel's stack) */
}

static volatile int threads_bad;
static void in_thread(void *arg) {
    (void)arg;
    if (dirty()) __sync_fetch_and_or(&threads_bad, dirty());
    fill();
    thread_exit();
}

static volatile int in_handler = -1;
static void handler(int signal) {
    (void)signal;
    in_handler = dirty();
    __asm__ volatile("fninit\nfldz\npxor %%xmm7, %%xmm7\n" : : : "xmm7");
}

/* A handler in the middle of a calculation: it starts clean, and what it
   interrupted goes on with its own. */
static int handler_right(void) {
    double x = 0, y = 0, two = 2;
    signal(SIGHUP, handler);
    int me = getpid();
    __asm__ volatile("fninit\nfld1\nfldpi\n");
    kill(me, SIGHUP);
    for (int i = 0; i < 100 && in_handler < 0; i++) yield();
    __asm__ volatile("fmull %2\nfstpl %0\nfstpl %1\n" : "=m"(x), "=m"(y) : "m"(two));
    return !in_handler && x > 6.2831853 && x < 6.2831854 && y == 1;
}

int main(int argc, char **argv) {
    int seen = dirty();
    if (argc > 1) {
        (void)argv;
        fill();
        return seen;
    }
    int bad = 0;
    if (!handler_right()) {
        printf("a signal handler: registers wrong (%d)\n", in_handler);
        return 1;
    }
    for (int i = 0; i < 200; i++) {
        int r = wait(spawn("fputest child", 0, 1));
        if (r) bad++, seen |= r;
        thread_join(thread_create(in_thread, NULL));
    }
    if (bad || threads_bad) printf("%d of 200 programs started with dirty registers (%d), threads: %d\n", bad, seen, threads_bad);
    else printf("200 programs and 200 threads started with clean registers\n");
    return bad || threads_bad;
}
