/* MCC's <float.h> and <math.h> under HFP, and float constants rounded once
 * to HFP short: tests/tk5/float_limits_driver.c, compiled by GCCMVS (whose
 * float.h is PDPCLIB's), compares each value with its own.
 *   mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o float_limits.s tests/tk5/float_limits.c
 *   run_tk5.py --tk5 DIR run --driver tests/tk5/float_limits_driver.c
 *              --expect tests/tk5/float_limits.expected float_limits.s
 * Constants in data (the tables) and in code (the switches).  The expected
 * output records where the two differ, measured on TK5: PDPCLIB's FLT_DIG
 * is 7 (C11 5.2.4.2.2's formula gives 6); GCCMVS truncates a decimal
 * constant to HFP (0.1f X'40199999', so 0.1f + 0.2f X'404CCCCC'), where
 * MCC rounds to nearest, as HLASM's DC does; DBL_MAX is the largest double
 * HFP long holds, as an IR constant is a double (HFP long's largest has 56
 * significant bits), HUGE_VAL it, PDPCLIB's another value; and 0.4 is the
 * double nearest it, 14 hexadecimal digits holding more bits than that. */

#include <float.h>
#include <math.h>

static const int integers[] = {
    FLT_RADIX, FLT_MANT_DIG, DBL_MANT_DIG, FLT_DIG, DBL_DIG, FLT_MIN_EXP, FLT_MAX_EXP, DBL_MIN_EXP, DBL_MAX_EXP,
    FLT_MIN_10_EXP, FLT_MAX_10_EXP, DBL_MIN_10_EXP, DBL_MAX_10_EXP, FLT_ROUNDS,
};

static const float singles[] = {FLT_MAX, FLT_MIN, FLT_EPSILON, 0.4f, 1e40f, 0.1f + 0.2f, 0.1f};

static const double doubles[] = {DBL_MAX, DBL_MIN, DBL_EPSILON, HUGE_VAL, 0.4, 0.1};

int fltint(int which)
{
    return integers[which];
}

float fltdata(int which)
{
    return singles[which];
}

float fltcode(int which)
{
    switch (which) {
    case 0: return FLT_MAX;
    case 1: return FLT_MIN;
    case 2: return FLT_EPSILON;
    case 3: return 0.4f;
    case 4: return 1e40f;
    case 5: return 0.1f + 0.2f;
    default: return 0.1f;
    }
}

double dbldata(int which)
{
    return doubles[which];
}

double dblcode(int which)
{
    switch (which) {
    case 0: return DBL_MAX;
    case 1: return DBL_MIN;
    case 2: return DBL_EPSILON;
    case 3: return HUGE_VAL;
    case 4: return 0.4;
    default: return 0.1;
    }
}
