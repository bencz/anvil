/* Conditions read from the flags: every floating-point comparison, NaN
 * included, as a value (widened, stored as a byte), a branch and a
 * select; one comparison read by several selects and a branch, by a count
 * and a select (a clamp's second comparison between them), by seven
 * selects with sums between; a select
 * of a constant (0, 1 and -1 among them), after an integer or a
 * floating-point comparison; a
 * comparison stored as a byte; x & c tested against zero;
 * selects of x + 1, ~x and -x; the all-ones mask of a condition; integer
 * constants converted to floating point; accesses that advance their
 * pointer between one comparison's selects (post-increment and
 * pre-increment stores, the next load) and a call in return position after
 * them.  The C values on every target. */
#include <stdio.h>

typedef long long i64;

#define FP_PREDICATES(X) \
    X(lt, a < b) X(le, a <= b) X(gt, a > b) X(ge, a >= b) X(eq, a == b) X(ne, a != b) \
    X(ult, !(a >= b)) X(ule, !(a > b)) X(ugt, !(a <= b)) X(uge, !(a < b)) X(ord, a == a && b == b) X(uno, a != a || b != b) \
    X(one, a < b || a > b) X(ueq, !(a < b || a > b))

#define DEFINE(name, test)                                                                         \
    static int value_##name(double a, double b) { return test; }                                     \
    static int branch_##name(double a, double b) { if (test) return 3; return 5; }                    \
    static i64 select_##name(double a, double b, i64 x, i64 y) { return (test) ? x : y; }            \
    static double fselect_##name(double a, double b, double x, double y) { return (test) ? x : y; }  \
    static int value32_##name(float a, float b) { return test; }                                     \
    static i64 widen_##name(double a, double b, i64 x, unsigned char *out)                           \
    {                                                                                                \
        unsigned char c = test;                                                                      \
        *out = c;                                                                                    \
        return x + (i64)(test);                                                                      \
    }
FP_PREDICATES(DEFINE)

static i64 fp_all(double a, double b)
{
    unsigned long long h = 0;
    unsigned char byte = 0;
#define USE(name, test)                                                                              \
    h = h * 7 + value_##name(a, b) * 2 + branch_##name(a, b) + select_##name(a, b, 11, 13) +          \
        (i64)fselect_##name(a, b, 1.5, -2.5) + value32_##name((float)a, (float)b);                    \
    h = h * 3 + widen_##name(a, b, (i64)(h & 0xffff), &byte);                                         \
    h += byte;
    FP_PREDICATES(USE)
    return h;
}

/* One comparison, several readers in its block. */
static i64 shared(i64 a, i64 b, i64 x, i64 y, i64 *out)
{
    *out = a < b ? x : y;
    i64 z = 0;
    i64 w = a < b ? y + 1 : x;
    i64 v = a < b ? z : w;
    return v + w;
}

static double shared_fp(double a, double b, double x, double y, double *out)
{
    *out = a <= b ? x : y;
    double w = a <= b ? y * 2 : x;
    if (a <= b)
        return w + 1;
    return w - 1;
}

static int bits_select(unsigned x, int p, int q) { return (x & 0xf0) ? p : q; }
static i64 bits_select64(i64 x, i64 p, i64 q) { return (x & 0x30000) == 0 ? p : q; }
static int bits_branch(int x) { if (x & 6) return 1; return 2; }
static int bit_branch(i64 x) { if (x & 8) return 4; return 9; }
static int bits_shared(unsigned x, int p, int q, int *out)
{
    int t = x & 0x80;
    *out = t ? p : q;
    return t ? q : p;
}

static i64 inc_select(i64 a, i64 b, i64 x, i64 y) { return a < b ? x + 1 : y; }
static int inc_select_else(int a, int b, int x, int y) { return a < b ? y : x + 1; }
static i64 not_select(i64 a, i64 b, i64 x, i64 y) { return a < b ? ~x : y; }
static i64 neg_select(i64 a, i64 b, i64 x, i64 y) { return a >= b ? y : -x; }
static i64 neg_select_fp(double a, double b, i64 x, i64 y) { return a < b ? -x : y; }
static i64 neg_select_two(double a, double b, i64 x, i64 y) { return a == b ? -x : y; }
static i64 inc_select_ordered_ne(double a, double b, i64 x, i64 y) { return (a < b || a > b) ? x + 1 : y; }
static i64 not_select_unordered_eq(double a, double b, i64 x, i64 y) { return !(a < b || a > b) ? ~x : y; }
static i64 mask_of(i64 a, i64 b) { return -(i64)(a < b); }
static int mask_of_unsigned(unsigned a, unsigned b) { return -(int)(a > b); }
static i64 zero_of_difference(i64 a, i64 b, i64 x, i64 y) { i64 s = a - b; return s == 0 ? x : y; }
static int both(int a, int b, int c, int d) { return a < b && c < d; }

