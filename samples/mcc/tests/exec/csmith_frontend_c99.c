/* Valid C that MCC rejected, reduced from csmith programs (tests/fuzz_csmith.py):
 * a subscript inside a subscript (the lexer read "]]" as one token), null
 * pointer constants cast to another pointer type as static initializers, the
 * address of a global that is itself a pointer, a byte sign-extended to a
 * short, and unary -, + and ~ of narrow operands (promoted to int first). */
#include <stdint.h>
#include <stdio.h>

static int32_t g_values[4] = { 3, 1, 2, 0 };
static int32_t g_index[3] = { 2, 0, 1 };
static int32_t *g_null = (void *)0;
static int32_t *g_nulls[3] = { (void *)0, (int32_t *)0, (int32_t *)(void *)0 };
static volatile int32_t *volatile g_volatile_null = (void *)0;
static int16_t g_short = 7;
static int16_t *g_short_pointer = &g_short;
static int8_t g_byte = -100;

static int16_t widen(int8_t value)
{
    int16_t wide = value;
    return (int16_t)(wide * 3);
}

static int promoted(uint8_t byte, uint16_t half, int8_t small)
{
    int values[4];
    values[0] = (~byte);
    values[1] = -half;
    values[2] = +small;
    values[3] = ~half + -byte;
    return values[0] + values[1] * 3 + values[2] * 5 + values[3] * 7;
}

int main(void)
{
    int16_t **address = &g_short_pointer;
    int32_t ***triple;
    int32_t **double_pointer = &g_null;
    int sum = 0;

    if (g_values[g_index[2]])
        sum += g_values[g_index[g_index[1]]];
    sum += g_values[g_index[0]] * 10;
    triple = &double_pointer;
    sum += (**triple == (void *)0) + (g_nulls[0] == 0) + (g_nulls[2] == 0) + (g_volatile_null == 0);
    sum += **address;
    *address = (void *)0;
    sum += g_short_pointer == 0;
    sum += widen(g_byte);
    printf("sum = %d, promoted = %d\n", sum, promoted(200, 40000, -9));
    return sum == -266 ? 0 : 1;
}
