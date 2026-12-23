// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_setjmp.S — setjmp/longjmp for the ring-3 native runtime (x86-64).
//
// jmp_buf[8]: rbx, rbp, r12, r13, r14, r15, rsp, rip.
// The return address of setjmp is at (%rsp) on entry; the restored stack
// pointer is the one after the return, so that longjmp lands as if setjmp
// had returned a second time.

    .text
    .globl setjmp, _setjmp, __sigsetjmp
    .type setjmp, @function
    .type _setjmp, @function
    .type __sigsetjmp, @function
/* There is no POSIX signal-mask subsystem in the native RMI profile. */
__sigsetjmp:
_setjmp:
setjmp:
    movq %rbx, 0(%rdi)
    movq %rbp, 8(%rdi)
    movq %r12, 16(%rdi)
    movq %r13, 24(%rdi)
    movq %r14, 32(%rdi)
    movq %r15, 40(%rdi)
    leaq 8(%rsp), %rax
    movq %rax, 48(%rdi)
    movq (%rsp), %rax
    movq %rax, 56(%rdi)
    xorl %eax, %eax
    ret

    .globl longjmp, _longjmp, siglongjmp, __longjmp_chk
    .type longjmp, @function
    .type _longjmp, @function
    .type siglongjmp, @function
    .type __longjmp_chk, @function
/* Checked GNU entry refuses a jump to an already-unwound downward stack. */
__longjmp_chk:
    movq 48(%rdi), %rax
    cmpq %rsp, %rax
    jb __stack_chk_fail
    testq $7, %rax
    jnz __stack_chk_fail
siglongjmp:
_longjmp:
longjmp:
    testl %esi, %esi
    jnz 1f
    movl $1, %esi
1:
    movl %esi, %eax
    movq 0(%rdi), %rbx
    movq 8(%rdi), %rbp
    movq 16(%rdi), %r12
    movq 24(%rdi), %r13
    movq 32(%rdi), %r14
    movq 40(%rdi), %r15
    movq 48(%rdi), %rsp
    movq 56(%rdi), %rcx
    jmp *%rcx

    .section .note.GNU-stack,"",@progbits
