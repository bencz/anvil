/* Unary - and ~ promote a narrow integer operand first (C11 6.5.3.3): -c of
 * an unsigned char c is the int -c, ~c the int ~c, and a byte cast of
 * either keeps the low eight bits of that int. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static volatile uint8_t bytes[6] = { 0, 1, 2, 127, 128, 255 };
static volatile int8_t signed_bytes[4] = { -128, -1, 0, 127 };
static volatile uint16_t halves[4] = { 0, 1, 32768, 65535 };
static volatile int16_t signed_halves[4] = { -32768, -1, 0, 32767 };
static volatile bool flag = true;

static unsigned negated_bytes(void)
{
    unsigned sum = 0;
    for (int i = 0; i < 6; i++) {
        uint8_t q = (uint8_t)-bytes[i], n = (uint8_t)~bytes[i];
        sum = sum * 31 + q + n * 7u;
    }
    return sum;
}

int main(void)
{
    long long total = 0;
    for (int i = 0; i < 6; i++) {
        int negative = -bytes[i], inverted = ~bytes[i];
        long long wide = -bytes[i];
        printf("byte %d: %d %d %lld\n", bytes[i], negative, inverted, wide);
        total += negative + inverted;
    }
    for (int i = 0; i < 4; i++) {
        printf("signed byte %d: %d %d\n", signed_bytes[i], -signed_bytes[i], ~signed_bytes[i]);
        printf("half %d: %d %d\n", halves[i], -halves[i], ~halves[i]);
        printf("signed half %d: %d %d\n", signed_halves[i], -signed_halves[i], ~signed_halves[i]);
        total += -halves[i] + ~signed_halves[i];
    }
    printf("bool: %d\n", -flag);
    printf("bytes: %u total: %lld\n", negated_bytes(), total);
    return 0;
}
