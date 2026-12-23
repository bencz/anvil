/* Under #pragma STDC FENV_ACCESS ON (at file scope, opening a block of the
 * function, then DEFAULT) a subtraction or a product the condition skips
 * raises no exception flag.  ANVIL speculates no FP arithmetic in either
 * setting, so this checks the flags at run time; which functions the pragma
 * reaches, fenv_access_pragma.c in test-codegen. */
#include <stdio.h>

/* <fenv.h>'s calls, declared here (MCC ships no <fenv.h>), and the C
 * library's FE_INEXACT, which differs by target (glibc's bits/fenv.h): the
 * skipped operations are inexact.  One sticky flag, as PowerPC's
 * fetestexcept reports every FPSCR bit of its mask, the result class a
 * compare sets too. */
int feclearexcept(int excepts);
int fetestexcept(int excepts);
#if defined(__powerpc__)
#define INEXACT (1 << 25)
#elif defined(__aarch64__)
#define INEXACT 16
#else
#define INEXACT 0x20
#endif

#pragma STDC FENV_ACCESS ON
static double wrap_strict(double y)
{
    return y > 100.0 ? y - 100.0 : y;
}

static float halve_strict(float y)
{
    return y > 1.0f ? y * 0.5f : y;
}
#pragma STDC FENV_ACCESS DEFAULT

static double wrap_block(double y)
{
    {
#pragma STDC FENV_ACCESS ON
        return y > 100.0 ? y - 100.0 : y;
    }
}

static double wrap(double y)
{
    return y > 100.0 ? y - 100.0 : y;
}

static int raised(void)
{
    return fetestexcept(INEXACT) != 0;
}

int main(void)
{
    volatile double tiny = 1e-300, big = 250.5;
    volatile float small = 1.5e-45f;
    feclearexcept(INEXACT);
    double value = wrap_strict(tiny);
    printf("strict %g raised %d\n", value, raised());
    feclearexcept(INEXACT);
    value = wrap_strict(big);
    printf("strict %g raised %d\n", value, raised());
    feclearexcept(INEXACT);
    float half = halve_strict(small);
    printf("halve %g raised %d\n", (double)half, raised());
    feclearexcept(INEXACT);
    value = wrap_block(tiny);
    printf("block %g raised %d\n", value, raised());
    printf("default %g %g\n", wrap(tiny), wrap(big));
    return 0;
}
