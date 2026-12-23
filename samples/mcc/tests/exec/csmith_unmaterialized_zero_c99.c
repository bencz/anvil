/* A zero stored through a pointer while calls keep many values live
 * (csmith seed 465, ARM64 at -O0 and -Og): the allocator rematerialized
 * the zero into a fixed register after the registerless marking, the
 * printer skipped its MOV (the store takes a zero in place) but stored
 * from the register, which still held 0x0F3ADCFE. */
#include <stdint.h>
#include <stdio.h>

static uint64_t g_23 = 0x5FA2EF703C576436ull;
static uint8_t g_36 = 0x30;
static uint8_t g_38[4];
static int32_t g_43 = 0x221494FB;
static int16_t g_59 = 7;
static int8_t g_63 = 0x20;
static int32_t g_65 = 1;
static int32_t *volatile g_64 = &g_65;

static int16_t add16(int16_t a, int16_t b)
{
    return (int16_t)(a + b);
}

static int16_t div16(int16_t a, int16_t b)
{
    return b == 0 ? a : (int16_t)(a / b);
}

static int32_t add32(int32_t a, int32_t b)
{
    return a + b;
}

static uint64_t mul64(uint64_t a, uint64_t b)
{
    return a * b;
}

static uint64_t shl64(uint64_t value, uint32_t shift)
{
    return shift >= 32 ? value : value << shift;
}

static uint32_t step32(uint32_t a, uint32_t b)
{
    return a + b;
}

static uint8_t func_29(uint32_t p_30)
{
    int32_t *l_42 = &g_43;
    uint32_t l_61 = 3;
    for (g_23 = 0; g_23 < 6; g_23 = step32((uint32_t)g_23, 3)) {
        int16_t *l_58 = &g_59;
        const uint32_t l_60 = 0x0F3ADCFE;
        int8_t *l_62 = &g_63;
        *g_64 |= (int32_t)shl64(
            (*l_42 && (*l_62 = (int8_t)(((mul64(0, ((add32(div16(add16(*l_58 = 0, 0), 0), 4) >= g_38[2]), l_61)) ^ (uint64_t)-1) ||
                                        0xC91930E88FEFD6E5ull)))),
            p_30);
        (void)l_60;
        for (g_36 = 0; g_36 == 43; g_36 = (uint8_t)add16(g_36, 9))
            ;
    }
    return (uint8_t)g_65;
}

int main(void)
{
    uint8_t result = func_29(0);
    printf("%d %d %d %d %llu\n", g_59, g_63, g_65, result, (unsigned long long)g_23);
    return g_59 == 0 ? 0 : 1;
}
