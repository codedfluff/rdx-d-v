/* waittest - waiting without asking again and again: locks and conditions
   between threads, poll for a process, and that a wait ends on time. */
#include "rdx.h"

static int bad;
static void check(int ok, const char *what) {
    printf("%s: %s\n", ok ? "ok" : "WRONG", what);
    bad += !ok;
}

static mutex_t lock;
static cond_t news;
static volatile int counter, turn, awake, ready;

static void adder(void *arg) {
    (void)arg;
    for (int i = 0; i < 20000; i++) {
        mutex_lock(&lock);
        int was = counter;
        if (i % 1000 == 0) yield(); /* (the others find it taken) */
        counter = was + 1;
        mutex_unlock(&lock);
    }
    thread_exit();
}

/* Four that take turns, 2000 times round. */
static void turns(void *arg) {
    int me = (int)(i64)arg;
    for (int i = 0; i < 2000; i++) {
        mutex_lock(&lock);
        while (turn % 4 != me) cond_wait(&news, &lock);
        turn++;
        cond_wake(&news);
        mutex_unlock(&lock);
    }
    thread_exit();
}

static void sleeper(void *arg) {
    (void)arg;
    mutex_lock(&lock);
    ready++;
    while (!awake) cond_wait(&news, &lock);
    mutex_unlock(&lock);
    thread_exit();
}

static u64 used(void) { /* processor time of this program so far, in ms */
    proc_info p;
    u64 ms = 0;
    for (int i = 0; proc_list(i, &p) == 0; i++)
        if ((int)p.pid == getpid()) ms += p.cpu_ms;
    return ms;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        sleep_ms((u64)atoi(argv[1]));
        return 5;
    }
    int ids[8];
    for (int i = 0; i < 8; i++) ids[i] = thread_create(adder, NULL);
    for (int i = 0; i < 8; i++) thread_join(ids[i]);
    check(counter == 160000, "eight threads and one lock");

    u64 began = time_us();
    for (int i = 0; i < 4; i++) ids[i] = thread_create(turns, (void *)(i64)i);
    for (int i = 0; i < 4; i++) thread_join(ids[i]);
    check(turn == 8000, "four threads take turns");
    printf("(%llu us for each turn)\n", (time_us() - began) / 8000);

    for (int i = 0; i < 8; i++) ids[i] = thread_create(sleeper, NULL);
    while (ready < 8) sleep_ms(1);
    u64 before = used();
    sleep_ms(500);
    u64 cost = used() - before;
    check(cost < 5, "eight that wait cost nothing");
    mutex_lock(&lock);
    awake = 1;
    cond_wake(&news);
    mutex_unlock(&lock);
    for (int i = 0; i < 8; i++) thread_join(ids[i]);
    check(1, "and all wake up");

    mutex_lock(&lock);
    began = time_us();
    int r;
    while ((r = cond_wait_for(&news, &lock, 50)) == 0 && time_us() - began < 1000000) {}
    u64 took = time_us() - began;
    mutex_unlock(&lock);
    check(r == -1 && took >= 50000 && took < 80000, "a wait with a limit ends on time");

    int pid = spawn("waittest 200", 0, 1), fds[2];
    pipe(fds);
    pollfd p[2] = {{fds[0], POLLIN, 0}, {pid, POLLPROC, 0}};
    began = time_us();
    int n = poll(p, 2, 50);
    check(n == 0, "poll: the process still runs");
    n = poll(p, 2, 5000);
    took = time_us() - began;
    check(n == 1 && !p[0].revents && p[1].revents == POLLPROC && took > 150000 && took < 400000, "poll: it has ended");
    check(wait(pid) == 5, "and its exit code is still there");
    fd_write(fds[1], "x", 1);
    check(poll(p, 1, 5000) == 1 && p[0].revents == POLLIN, "poll: a pipe");

    printf(bad ? "%d of them WRONG\n" : "all waiting checks passed\n", bad);
    return bad != 0;
}
