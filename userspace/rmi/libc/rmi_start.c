// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_start.c — freestanding entry point for RMI servants.
//
// A servant is a static ELF executable that the kernel starts as a
// ring-3 process (argv = { path, space name }). The System V ABI puts
// argc at the top of the stack, followed by argv[0..argc-1] and a NULL
// terminator. We align the stack, call main() and leave through the
// RMI doorbell — no C runtime, no Linux ABI.

#include "rmi_sys.h"

extern int main(int argc, char **argv);
extern char **environ __attribute__((weak));
extern void rmi_run_atexit(void) __attribute__((weak));

__attribute__((noreturn)) void rmi_start_main(int argc, char **argv) {
    if (&environ) environ = argv + argc + 1;
    int code = main(argc, argv);
    if(rmi_run_atexit)rmi_run_atexit();
    rmi_exit(code);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "xor %rbp, %rbp\n"
        "mov (%rsp), %rdi\n"
        "lea 8(%rsp), %rsi\n"
        "and $-16, %rsp\n"
        "call rmi_start_main\n"
        "1: jmp 1b\n");
}
