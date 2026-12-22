#include "bench.h"

uint64_t kfcmp64(const double *a, const double *b, size_t n, uint8_t *flags);
uint64_t kfcmp32(const float *a, const float *b, size_t n, uint8_t *flags);
uint64_t kicmp64(const int64_t *a, const int64_t *b, size_t n, uint8_t *flags);
uint64_t kicmp32(const int32_t *a, const int32_t *b, size_t n, uint8_t *flags);
uint64_t kandtest(const uint64_t *a, size_t n, uint8_t *flags);

/* Every pair of these values, both ways round; per element every FCMP
 * predicate, every integer compare, or two tests of eight masks. */
enum { SPECIALS = 10, PAIRS = SPECIALS * SPECIALS, MASKED = 64, FP_PREDICATES = 16, INT_COMPARES = 10, AND_COMPARES = 16 };

static double da[PAIRS], db[PAIRS];
static float fa[PAIRS], fb[PAIRS];
static int64_t la[PAIRS], lb[PAIRS];
static int32_t ia[PAIRS], ib[PAIRS];
static uint64_t bits[MASKED];
static uint8_t flags[PAIRS * FP_PREDICATES];

/* The flags as one number, each position weighted. */
static uint64_t flags_sum(size_t count)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < count; i++)
        sum = sum * 3 + flags[i];
    return sum;
}

int main(void)
{
    union { double d; uint64_t u; } nan = { .u = UINT64_C(0x7ff8000000000000) }, inf = { .u = UINT64_C(0x7ff0000000000000) },
                                    tiny = { .u = 1 };
    const double specials[SPECIALS] = { 0.0, -0.0, 1.0, -1.0, 1.5, inf.d, -inf.d, nan.d, tiny.d, 1e300 };
    const int64_t integers[SPECIALS] = { 0, 1, -1, 2, INT64_MAX, INT64_MIN, INT32_MAX, INT32_MIN, (int64_t)UINT32_MAX, -2 };
    for (size_t i = 0; i < PAIRS; i++) {
        da[i] = specials[i / SPECIALS];
        db[i] = specials[i % SPECIALS];
        fa[i] = (float)da[i];
        fb[i] = (float)db[i];
        la[i] = integers[i / SPECIALS];
        lb[i] = integers[i % SPECIALS];
        ia[i] = (int32_t)la[i];
        ib[i] = (int32_t)lb[i];
    }
    uint64_t state = UINT64_C(0x9E3779B97F4A7C15);
    for (size_t i = 0; i < MASKED; i++) {
        state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        bits[i] = i < 8 ? (UINT64_C(0xFFFFFFFFFFFFFF00) | (i << 4)) ^ (i & 1 ? UINT64_C(0xFFFF0000FFFF0000) : 0) : state;
    }
    uint64_t total = 0;
    for (int rep = 0; rep < BENCH_PICK(200, 2); rep++) {
        uint64_t h = kfcmp64(da, db, PAIRS, flags);
        if (!rep)
            printf("fcmp64 %llx %llx\n", (unsigned long long)h, (unsigned long long)flags_sum(PAIRS * FP_PREDICATES));
        total += h;
        h = kfcmp32(fa, fb, PAIRS, flags);
        if (!rep)
            printf("fcmp32 %llx %llx\n", (unsigned long long)h, (unsigned long long)flags_sum(PAIRS * FP_PREDICATES));
        total += h;
        h = kicmp64(la, lb, PAIRS, flags);
        if (!rep)
            printf("icmp64 %llx %llx\n", (unsigned long long)h, (unsigned long long)flags_sum(PAIRS * INT_COMPARES));
        total += h;
        h = kicmp32(ia, ib, PAIRS, flags);
        if (!rep)
            printf("icmp32 %llx %llx\n", (unsigned long long)h, (unsigned long long)flags_sum(PAIRS * INT_COMPARES));
        total += h;
        h = kandtest(bits, MASKED, flags);
        if (!rep)
            printf("andtest %llx %llx\n", (unsigned long long)h, (unsigned long long)flags_sum(MASKED * AND_COMPARES));
        total += h;
    }
    printf("conditions %llx\n", (unsigned long long)total);
    return 0;
}
