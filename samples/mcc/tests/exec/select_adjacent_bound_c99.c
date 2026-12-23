/* Test: selects of a value or zero by an order compare with a constant,
 * the constant at and beside the edges of a 16-bit compare immediate
 * (PowerPC compares x < c as x <= c - 1 where isel then reads the zero
 * for free), signed and unsigned, 16, 32 and 64 bits; and the compares'
 * values. */
#include <stdio.h>

static int lt10(int a, int x) { return a < 10 ? x : 0; }
static int gt10(int a, int x) { return a > 10 ? x : 0; }
static int gtm5(int a, int x) { return a > -5 ? x : 0; }
static int ge10(int a, int x) { return a >= 10 ? x : 0; }
static int le10(int a, int x) { return a <= 10 ? 0 : x; }
static int ltmin(int a, int x) { return a < -32768 ? x : 0; }
static int ltmin1(int a, int x) { return a < -32767 ? x : 0; }
static int gtmax(int a, int x) { return a > 32767 ? x : 0; }
static int gtmax1(int a, int x) { return a > 32766 ? x : 0; }
static unsigned ult100(unsigned a, unsigned x) { return a < 100u ? x : 0; }
static unsigned ugt65535(unsigned a, unsigned x) { return a > 65535u ? x : 0; }
static unsigned ugt65534(unsigned a, unsigned x) { return a > 65534u ? x : 0; }
static unsigned ult1(unsigned a, unsigned x) { return a < 1u ? x : 0; }
static long long llt10(long long a, long long x) { return a < 10 ? x : 0; }
static unsigned long long ullgt7(unsigned long long a, unsigned long long x) { return a > 7u ? x : 0; }
static unsigned short slt(short a) { return a < 100 ? 0xffff : 0; }
static int twice(int a, int x, int y) { int c = a < 50; return (c ? x : 0) + (c ? 0 : y); }
static int vlt10(int a) { return a < 10; }
static int vgt10(int a) { return a > 10; }
static int vltmin1(int a) { return a < -32767; }
static int vugt65534(unsigned a) { return a > 65534u; }
static int both(int a, int x) { int c = a > 99; return (c ? x : 0) + c; }

int main(void)
{
    static const int values[] = {-2147483647 - 1, -32769, -32768, -32767, -6, -5, -4, 0, 1, 9, 10, 11, 49, 50, 99, 100, 101,
                                 32766, 32767, 32768, 65534, 65535, 65536, 2147483647};
    volatile int x = 77, y = 13;
    unsigned long long sum = 0;
    for (unsigned k = 0; k < sizeof(values) / sizeof(values[0]); k++) {
        volatile int a = values[k];
        int r[] = {lt10(a, x), gt10(a, x), gtm5(a, x), ge10(a, x), le10(a, x), ltmin(a, x), ltmin1(a, x), gtmax(a, x), gtmax1(a, x), twice(a, x, y)};
        unsigned u[] = {ult100((unsigned)a, (unsigned)x), ugt65535((unsigned)a, (unsigned)x), ugt65534((unsigned)a, (unsigned)x), ult1((unsigned)a, (unsigned)x)};
        printf("%d:", a);
        for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++)
            printf(" %d", r[i]);
        for (unsigned i = 0; i < sizeof(u) / sizeof(u[0]); i++)
            printf(" %u", u[i]);
        printf(" %lld %llu %u", llt10(a, x), ullgt7((unsigned long long)(long long)a, (unsigned long long)x), (unsigned)slt((short)a));
        printf(" %d %d %d %d %d\n", vlt10(a), vgt10(a), vltmin1(a), vugt65534((unsigned)a), both(a, x));
        sum += (unsigned)r[0] + u[1];
    }
    printf("sum %llu\n", sum);
    return 0;
}
