/* crashtest - crash on purpose, in the way asked for: to see that RDX stops
   the program, that everything else goes on, and that the report in
   /crashes says what happened.
   Usage: crashtest null | stack | smash | data | code | divide | thread */
#include "rdx.h"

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
    } else {
        printf("usage: crashtest null | stack | smash | data [heap | stack] | code | divide | thread\n");
        return 1;
    }
    printf("NOT STOPPED\n");
    return 0;
}
