/* Elements changing width in one loop: bytes and halves widened into
 * words for a sum (C's promotions), stored narrowed to halves. */
#include <stdint.h>
#include <stdio.h>

#define N 4096
static int8_t bytes[N];
static uint16_t halves[N];
static int16_t out_halves[N];
static int32_t words[N];

static void widths(int n)
{
    for (int i = 0; i < n; i++)
        out_halves[i] = (int16_t)((bytes[i] + halves[i] + words[i]) >> 2);
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        bytes[i] = (int8_t)((i * 37 + 11) % 256 - 128);
        halves[i] = (uint16_t)(i * 977 + 13);
        words[i] = i * 12345 - 1000000;
    }
    long long total = 0;
    for (int rep = 0; rep < 50000; rep++) {
        widths(N - (rep & 15));
        total += out_halves[rep & 1023];
    }
    printf("widths %lld\n", total);
    return 0;
}
