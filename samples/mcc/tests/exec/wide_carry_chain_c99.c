/* 64-bit adds, subtracts and negations whose low halves carry or borrow
 * into the high ones (on 32-bit targets one add or subtract with carry):
 * full operands, sign- and zero-extended 32-bit ones, constants on either
 * side, negation, and sums and differences carried around a loop. */
#include <stdio.h>

typedef long long i64;
typedef unsigned long long u64;

#define COUNT 12
static volatile u64 values[COUNT] = {0, 1, 2, 0xffffffffull, 0x100000000ull, 0x100000001ull, 0x7fffffffffffffffull, 0x8000000000000000ull,
                                     0xfffffffeffffffffull, 0xffffffff00000000ull, 0xffffffffffffffffull, 0x00000001fffffffeull};
static volatile int words[COUNT] = {0, 1, -1, 2, -2, 0x7fffffff, -0x7fffffff - 1, 12345, -12345, 0x40000000, -0x40000000, 7};

static u64 add(u64 a, u64 b) { return a + b; }
static u64 sub(u64 a, u64 b) { return a - b; }
/* Wrapping: no signed overflow is undefined. */
static i64 add_signed(i64 a, int b) { return (i64)((u64)a + (u64)(i64)b); }
static i64 sub_signed(i64 a, int b) { return (i64)((u64)a - (u64)(i64)b); }
static u64 add_unsigned(u64 a, unsigned b) { return a + b; }
static u64 sub_unsigned(u64 a, unsigned b) { return a - b; }
static i64 negate(i64 a) { return (i64)(0 - (u64)a); }
static u64 plus_constants(u64 a) { return (a + 5) ^ (a - 7) ^ (a + 0x100000003ull) ^ (a - 0xfffffffffull); }
static u64 from_constants(u64 a) { return (5 - a) ^ (0x100000000ull - a) ^ (0 - a); }

/* Two-word arithmetic written out, the low word stored last: on 64-bit
 * targets one add (subtract) with carry after the low words' (a borrow's
 * extension comes before the subtract, as C orders it).  Called through
 * volatile pointers, so that these bodies run as written. */
static u64 add_words(u64 a, u64 b, u64 x, u64 y, u64 *low)
{
    u64 sum = a + b;
    u64 high = x + (sum < b) + y;
    *low = sum;
    return high;
}

static u64 sub_words(u64 a, u64 b, u64 x, u64 y, u64 *low)
{
    u64 borrow = a < b;
    u64 difference = a - b;
    u64 high = x - borrow - y;
    *low = difference;
    return high;
}

static u64 negate_words(u64 a, u64 y, u64 *low)
{
    u64 borrow = 0 < a;
    u64 negation = 0 - a;
    u64 high = 0 - borrow - y;
    *low = negation;
    return high;
}

static i64 accumulate(const volatile int *p, int n)
{
    i64 sum = 0x7ffffff0ll, difference = -0x7ffffff0ll;
    for (int i = 0; i < n; i++) {
        sum += p[i];
        difference -= p[i];
    }
    return sum * 3 + difference;
}

static u64 chain(const volatile u64 *p, int n)
{
    u64 total = 0;
    for (int i = 0; i < n; i++)
        total = total + p[i] - p[(i + 5) % n] + (u64)(unsigned)words[i];
    return total;
}

static u64 (*volatile add_words_p)(u64, u64, u64, u64, u64 *) = add_words;
static u64 (*volatile sub_words_p)(u64, u64, u64, u64, u64 *) = sub_words;
static u64 (*volatile negate_words_p)(u64, u64, u64 *) = negate_words;

int main(void)
{
    u64 hash = 0;
    for (int x = 0; x < COUNT; x++) {
        for (int y = 0; y < COUNT; y++) {
            hash = hash * 31 + add(values[x], values[y]);
            hash = hash * 31 + sub(values[x], values[y]);
            hash = hash * 31 + (u64)add_signed((i64)values[x], words[y]);
            hash = hash * 31 + (u64)sub_signed((i64)values[x], words[y]);
            hash = hash * 31 + add_unsigned(values[x], (unsigned)words[y]);
            hash = hash * 31 + sub_unsigned(values[x], (unsigned)words[y]);
            u64 low = 0;
            hash = hash * 31 + add_words_p(values[x], values[y], values[(x + y) % COUNT], values[(x + 3) % COUNT], &low);
            hash = hash * 31 + low;
            hash = hash * 31 + sub_words_p(values[x], values[y], values[(x + y) % COUNT], values[(x + 3) % COUNT], &low);
            hash = hash * 31 + low;
            hash = hash * 31 + negate_words_p(values[x], values[y], &low);
            hash = hash * 31 + low;
        }
        hash = hash * 31 + (u64)negate((i64)values[x]);
        hash = hash * 31 + plus_constants(values[x]);
        hash = hash * 31 + from_constants(values[x]);
    }
    printf("hash %llu\n", hash);
    printf("accumulate %lld\n", accumulate(words, COUNT));
    printf("chain %llu\n", chain(values, COUNT));
    printf("negate %lld %lld %lld\n", negate(0), negate(1), negate((i64)0x100000000ull));
    return 0;
}
