/* memtest - tries the calls for other programs' memory (proc_read and the
   rest in rdx.h) on a second copy of itself, which it changes in every way
   there is, up to breaking it.
   Usage: memtest */
#include "rdx.h"

/* The two copies are the same program, so these are equally far from the
   start of it in both (THERE: where one is in the other copy). */
static volatile int score = 100;
static const volatile int locked = 5;
__attribute__((noinline)) static int answer(void) { return 42; }
static int (*volatile ask)(void) = answer;

static void set_score(void *value) { score = (int)(i64)value; }

/* The other copy: for each letter it is sent, it says what it sees. */
static int target(void) {
    char c;
    while (read(0, &c, 1) == 1) {
        if (c == '+') score++; /* (crashes if that was made read-only) */
        int seen[3] = {score, locked, ask()};
        fd_write(1, seen, sizeof(seen));
    }
    return 0;
}

static u64 moved;
#define THERE(p) ((u64)(p) + moved)
static int to, from, failures, seen[3];

static void look(char c) {
    memset(seen, 0, sizeof(seen));
    fd_write(to, &c, 1);
    for (size_t at = 0; at < sizeof(seen);) {
        i64 n = read(from, (char *)seen + at, sizeof(seen) - at);
        if (n <= 0) return;
        at += (size_t)n;
    }
}

