/* Sorting networks on triples: three compare-and-swaps of array elements,
 * each test reading what the previous swap stored or tested. */
#include <stdint.h>
#include <stdio.h>

static int32_t data[1024 * 3];

static uint32_t sort3(int32_t *a, int32_t n)
{
    uint32_t h = 2166136261u;
    for (int32_t i = 0; i < n; i++) {
        int32_t *t = a + (i & 1023) * 3;
        t[1] = (int32_t)((uint32_t)t[1] * 1103515245u + (uint32_t)i);
        if (t[0] > t[1]) { int32_t s = t[0]; t[0] = t[1]; t[1] = s; }
        if (t[1] > t[2]) { int32_t s = t[1]; t[1] = t[2]; t[2] = s; }
        if (t[0] > t[1]) { int32_t s = t[0]; t[0] = t[1]; t[1] = s; }
        h = (h ^ (uint32_t)t[0] ^ (uint32_t)t[2]) * 16777619u;
    }
    return h;
}

int main(void)
{
    uint32_t state = 12345u;
    for (int i = 0; i < 1024 * 3; i++) {
        state = state * 1103515245u + 12345u;
        data[i] = (int32_t)(state >> 1);
    }
    uint32_t h = sort3(data, 60000000);
    uint32_t check = 0;
    for (int i = 0; i < 1024 * 3; i++)
        check = (check ^ (uint32_t)data[i]) * 16777619u;
    printf("sort3 %u %u\n", h, check);
    return 0;
}
