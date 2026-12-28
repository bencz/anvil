#include "bench.h"

const uint8_t *kfind(const uint8_t *p, size_t n, uint32_t key);

/* Bytes below 200, with each key from 200 to 255 planted once: a search
 * runs about half the buffer before it finds its key. */
static uint8_t text[BENCH_PICK(1 << 16, 1 << 12)];

int main(void)
{
    for (size_t i = 0; i < sizeof(text); i++)
        text[i] = (uint8_t)((i * 37 + i / 11) % 200);
    for (uint32_t key = 200; key < 256; key++)
        text[(key * 2654435761u) % sizeof(text)] = (uint8_t)key;
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(400, 2); rep++)
        for (uint32_t key = 200; key < 257; key++) {
            const uint8_t *at = kfind(text + (rep & 3), sizeof(text) - 4, key);
            h = h * 31 + (at ? (uint32_t)(at - text) : 0xffffu);
        }
    printf("find %u\n", h);
    return 0;
}
