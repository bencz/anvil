/* Loops whose last iterations run past the vector loop: the remainder
 * (masked vector iterations, a narrower vector loop or the scalar loop,
 * whichever the target and CPU make cheapest) must store only the elements
 * in range, read nothing past them, and finish every accumulator. */
#include <stdio.h>
#include <stdint.h>

static void triple(int32_t *dst, const int32_t *src, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = src[i] * 3 + 1;
}

static void scale_from(double *v, unsigned start, unsigned end, double k)
{
    for (unsigned i = start; i != end; i++)
        v[i] = v[i] * k + 0.5;
}

static void add64(int64_t *dst, const int64_t *a, const int64_t *b, long n)
{
    for (long i = 0; i < n; i++)
        dst[i] = a[i] + b[i];
}

/* Entered with start past end as well: no iteration runs. */
static void fill_range(int32_t *dst, const int32_t *src, int start, int end)
{
    for (int i = start; i < end; i++)
        dst[i] = src[i] * 5 - 7;
}

static void sum_float(float *dst, const float *a, const float *b, int n)
{
    for (int i = 0; i < n; i++)
        dst[i] = a[i] * 2.0f - b[i];
}

/* An early exit: the first element above `key`, or n. */
static int first_above(const int32_t *a, int n, int32_t key)
{
    for (int i = 0; i < n; i++)
        if (a[i] > key)
            return i;
    return n;
}

static int32_t sum32(const int32_t *a, int n)
{
    int32_t s = 7;
    for (int i = 0; i < n; i++)
        s += a[i] ^ 5;
    return s;
}

static uint32_t xor32(const uint32_t *a, unsigned n)
{
    uint32_t x = 0x1234u;
    for (unsigned i = 0; i < n; i++)
        x ^= a[i] * 3u;
    return x;
}

static int32_t min32(const int32_t *a, int n)
{
    int32_t m = 1000000;
    for (int i = 0; i < n; i++)
        m = a[i] < m ? a[i] : m;
    return m;
}

static int64_t max64(const int64_t *a, int n)
{
    int64_t m = -5;
    for (int i = 0; i < n; i++)
        m = a[i] > m ? a[i] : m;
    return m;
}

static int32_t bytes_sum(const uint8_t *a, int n)
{
    int32_t s = 0;
    for (int i = 0; i < n; i++)
        s += a[i];
    return s;
}

static int32_t shorts_sum(const int16_t *a, int n)
{
    int32_t s = 3;
    for (int i = 0; i < n; i++)
        s += a[i] + 1;
    return s;
}

/* Elements past the end carry a canary that no stored value equals. */
#define SPAN 72
#define CANARY 0x5a5a5a5a

static int32_t src32[SPAN], dst32[SPAN], range32[SPAN];
static int64_t a64[SPAN], b64[SPAN], d64[SPAN];
static double v64[SPAN];
static float fa[SPAN], fb[SPAN], fd[SPAN];
static uint8_t bytes[SPAN];
static int16_t shorts[SPAN];

int main(void)
{
    uint64_t check = 0;
    for (int i = 0; i < SPAN; i++) {
        src32[i] = (int32_t)((i * 2654435761u) >> 20) - 300;
        a64[i] = (int64_t)i * 1000003 - 99999;
        b64[i] = (int64_t)(SPAN - i) * 77;
        fa[i] = (float)i * 0.25f;
        fb[i] = (float)(i % 7) - 3.0f;
        bytes[i] = (uint8_t)(i * 37 + 11);
        shorts[i] = (int16_t)(i * 1013 - 30000);
    }
    for (int n = 0; n <= 40; n++) {
        for (int off = 0; off < 3; off++) {
            for (int i = 0; i < SPAN; i++) {
                dst32[i] = CANARY;
                range32[i] = CANARY;
                d64[i] = CANARY;
                fd[i] = -1.0f;
                v64[i] = (double)i;
            }
            triple(dst32 + off, src32 + off, n);
            add64(d64 + off, a64 + off, b64, n);
            sum_float(fd + off, fa, fb + off, n);
            scale_from(v64, (unsigned)off, (unsigned)(off + n), 1.5);
            fill_range(range32, src32, 12 + off, off + n);
            for (int i = 0; i < SPAN; i++) {
                check = check * 31 + (uint32_t)dst32[i];
                check = check * 31 + (uint32_t)range32[i];
                check = check * 31 + (uint64_t)d64[i];
                check = check * 31 + (uint64_t)(int64_t)(fd[i] * 8.0f);
                check = check * 31 + (uint64_t)(int64_t)(v64[i] * 4.0);
            }
            check = check * 31 + (uint32_t)sum32(src32 + off, n);
            check = check * 31 + (uint32_t)first_above(src32 + off, n, 3000 + 100 * off);
            check = check * 31 + xor32((const uint32_t *)src32 + off, (unsigned)n);
            check = check * 31 + (uint32_t)min32(src32 + off, n);
            check = check * 31 + (uint64_t)max64(a64 + off, n);
            check = check * 31 + (uint32_t)bytes_sum(bytes + off, n);
            check = check * 31 + (uint32_t)shorts_sum(shorts + off, n);
        }
        printf("%d %llu\n", n, (unsigned long long)check);
    }
    /* Overlapping operands: the run-time check sends them to the scalar loop. */
    for (int i = 0; i < SPAN; i++)
        dst32[i] = i;
    triple(dst32 + 1, dst32, 30);
    triple(dst32, dst32 + 3, 29);
    for (int i = 0; i < SPAN; i++)
        check = check * 31 + (uint32_t)dst32[i];
    printf("overlap %llu\n", (unsigned long long)check);
    return 0;
}
