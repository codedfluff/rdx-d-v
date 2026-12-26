/* where - where the parts of a program are in its memory: somewhere else
   every time it is started, so that nobody who finds a mistake in a program
   can count on it. (One made by cc in RDX itself cannot be moved: only its
   stack and heap are.)
   Usage: where */
#include "rdx.h"

static int number = 7;
static int *const pointer = &number; /* (an address in the file: it has to be put right) */
static u64 other;

static void thread(void *arg) {
    int here;
    *(u64 *)arg = (u64)&here;
}

int main(void) {
    int here;
    int t = thread_create(thread, &other);
    if (t >= 0) thread_join(t);
    void *shared = shm_open("where-test", 4096);
    shm_unlink("where-test");
    printf("code    %llx\ndata    %llx\nheap    %llx\nstack   %llx\nthread  %llx\nshared  %llx\n", (u64)main, (u64)&number, (u64)malloc(100), (u64)&here, other, (u64)shared);
    if (*pointer != 7) printf("WRONG: an address in the program was not put right\n");
    return *pointer != 7;
}
