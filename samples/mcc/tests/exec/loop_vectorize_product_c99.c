/* Wrapping products of 8-, 16-, 32- and 64-bit elements from a start value,
 * and of signed halfwords, over every length from 0 to 70: vector
 * multiplies and a lane product after the loop where the target multiplies
 * such lanes (64-bit lanes stay scalar). */
#include <stdint.h>
#include <stdio.h>

#define N 70

static uint8_t b8[N];
static uint16_t b16[N];
static uint32_t b32[N];
static uint64_t b64[N];
static int16_t s16[N];

static uint8_t product8(const uint8_t *a, int n, uint8_t p)
{
    for (int i = 0; i < n; i++)
        p = (uint8_t)(p * a[i]);
    return p;
}

static uint16_t product16(const uint16_t *a, int n, uint16_t p)
{
    for (int i = 0; i < n; i++)
        p = (uint16_t)((uint32_t)a[i] * p);
    return p;
}

static uint32_t product32(const uint32_t *a, int n, uint32_t p)
{
    for (int i = 0; i < n; i++)
        p *= a[i];
    return p;
}

static uint64_t product64(const uint64_t *a, int n, uint64_t p)
{
    for (int i = 0; i < n; i++)
        p *= a[i];
    return p;
}

static int16_t product_signed(const int16_t *a, int n)
{
    int16_t p = 1;
    for (int i = 0; i < n; i++)
        p = (int16_t)(p * a[i]);
    return p;
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        b8[i] = (uint8_t)(i * 37 + 3) | 1u;
        b16[i] = (uint16_t)(i * 40503u + 7) | 1u;
        b32[i] = ((uint32_t)i * 2654435761u + 11u) | 1u;
        b64[i] = ((uint64_t)i * 0x9e3779b97f4a7c15u + 13u) | 1u;
        s16[i] = (int16_t)(((i % 5) - 2) * 2 + 1);
    }
    uint64_t check = 0;
    for (int n = 0; n <= N; n++) {
        check = check * 31 + product8(b8, n, (uint8_t)(n | 1));
        check = check * 31 + product16(b16, n, (uint16_t)(n * 3 + 1));
        check = check * 31 + product32(b32, n, (uint32_t)n + 5u);
        check = check * 31 + product64(b64, n, (uint64_t)n * 7u + 1u);
        check = check * 31 + (uint16_t)product_signed(s16, n);
    }
    printf("product %llu\n", (unsigned long long)check);
    printf("tail %u %u %u\n", (unsigned)product8(b8 + 1, 33, 1), (unsigned)product16(b16 + 3, 17, 2), (unsigned)product32(b32 + 5, 9, 3));
    return 0;
}
