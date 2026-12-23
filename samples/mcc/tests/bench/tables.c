/* A small lookup table initialized in a loop, and a status flag set and
 * reset around a branch: the table's zeros and the flag's first store are
 * overwritten before anything reads them. */
#include <stdint.h>
#include <stdio.h>

int32_t status;
int32_t hits;

static int32_t data[1 << 16];

static int32_t tables(const int32_t *values, int32_t n)
{
    uint32_t sum = 0;
    for (int32_t i = 0; i < n; i++) {
        int32_t t[8] = {3, 1, 4, 1, 5, 9, 2, 6};
        int32_t v = values[i];
        status = 1;
        if (v & 8) {
            sum += (uint32_t)v * 3u;
            hits++;
        } else {
            sum -= (uint32_t)v;
        }
        status = 0;
        sum += (uint32_t)t[v & 7];
    }
    return (int32_t)sum;
}

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < (1 << 16); i++) {
        state = state * 1103515245u + 12345u;
        data[i] = (int32_t)(state >> 8);
    }
    int32_t total = 0;
    for (int round = 0; round < 2000; round++)
        total += tables(data, 1 << 16);
    printf("tables %d %d %d\n", total, status, hits);
    return 0;
}
