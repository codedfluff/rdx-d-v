/* callstorm - ask the kernel for things at random: any system call, with
   numbers and addresses that make sense, almost make sense, or none at all.
   Whatever a program asks for, RDX must go on, and get back all the program
   had once it is gone.
   Usage: callstorm programs [SECONDS] [SEED]    start damaged program files
          callstorm [SECONDS] [SEED] [-v | -t]     (-v: print the calls, -t: how long they took)

   Programs that do the calls are started again and again, each in a terminal
   of its own, and stopped after a while. They stay away from what would harm
   others although it works as it should: turning the machine off, stopping
   the kernel on purpose, taking the screen, other programs, files outside
   FOLDER, other machines, noise. */
#include "rdx.h"

#define FOLDER "/tmp/callstorm"
#define ROOM 65536
#define CALLS 100

/* What names and addresses are chosen from is read-only, so that no call can
   write a file name into it that was not meant. */
static const char *const FILES[] = {FOLDER "/a", FOLDER "/b", FOLDER "/dir", FOLDER "/dir/c", FOLDER "/dir/deep/d", FOLDER "/../callstorm/e",
    FOLDER "/a/not-a-folder", FOLDER "/", FOLDER "/\xff\xfe", FOLDER "/con:*?", FOLDER "/dir/./b",
    FOLDER "/a-name-that-is-longer-than-the-names-that-files-usually-have-and-then-goes-on-for-quite-a-while-after-that-"
           "a-name-that-is-longer-than-the-names-that-files-usually-have-and-then-goes-on-for-quite-a-while-after-that-"
           "a-name-that-is-longer-than-the-names-that-files-usually-have-and-then-goes-on-for-quite-a-while-after-that"};
static const char *const READABLE[] = {"/", "/proc", "/proc/crash-0", "/proc/self", "/bin", "/bin/hello.exe", "", ".", "..", "hello.exe", "/nothing/here"};
static const char *const NAMES[] = {"callstorm-a", "callstorm-b", "", "callstorm=x", "callstorm-a-very-long-name-that-goes-on-for-more-than-sixty-four-letters-in-all"};
static const char *const COMMANDS[] = {"true", "hello", "echo a b c", "no-such-program", "", "   ", "\"", "true \"a", "/bin", FOLDER "/a"};
static const char *const HOSTS[] = {"127.0.0.1", "", "1.2.3", "300.1.1.1", "callstorm.invalid", "..", "-"};
static const unsigned char IPS[][4] = {{127, 0, 0, 1}, {0, 0, 0, 0}, {192, 0, 2, 1}};
static const char QUIET[ROOM] = {0};

static u64 seed;
static int mine[2]; /* this program: whom Ctrl+C in a terminal may go to */
static unsigned char room[ROOM + (4 << 20)] __attribute__((aligned(4096))); /* (4 MB more: answers go past the end) */
static volatile u64 *made; /* (shared: how many calls so far) */

static u64 any(void) { /* xorshift: the same calls again for the same seed, but for what threads do to each other */
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed * 0x2545F4914F6CDD1Dull;
}
static u64 below(u64 n) { return (any() >> 20) % n; }
#define ONE_OF(list) ((i64)(list)[below(sizeof(list) / sizeof((list)[0]))])

