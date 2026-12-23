/* Block memory operations: small constant copies, fills and compares (inline),
 * copies of run-time sizes (the C library), and struct copies past MCC's
 * unrolling limit. */
#include <stdio.h>
#include <string.h>

struct record {
    long fields[96];
};

static unsigned char pool[1 << 16];
static struct record records[64];

int main(void)
{
    unsigned long sum = 0;
    for (size_t i = 0; i < sizeof pool; i++)
        pool[i] = (unsigned char)(i * 13 + 7);
    for (int r = 0; r < 64; r++)
        for (int f = 0; f < 96; f++)
            records[r].fields[f] = r * 100 + f;
    for (long rep = 0; rep < 3000000; rep++) {
        size_t offset = (size_t)(rep * 97) & 0x7FF0;
        unsigned char key[24];
        memcpy(key, pool + offset, 24);
        key[rep & 7] ^= 1;
        sum += memcmp(key, pool + offset, 24) < 0;
        memset(key + 8, (int)(rep & 0xFF), 16);
        sum += key[10] + key[23];
        size_t count = (size_t)(rep & 255) + 1;
        memcpy(pool + 40000, pool + offset, count);
        sum += pool[40000 + count - 1];
        struct record copy = records[rep & 63];
        copy.fields[rep % 96] += rep;
        records[(rep + 1) & 63] = copy;
        sum += (unsigned long)copy.fields[95];
    }
    printf("%lu\n", sum);
    return 0;
}
