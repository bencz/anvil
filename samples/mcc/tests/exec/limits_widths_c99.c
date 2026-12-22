/* <limits.h> follows the target's integer widths: long is 64 bits on LP64
 * targets and 32 bits elsewhere; long long is 64 bits everywhere. */
#include <limits.h>
#include <stdio.h>

int main(void)
{
    long long_max = LONG_MAX;
    long long_min = LONG_MIN;
    unsigned long ulong_max = ULONG_MAX;
    printf("long bits %d\n", (int)(sizeof(long) * CHAR_BIT));
    printf("long %ld %ld %lu\n", LONG_MAX, LONG_MIN, ULONG_MAX);
    printf("long max ok %d\n", long_max + 0 == LONG_MAX && (unsigned long)long_max == ULONG_MAX / 2);
    printf("long min ok %d\n", long_min == -long_max - 1 && long_min < 0);
    printf("ulong max wraps %d\n", ulong_max + 1 == 0);
    printf("llong %lld %lld %llu\n", LLONG_MAX, LLONG_MIN, ULLONG_MAX);
    printf("llong wraps %d\n", (unsigned long long)LLONG_MAX + 1 == (unsigned long long)LLONG_MIN);
    printf("int %d %d %u\n", INT_MAX, INT_MIN, UINT_MAX);
    return 0;
}
