/* Values at call boundaries: narrow arguments and results extended by the
 * ABI (and those it leaves to the callee), an argument kept across calls
 * and passed again, locals whose addresses calls receive (in loops, in a
 * frame larger than the short displacements reach), locals accessed at
 * every width at no multiple of their size and beyond the short
 * displacements, extensions of loaded values, quotients, remainders and
 * high products used after calls, and shift and rotate counts computed
 * once and read again after the shift. */
#include <stdio.h>
#include <string.h>

static int (*volatile id_ptr)(int);
static unsigned long long counter;

static int ident(int x)
{
    counter += (unsigned long long)(long long)x;
    return x;
}

static signed char narrow_s8(signed char x)
{
    return (signed char)(x - 1);
}

static unsigned char narrow_u8(unsigned char x)
{
    return (unsigned char)(x + 1);
}

static short narrow_s16(short x)
{
    return (short)(x * 3);
}

static unsigned short narrow_u16(unsigned short x)
{
    return (unsigned short)(x ^ 0x8001u);
}

static long long widen_param(int x, short y, unsigned short z, signed char w)
{
    return (long long)x * 3 + y + z + w;
}

static long long widen_results(int x)
{
    long long a = narrow_s8((signed char)x);
    long long b = narrow_u8((unsigned char)x);
    long long c = narrow_s16((short)x);
    long long d = narrow_u16((unsigned short)x);
    long long e = id_ptr(x);
    return a * 1000003 + b * 10007 + c * 101 + d + e;
}

static unsigned args_back(int a, int b)
{
    id_ptr(a);
    return (unsigned)id_ptr(a) + (unsigned)id_ptr(b) + (unsigned)a;
}

static void bump(int *p)
{
    *p += 3;
}

static void fill(char *p, int n, char v)
{
    for (int i = 0; i < n; i++)
        p[i] = (char)(v + i);
}

static int frame_calls(int n)
{
    int x = n, y = 0;
    bump(&x);
    bump(&y);
    bump(&x);
    for (int i = 0; i < n; i++)
        bump(&y);
    return x * 100 + y;
}

static long big_frame(int seed)
{
    char big[70000];
    int near = seed;
    long sum = 0;
    fill(big, (int)sizeof(big), (char)seed);
    bump(&near);
    sum += big[0] + big[4095] + big[4096] + big[32767] + big[32768] + big[69999];
    bump(&near);
    big[65000] = (char)near;
    fill(big + 10, 5, 1);
    return sum * 7 + near + big[65000] + big[12];
}

static long long unaligned_frame(long long seed)
{
    unsigned char small[24];
    char big[70000];
    long long sum = 0, q;
    int w;
    short h;
    for (int i = 0; i < 24; i++)
        small[i] = (unsigned char)(seed + i * 37);
    fill(big, (int)sizeof(big), (char)seed);
    memcpy(&q, small + 2, 8);
    memcpy(&w, small + 6, 4);
    memcpy(&h, small + 11, 2);
    sum += q ^ w ^ h;
    memcpy(small + 10, &seed, 8);
    memcpy(&q, small + 10, 8);
    sum += q + small[9] + small[18];
    memcpy(big + 69990, &seed, 8);
    memcpy(&q, big + 69990, 8);
    memcpy(&w, big + 40001, 4);
    memcpy(&h, big + 32769, 2);
    w ^= (int)seed;
    memcpy(big + 50003, &w, 4);
    h = (short)(h + 3);
    memcpy(big + 60001, &h, 2);
    sum += q + w + h + big[69989] + big[69998] + big[50003] + big[50006] + big[60002];
    return sum;
}

static long long loaded(const int *p, const short *q, const unsigned char *r)
{
    long long a = p[3];
    long long b = q[2];
    unsigned long long c = r[1];
    id_ptr((int)a);
    return a * 7 + b * 5 + (long long)c + p[0];
}

static long long divisions(long long a, long long b, int c, int d, short e, short f, signed char g, signed char h)
{
    long long q = a / b, r = a % b;
    id_ptr((int)q);
    int qi = c / d, ri = c % d;
    id_ptr(qi);
    short qs = (short)(e / f), rs = (short)(e % f);
    signed char qc = (signed char)(g / h), rc = (signed char)(g % h);
    unsigned long long u = (unsigned long long)a / 7u, v = (unsigned long long)a % 7u;
    return q + r * 3 + qi * 5LL + ri * 7LL + qs * 11LL + rs * 13LL + qc * 17LL + rc * 19LL + (long long)(u % 1000003u) + (long long)v;
}

static unsigned long long shifts(unsigned long long x, int n, unsigned m)
{
    unsigned long long sum = 0;
    for (int i = 0; i < 6; i++) {
        int count = (n + i) & 63;
        unsigned r = (m + (unsigned)i) & 31;
        unsigned w = (unsigned)x;
        sum += (x << count) ^ (x >> count) ^ (unsigned long long)((long long)x >> count);
        sum += (w << r) | (w >> ((32 - r) & 31));
        sum += (unsigned long long)count * 3 + r;
        id_ptr(count);
    }
    return sum;
}

int main(void)
{
    id_ptr = ident;
    static const int values[] = { 0, 1, -1, 127, 128, -128, 255, 256, 32767, 32768, -32768, 65535, 65536, 2147483647, -2147483647 - 1 };
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        int v = values[i];
        printf("%d: %lld %lld %u\n", v, widen_param(v, (short)v, (unsigned short)v, (signed char)v), widen_results(v), args_back(v, v ^ 5));
    }
    printf("frame %d %d\n", frame_calls(4), frame_calls(0));
    printf("big %ld %ld\n", big_frame(3), big_frame(-100));
    printf("unaligned %lld %lld\n", unaligned_frame(0x0123456789abcdefLL), unaligned_frame(-77));
    int ints[] = { -5, 6, -7, -2147483647 - 1 };
    short shorts[] = { 1, -2, -32768 };
    unsigned char bytes[] = { 9, 250 };
    printf("loaded %lld\n", loaded(ints, shorts, bytes));
    printf("div %lld %lld %lld\n", divisions(1000000007LL, 97, -1000, 33, -300, 7, -100, 9), divisions(-123456789012LL, -1000, 7, -2, 32767, -3, 127, -128),
           divisions(9223372036854775807LL, 3, -2147483647 - 1, 3, -32768, 1, -128, 3));
    printf("shifts %llu %llu\n", shifts(0x8123456789abcdefULL, 3, 29), shifts(1, 60, 0));
    printf("counter %llu\n", counter);
    return 0;
}