static i64 nowhere(void) { /* addresses that are not the program's */
    static const u64 PLACES[] = {0, 1, 8, 0x1000, 0xFFF, 0x100000, 0xFEE00000, 0x7FFFFFFFFFFF, 0x7FFFFFFFF000, 0x800000000000, 0xFFFF800000000000,
        0xFFFFFFFFFFFFFFFF, 0xFFFFFFFFFFFFF000, 0xFFFFFFFF80000000, 0x8000000000, 0x7FFFFFFFFF};
    return below(4) ? ONE_OF(PLACES) : (i64)any();
}
static i64 number(void) {
    static const i64 ODD[] = {0, 1, 2, 3, 4, 7, 8, 16, 63, 64, 65, 255, 256, 4095, 4096, 4097, 65535, 65536, 65537, 1 << 20, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x100000000,
        -1, -2, -4096, 0x7FFFFFFFFFFFFFFF, -0x7FFFFFFFFFFFFFFF - 1, 0x4000000000000000, 0x2000000000000001, 0x1FFFFFFFFFFFFFFF, 0x3FFFFFFFFFFFFFFF};
    return below(3) ? ONE_OF(ODD) : below(2) ? (i64)below(300) : (i64)any();
}
static i64 size(void) { return below(3) ? (i64)below(5000) : number(); }
static i64 fd(void) { return below(8) ? (i64)below(24) : number(); }
static i64 buffer(void) { return !below(8) ? nowhere() : (i64)room + (below(2) ? (i64)below(ROOM) : !below(4) ? ROOM - 1 : 0); }
static i64 text(const char *const *list, int n) { return below(10) ? (i64)list[below((u64)n)] : nowhere(); }
#define TEXT(list) text(list, (int)(sizeof(list) / sizeof((list)[0])))
static i64 me_or_nobody(void) { static const i64 PIDS[] = {0, -1, 0x7FFFFFFF, 0x80000000, 0xFFFFFF}; return below(2) ? getpid() : ONE_OF(PIDS); }

static void thread_body(void *arg);
static void nothing(int signal) { (void)signal; }

