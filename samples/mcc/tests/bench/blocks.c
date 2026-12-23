/* Block memory operations: small constant copies, fills and compares (inline),
 * copies of run-time sizes (the C library), copies of a large struct, and
 * small structs copied through locals and zeroed (split into their fields). */
#include <stdio.h>
#include <string.h>

struct record {
    long fields[96];
};

static unsigned char pool[1 << 16];
static struct record records[64];

struct item {
    int key;
    short low, high;
    double weight;
    const unsigned char *data;
};

static struct item items[256];

int main(void)
{
    unsigned long sum = 0;
    for (size_t i = 0; i < sizeof pool; i++)
        pool[i] = (unsigned char)(i * 13 + 7);
    for (int r = 0; r < 64; r++)
        for (int f = 0; f < 96; f++)
            records[r].fields[f] = r * 100 + f;
    for (int i = 0; i < 256; i++)
        items[i] = (struct item){i * 7, (short)i, (short)-i, i * 0.5, pool + i};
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
        for (int k = 0; k < 8; k++) {
            struct item item = items[(rep + k) & 255];
            item.key += item.low;
            item.weight = item.weight * 0.5 + 1.0;
            struct item fresh = {0};
            fresh.high = item.high;
            items[(rep * 3 + k) & 255] = item;
            items[(rep * 5 + k + 1) & 255].data = fresh.data ? fresh.data : item.data;
            sum += (unsigned long)(item.key + fresh.high + item.data[0]) + (unsigned long)item.weight;
        }
    }
    printf("%lu\n", sum);
    return 0;
}
