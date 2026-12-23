/* A masked value tested against zero by a branch, with arithmetic between
 * the mask and the branch: the branch reads the test's flags, not those of
 * the arithmetic. */
#include <stdint.h>
#include <stdio.h>

unsigned pick(unsigned x, unsigned a, unsigned b)
{
    unsigned sum = a + b, difference = a - b;
    return (x & 16) ? sum : difference;
}

uint64_t pair_low_bits(int16_t p0, int64_t p1, int64_t p3)
{
    uint64_t x0 = (uint64_t)(~p3 & p0);
    return (uint64_t)((uint32_t)((2u == (x0 & 3u)) ? (int16_t)(15 >> ((unsigned)p1 & 31u)) : (int16_t)0) << 8);
}

unsigned (*volatile call_pick)(unsigned, unsigned, unsigned) = pick;
uint64_t (*volatile call_pair_low_bits)(int16_t, int64_t, int64_t) = pair_low_bits;

int main(void)
{
    static const int64_t values[] = {0, 1, 2, 3, -1, -3, 16, 17, 0x7ffe, -0x8000, 0x123456789abcdef0ll, 5};
    unsigned n = sizeof(values) / sizeof(values[0]);
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < n; i++)
        for (unsigned j = 0; j < n; j++) {
            hash = (hash ^ call_pick((unsigned)values[i], (unsigned)values[j], 7u)) * 16777619u;
            for (unsigned k = 0; k < n; k++)
                hash = (hash ^ (uint32_t)call_pair_low_bits((int16_t)values[i], values[k], values[j])) * 16777619u;
        }
    printf("%08x\n", hash);
    return 0;
}
