/*
 * MCC Standard Library - setjmp.h
 * Non-local jumps
 */

#ifndef _SETJMP_H
#define _SETJMP_H

/* The C library's setjmp saves the registers its target's ABI preserves
 * into the buffer: 200 bytes on x86-64, 156 on i386, 312 on AArch64, 448 on
 * PowerPC, 656 on PowerPC64, 320 on s390x (glibc), vector registers on 16
 * bytes where the target has them.  One kilobyte holds any of them, aligned
 * as the C library declares its buffer, no more (a frame holding one
 * realigns where that exceeds the stack's alignment): 16 on PowerPC
 * (glibc's __jmp_buf) and Windows x64 (the CRT's SETJMP_FLOAT128), else
 * as the library's register word, an int on Darwin and a long elsewhere.
 * _Alignas stands in every language mode. */
#if defined(__APPLE__)
#define __MCC_JMP_BUF_WORD int
#else
#define __MCC_JMP_BUF_WORD long
#endif
typedef union {
#if defined(__powerpc__) || defined(_WIN64)
    _Alignas(16) unsigned char __bytes[1024];
#else
    unsigned char __bytes[1024];
#endif
    __MCC_JMP_BUF_WORD __word;
} jmp_buf[1];

/* Save calling environment */
extern int setjmp(jmp_buf env);

/* Restore calling environment */
extern void longjmp(jmp_buf env, int val);

#endif /* _SETJMP_H */
