/* Clamps and select chains on one value at their edges: the second test
 * may read the first select only where that gives the same answer. */
#include <limits.h>
#include <stdio.h>

#define WIDE_MAX 0x7fffffffffffffffLL
#define WIDE_MIN (-WIDE_MAX - 1)

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int clamp_high_first(int v) { return v > 1000 ? 1000 : v < -1000 ? -1000 : v; }
static unsigned clamp_unsigned(unsigned v) { return v < 10u ? 10u : v > 200u ? 200u : v; }
static int crossed(int v) { return v < 10 ? 10 : v > 5 ? 5 : v; }
static int touching(int v) { return v < 0 ? 0 : v > 0 ? 0 : v; }
static int constant_inside(int v) { return v < -1000 ? -1000 : v > 1000 ? -2000 : v; }
static int nested_inside(int v) { return v > 500 ? 500 : v > 1000 ? 1000 : v; }
static int constant_first(int v) { return -1000 > v ? -1000 : 1000 < v ? 1000 : v; }
static unsigned long long clamp_u64(unsigned long long v) { return v < 10 ? 10 : v > 0xfffffffffffffff0ull ? 0xfffffffffffffff0ull : v; }
static long long clamp_wide(long long v) { return v < WIDE_MIN + 2 ? WIDE_MIN + 2 : v > WIDE_MAX - 2 ? WIDE_MAX - 2 : v; }
static signed char clamp_narrow(signed char v) { return v < -100 ? -100 : v > 100 ? 100 : v; }
static int shared(int v, int *flag)
{
    int below = v < -5;
    *flag = below;
    return below ? -5 : v > 5 ? 5 : v;
}

int main(void)
{
    static const int ints[] = {INT_MIN, INT_MIN + 1, -1001, -1000, -999, -6, -5, -4, -1, 0, 1, 4, 5, 6, 9, 10, 11, 999, 1000, 1001, INT_MAX - 1, INT_MAX};
    static const unsigned uns[] = {0u, 9u, 10u, 11u, 199u, 200u, 201u, 0x7fffffffu, 0x80000000u, 0xffffffffu};
    static const long long wide[] = {WIDE_MIN, WIDE_MIN + 1, WIDE_MIN + 2, WIDE_MIN + 3, -1, 0, 1, WIDE_MAX - 3, WIDE_MAX - 2, WIDE_MAX - 1, WIDE_MAX};
    unsigned hash = 2166136261u;
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        int v = ints[i], flag = 0;
        int s = shared(v, &flag);
        printf("%d: %d %d %d %d %d %d %d %d %d\n", v, clamp(v, -1000, 1000), clamp_high_first(v), crossed(v), touching(v), s, flag,
               constant_inside(v), nested_inside(v), constant_first(v));
    }
    for (size_t i = 0; i < sizeof(uns) / sizeof(uns[0]); i++)
        printf("%u: %u\n", uns[i], clamp_unsigned(uns[i]));
    for (size_t i = 0; i < sizeof(wide) / sizeof(wide[0]); i++)
        printf("%lld: %lld %llu\n", wide[i], clamp_wide(wide[i]), clamp_u64((unsigned long long)wide[i]));
    for (int v = -128; v < 128; v++)
        hash = (hash ^ (unsigned)clamp_narrow((signed char)v)) * 16777619u;
    for (int v = -3000; v < 3000; v += 7)
        hash = (hash ^ (unsigned)clamp(v, -1000, 1000) ^ ((unsigned)clamp_high_first(v) << 3)) * 16777619u;
    printf("hash %u\n", hash);
    return 0;
}
