/* Conversions to unsigned of values from 2^31 up raise no invalid exception
 * under FENV_ACCESS: the i386 SSE2 conversion compares with 2^31 before the
 * signed conversion that would overflow; values below 2^31, and 2^32 - 1,
 * convert exactly either way. */
#include <stdio.h>

/* <fenv.h>'s calls, declared here (MCC ships no <fenv.h>), and the C
 * library's FE_INVALID (glibc's bits/fenv.h: bit 29 of the FPSCR on
 * PowerPC, bit 0 elsewhere). */
int feclearexcept(int excepts);
int fetestexcept(int excepts);
#if defined(__powerpc__)
#define INVALID (1 << 29)
#else
#define INVALID 1
#endif

#pragma STDC FENV_ACCESS ON

static volatile double doubles[] = { 0.0, 1.5, 2147483647.0, 2147483648.0, 3000000000.75, 4294967295.0 };
static volatile float floats[] = { 0.0f, 2.5f, 2147483648.0f, 3000000000.0f, 4294967040.0f };

int main(void)
{
    for (int i = 0; i < 6; i++) {
        feclearexcept(INVALID);
        unsigned value = (unsigned)doubles[i];
        int invalid = fetestexcept(INVALID) != 0;
        printf("double %d: %u invalid %d\n", i, value, invalid);
    }
    for (int i = 0; i < 5; i++) {
        feclearexcept(INVALID);
        unsigned value = (unsigned)floats[i];
        int invalid = fetestexcept(INVALID) != 0;
        printf("float %d: %u invalid %d\n", i, value, invalid);
    }
    return 0;
}
