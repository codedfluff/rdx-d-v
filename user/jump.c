/* jump.c - setjmp and longjmp: back to a place in a function that called
   this one, over everything between. Kept: what a called function has to
   leave alone (rbx, rbp, rdi, rsi, rsp, r12-r15, xmm6-xmm15). */
#include "jump.h"

__attribute__((naked, returns_twice)) int jump_set(jump_place place) {
    __asm__("movq %rbx, 0(%rcx)\n movq %rbp, 8(%rcx)\n movq %rdi, 16(%rcx)\n movq %rsi, 24(%rcx)\n"
            "movq %r12, 32(%rcx)\n movq %r13, 40(%rcx)\n movq %r14, 48(%rcx)\n movq %r15, 56(%rcx)\n"
            "leaq 8(%rsp), %rax\n movq %rax, 64(%rcx)\n movq (%rsp), %rax\n movq %rax, 72(%rcx)\n"
            "movups %xmm6, 80(%rcx)\n movups %xmm7, 96(%rcx)\n movups %xmm8, 112(%rcx)\n movups %xmm9, 128(%rcx)\n"
            "movups %xmm10, 144(%rcx)\n movups %xmm11, 160(%rcx)\n movups %xmm12, 176(%rcx)\n movups %xmm13, 192(%rcx)\n"
            "movups %xmm14, 208(%rcx)\n movups %xmm15, 224(%rcx)\n xorl %eax, %eax\n ret\n");
}

__attribute__((naked, noreturn)) void jump_back(jump_place place, int value) {
    __asm__("movups 80(%rcx), %xmm6\n movups 96(%rcx), %xmm7\n movups 112(%rcx), %xmm8\n movups 128(%rcx), %xmm9\n"
            "movups 144(%rcx), %xmm10\n movups 160(%rcx), %xmm11\n movups 176(%rcx), %xmm12\n movups 192(%rcx), %xmm13\n"
            "movups 208(%rcx), %xmm14\n movups 224(%rcx), %xmm15\n"
            "movq 0(%rcx), %rbx\n movq 8(%rcx), %rbp\n movq 16(%rcx), %rdi\n movq 24(%rcx), %rsi\n"
            "movq 32(%rcx), %r12\n movq 40(%rcx), %r13\n movq 48(%rcx), %r14\n movq 56(%rcx), %r15\n"
            "movl %edx, %eax\n testl %eax, %eax\n jnz 1f\n incl %eax\n1: movq 64(%rcx), %rsp\n jmpq *72(%rcx)\n");
}
