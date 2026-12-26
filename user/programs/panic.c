/* panic - make the kernel panic on purpose, to see what that looks like.
   The machine stops; you will need to restart it.
   Usage: panic          just that
          panic stack    have the kernel use up its stack: what is below it
                         is not mapped, so that is noticed at once
          panic read     have it read this program's memory by accident, and
          panic run      run it: the processor stops both (SMAP, SMEP) */
#include "rdx.h"

/* (a function that only returns 42) */
__attribute__((naked)) static void code(void) { __asm__("movl $42, %eax\n\tretq"); }

int main(int argc, char **argv) {
    const char *how = argc > 1 ? argv[1] : "";
    int op = !strcmp(how, "stack") ? 3 : !strcmp(how, "read") ? 4 : !strcmp(how, "run") ? 5 : 2;
    unsigned long long answer;
    /* (with the AC flag set, which would allow the reading if it stayed) */
    __asm__ volatile("pushfq\n\torq $0x40000, (%%rsp)\n\tpopfq\n\tint $0x80\n\tpushfq\n\tandq $~0x40000, (%%rsp)\n\tpopfq"
                     : "=a"(answer)
                     : "a"(58LL), "D"((long long)op), "S"(code), "d"(0LL)
                     : "rcx", "r8", "r9", "r10", "r11", "memory", "cc");
    printf("the kernel did it and got %llx: this processor does not stop it (see: cat /proc/cpuinfo)\n", answer);
    return 1;
}
