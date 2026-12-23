/* Pairs of 32-bit words packed into 64-bit keys, as a hash of coordinate
 * pairs or a table of (id, version) entries builds them, a field of the
 * key replaced under a mask, and the key's lowest set bit counted. */
#include <stdint.h>
#include <stdio.h>

enum { WORDS = 1 << 16, ROUNDS = 400 };

static uint32_t words[WORDS + 1];

static uint64_t keys(const uint32_t *p, size_t n)
{
    uint64_t h = 0;
    for (size_t i = 0; i + 2 <= n; i += 2) {
        uint64_t key = (uint64_t)p[i + 1] << 32 | p[i];
        uint64_t tagged = (key & ~UINT64_C(0xff0)) | (((uint64_t)p[i + 1] << 4) & UINT64_C(0xff0));
        h = h * 31 + (key ^ (tagged << 1)) + (uint64_t)__builtin_ctzll(key | UINT64_C(1) << 63);
    }
    return h;
}

int main(void)
{
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < WORDS + 1; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        words[i] = seed;
    }
    uint64_t h = 0;
    for (int round = 0; round < ROUNDS; round++)
        h += keys(words + (round & 1), WORDS) ^ (uint64_t)round;
    printf("pack %llu\n", (unsigned long long)h);
    return 0;
}
