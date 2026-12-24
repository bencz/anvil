#include <stdio.h>
#include <stdint.h>

/* Results written beside operands that stay live: 64-bit sums of a
 * constant or of two values (wrapping, unsigned), negations, a word
 * sign-extended into a doubleword sum or difference, 128-bit sums by
 * halves whose low operand stays live (the carry from the low add, the
 * borrow from the low subtract), a word extended into the sum with a
 * loaded doubleword, the word kept, and floating signs. */

static volatile uint64_t sink;

static uint64_t sums(uint64_t a, uint64_t b)
{
    uint64_t less = a - 7, more = a + 4000, far = a - 300000, both = a + b;
    return (less * both) ^ (more * a) ^ (far * b) ^ (a * b);
}

static uint64_t negated(uint64_t a)
{
    uint64_t minus = -a;
    return minus * a + (minus ^ a);
}

static uint64_t widened(uint64_t acc, int32_t word)
{
    return acc + (uint64_t)(int64_t)word;
}

static uint64_t narrowed(uint64_t acc, int32_t word)
{
    return acc - (uint64_t)(int64_t)word;
}

struct wide {
    uint64_t low, high;
};

static uint64_t wide_sum(uint64_t a, uint64_t b, uint64_t x, uint64_t y, struct wide *out)
{
    uint64_t low = a + b;
    out->high = x + (low < b) + y;
    out->low = low;
    return low * a;
}

static uint64_t wide_word_sum(uint64_t a, int32_t word, uint64_t x, uint64_t y, struct wide *out)
{
    uint64_t b = (uint64_t)(int64_t)word, low = a + b;
    out->high = x + (low < a) + y;
    out->low = low;
    return (low * a) ^ ((uint64_t)word * (uint32_t)word);
}

static uint64_t wide_word_difference(uint64_t a, int32_t word, uint64_t x, uint64_t y, struct wide *out)
{
    uint64_t b = (uint64_t)(int64_t)word, low = a - b;
    out->high = x - (a < b) - y;
    out->low = low;
    return (low * a) ^ ((uint64_t)word * (uint32_t)word);
}

static uint64_t loaded_signed(int32_t word, const uint64_t *p)
{
    return ((uint64_t)(int64_t)word + *p) ^ ((uint64_t)(uint32_t)word * (uint32_t)word);
}

static uint64_t loaded_unsigned(uint32_t word, const uint64_t *p)
{
    return ((uint64_t)word + *p) ^ ((uint64_t)word * word);
}

/* Called through volatile pointers, so they stay out of line. */
static uint64_t (*volatile wide_sum_call)(uint64_t, uint64_t, uint64_t, uint64_t, struct wide *) = wide_sum;
static uint64_t (*volatile wide_word_sum_call)(uint64_t, int32_t, uint64_t, uint64_t, struct wide *) = wide_word_sum;
static uint64_t (*volatile wide_word_difference_call)(uint64_t, int32_t, uint64_t, uint64_t, struct wide *) = wide_word_difference;
static uint64_t (*volatile loaded_signed_call)(int32_t, const uint64_t *) = loaded_signed;
static uint64_t (*volatile loaded_unsigned_call)(uint32_t, const uint64_t *) = loaded_unsigned;

static int32_t live[16];

static int64_t accumulate(const int32_t *words, int n)
{
    int64_t total = 0;
    for (int i = 0; i < n; i++) {
        int32_t x = words[i];
        if (x < 0)
            x = x / 3;
        total += x;
    }
    return total;
}

static double signs(double x)
{
    double minus = -x;
    return minus * x + (x < 0 ? -x : x) * 0.5 + minus;
}

int main(void)
{
    static const uint64_t values[] = {0, 1, UINT64_MAX, 7, 4096, (uint64_t)-300000, INT64_MAX, (uint64_t)INT64_MIN, UINT64_MAX - 3, (uint64_t)INT64_MIN + 5,
                                      0x123456789abcdefULL};
    static const int32_t words[] = {0, 1, -1, INT32_MAX, INT32_MIN, 12345, -98765};
    int count = (int)(sizeof(values) / sizeof(values[0])), wcount = (int)(sizeof(words) / sizeof(words[0]));
    for (int i = 0; i < 16; i++)
        live[i] = (int32_t)((uint32_t)(values[i % count] >> (i & 7)) & 0x7fffffffu) ^ words[i % wcount];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < count; j++)
            sink = sums(values[i], values[j]);
        printf("%llu %llu\n", (unsigned long long)sums(values[i], values[(i + 3) % count]), (unsigned long long)negated(values[i]));
        for (int j = 0; j < wcount; j++)
            printf(" %llu %llu", (unsigned long long)widened(values[i], words[j]), (unsigned long long)narrowed(values[i], words[j]));
        for (int j = 0; j < 16; j++)
            printf(" %llu %llu", (unsigned long long)widened(values[i], live[j]), (unsigned long long)narrowed(values[i], live[j]));
        printf("\n");
        struct wide w;
        for (int j = 0; j < count; j++) {
            uint64_t kept = wide_sum_call(values[i], values[j], values[(i + j) % count], values[j] ^ 5, &w);
            printf(" %llu:%llu:%llu", (unsigned long long)w.high, (unsigned long long)w.low, (unsigned long long)kept);
        }
        for (int j = 0; j < wcount; j++) {
            uint64_t kept = wide_word_sum_call(values[i], words[j], values[j], values[i] >> 1, &w);
            printf(" %llu:%llu:%llu", (unsigned long long)w.high, (unsigned long long)w.low, (unsigned long long)kept);
            kept = wide_word_difference_call(values[i], words[j], values[j], values[i] >> 2, &w);
            printf(" %llu:%llu:%llu", (unsigned long long)w.high, (unsigned long long)w.low, (unsigned long long)kept);
            printf(" %llu %llu", (unsigned long long)loaded_signed_call(words[j], &values[i]),
                   (unsigned long long)loaded_unsigned_call((uint32_t)words[j], &values[i]));
        }
        printf("\n");
    }
    printf("total %lld %lld\n", (long long)accumulate(words, wcount), (long long)accumulate(live, 16));
    printf("signs %.3f %.3f %.3f\n", signs(2.5), signs(-3.25), signs(0.0));
    return 0;
}
