#include <stddef.h>
#include <stdint.h>

/* Compares per element: every FCMP predicate, every integer compare. */
enum { FP_PREDICATES = 16, INT_COMPARES = 10 };

static int fp_predicate(int k, double x, double y)
{
    int unordered = x != x || y != y;
    switch (k) {
    case 0: return 0;
    case 1: return x == y;
    case 2: return x > y;
    case 3: return x >= y;
    case 4: return x < y;
    case 5: return x <= y;
    case 6: return x < y || x > y;
    case 7: return !unordered;
    case 8: return unordered || x == y;
    case 9: return unordered || x > y;
    case 10: return unordered || x >= y;
    case 11: return unordered || x < y;
    case 12: return unordered || x <= y;
    case 13: return x != y;
    case 14: return unordered;
    default: return 1;
    }
}

static int int_predicate(int k, int64_t x, int64_t y, uint64_t ux, uint64_t uy)
{
    switch (k) {
    case 0: return x == y;
    case 1: return x != y;
    case 2: return x < y;
    case 3: return x <= y;
    case 4: return x > y;
    case 5: return x >= y;
    case 6: return ux < uy;
    case 7: return ux <= uy;
    case 8: return ux > uy;
    default: return ux >= uy;
    }
}

static uint64_t mix(uint64_t h, int c, int k, int count, size_t i, uint8_t *flags)
{
    uint64_t j = (uint64_t)i;
    h = h * 31 + (uint64_t)(uint32_t)(c ? (uint32_t)(k + 1) : (uint32_t)j) + (c ? j : (uint64_t)(int64_t)-(k + 1));
    flags[i * (size_t)count + (size_t)k] = (uint8_t)c;
    if (c)
        h ^= (uint64_t)(k + 1);
    return h;
}

uint64_t kfcmp64(const double *a, const double *b, size_t n, uint8_t *flags)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < FP_PREDICATES; k++)
            h = mix(h, fp_predicate(k, a[i], b[i]), k, FP_PREDICATES, i, flags);
    }
    return h;
}

uint64_t kfcmp32(const float *a, const float *b, size_t n, uint8_t *flags)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < FP_PREDICATES; k++)
            h = mix(h, fp_predicate(k, a[i], b[i]), k, FP_PREDICATES, i, flags);
    }
    return h;
}

uint64_t kicmp64(const int64_t *a, const int64_t *b, size_t n, uint8_t *flags)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < INT_COMPARES; k++)
            h = mix(h, int_predicate(k, a[i], b[i], (uint64_t)a[i], (uint64_t)b[i]), k, INT_COMPARES, i, flags);
    }
    return h;
}

uint64_t kicmp32(const int32_t *a, const int32_t *b, size_t n, uint8_t *flags)
{
    uint64_t h = 0;
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < INT_COMPARES; k++)
            h = mix(h, int_predicate(k, a[i], b[i], (uint32_t)a[i], (uint32_t)b[i]), k, INT_COMPARES, i, flags);
    }
    return h;
}

static const struct {
    unsigned bits;
    uint64_t mask;
} and_tests[] = {
    {8, 0x01}, {8, 0x80}, {16, 0x8000}, {16, 0x0FF0}, {32, 0x80000000u}, {32, 0x00010001u}, {64, UINT64_C(0x8000000000000000)}, {64, UINT64_C(0xFFFF00000000)},
};

uint64_t kandtest(const uint64_t *a, size_t n, uint8_t *flags)
{
    uint64_t h = 0;
    int count = 2 * (int)(sizeof(and_tests) / sizeof(and_tests[0]));
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < count; k++) {
            unsigned bits = and_tests[k / 2].bits;
            uint64_t value = bits == 64 ? a[i] : a[i] & ((UINT64_C(1) << bits) - 1);
            int zero = (value & and_tests[k / 2].mask) == 0;
            h = mix(h, k % 2 ? !zero : zero, k, count, i, flags);
        }
    }
    return h;
}
