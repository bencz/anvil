#include <stdio.h>
#include <string.h>
#include <float.h>
#include <math.h>

int fltint(int which);
float fltdata(int which);
float fltcode(int which);
double dbldata(int which);
double dblcode(int which);

static const char *intnames[] = {
    "FLT_RADIX", "FLT_MANT_DIG", "DBL_MANT_DIG", "FLT_DIG", "DBL_DIG",
    "FLT_MIN_EXP", "FLT_MAX_EXP", "DBL_MIN_EXP", "DBL_MAX_EXP",
    "FLT_MIN_10_EXP", "FLT_MAX_10_EXP", "DBL_MIN_10_EXP",
    "DBL_MAX_10_EXP", "FLT_ROUNDS"
};

static const int integers[] = {
    FLT_RADIX, FLT_MANT_DIG, DBL_MANT_DIG, FLT_DIG, DBL_DIG,
    FLT_MIN_EXP, FLT_MAX_EXP, DBL_MIN_EXP, DBL_MAX_EXP,
    FLT_MIN_10_EXP, FLT_MAX_10_EXP, DBL_MIN_10_EXP, DBL_MAX_10_EXP,
    FLT_ROUNDS
};

static const char *fltnames[] = {
    "FLT_MAX", "FLT_MIN", "FLT_EPSILON", "0.4f", "1e40f", "0.1f+0.2f",
    "0.1f"
};

static const char *dblnames[] = {
    "DBL_MAX", "DBL_MIN", "DBL_EPSILON", "HUGE_VAL", "0.4", "0.1"
};

static void image(char *out, const void *value, int size)
{
    const unsigned char *bytes = value;
    int i;
    for (i = 0; i < size; i++)
        sprintf(out + 2 * i, "%02X", bytes[i]);
}

static void compare(const char *what, const char *name,
                    const void *mine, const void *theirs, int size)
{
    /* OK when MCC's value is GCCMVS's, else both images. */
    char a[17], b[17];
    if (memcmp(mine, theirs, size) == 0) {
        printf("ANVIL %s %s OK\n", what, name);
        return;
    }
    image(a, mine, size);
    image(b, theirs, size);
    printf("ANVIL %s %s mcc %s gcc %s\n", what, name, a, b);
}

int main(void)
{
    float singles[7];
    double doubles[6];
    float f;
    double d;
    int i, n;
    singles[0] = FLT_MAX;
    singles[1] = FLT_MIN;
    singles[2] = FLT_EPSILON;
    singles[3] = 0.4f;
    singles[4] = 1e40f;
    singles[5] = 0.1f + 0.2f;
    singles[6] = 0.1f;
    doubles[0] = DBL_MAX;
    doubles[1] = DBL_MIN;
    doubles[2] = DBL_EPSILON;
    doubles[3] = HUGE_VAL;
    doubles[4] = 0.4;
    doubles[5] = 0.1;
    for (i = 0; i < 14; i++) {
        n = fltint(i);
        compare("int", intnames[i], &n, &integers[i], sizeof n);
    }
    for (i = 0; i < 7; i++) {
        f = fltdata(i);
        compare("data", fltnames[i], &f, &singles[i], sizeof f);
        f = fltcode(i);
        compare("code", fltnames[i], &f, &singles[i], sizeof f);
    }
    for (i = 0; i < 6; i++) {
        d = dbldata(i);
        compare("data", dblnames[i], &d, &doubles[i], sizeof d);
        d = dblcode(i);
        compare("code", dblnames[i], &d, &doubles[i], sizeof d);
    }
    printf("ANVIL done\n");
    return 0;
}
