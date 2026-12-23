/* The CPU macros the target's compilers predefine and its C library's
 * headers read (glibc's fenv.h, fpu_control.h and sys/ucontext.h on m68k:
 * the FPU's registers and modes where __HAVE_68881__ or __mcffpu__ says
 * the CPU has one), the same as the reference compiler's for an FPU model.
 * Elsewhere none is defined by either compiler. */
#include <stdio.h>

int main(void)
{
#if defined(__HAVE_68881__)
    puts("68881 FPU");
#endif
#if defined(__mcoldfire__)
    puts("ColdFire");
#endif
#if defined(__mcffpu__)
    puts("ColdFire FPU");
#endif
#if defined(__m68k__) && !defined(__mcoldfire__) && !defined(__HAVE_68881__)
    puts("680x0 without an FPU");
#endif
    puts("done");
    return 0;
}
