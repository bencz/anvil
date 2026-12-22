/* Carries and borrows read straight from a compare (x - (a < b) - y,
 * x + (a < b) + y, with constants), chains from an add of a constant or
 * ending in a constant, chains under register pressure (more
 * live values than registers around the add and its carry), and counted
 * loops (counting up to zero) whose step has the shape of a carrying add
 * or whose counter starts as a borrowing negation.  Each is
 * called through a volatile pointer, so its own body runs. */
#include <stdio.h>

typedef unsigned long long u64;
typedef unsigned u32;

#define COUNT 10
static volatile u64 values[COUNT] = {0, 1, 2, 100, 0xffffffffull, 0x100000000ull, 0x7fffffffffffffffull, 0x8000000000000000ull,
                                     0xfffffffffffffffeull, 0xffffffffffffffffull};

static u64 sub_step(u64 a, u64 b, u64 x, u64 y) { return x - (a < b) - y; }
static u64 add_step(u64 a, u64 b, u64 x, u64 y) { return x + (a < b) + y; }
static u64 sub_step_only(u64 a, u64 b, u64 x) { return x - (a < b); }
static u64 add_step_only(u64 a, u64 b, u64 x) { return x + (b > a); }
static u64 sub_step_constant(u64 a, u64 x, u64 y) { return x - (a < 100) - y; }
static u32 sub_step_word(u32 a, u32 b, u32 x, u32 y) { return x - (a < b) - y; }
static u64 add_step_above(u64 a, u64 x, u64 y) { return x + (a > 5) + y; }
static u64 sub_step_far_below(u64 a, u64 x, u64 y) { return x - (a < 0xfffffffffffffffbull) - y; }
static u64 five_minus_step(u64 a, u64 b, u64 y) { return 5 - (a < b) - y; }

static u64 chain_plus_five(u64 a, u64 x, u64 y, u64 *low)
{
    u64 sum = a + 5;
    *low = sum;
    return x + (sum < 5) + y;
}

static u64 chain_minus_five(u64 a, u64 x, u64 y, u64 *low)
{
    u64 sum = a + 0xfffffffffffffffbull;
    *low = sum;
    return x + (sum < 0xfffffffffffffffbull) + y;
}

static u64 carry_only(u64 a, u64 b, u64 x, u64 *low)
{
    u64 sum = a + b;
    *low = sum;
    return x + (sum < b);
}

static u64 carry_minus_one(u64 a, u64 b, u64 x, u64 *low)
{
    u64 sum = a + b;
    *low = sum;
    return x + (sum < b) - 1;
}

static u64 pressure(const volatile u64 *p, u64 a, u64 b)
{
    u64 v0 = p[0] * 3, v1 = p[1] * 5, v2 = p[2] * 7, v3 = p[3] * 11, v4 = p[4] * 13, v5 = p[5] * 17, v6 = p[6] * 19, v7 = p[7] * 23;
    u64 v8 = p[8] * 29, v9 = p[9] * 31, w0 = p[0] ^ a, w1 = p[1] ^ b, w2 = p[2] + a, w3 = p[3] + b, w4 = p[4] - a, w5 = p[5] - b;
    u64 w6 = p[6] | a, w7 = p[7] & b, w8 = p[8] ^ (a >> 3), w9 = p[9] ^ (b << 5), z0 = a * b, z1 = a ^ b ^ 0x5555, z2 = a + (b >> 7);
    u64 sum = a + b;
    u64 high = v0 + (sum < b) + v1;
    u64 borrow = a < b;
    u64 difference = a - b;
    u64 low_high = v2 - borrow - v3;
    return sum ^ high ^ difference ^ low_high ^ v4 ^ v5 ^ v6 ^ v7 ^ v8 ^ v9 ^ w0 ^ w1 ^ w2 ^ w3 ^ w4 ^ w5 ^ w6 ^ w7 ^ w8 ^ w9 ^ z0 ^ z1 ^ z2 ^
           (v0 + w0) ^ (v1 + w1) ^ (v2 + w2) ^ (v3 + w3) ^ (v4 + w4) ^ (v5 + w5) ^ (v6 + w6) ^ (v7 + w7) ^ (v8 + w8) ^ (v9 + w9);
}

