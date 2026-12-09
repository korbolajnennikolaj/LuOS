// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// setjmp.h — the minimal setjmp/longjmp of the ring-3 script runtime.
//
// Lua uses setjmp/longjmp for its error handling (ldo.c).  The freestanding
// RMI libc has none, and the two functions are trivial on x86-64: the
// callee-saved registers, the stack pointer and the return address.

#ifndef LUOS_SETJMP_H
#define LUOS_SETJMP_H

typedef unsigned long jmp_buf[8];

int setjmp(jmp_buf buf);
void longjmp(jmp_buf buf, int val) __attribute__((noreturn));

#endif
