/* Test: global accesses whose address part a target may fold into the
 * access (low parts, relative-long forms) read and write the right bytes:
 * struct fields at offsets 2 to 28, array elements of every width, a long
 * read inside a byte array and inside an over-aligned one, static, common
 * and later-defined globals; with -0.0 and conversions to unsigned 64-bit
 * that keep their exact results. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct record {
    char tag;
    char pad;
    short at2;
    int at4;
    long long at8;
    double at16;
    float at24;
    int at28;
};

struct record rec = { 1, 0, -2, 300000, 0x1122334455667788LL, -0.0, 0.1f, 7 };
long larr[5] = { 10, -20, 30, -40, 50 };
short sarr[5] = { 1, -2, 3, -4, 5 };
double darr[4] = { 0.1, -0.0, 1e300, 5e-324 };
float farr[4] = { 0.3f, -0.0f, 3.4e38f, 1.4e-45f };
char bytes[32];
_Alignas(16) char aligned[32];
static long static_word = 42;
static double static_fp = 0.7;
int common_word;
extern int later_word;

static unsigned long long bits64(double value)
{
    unsigned long long bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static unsigned bits32(float value)
{
    unsigned bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

long long field_sum(void) { return rec.tag + rec.at2 + rec.at4 + rec.at8 + rec.at28; }
void field_write(int v)
{
    rec.at2 = (short)(v - 1);
    rec.at4 = v * 3;
    rec.at8 = (long long)v << 33;
    rec.at16 = -0.0;
    rec.at24 = 2.5f;
    rec.at28 = v + 28;
}
long element_long(void) { return larr[1] + larr[4]; }
short element_short(void) { return (short)(sarr[1] + sarr[3]); }
double element_double(void) { return darr[0] + darr[3]; }
float element_float(void) { return farr[0] * farr[2] / 4.0f; }
void element_write(void)
{
    larr[2] = -7;
    sarr[2] = -9;
    darr[1] = -0.0;
    farr[3] = -0.0f;
}
/* Deliberately a long read through a char array (as C code in the wild
 * does): whether the target may fold the address depends on the array's
 * alignment, which only the byte type promises. */
long unaligned_long(void) { return *(long *)(bytes + 8); }
long aligned_long(void) { return *(long *)(aligned + 8); }
void aligned_write(long v) { *(long *)(aligned + 8) = v; }
long statics(void) { return static_word + (long)(static_fp * 10.0); }
int common_and_later(void) { return common_word * 100 + later_word; }
double negative_zero(void) { return -0.0; }
unsigned long long to_u64(double x) { return (unsigned long long)x; }
unsigned long long float_to_u64(float x) { return (unsigned long long)x; }

int main(void)
{
    for (int i = 0; i < 32; i++) {
        bytes[i] = (char)(i * 7 + 1);
        aligned[i] = (char)(i * 5 + 3);
    }
    long expected_bytes, expected_aligned;
    memcpy(&expected_bytes, bytes + 8, sizeof(long));
    memcpy(&expected_aligned, aligned + 8, sizeof(long));
    printf("fields %lld\n", field_sum());
    field_write(11);
    printf("fields %lld %llx %x\n", field_sum(), bits64(rec.at16), bits32(rec.at24));
    printf("elements %ld %d %llx %x\n", element_long(), element_short(), bits64(element_double()), bits32(element_float()));
    element_write();
    printf("elements %ld %d %llx %x\n", larr[2], sarr[2], bits64(darr[1]), bits32(farr[3]));
    printf("bytes %d %d\n", unaligned_long() == expected_bytes, aligned_long() == expected_aligned);
    aligned_write(-123456);
    printf("aligned %ld %d\n", aligned_long(), aligned[0]);
    common_word = 3;
    static_word += 1;
    printf("globals %ld %d\n", statics(), common_and_later());
    printf("zero %llx %llx\n", bits64(negative_zero()), bits64(-negative_zero()));
    printf("u64 %llu %llu %llu %llu\n", to_u64(9223372036854775808.0), to_u64(1e19), to_u64(9.2e18), to_u64(0.5));
    printf("u64 %llu %llu\n", float_to_u64(9.2233720e18f), float_to_u64(1.5e19f));
    return 0;
}

int later_word = 17;
