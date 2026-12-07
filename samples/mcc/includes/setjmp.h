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
 * to 16 or the most the target's stack gives (8 on SystemZ); _Alignas
 * stands in every language mode. */
#if defined(__MCC_MAX_STACK_ALIGNMENT__) && __MCC_MAX_STACK_ALIGNMENT__ < 16
#define __MCC_JMP_BUF_ALIGNMENT __MCC_MAX_STACK_ALIGNMENT__
#else
#define __MCC_JMP_BUF_ALIGNMENT 16
#endif
typedef struct {
    _Alignas(__MCC_JMP_BUF_ALIGNMENT) unsigned char __bytes[1024];
} jmp_buf[1];

/* Save calling environment */
extern int setjmp(jmp_buf env);

/* Restore calling environment */
extern void longjmp(jmp_buf env, int val);

#endif /* _SETJMP_H */
