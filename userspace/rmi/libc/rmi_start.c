// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_start.c — freestanding entry point for RMI servants.
//
// A servant is a static ELF executable that the kernel starts as a
// ring-3 process (argv = { path, space name }). The System V ABI puts
// argc at the top of the stack, followed by argv[0..argc-1] and a NULL
// terminator. We align the stack, call main() and leave through the
// exit syscall — no C runtime, no Linux ABI.

#include "rmi_sys.h"

extern int main(int argc, char **argv);

__attribute__((naked)) void _start(void) {
    /* Basic asm (no operands): registers are written with a single '%'.
     * argc sits at the top of the stack, argv follows it. */
    __asm__ volatile(
        "xor %rbp, %rbp\n"
        "mov (%rsp), %rdi\n"  /* argc */
        "lea 8(%rsp), %rsi\n" /* argv */
        "and $-16, %rsp\n"
        "call main\n"
        "mov %eax, %edi\n"
        "mov $60, %eax\n" /* exit(2), same number the kernel already uses */
        "syscall\n"
        "1: jmp 1b\n");
}