static i64 count_clamp(double x, double lo, double hi, i64 count, double *out)
{
    count += x > hi;
    *out = x > hi ? hi : x < lo ? lo : x;
    return count;
}

static i64 count_select(i64 a, i64 b, i64 x, i64 y, i64 *out)
{
    i64 n = x + (a < b);
    *out = a < b ? x : y;
    return n;
}

static int select_chain(int a, int b, int x, int y)
{
    int c = a < b, acc = 0;
    acc = acc * 3 + (c ? x + 1 : y);
    acc = acc * 3 + (c ? x + 2 : y);
    acc = acc * 3 + (c ? x + 3 : y);
    acc = acc * 3 + (c ? x + 4 : y);
    acc = acc * 3 + (c ? x + 5 : y);
    acc = acc * 3 + (c ? x + 6 : y);
    acc = acc * 3 + (c ? x + 7 : y);
    return acc;
}

static int constant_arm(int a, int b, int x) { return a < b ? x : 5; }
static int constant_arm_first(i64 a, i64 b, int x) { return a >= b ? -9 : x; }
static int fp_constant_eq(double a, double b, int x) { return a == b ? x : 5; }
static int fp_constant_eq_first(double a, double b, int x) { return a == b ? 11 : x; }
static int fp_constant_ne_first(double a, double b, int x) { return a != b ? -3 : x; }
static int fp_constant_gt(double a, double b, int x) { return a > b ? x : 7; }
static int zero_arm(int a, int b, int x) { return a < b ? x : 0; }
static i64 zero_arm_first(i64 a, i64 b, i64 x) { return a <= b ? 0 : x; }
static i64 one_arm(i64 a, i64 b, i64 x) { return a > b ? x : 1; }
static int one_arm_first(int a, int b, int x) { return a != b ? 1 : x; }
static i64 ones_arm(i64 a, i64 b, i64 x) { return a < b ? -1 : x; }
static int ones_arm_last(int a, int b, int x) { return a >= b ? x : -1; }
static signed char byte_ones_arm(int a, int b, signed char x) { return a < b ? x : -1; }
static int one_zero(int a, int b) { return a < b ? 0 : 1; }
static i64 ones_zero(i64 a, i64 b) { return a == b ? -1 : 0; }
static int zero_ones(int a, int b) { return a > b ? 0 : -1; }
static int fp_one_arm(double a, double b, int x) { return a > b ? x : 1; }
static int fp_one_arm_two(double a, double b, int x) { return a < b || a > b ? x : 1; }

static int walk_after(const int *in, int *out, int n, int a, int b)
{
    int acc = 0;
    for (int i = 0; i < n; i++) {
        int x = *in;
        int c = x < a;
        *out++ = c ? x : b;
        int w = *++in;
        acc += c ? b : w;
    }
    return acc;
}

static int walk_before(const int *in, int *out, int n, int a, int b)
{
    int acc = 0;
    for (int i = 0; i < n; i++) {
        int x = *in++;
        int c = x < a;
        *++out = c ? x : b;
        int w = *in;
        acc = acc * 3 + (c ? b : w);
    }
    return acc;
}

static volatile int never;
/* Called through a volatile table: the walks keep bodies of their own, where
 * the accesses advancing a pointer lie between the selects. */
static int (*volatile walks_called[2])(const int *, int *, int, int, int) = { walk_after, walk_before };
int tail_target(int u, int z, int w);

int selects_in_tail(int a, int b, int x, int y)
{
    int c = a < b;
    return tail_target(c ? x : y, 0, c ? y : x);
}

int tail_target(int u, int z, int w)
{
    if (never)
        return selects_in_tail(u, z, w, 0);
    return u * 7 - w + z;
}

static unsigned char stored_flag(i64 a, i64 b, unsigned char *out)
{
    unsigned char c = a < b;
    *out = c;
    return (unsigned char)(c + (a == b));
}

static double converted(void)
{
    volatile int lost = 0;
    double sum = (double)-7 + (double)(unsigned)4000000000u + (double)(i64)9007199254740993LL + (float)16777217 + (float)-3 + lost;
    return sum + (double)(unsigned char)200 + (double)(signed char)-100;
}

