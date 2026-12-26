/* schedtest - how well the processors are shared: how late a program that
   mostly waits gets its turn while others are busy, and how much each of
   the busy ones gets.
   Usage: schedtest */
#include "rdx.h"

static void sort(u64 *v, int n) {
    for (int i = 1; i < n; i++) {
        u64 x = v[i];
        int k = i;
        while (k > 0 && v[k - 1] > x) v[k] = v[k - 1], k--;
        v[k] = x;
    }
}

/* Wakes every 5 ms, and does a little: like a program showing something. */
static u64 lateness(const char *what) {
    static u64 late[400];
    u64 next = time_us() + 5000;
    for (int i = 0; i < 400; i++) {
        sleep_until_us(next);
        u64 now = time_us();
        late[i] = now - next;
        for (volatile int k = 0; k < 20000; k++) {}
        next += 5000;
        if (next < time_us()) next = time_us() + 5000;
    }
    sort(late, 400);
    printf("%-26s late by %5llu us mostly, %6llu in the worst 5 of 100, %6llu at most\n", what, late[200], late[380], late[399]);
    return late[380];
}

/* A busy program: counts until the time is up, and says how far it got. */
static int busy(u64 end) {
    u64 n = 0;
    while (time_us() < end) {
        for (volatile int k = 0; k < 1000; k++) {}
        n++;
    }
    return (int)(n / 100);
}

/* Busy programs, two for each processor, the first half (or the first one)
   favoured: how many times as much each of those gets. */
static int share(int nice, int front) {
    int half = front ? 1 : cpu_count(), all = cpu_count() * 2, pids[128];
    if (all > 128) all = 128;
    u64 much = 0, little = 0;
    for (int i = 0; i < all; i++) {
        pids[i] = spawn("schedtest 1000", 0, 1);
        if (i >= half && nice) proc_nice_set(pids[i], nice);
    }
    if (front) proc_front(pids[0]);
    for (int i = 0; i < all; i++) *(i < half ? &much : &little) += (u64)wait(pids[i]);
    return (int)(much * 100 / (u64)half * (u64)(all - half) / (little ? little : 1));
}

int main(int argc, char **argv) {
    if (argc > 1) return busy(time_us() + (u64)atoi(argv[1]) * 1000);
    lateness("alone:");
    int pids[64];
    for (int i = 0; i < 24; i++) pids[i] = spawn("schedtest 2500", 0, 1);
    sleep_ms(100);
    u64 late = lateness("with 24 busy programs:");
    int least = 1 << 30, most = 0;
    for (int i = 0; i < 24; i++) {
        int n = wait(pids[i]);
        if (n < least) least = n;
        if (n > most) most = n;
    }
    printf("the busy ones did %d to %d\n", least, most);
    int equal = share(0, 0), more = share(10, 0), front = share(0, 1);
    printf("a share for equals: %d%%, against niceness 10: %d%%, for the one looked at: %d%%\n", equal, more, front);
    int ok = late < 3000 && most < least * 2 && equal > 70 && equal < 140 && more > 400 && front > 140;
    printf(ok ? "the processors are shared well\n" : "the processors are NOT shared well\n");
    return !ok;
}
