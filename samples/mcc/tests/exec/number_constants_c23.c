/* The values of numeric constants spelled with C23 digit separators, of
 * binary constants, of hexadecimal floating constants without a period and
 * of decimal floating constants with a leading zero, of octal constants
 * with a separator after their 0 and of constants a line splice cuts, in
 * code and in #if. */
#include <stdio.h>
#include <string.h>

#if 0b101 != 5 || 1'000 != 1000 || 0x1'0 != 16 || 0'10 != 8
#error wrong constant in #if
#endif

#define STRING(x) #x

static unsigned long long bits(double value)
{
    unsigned long long result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

int main(void)
{
    printf("%d %d %d %d %lld\n", 1'000, 0b1'01, 0b101, 07'7, 0xFF'FF'FFLL);
    printf("%d %d %d\n", 0'10, 0'7'7, (int)sizeof(0'37777777777));
    printf("%016llx %016llx %016llx\n", bits(1'0.2'5), bits(1e1'0), bits(0x1.8p1'0));
    printf("%016llx %016llx %016llx\n", bits(0x1p-3), bits(01'9.5), bits(09e1));
    printf("%s %s\n", STRING(1'a), STRING(0x1e+1));
    /* Line splices inside constants. */
    printf("%016llx %016llx %d\n", bits(1e\
5), bits(0x1p\
3), 1\
'000);
    return 0;
}