static void one_call(int talk) {
    i64 n = below(40) ? (i64)below(86) : number(), a = below(2) ? number() : buffer(), b = below(2) ? number() : buffer(), c = below(2) ? size() : buffer(), d = below(2) ? size() : buffer(), e = size();
    switch (n) {
    case 0: case 13: if (below(20)) return; break;
    case 53: case 58: case 65: return; /* power, stopping the kernel on purpose, the screen */
    case 44: if (below(20)) return; break; /* (back from a signal that never came) */
    case 3: a = below(3) ? (i64)below(20) : number(); if (below(4)) return; break;
    case 80: a = below(3) ? (i64)time_us() + (i64)below(9999) : number(); if (below(4)) return; break;
    case 6: if (below(2)) a = (i64)below(100000) - 50000; break;
    case 7: a = below(2) ? TEXT(READABLE) : TEXT(FILES); b = buffer(); c = size(); break;
    case 8: a = TEXT(FILES); b = buffer(); c = size(); break;
    case 12: a = below(6) ? (i64)thread_body : nowhere(); break;
    case 14: a = below(2) ? gettid() + (i64)below(5) : number(); break;
    case 1: a = buffer(); b = size(); break;
    case 17: case 18: case 38: a = fd(); b = buffer(); c = size(); break;
    case 20: a = 3 + (i64)below(30); break;
    case 30: case 32: case 35: case 37: case 54: case 63: case 68: a = fd(); break;
    case 21: case 64: a = TEXT(COMMANDS); b = below(2) ? -1 : fd(); c = below(2) ? -1 : fd(); d = below(2) ? -1 : fd(); if (below(6)) return; break;
    case 22: a = below(2) ? me_or_nobody() : number(); break;
    case 23: a = TEXT(NAMES); b = below(4) ? size() : number(); break;
    case 24: case 66: case 67: a = TEXT(NAMES); break;
    case 26: case 41: a = TEXT(FILES); break;
    case 40: a = TEXT(FILES); break;
    case 42: a = TEXT(FILES); b = (i64)below(2); break;
    case 28: a = TEXT(HOSTS); b = buffer(); break;
    case 29: if (below(6)) return; /* (each is work for the other side, too) */
    case 59: a = below(10) ? (i64)IPS[below(3)] : nowhere(); break;
    case 34: a = fd(); b = below(10) ? (i64)IPS[below(3)] : nowhere(); break;
    case 43: a = below(3) ? (i64)nothing : below(2) ? 0 : nowhere(); break;
    case 45: a = me_or_nobody(); b = below(2) ? 2 : number(); if (below(3)) return; break;
    case 46: case 47: a = TEXT(NAMES); if (n == 47) b = below(2) ? TEXT(READABLE) : buffer(); break;
    case 50: a = below(2) ? TEXT(READABLE) : TEXT(FILES); b = buffer(); break;
    case 56: b = below(5) ? (i64)below(4) : number(); a = b ? TEXT(FILES) : TEXT(READABLE); break;
    case 61: b = below(2) ? (i64)below(70) : number(); a = buffer(); c = below(3) ? (i64)below(30) : number(); break;
    case 55: a = below(8) ? (i64)mine : nowhere(); b = below(4) ? (i64)below(3) : number(); break;
    case 70: a = fd(); b = below(8) ? (i64)mine : nowhere(); c = below(4) ? (i64)below(3) : number(); break;
    case 72: a = (i64)below(8); if (a == 1) c = below(4) ? (i64)QUIET : nowhere(), d = size(); break; /* (all of it silent) */
    case 73: a = TEXT(FILES); b = TEXT(FILES); c = below(3) ? (i64)below(3) : number(); if (c == 2) b = number(); break;
    case 74: a = me_or_nobody(); break;
    case 75: /* memory of programs: this one, or none */
        a = below(20) ? (i64)below(9) : number();
        b = a == 5 ? (below(2) ? number() : buffer()) : me_or_nobody();
        if (a == 0 || a == 1) c = buffer(), d = buffer(), e = size();
        else if (a == 2) c = size(), d = (i64)below(4);
        else if (a == 3) c = buffer(), d = size(), e = (i64)below(4) | 1;
        else if (a == 6) c = below(6) ? (i64)thread_body : nowhere();
        if (a == 1 || a == 3) d = a == 1 ? d : (i64)below(ROOM); /* (what is chosen from stays read-only) */
        break;
    case 76: case 77: a = fd(); b = number(); c = (i64)below(4); if (n == 77 && b > 1 << 26 && b < (i64)1 << 40) b = 5000; break; /* (not all of the disk) */
    case 78: if (below(10)) return; break;
    case 81: a = me_or_nobody(); b = (i64)below(4); if (b == 2) return; break;
    case 82: a = buffer() & (below(8) ? -4 : -1); b = below(2) ? *(int *)room : number(); c = below(3) ? (i64)below(9999) : number(); break;
    case 83: a = buffer() & -4; break;
    case 84:
        a = below(12) ? (i64)below(6) : number();
        b = (a >= 2 && a <= 4) || below(3) ? TEXT(FILES) : TEXT(READABLE); /* (nothing outside the folder is changed, and no link leads out of it) */
        c = a == 4 ? TEXT(FILES) : a == 2 ? (i64)below(010000) : a == 3 ? number() : buffer();
        d = a == 3 ? number() : size();
        break;
    case 85: /* who it works for; now and then it becomes somebody else, for good */
        a = below(12) ? (i64)below(6) : number();
        if (a == 3 && below(10)) return;
        break;
    }
    if ((n == 2 || n == 22 || n == 27 || n == 28 || n == 30 || n == 32 || n == 35 || n == 68 || n == 14 || n == 18) && below(12)) return; /* (these wait) */
    if (talk) {
        char line[200];
        int len = snprintf(line, sizeof(line), "%d: %lld(%llx, %llx, %llx, %llx, %llx)\n", gettid(), n, a, b, c, d, e);
        fd_write(2, line, (size_t)len);
    }
    __sync_fetch_and_add(made, 1);
    u64 start = time_us();
    syscall5(n, a, b, c, d, e);
    if ((u64)n < CALLS) {
        __sync_fetch_and_add(&made[1 + n], time_us() - start);
        __sync_fetch_and_add(&made[1 + CALLS + n], 1);
    }
}

static void thread_body(void *arg) {
    (void)arg;
    for (;;) one_call(0);
}

static int storm(int talk) { /* one of the programs that do it */
    signal(SIGINT, nothing);
    mine[0] = mine[1] = getpid();
    for (int i = 0; i < ROOM; i++) room[i] = (unsigned char)any();
    if (below(2)) for (int i = 0; i < 2; i++) thread_create(thread_body, NULL);
    for (;;) one_call(talk);
}

