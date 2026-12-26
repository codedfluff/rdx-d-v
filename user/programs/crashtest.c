/* crashtest - crash on purpose, in the way asked for: to see that RDX stops
   the program, that everything else goes on, and that the report in
   /crashes says what happened.
   Usage: crashtest null | stack | smash | data | code | divide | thread
          crashtest in PROGRAM        crash that one, from inside it
          crashtest memory [SECONDS]  take all there is, and keep it that long
          crashtest window [SECONDS]  a window that stops answering for that
                                      long at a key press (0: for good) */
#include "gui.h"

/* (volatile and noinline: the compiler must not see through any of it) */
static volatile int zero;
static volatile int sink;
static char *volatile nowhere;

__attribute__((noinline)) static void third_function(int v) {
    nowhere[v] = 1;
    sink++;
}

__attribute__((noinline)) static void second_function(int v) {
    char room[300];
    for (int i = 0; i < 300; i++) room[i] = (char)(v + i);
    third_function(room[v + 5] - room[v + 5]);
    sink += room[7];
}

__attribute__((noinline)) static void first_function(int v) {
    second_function(v + 1);
    sink++;
}

__attribute__((noinline)) static int calls_itself(int n) {
    if (zero) return 0;
    volatile char room[200];
    room[n & 127] = (char)n;
    return calls_itself(n + 1) + room[n & 63];
}

__attribute__((noinline)) static void writes_too_much(int n) {
    char room[16];
    char *volatile p = room;
    for (int i = 0; i < n; i++) p[i] = 'A';
    sink += room[3];
}

static void in_a_thread(void *arg) { first_function(*(int *)arg); }

int main(int argc, char **argv) {
    const char *how = argc > 1 ? argv[1] : "";
    int arg = 1;
    if (!strcmp(how, "null")) first_function(1);
    else if (!strcmp(how, "stack")) sink = calls_itself(0);
    else if (!strcmp(how, "smash")) writes_too_much(200);
    else if (!strcmp(how, "divide")) sink = 5 / zero;
    else if (!strcmp(how, "data")) { /* memory with data in it must not run */
        static unsigned char data[16] = {0xC3}; /* ret */
        unsigned char *heap = malloc(16), stack[16] = {0xC3};
        void (*volatile run)(void);
        heap[0] = 0xC3;
        if (argc > 2 && !strcmp(argv[2], "heap")) run = (void (*)(void))heap;
        else if (argc > 2 && !strcmp(argv[2], "stack")) run = (void (*)(void))stack;
        else run = (void (*)(void))data;
        run();
        printf("DATA RAN AS CODE\n");
    } else if (!strcmp(how, "code")) {
        *(volatile unsigned char *)first_function = 0xC3;
        printf("CODE WAS CHANGED\n");
    } else if (!strcmp(how, "thread")) {
        thread_join(thread_create(in_a_thread, &arg));
    } else if (!strcmp(how, "in") && argc > 2) {
        static const unsigned char bad[] = {0x31, 0xC0, 0x89, 0x00}; /* xor eax, eax; mov [rax], eax */
        proc_info p;
        int pid = -1;
        for (int i = 0; proc_list(i, &p) == 0; i++) /* (the last one: of two desktops, the real one) */
            if (p.user && !strncmp(p.name, argv[2], strlen(argv[2]))) pid = (int)p.pid;
        u64 there = proc_alloc(pid, sizeof(bad), MEM_WRITE | MEM_RUN);
        if (pid < 0 || !there || proc_write(pid, there, bad, sizeof(bad)) < 0 || proc_thread(pid, there, 0) < 0) {
            printf("crashtest: %s\n", last_error());
            return 1;
        }
        return 0;
    } else if (!strcmp(how, "memory")) {
        int mb = 0, window = argc > 3;
        gui_window *w = window ? gui_window_new(200, 80, "Hoarder") : NULL;
        for (char *piece; (piece = malloc(1 << 20)) != NULL; mb++) memset(piece, 1, 1 << 20);
        printf("got %d MB, then no more: %s\n", mb, last_error());
        gui_message m;
        for (u64 until = uptime_ms() + (u64)(argc > 2 ? atoi(argv[2]) : 0) * 1000; uptime_ms() < until;)
            if (w) gui_next(&m, 200);
            else sleep_ms(50);
        return 0;
    } else if (!strcmp(how, "window")) {
        gui_window *w = gui_window_new(320, 160, "Crashtest");
        gui_message m;
        int seconds = argc > 2 ? atoi(argv[2]) : 0;
        if (!w) return 1;
        fill_rect(&w->pixels, 0, 0, 320, 160, 0x8FC0E8);
        gui_update(w, 0, 0, 320, 160);
        while (gui_next(&m, -1) >= 0) {
            if (m.type == MSG_CLOSE) return 0;
            if (m.type != MSG_KEY) continue;
            for (u64 until = uptime_ms() + (u64)seconds * 1000; !seconds || uptime_ms() < until;) sleep_ms(20);
        }
        return 0;
    } else {
        printf("usage: crashtest null | stack | smash | data [heap | stack] | code | divide | thread | in PROGRAM | memory [SECONDS] | window [SECONDS]\n");
        return 1;
    }
    printf("NOT STOPPED\n");
    return 0;
}
