// SPDX-License-Identifier: MIT
#ifndef LUOS_NATIVE_SETJMP_H
#define LUOS_NATIVE_SETJMP_H
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned long jmp_buf[8];
int setjmp(jmp_buf) __attribute__((returns_twice));
int _setjmp(jmp_buf) __attribute__((returns_twice));
void longjmp(jmp_buf,int) __attribute__((noreturn));
void _longjmp(jmp_buf,int) __attribute__((noreturn));
#ifdef __cplusplus
}
#endif
#endif
