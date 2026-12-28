/* A double's and a float's bits through memcpy and through a union, and
 * back: signed zeros, denormals, infinities, NaN payloads (quiet ones: a
 * signalling NaN may be quieted by a floating load on some targets), the
 * largest and smallest normals.  The values come from volatile storage, so
 * the conversions stay in the code. */
#include <stdio.h>
#include <string.h>

typedef unsigned long long u64;
typedef unsigned int u32;

static u64 bits_by_copy(double value)
{
    u64 bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static double value_by_copy(u64 bits)
{
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static u64 bits_by_union(double value)
{
    union { double value; u64 bits; } image;
    image.value = value;
    return image.bits;
}

static double value_by_union(u64 bits)
{
    union { u64 bits; double value; } image;
    image.bits = bits;
    return image.value;
}

static u32 float_bits(float value)
{
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static float float_value(u32 bits)
{
    union { u32 bits; float value; } image;
    image.bits = bits;
    return image.value;
}

static volatile u64 doubles[] = {0, 0x8000000000000000ull, 0x0000000000000001ull, 0x800fffffffffffffull, 0x3ff0000000000000ull,
                                 0x7fefffffffffffffull, 0x0010000000000000ull, 0x7ff0000000000000ull, 0xfff0000000000000ull,
                                 0x7ff8000000000000ull, 0x7ff8000000000001ull, 0xfff8dead0000beefull, 0x0123456789abcdefull};
static volatile u32 floats[] = {0, 0x80000000u, 0x00000001u, 0x807fffffu, 0x3f800000u, 0x7f7fffffu,
                                0x7f800000u, 0xff800000u, 0x7fc00000u, 0x7fc00001u, 0xffc0beefu, 0x12345678u};

int main(void)
{
    unsigned wrong = 0;
    for (unsigned i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        u64 bits = doubles[i];
        double copied = value_by_copy(bits), joined = value_by_union(bits);
        u64 back = bits_by_copy(copied), again = bits_by_union(joined);
        printf("%016llx %016llx %016llx\n", bits, back, again);
        wrong += back != bits || again != bits;
    }
    for (unsigned i = 0; i < sizeof(floats) / sizeof(floats[0]); i++) {
        u32 bits = floats[i];
        u32 back = float_bits(float_value(bits));
        printf("%08x %08x\n", bits, back);
        wrong += back != bits;
    }
    double negative_zero = value_by_copy(0x8000000000000000ull);
    printf("%d %d %u\n", negative_zero == 0.0, bits_by_union(-negative_zero) == 0, wrong);
    return 0;
}
