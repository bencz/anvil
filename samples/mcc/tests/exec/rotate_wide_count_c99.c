/* A 32-bit rotate whose count is 64 bits wide: the rotate counts by the
 * count's low word, on targets that hold the count in a register pair. */
#include <stdint.h>
#include <stdio.h>

uint32_t rotate_left(uint32_t x, uint64_t n) { return (x << n) | (x >> (32 - n)); }
uint32_t rotate_right(uint32_t x, uint64_t n) { return (x >> n) | (x << (32 - n)); }

uint32_t (*volatile call_left)(uint32_t, uint64_t) = rotate_left;
uint32_t (*volatile call_right)(uint32_t, uint64_t) = rotate_right;

int main(void)
{
    static const uint64_t counts[] = {1, 5, 13, 31};
    for (unsigned i = 0; i < sizeof(counts) / sizeof(counts[0]); i++)
        printf("%u %u\n", (unsigned)call_left(0x80123457u, counts[i]), (unsigned)call_right(0x80123457u, counts[i]));
    return 0;
}
