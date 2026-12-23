/* A reader of packed binary records, as file formats and network headers
 * are read: each record is a 16-bit little-endian kind, a 32-bit
 * big-endian length and a 64-bit little-endian value, at any byte offset,
 * every field assembled from its bytes. */
#include <stdint.h>
#include <stdio.h>

enum { RECORD = 14, RECORDS = 1 << 16 };

static uint8_t stream[RECORD * RECORDS + 8];

static uint16_t get16le(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t get64le(const uint8_t *p)
{
    return (uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 24 | (uint64_t)p[4] << 32 | (uint64_t)p[5] << 40 |
           (uint64_t)p[6] << 48 | (uint64_t)p[7] << 56;
}

static uint64_t scan(const uint8_t *p, size_t records)
{
    uint64_t h = 0;
    for (size_t i = 0; i < records; i++, p += RECORD) {
        uint16_t kind = get16le(p);
        uint32_t length = get32be(p + 2);
        uint64_t value = get64le(p + 6);
        h = (h ^ value) * 0x100000001b3ull + kind * (uint64_t)length;
    }
    return h;
}

int main(void)
{
    uint32_t seed = 2463534242u;
    for (size_t i = 0; i < sizeof(stream); i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        stream[i] = (uint8_t)(seed >> 7);
    }
    uint64_t h = 0;
    for (int rep = 0; rep < 1500; rep++)
        h += scan(stream + (rep & 7), RECORDS) ^ (uint64_t)rep;
    printf("bytes %llu\n", (unsigned long long)h);
    return 0;
}
