/*
 * Clang (23.1.8) miscompiles va_arg of an 8-aligned aggregate on 32-bit
 * PowerPC SVR4 once the argument registers are spent.
 *
 * The ABI passes an aggregate by reference: the caller copies it and passes
 * a 4-byte pointer, here in the overflow area (pad and seven ints fill r3 to
 * r10, the eighth int is the overflow area's first word, the pointer its
 * second, 77 its third).  Clang's caller places them so.  Clang's va_arg
 * rounds the overflow pointer up to the aggregate's alignment (8) before
 * reading the pointer, a 4-byte word, so it reads 77 as the pointer and the
 * program faults.  Expected output: 80.
 *
 * With seven ints instead of eight (the pointer then on an 8-byte boundary)
 * or with an aggregate aligned to 4 (`struct { int a, b, c; }`), the output
 * is right.
 *
 * Command (SYSROOT: a Debian powerpc-linux-gnu sysroot holding
 * usr/powerpc-linux-gnu and usr/lib/gcc-cross/powerpc-linux-gnu):
 *
 *   clang --target=powerpc-linux-gnu --sysroot=$SYSROOT -fuse-ld=lld -static -O2 clang_ppc32_va_arg.c -o va
 *   qemu-ppc-static ./va
 *
 * Every level -O0 to -O2 faults (SIGSEGV), and so does a dynamic link.
 *
 * Fixed upstream by llvm-project PR #246992 (commit 5efa7272, on clang's
 * main branch after 23.1.8, not in release/23.x): nothing to report.
 * tests/run_qemu.py's HOST_REFERENCE keeps its PPC32 run on the host's
 * reference while clang 23.1.8 is the reference compiler.
 */
#include <stdarg.h>
#include <stdio.h>

typedef struct {
    long long a, b;
} pair_t;

__attribute__((noinline)) static unsigned consume(int pad, ...)
{
    va_list ap;
    va_start(ap, pad);
    for (int i = 0; i < 8; i++)
        (void)va_arg(ap, int);
    pair_t t = va_arg(ap, pair_t);
    int k = va_arg(ap, int);
    va_end(ap);
    return (unsigned)(t.a + t.b + k);
}

int main(void)
{
    pair_t t = {1, 2};
    printf("%u\n", consume(0, 1, 2, 3, 4, 5, 6, 7, 8, t, 77));
    return 0;
}
