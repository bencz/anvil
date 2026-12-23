#include <stdint.h>
#include <stdio.h>

/* Vector loops entered with trips from 0 to 40 from several starts: too
 * short for one vector iteration, the scalar loop alone runs from the
 * start (the vector setup skipped); longer ones resume it after the vector
 * loop.  Maps, accumulators from nonzero starts (signed and unsigned
 * indices, a start past the end included), minimum and maximum, a search
 * leaving early and overlapping arrays. */
#define N 48

static int32_t a[N + 8], b[N + 8];
static uint8_t bytes[N];

static void map(int32_t *dst, const int32_t *src, int from, int n)
{
    for (int i = from; i < n; i++)
        dst[i] = (int32_t)((uint32_t)src[i] * 3u + 1u);
}

static uint32_t sum(const int32_t *src, int from, int n, uint32_t init)
{
    uint32_t s = init;
    for (int i = from; i < n; i++)
        s += (uint32_t)src[i];
    return s;
}

static uint32_t unsigned_sum(const int32_t *src, unsigned from, unsigned n)
{
    uint32_t s = 5;
    for (unsigned i = from; i < n; i++)
        s += (uint32_t)src[i] * 7u;
    return s;
}

static uint32_t product(const int32_t *src, int from, int n)
{
    uint32_t p = 7;
    for (int i = from; i < n; i++)
        p *= (uint32_t)src[i] | 1u;
    return p;
}

static int32_t smallest(const int32_t *src, int n, int32_t init)
{
    int32_t m = init;
    for (int i = 0; i < n; i++)
        m = src[i] < m ? src[i] : m;
    return m;
}

static uint8_t largest(const uint8_t *src, int n)
{
    uint8_t m = 3;
    for (int i = 0; i < n; i++)
        m = src[i] > m ? src[i] : m;
    return m;
}

static int find(const int32_t *src, int n, int32_t key)
{
    for (int i = 0; i < n; i++) {
        if (src[i] == key)
            return i;
    }
    return -1;
}

int main(void)
{
    uint64_t check = 0;
    for (int n = 0; n <= 40; n++) {
        for (int from = 0; from < 3; from++) {
            for (int i = 0; i < N + 8; i++) {
                a[i] = (int32_t)((i * 2654435761u) >> 23) - 200;
                b[i] = 0;
            }
            for (int i = 0; i < N; i++)
                bytes[i] = (uint8_t)(i * 37 + n);
            map(b, a, from, n);
            map(a + 1, a, from, n);
            for (int i = 0; i < N + 8; i++)
                check = check * 31 + (uint32_t)b[i] + (uint32_t)a[i];
            check = check * 31 + sum(a, from, n, 1000u - (uint32_t)n);
            check = check * 31 + unsigned_sum(a, (unsigned)from, (unsigned)n);
            check = check * 31 + product(a, from, n);
            check = check * 31 + (uint32_t)smallest(a, n, n * 5 - 100);
            check = check * 31 + largest(bytes, n);
            check = check * 31 + (uint32_t)find(a, n, a[n / 2]);
            check = check * 31 + (uint32_t)find(a, n, 12345);
        }
    }
    /* Starts far past the end: an unsigned start near the top of its range,
     * a negative signed limit. */
    volatile unsigned far = 0xFFFFFFF0u;
    volatile int below = -3;
    check = check * 31 + unsigned_sum(a, far, 5u);
    check = check * 31 + product(a, 5, below);
    check = check * 31 + sum(a, 7, below, 9u);
    printf("short trips %llu\n", (unsigned long long)check);
    return 0;
}
