#include "bench.h"

uint64_t kbits(const uint64_t *words, size_t n);

static uint64_t words[BENCH_PICK(1 << 16, 1 << 10)];

int main(void)
{
    uint64_t state = 0x9e3779b97f4a7c15ull;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        /* Sparse and dense words alike: a few bits, half of them, or most. */
        uint64_t r = state ^ (state >> 29);
        words[i] = i % 3 == 0 ? r & (r >> 17) & (r >> 31) : i % 3 == 1 ? r : r | (r << 7);
    }
    words[0] = 0;
    uint64_t sum = 0;
    for (int rep = 0; rep < BENCH_PICK(400, 4); rep++)
        sum += kbits(words, sizeof(words) / sizeof(words[0]));
    printf("bits %llu\n", (unsigned long long)sum);
    return 0;
}