int main(void)
{
    volatile double zero = 0.0;
    double nan = zero / zero;
    double inf = 1.0 / zero;
    const double values[] = { -2.5, -0.0, 0.0, 1.0, 3.25, 1e300, -1e-300 };
    double specials[] = { 0.0, 0.0, 0.0 };
    specials[0] = nan;
    specials[1] = inf;
    specials[2] = -inf;
    unsigned long long h = 0;
    for (int i = 0; i < 10; i++)
        for (int j = 0; j < 10; j++) {
            double a = i < 7 ? values[i] : specials[i - 7], b = j < 7 ? values[j] : specials[j - 7];
            h = h * 31 + fp_all(a, b);
            h = h * 7 + (unsigned)(fp_constant_eq(a, b, i) + fp_constant_eq_first(a, b, j) + fp_constant_ne_first(a, b, i + j) + fp_constant_gt(a, b, i - j));
            h = h * 5 + (unsigned)(fp_one_arm(a, b, i + 3) + fp_one_arm_two(a, b, j - 2));
        }
    printf("fp %llu\n", h);

    const i64 ints[] = { -5, 0, 3, 3, 1LL << 40, -(1LL << 40) };
    unsigned long long s = 0;
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 6; j++) {
            i64 out = 0;
            double fout = 0;
            i64 a = ints[i], b = ints[j];
            s = s * 17 + shared(a, b, a * 3, b - 2, &out);
            s += out;
            s = s * 13 + (i64)shared_fp((double)a, (double)b, 1.5, -4.0, &fout);
            s += (i64)fout;
            s = s * 5 + inc_select(a, b, a, b) + inc_select_else((int)a, (int)b, (int)a, (int)b) + not_select(a, b, a, b) + neg_select(a, b, a, b);
            s = s * 3 + mask_of(a, b) + mask_of_unsigned((unsigned)a, (unsigned)b) + zero_of_difference(a, b, 7, 8) + both((int)a, (int)b, (int)b, (int)a);
            s = s * 7 + neg_select_fp((double)a, (double)b, a, b) + neg_select_two((double)a, j == 0 ? nan : (double)b, a, b);
            s = s * 7 + inc_select_ordered_ne((double)a, j == 1 ? nan : (double)b, a, b) + not_select_unordered_eq(i == 2 ? nan : (double)a, (double)b, a, b);
        }
    printf("int %llu\n", s);

    unsigned long long r = 0;
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 6; j++) {
            i64 a = ints[i], b = ints[j], out = 0;
            double fout = 0;
            unsigned char flag = 0;
            r = r * 11 + count_clamp(i == 5 ? nan : (double)a, -3.0, (double)b, i, &fout);
            r += fout == fout ? (i64)fout : 99;
            r = r * 7 + count_select(a, b, a, b, &out) + select_chain((int)a, (int)b, i, j);
            r += out;
            r = r * 5 + constant_arm((int)a, (int)b, (int)b) + constant_arm_first(a, b, i) + stored_flag(a, b, &flag);
            r += flag;
            r = r * 3 + zero_arm((int)a, (int)b, i + 2) + zero_arm_first(a, b, j + 5) + one_arm(a, b, i * 3) + one_arm_first((int)a, (int)b, j);
            r = r * 3 + ones_arm(a, b, i) + ones_arm_last((int)a, (int)b, j) + byte_ones_arm((int)a, (int)b, (signed char)(i - 4));
            r = r * 3 + one_zero((int)a, (int)b) + ones_zero(a, b) + zero_ones((int)a, (int)b);
        }
    printf("readers %llu\n", r);

    int in[9] = { 4, -2, 9, 0, 7, 7, -5, 3, 1 }, out[9] = { 0 };
    unsigned long long walks = 0;
    for (int a = -6; a < 10; a += 3) {
        walks = walks * 31 + (unsigned)walks_called[0](in, out, 8, a, a - 1);
        for (int k = 0; k < 9; k++)
            walks = walks * 3 + (unsigned)out[k];
        walks = walks * 31 + (unsigned)walks_called[1](in, out, 8, a, 2 * a);
        for (int k = 0; k < 9; k++)
            walks = walks * 5 + (unsigned)out[k];
        walks = walks * 7 + (unsigned)selects_in_tail(a, 1, a * 2, 5) + (unsigned)selects_in_tail(1, a, 3, a);
    }
    printf("walks %llu\n", walks);

    unsigned t = 0;
    for (unsigned x = 0; x < 300; x += 7) {
        int out = 0;
        t = t * 3 + bits_select(x, 5, 6) + (int)bits_select64((i64)x << 10, 1, 2) + bits_branch((int)x) + bit_branch((i64)x);
        t += bits_shared(x, 10, 20, &out);
        t += out;
    }
    printf("bits %u\n", t);
    printf("converted %.17g\n", converted());
    return 0;
}