static u64 counted(u64 n, u64 x, u64 y)
{
    u64 total = 0;
    for (u64 j = 0 - n; j != 0;) {
        u64 next = j + 1;
        x = x + (next < 1) + y;
        total += x ^ j;
        j = next;
    }
    for (u64 j = 0 - n; j != 0; j++)
        total += j ^ y;
    return total;
}

static u64 counted_negation(u64 n, u64 x, u64 y)
{
    u64 borrow = 0 < n;
    u64 j = 0 - n;
    u64 total = x - borrow - y;
    for (; j != 0; j++)
        total = total * 3 + y;
    return total;
}

static u64 counted_words(const volatile u64 *p, int n)
{
    u64 high = 0, low = 0;
    for (int i = 0; i < n; i++) {
        u64 sum = low + p[i];
        high = high + (sum < p[i]) + p[(i + 3) % COUNT];
        low = sum;
    }
    return high ^ low;
}

static u64 (*volatile sub_step_p)(u64, u64, u64, u64) = sub_step;
static u64 (*volatile add_step_p)(u64, u64, u64, u64) = add_step;
static u64 (*volatile sub_step_only_p)(u64, u64, u64) = sub_step_only;
static u64 (*volatile add_step_only_p)(u64, u64, u64) = add_step_only;
static u64 (*volatile sub_step_constant_p)(u64, u64, u64) = sub_step_constant;
static u32 (*volatile sub_step_word_p)(u32, u32, u32, u32) = sub_step_word;
static u64 (*volatile add_step_above_p)(u64, u64, u64) = add_step_above;
static u64 (*volatile sub_step_far_below_p)(u64, u64, u64) = sub_step_far_below;
static u64 (*volatile five_minus_step_p)(u64, u64, u64) = five_minus_step;
static u64 (*volatile chain_plus_five_p)(u64, u64, u64, u64 *) = chain_plus_five;
static u64 (*volatile chain_minus_five_p)(u64, u64, u64, u64 *) = chain_minus_five;
static u64 (*volatile carry_only_p)(u64, u64, u64, u64 *) = carry_only;
static u64 (*volatile carry_minus_one_p)(u64, u64, u64, u64 *) = carry_minus_one;
static u64 (*volatile pressure_p)(const volatile u64 *, u64, u64) = pressure;
static u64 (*volatile counted_p)(u64, u64, u64) = counted;
static u64 (*volatile counted_negation_p)(u64, u64, u64) = counted_negation;
static u64 (*volatile counted_words_p)(const volatile u64 *, int) = counted_words;

int main(void)
{
    u64 hash = 0;
    for (int i = 0; i < COUNT; i++) {
        for (int j = 0; j < COUNT; j++) {
            u64 a = values[i], b = values[j], x = values[(i + j) % COUNT], y = values[(i * 3 + j) % COUNT];
            hash = hash * 31 + sub_step_p(a, b, x, y);
            hash = hash * 31 + add_step_p(a, b, x, y);
            hash = hash * 31 + sub_step_only_p(a, b, x);
            hash = hash * 31 + add_step_only_p(a, b, x);
            hash = hash * 31 + sub_step_constant_p(a, x, y);
            hash = hash * 31 + sub_step_word_p((u32)a, (u32)b, (u32)x, (u32)y);
            hash = hash * 31 + pressure_p(values, a, b);
            u64 low = 0;
            hash = hash * 31 + add_step_above_p(a, x, y);
            hash = hash * 31 + sub_step_far_below_p(a, x, y);
            hash = hash * 31 + five_minus_step_p(a, b, y);
            hash = hash * 31 + chain_plus_five_p(a, x, y, &low);
            hash = hash * 31 + low;
            hash = hash * 31 + chain_minus_five_p(a, x, y, &low);
            hash = hash * 31 + low;
            hash = hash * 31 + carry_only_p(a, b, x, &low);
            hash = hash * 31 + low;
            hash = hash * 31 + carry_minus_one_p(a, b, x, &low);
            hash = hash * 31 + low;
        }
        hash = hash * 31 + counted_p(values[i] & 63, values[(i + 1) % COUNT], values[(i + 2) % COUNT]);
        hash = hash * 31 + counted_negation_p(values[i] & 63, values[(i + 4) % COUNT], values[(i + 5) % COUNT]);
        hash = hash * 31 + counted_words_p(values, i + 1);
    }
    printf("%016llx\n", hash);
    return 0;
}