static void clear_folder(void) { /* (it may be gone, or a file by now) */
    file_delete(FOLDER);
    syscall(42, (i64)FOLDER, 1, 0);
}

/* Programs the storm started may wait for ever: for a pipe of which they have
   both ends themselves. End those that were not there before. */
static void end_children(unsigned newer_than) {
    proc_info p;
    for (int more = 1; more;) { /* (the list changes as they go) */
        more = 0;
        for (int i = 0; proc_list(i, &p) == 0; i++)
            if (p.user && p.state != 4 && p.pid > newer_than && (!strcmp(p.name, "hello.exe") || !strcmp(p.name, "echo.exe") || !strcmp(p.name, "true.exe")))
                more |= !kill((int)p.pid, SIGKILL);
    }
}

/* Damaged program files: what loads them must refuse them, or start them, but
   never stumble. Their code is replaced: all it does is to end the program. */
static unsigned get32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
static void put32(unsigned char *p, unsigned v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24); }

static int damaged_programs(int seconds) {
    static unsigned char whole[1 << 20], bad[1 << 20];
    static const unsigned char ENDS[4] = {0x31, 0xC0, 0xCD, 0x80}; /* xor eax, eax; int 0x80 */
    i64 len = file_read("/bin/hello.exe", whole, sizeof(whole));
    if (len < 1024 || len > (i64)sizeof(whole)) len = file_read("/hello.exe", whole, sizeof(whole));
    if (len < 1024 || len > (i64)sizeof(whole)) return printf("there is no hello.exe to start from\n"), 1;
    unsigned pe = get32(whole + 60), sections = whole[pe + 6], table = pe + 24 + whole[pe + 20], relocations = 0;
    for (unsigned i = 0; i < sections; i++) {
        unsigned char *s = whole + table + i * 40;
        unsigned at = get32(s + 20), size = get32(s + 16);
        if (get32(s + 36) & 0x20000000)
            for (unsigned k = 0; k < size && at + k < (u64)len; k++) whole[at + k] = ENDS[k & 3];
        if (!memcmp(s, ".reloc", 6)) relocations = at;
    }
    int tries = 0, started = 0;
    mkdir(FOLDER);
    setenv("CRASH_REPORT", "no");
    for (u64 end = uptime_ms() + (u64)seconds * 1000; uptime_ms() < end; tries++) {
        memcpy(bad, whole, (size_t)len);
        i64 left = below(12) ? len : (i64)below((u64)len + 1);
        for (int n = tries ? 1 + (int)below(6) : 0; n > 0; n--) {
            unsigned at = below(4) || !relocations ? (below(5) ? pe + (unsigned)below(table + sections * 40 - pe) : (unsigned)below(1024)) : relocations + (unsigned)below(256);
            if (at + 4 > (u64)len) continue;
            if (below(2)) bad[at] = (unsigned char)any();
            else put32(bad + (at & ~3u), below(3) ? (unsigned)number() : get32(bad + (at & ~3u)) + (unsigned)below(9) * 4096 - 16384);
        }
        if (file_write(FOLDER "/bad.exe", bad, (size_t)left)) return printf("cannot write: %s\n", last_error()), 1;
        int pid = spawn(FOLDER "/bad.exe", -1, -1);
        if (pid <= 0) {
            if (!tries) return printf("the whole one does not start: %s\n", last_error()), 1;
            continue;
        }
        started++;
        pollfd p = {pid, POLLPROC, 0};
        if (poll(&p, 1, 300) == 0) kill(pid, SIGKILL);
        wait(pid);
    }
    clear_folder();
    int child = spawn("true", -1, -1);
    if (child < 0 || wait(child)) return printf("programs do not start any more\n"), 1;
    printf("%d damaged program files, %d of them started: RDX goes on\n", tries, started);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "programs")) {
        seed = argc > 3 ? (u64)atoi(argv[3]) * 0x9E3779B97F4A7C15ull | 1 : time_us() * 0x9E3779B97F4A7C15ull | 1;
        return damaged_programs(argc > 2 ? atoi(argv[2]) : 10);
    }
    int talk = argc > 1 ? !strcmp(argv[argc - 1], "-t") + 2 * !strcmp(argv[argc - 1], "-v") : 0, seconds = argc > 1 ? atoi(argv[1]) : 10;
    seed = argc > 2 && atoi(argv[2]) ? (u64)atoi(argv[2]) * 0x9E3779B97F4A7C15ull : time_us() * 0x9E3779B97F4A7C15ull | 1;
    char shared[32];
    if (argc > 3 && !strcmp(argv[1], "storm")) {
        seconds = 0;
        made = shm_open(argv[3], 4096);
        return made ? storm(talk) : 1;
    }
    if (seconds < 1) seconds = 10;
    snprintf(shared, sizeof(shared), "storm-%d", getpid());
    made = shm_open(shared, 4096);
    if (!made) return 1;
    setenv("CRASH_REPORT", "no");
    job_lead(1); /* (one that asks to have its job stopped stops itself, not all of us) */
    clear_folder();
    mkdir(FOLDER);
    enum { SIDES = 6 };
    int pid[SIDES] = {0}, terminal[SIDES], programs = 0;
    u64 until[SIDES], end = uptime_ms() + (u64)seconds * 1000;
    static char out[4096];
    for (int running = 1; running;) {
        running = 0;
        for (int i = 0; i < SIDES; i++) {
            if (pid[i]) {
                i64 got = recv_nb(terminal[i], out, sizeof(out) - 1);
                if (talk > 1 && got > 0) fd_write(1, out, (size_t)got);
                pollfd p = {pid[i], POLLPROC, 0};
                if (uptime_ms() < until[i] && poll(&p, 1, 0) == 0) {
                    if (!below(50)) fd_write(terminal[i], "x\r\x03", 3);
                    running = 1;
                    continue;
                }
                kill(pid[i], SIGKILL);
                wait(pid[i]);
                close(terminal[i]);
                pid[i] = 0;
            }
            if (uptime_ms() > end) continue;
            int ends[2];
            char command[100];
            if (pty_open(ends)) continue;
            snprintf(command, sizeof(command), "callstorm storm %d %s%s", (int)(any() >> 34) | 1, shared, talk > 1 ? " -v" : "");
            pid[i] = spawn_fds(command, ends[1], ends[1], ends[1]);
            close(ends[1]);
            if (pid[i] < 0) pid[i] = 0, close(ends[0]);
            else {
                terminal[i] = ends[0];
                until[i] = uptime_ms() + 100 + below(900);
                programs++;
                running = 1;
            }
        }
        sleep_ms(10);
    }
    /* All of it is over: is everything still there? */
    u64 calls = *made;
    if (talk) { /* what took how long (waiting is counted too) */
        for (int i = 0; i < CALLS; i++)
            if (made[1 + CALLS + i]) printf("call %d: %llu times, %llu us each\n", i, made[1 + CALLS + i], made[1 + i] / made[1 + CALLS + i]);
    }
    end_children((unsigned)getpid());
    shm_close((void *)made);
    shm_unlink(shared);
    for (int i = 0; i < 5; i++) shm_unlink(NAMES[i]);
    int bad = 0;
    char back[8] = "";
    clear_folder();
    if (mkdir(FOLDER)) bad = 1, printf("the folder cannot be made again: %s\n", last_error());
    if (file_write(FOLDER "/after", "whole", 5) || file_read(FOLDER "/after", back, 8) != 5 || memcmp(back, "whole", 5)) bad = 1, printf("files do not work any more\n");
    clear_folder();
    int child = spawn("true", -1, -1);
    if (child < 0 || wait(child)) bad = 1, printf("programs do not start any more\n");
    printf("%llu calls by %d programs: %s\n", calls, programs, bad ? "RDX IS DAMAGED" : "RDX goes on");
    return bad;
}
