/* Structs of 16, 32 and 64 words copied through a local with one field
 * changed: larger than SROA splits (the copies stay block operations). */
#include <stdio.h>

#define TABLE 64

struct words16 {
    long values[16];
};

struct words32 {
    long values[32];
};

struct words64 {
    long values[64];
};

static struct words16 table16[TABLE];
static struct words32 table32[TABLE];
static struct words64 table64[TABLE];

static void step16(struct words16 *to, const struct words16 *from, long k)
{
    struct words16 t = *from;
    t.values[3] += k;
    *to = t;
}

static void step32(struct words32 *to, const struct words32 *from, long k)
{
    struct words32 t = *from;
    t.values[3] += k;
    *to = t;
}

static void step64(struct words64 *to, const struct words64 *from, long k)
{
    struct words64 t = *from;
    t.values[3] += k;
    *to = t;
}

int main(void)
{
    for (int i = 0; i < TABLE; i++) {
        for (int j = 0; j < 16; j++)
            table16[i].values[j] = i * j;
        for (int j = 0; j < 32; j++)
            table32[i].values[j] = i + j;
        for (int j = 0; j < 64; j++)
            table64[i].values[j] = i - j;
    }
    long sum = 0;
    for (long rep = 0; rep < 2000000; rep++) {
        long from = rep & (TABLE - 1), to = (rep + 1) & (TABLE - 1);
        step16(&table16[to], &table16[from], rep);
        step32(&table32[to], &table32[from], rep);
        step64(&table64[to], &table64[from], rep);
        sum += table16[to].values[15] + table32[to].values[31] + table64[to].values[63] + table64[to].values[3];
    }
    printf("%ld\n", sum);
    return 0;
}