static void expect(const char *what, int good) {
    printf("%s: %s\n", what, good ? "ok" : "WRONG");
    if (!good) {
        printf("  (%s)\n", last_error());
        failures++;
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--target")) return target();
    int in[2], out[2];
    if (pipe(in) < 0 || pipe(out) < 0) return 1;
    int pid = spawn("memtest --target", in[0], out[1]);
    if (pid < 0) return 1;
    close(in[0]);
    close(out[1]);
    to = in[1];
    from = out[0];
    look('?'); /* (it is up and running) */
    moved = proc_base(pid) - proc_base(0);
    expect("it is somewhere else", proc_base(pid) && moved && proc_base(99999) == 0);

    int value = 0;
    expect("read", proc_read(pid, THERE(&score), &value, 4) == 4 && value == 100);
    value = 777;
    int five = 6;
    expect("write", proc_write(pid, THERE(&score), &value, 4) == 4 && proc_write(pid, THERE(&locked), &five, 4) == 4 && (look('?'), seen[0] == 777 && seen[1] == 6));
    expect("this copy is as it was", score == 100 && locked == 5);
    unsigned char code[] = {0xB8, 99, 0, 0, 0, 0xC3}; /* mov eax, 99; ret */
    expect("write code", proc_write(pid, THERE(answer), code, sizeof(code)) == sizeof(code) && (look('?'), seen[2] == 99) && answer() == 42);

    volatile int *shown = proc_map(pid, THERE(&score), sizeof(int));
    expect("map", shown && *shown == 777);
    if (shown) {
        *shown = 5;
        look('+');
        expect("both see each change", seen[0] == 6 && *shown == 6);
    }

    /* A thread over there: in the program's own function, then in code
       brought along, which returns 7 to nobody. */
    int thread = proc_thread(pid, THERE(set_score), 1234);
    for (int i = 0; i < 100 && shown && *shown != 1234; i++) sleep_ms(10);
    expect("thread", thread > 0 && shown && *shown == 1234);
    unsigned char more[] = {0xC7, 0x01, 0x2E, 0x16, 0, 0, 0xC3}; /* mov dword [rcx], 5678; ret */
    u64 there = proc_alloc(pid, sizeof(more), MEM_WRITE | MEM_RUN);
    int good = there && proc_write(pid, there, more, sizeof(more)) == sizeof(more) && proc_thread(pid, there, THERE(&score)) > 0;
    for (int i = 0; i < 100 && shown && *shown != 5678; i++) sleep_ms(10);
    look('?');
    expect("thread in new memory", good && seen[0] == 5678);

    mem_region r = {0};
    int found = 0, code_found = 0, count = 0;
    for (u64 at = 0; proc_region(pid, at, &r) == 0 && count < 10000; at = r.start + r.len, count++) {
        if (THERE(&score) - r.start < r.len) found = (r.rights & MEM_WRITE) && !(r.rights & MEM_RUN);
        if (THERE(answer) - r.start < r.len) code_found = (r.rights & MEM_RUN) && !(r.rights & MEM_WRITE);
    }
    expect("list", found && code_found && count > 3);

    /* What is not the program's stays out of reach: the kernel above all. */
    int refused = 1;
    static const u64 NOT_THERE[] = {0, 0x1000, 0x100000, 0x200000, 0xFEE00000, 376ull << 30, 1ull << 47, ~0ull - 8, ~0ull};
    for (size_t i = 0; i < sizeof(NOT_THERE) / sizeof(NOT_THERE[0]); i++) {
        if (proc_read(pid, NOT_THERE[i], &value, 4) != -1 || proc_write(pid, NOT_THERE[i], &value, 4) != -1) refused = 0;
        if (proc_map(pid, NOT_THERE[i], 4) || proc_protect(pid, NOT_THERE[i], 4, MEM_WRITE | MEM_RUN) != -1 || proc_thread(pid, NOT_THERE[i], 0) != -1) refused = 0;
        if (proc_read(pid, THERE(&score), (void *)NOT_THERE[i], 4) != -1 || proc_region(pid, 0, (void *)NOT_THERE[i]) != -1) refused = 0;
    }
    if (proc_read(99999, (u64)&score, &value, 4) != -1 || proc_map(pid, THERE(&score), ~0ull) || proc_alloc(pid, ~0ull, MEM_WRITE)) refused = 0;
    expect("the kernel is out of reach", refused);

    /* This program's own memory: code made while it runs. In a big piece
       too, where the kernel uses 2 MiB pages and has to split one. */
    unsigned char *big = malloc(8 << 20), *own = big ? big + (4 << 20) : NULL;
    good = 0;
    if (own) {
        memset(big, 1, 8 << 20);
        memcpy(own, code, sizeof(code));
        good = proc_protect(0, (u64)own, sizeof(code), MEM_RUN) == 0 && ((int (*)(void))own)() == 99 && proc_protect(0, (u64)own, sizeof(code), MEM_WRITE) == 0;
        for (size_t i = 0; good && i < 8 << 20; i++)
            if (i - (4 << 20) >= sizeof(code) && big[i] != 1) good = 0;
        memset(big, 2, 8 << 20);
    }
    expect("code made while running", good);

    /* The font that all programs have the same one of: nobody changes it. */
    unsigned char *font = shm_find("boot:notosanscjk-regular.ttc", 1 << 20);
    good = font && !memcmp(font, "ttcf", 4) && proc_protect(0, (u64)font, 4096, MEM_WRITE) == -1 && proc_protect(0, (u64)font, 4096, MEM_RUN) == -1
        && proc_write(0, (u64)font, "bad!", 4) == -1 && file_read("/readme.txt", font, 4) <= 0 && !memcmp(font, "ttcf", 4);
    expect("a font in memory once is only read", good && shm_unlink("boot:notosanscjk-regular.ttc") == -1 && !shm_find("boot:nothing", 1) && shm_close(font) == 0);

    /* Break it: it cannot write its own score any more. */
    expect("protect", proc_protect(pid, THERE(&score), 4, 0) == 0);
    look('+');
    close(to);
    expect("the broken one crashes, alone", wait(pid) == CRASHED);
    expect("what was mapped is still there", shown && *shown == 5678);
    expect("unmap", proc_unmap((void *)shown) == 0 && proc_read(0, (u64)shown, &value, 4) == -1);
    printf(failures ? "memtest: %d wrong\n" : "memtest: all good\n", failures);
    return failures != 0;
}
