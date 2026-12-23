/* Narrow integers computed in wider registers: char and short arithmetic
 * that wraps, left and right shifts, division and remainder, values live
 * across calls (spilled and reloaded, then extended), variadic calls with
 * and without a floating-point argument, and narrow updates in memory whose
 * operand is a narrow value extended.  -128 / -1 of two chars is 128 in
 * int, as C promotes them: no 8-bit division may compute it. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

static volatile uint8_t bytes[24] = { 0, 1, 2, 127, 128, 129, 200, 250, 251, 252, 253, 254, 255, 7, 77, 99, 100, 101, 160, 170, 180, 190, 240, 245 };
static volatile int8_t signed_bytes[8] = { -128, -100, -7, -1, 0, 1, 7, 127 };
static volatile uint16_t halves[8] = { 0, 1, 255, 256, 32767, 32768, 65534, 65535 };
static volatile int16_t signed_halves[8] = { -32768, -1000, -7, -1, 0, 1, 7, 32767 };

static int calls;
static void touch(void)
{
    calls++;
}
static void (*volatile opaque)(void) = touch;

static unsigned across_calls(void)
{
    uint8_t v[24];
    for (int i = 0; i < 24; i++)
        v[i] = (uint8_t)(bytes[i] + i + 1);
    opaque();
    opaque();
    unsigned sum = 0;
    for (int i = 0; i < 24; i++)
        sum = sum * 3 + v[i];
    return sum;
}

static unsigned across_calls_unrolled(void)
{
    uint8_t a = (uint8_t)(bytes[0] + 201), b = (uint8_t)(bytes[6] + 100), c = (uint8_t)(bytes[12] * 3), d = (uint8_t)(bytes[3] << 1);
    uint16_t e = (uint16_t)(halves[7] + 2), f = (uint16_t)(halves[5] * 2), g = (uint16_t)(halves[2] << 9);
    int8_t h = (int8_t)(signed_bytes[7] + 1), k = (int8_t)(signed_bytes[0] - 1);
    int16_t m = (int16_t)(signed_halves[7] + 1);
    opaque();
    return (((((((((a * 7u + b) * 7u + c) * 7u + d) * 7u + e) * 7u + f) * 7u + g) * 7u + (unsigned)(h + 300)) * 7u + (unsigned)(k + 300)) * 7u) +
           (unsigned)(m + 40000);
}

static unsigned wraps(void)
{
    unsigned sum = 0;
    for (int i = 0; i < 24; i++) {
        uint8_t x = bytes[i], y = bytes[23 - i];
        uint8_t s = (uint8_t)(x + y), p = (uint8_t)(x * y), l = (uint8_t)(x << (i & 7)), r = (uint8_t)(x >> (i & 7)), n = (uint8_t)~x, q = (uint8_t)-x;
        sum = sum * 31 + s + p * 3u + l * 5u + r * 7u + n * 11u + q * 13u;
    }
    for (int i = 0; i < 8; i++) {
        uint16_t x = halves[i], y = halves[7 - i];
        int16_t sx = signed_halves[i];
        int8_t b = signed_bytes[i];
        uint16_t s = (uint16_t)(x + y), l = (uint16_t)(x << (i * 2)), r = (uint16_t)(x >> i);
        int16_t sr = (int16_t)(sx >> (i & 15));
        int8_t br = (int8_t)(b >> (i & 7)), bl = (int8_t)((unsigned)b << (i & 7));
        sum = sum * 31 + s + l * 3u + r * 5u + (unsigned)(sr + 40000) * 7u + (unsigned)(br + 300) * 11u + (unsigned)(bl + 300) * 13u;
    }
    return sum;
}

static unsigned divisions(void)
{
    unsigned sum = 0;
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) {
            int8_t a = signed_bytes[i], b = signed_bytes[j];
            uint8_t ua = bytes[i * 3], ub = bytes[j * 3 + 1];
            int16_t ha = signed_halves[i], hb = signed_halves[j];
            uint16_t uha = halves[i], uhb = halves[j];
            if (b != 0)
                sum = sum * 3 + (unsigned)(int8_t)(a / b + 1) + (unsigned)(uint8_t)(a % b + 1);
            if (ub != 0)
                sum = sum * 3 + (uint8_t)(ua / ub + 1) + (uint8_t)(ua % ub + 1);
            if (hb != 0)
                sum = sum * 3 + (unsigned)(int16_t)(ha / hb + 1) + (unsigned)(uint16_t)(ha % hb + 1);
            if (uhb != 0)
                sum = sum * 3 + (uint16_t)(uha / uhb + 1) + (uint16_t)(uha % uhb + 1);
        }
    }
    return sum;
}

static unsigned variadic_sum(int count, ...)
{
    va_list args;
    va_start(args, count);
    unsigned sum = 0;
    for (int i = 0; i < count; i++)
        sum = sum * 5 + (unsigned)va_arg(args, int);
    va_end(args);
    return sum;
}

static double variadic_mixed(int count, ...)
{
    va_list args;
    va_start(args, count);
    int whole = va_arg(args, int);
    double fraction = va_arg(args, double);
    int last = va_arg(args, int);
    va_end(args);
    return count + whole + fraction + last;
}

static void updates(int16_t *wide, uint8_t *narrow, int16_t step, uint8_t add)
{
    for (int i = 0; i < 4; i++) {
        wide[i] = (int16_t)(wide[i] + step);
        wide[i + 4] = (int16_t)(wide[i + 4] - (int16_t)(step * 3));
        narrow[i] = (uint8_t)(narrow[i] + add);
        narrow[i + 4] = (uint8_t)(narrow[i + 4] ^ add);
    }
}

int main(void)
{
    printf("across calls: %u\n", across_calls());
    printf("across calls unrolled: %u\n", across_calls_unrolled());
    printf("wraps: %u\n", wraps());
    printf("divisions: %u\n", divisions());
    printf("variadic: %u\n", variadic_sum(5, bytes[3], (uint8_t)(bytes[6] + 100), signed_bytes[2], halves[6], signed_halves[1]));
    printf("variadic mixed: %.3f\n", variadic_mixed(3, (uint8_t)(bytes[12] + 2), 0.25, (int8_t)(signed_bytes[7] + 2)));
    int16_t wide[8] = { -32768, -1, 0, 1, 32767, 1000, -1000, 7 };
    uint8_t narrow[8] = { 0, 1, 128, 255, 7, 77, 200, 250 };
    updates(wide, narrow, (int16_t)(signed_halves[7] - 32760), (uint8_t)(bytes[12] + 9));
    for (int i = 0; i < 8; i++)
        printf("%d %u%s", wide[i], narrow[i], i == 7 ? "\n" : ", ");
    printf("calls: %d\n", calls);
    return 0;
}
