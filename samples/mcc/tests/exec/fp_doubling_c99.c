/* Products by 2.0 (which compile as a sum of the value with itself) over
 * the values where a different result would show: signed zeros,
 * infinities, quiet NaNs of either sign with a payload, the largest finite
 * values (which overflow), subnormals and values that round, in double and
 * float, printed as their bits. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t double_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static uint32_t float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static double double_of(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static float float_of(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double twice(double x)
{
    return x * 2.0;
}

static float twice_float(float x)
{
    return 2.0f * x;
}

static double (*volatile twice_ptr)(double) = twice;
static float (*volatile twice_float_ptr)(float) = twice_float;

int main(void)
{
    static const uint64_t doubles[] = {
        0x0000000000000000ull, 0x8000000000000000ull, 0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000123ull,
        0xfff8000000000456ull, 0x7fefffffffffffffull, 0xffefffffffffffffull, 0x0000000000000001ull, 0x800fffffffffffffull,
        0x3ff0000000000001ull, 0x400921fb54442d18ull, 0x7fe0000000000000ull, 0x0010000000000000ull,
    };
    static const uint32_t floats[] = {
        0x00000000u, 0x80000000u, 0x7f800000u, 0xff800000u, 0x7fc00123u, 0xffc00456u, 0x7f7fffffu,
        0xff7fffffu, 0x00000001u, 0x807fffffu, 0x3f800001u, 0x40490fdbu, 0x7f000000u, 0x00800000u,
    };
    for (size_t index = 0; index < sizeof(doubles) / sizeof(doubles[0]); index++) {
        double x = double_of(doubles[index]);
        printf("double %016llx -> %016llx\n", (unsigned long long)doubles[index], (unsigned long long)double_bits(twice_ptr(x)));
    }
    for (size_t index = 0; index < sizeof(floats) / sizeof(floats[0]); index++) {
        float x = float_of(floats[index]);
        printf("float %08x -> %08x\n", (unsigned)floats[index], (unsigned)float_bits(twice_float_ptr(x)));
    }
    double sum = 0;
    for (int step = -40; step <= 40; step++)
        sum += twice_ptr(step * 0.37) - step * 0.74;
    printf("sum %.17g\n", sum);
    return 0;
}
