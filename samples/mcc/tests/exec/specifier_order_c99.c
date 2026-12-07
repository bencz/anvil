/* Declaration specifiers in any order (C11 6.7p2 and C99 alike): type
 * qualifiers after the type (char, void, _Bool, a struct, a typedef name),
 * the storage class after the type or a qualifier, and a function
 * specifier anywhere. */
#include <stdio.h>

struct point {
    int x, y;
};
typedef int count_t;

char const *greeting = "specifiers";
void const *nothing;
const static int limit = 3;
int static extra = 4;
_Bool const flag = 1;
struct point const origin = {5, 6};
count_t const step = 7;
unsigned const static long wide = 8;
int long unsigned long huge = 18446744073709551615ull;
char signed small = -5;
short unsigned int half = 65535;
long int long both = -9;

static inline int twice(int value)
{
    return 2 * value;
}

int inline static thrice(int value)
{
    return 3 * value;
}

int main(void)
{
    struct point volatile local = {9, 10};
    char const static *suffix = "!";
    printf("%s%s %d %d %d %d %d %d %lu %d %d %d\n", greeting, suffix, nothing == 0, limit, extra, flag, origin.x + origin.y, step, wide,
           local.x + local.y, twice(limit), thrice(step));
    printf("%llu %d %u %lld %lu\n", huge, small, half, both, (unsigned long)sizeof(int long unsigned long));
    return 0;
}
