/* Unsigned orders against the largest value of each width (csmith seed 3645,
 * x86-64 at -O0, -Og and -O1): x86-64 printed x u<= c as x u< c + 1, and for
 * the 64-bit maximum c + 1 wrapped to 0, so "0 <= 18446744073709551615UL"
 * was false. */
#include <stdint.h>
#include <stdio.h>

static volatile uint64_t wide[] = { 0, 1, 0x7FFFFFFFFFFFFFFFull, UINT64_MAX };
static volatile uint32_t word[] = { 0, 1, 0x7FFFFFFFu, UINT32_MAX };

int main(void)
{
    unsigned mask = 0;
    int bit = 0;
    for (int i = 0; i < 4; i++) {
        mask |= (unsigned)(wide[i] <= UINT64_MAX) << bit++;
        mask |= (unsigned)(wide[i] > UINT64_MAX) << bit++;
        mask |= (unsigned)(wide[i] <= UINT64_MAX - 1) << bit++;
        mask |= (unsigned)(word[i] <= UINT32_MAX) << bit++;
        mask |= (unsigned)(word[i] > UINT32_MAX - 1) << bit++;
    }
    int literal = 0;
    if (0 <= 18446744073709551615UL)
        literal = 1;
    int count = 0;
    for (volatile int8_t g = 10; g < 26; g += 7)
        if (0 <= 18446744073709551615UL)
            count++;
    printf("%08x %d %d\n", mask, literal, count);
    return 0;
}
