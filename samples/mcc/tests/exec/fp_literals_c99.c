/* Test: floating literals in registers keep their exact bits (signed zeros,
 * denormals, the largest magnitude, values an instruction encodes and
 * values it does not, hexadecimal ones with and without a period), next to
 * scalar globals of every width read and written in place.  A double
 * initialised by an f-suffixed literal holds the float's value (0.1f is
 * not 0.1), and a float operation converts an integer operand to float
 * first (16777217 - 16777216.0f is 0). */
#include <float.h>
#include <stdio.h>
#include <string.h>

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

double inputs[4] = { 3.0, -1.25, 0.5, 1000.0 };
float finputs[3] = { 2.0f, -0.75f, 96.0f };
int counter;
short half_word = -3;
long long wide_word = 0x123456789abcdefLL;
unsigned char flag;
struct { int first; int second; long long third; } record = { 1, 2, 3 };
double from_float = 0.1f;
double from_float_sum = 0.1f + 0.2f;
float from_integer = 16777217 - 16777216.0f;

double negative_zero(void) { return -0.0; }
double positive_zero(void) { return 0.0; }
double smallest_denormal(void) { return 4.9406564584124654e-324; }
double largest_denormal(void) { return 2.2250738585072009e-308; }
double largest(void) { return -DBL_MAX; }
double encodable(void) { return 1.5; }
double pool(void) { return 0.1; }
float fnegative_zero(void) { return -0.0f; }
float fsmallest_denormal(void) { return 1.40129846e-45f; }
float fencodable(void) { return -31.0f; }
float fpool(void) { return 0.3f; }

double scale(double x) { return x * 1.5 + 100.0; }
double clamp(double x) { return x > 100.0 ? x - 100.0 : x < 0.0 ? -0.0 : x; }
float fscale(float x) { return x * 0.0078125f - 2.5f; }
double table(int i)
{
    static const double values[] = { 0.25, -2.0, 1e300, 5e-324 };
    return values[i & 3];
}

void touch(int step)
{
    counter += step;
    half_word = (short)(half_word * 3);
    wide_word ^= 0xfedcba9876543210LL;
    flag = (unsigned char)(flag + 7);
    record.second += record.first;
    record.third = record.third * 5 + record.second;
}

int main(void)
{
    printf("%016llx %016llx %016llx %016llx\n", bits64(negative_zero()), bits64(positive_zero()), bits64(smallest_denormal()),
           bits64(largest_denormal()));
    printf("%016llx %016llx %016llx\n", bits64(largest()), bits64(encodable()), bits64(pool()));
    printf("%016llx %016llx %08x\n", bits64(from_float), bits64(from_float_sum), bits32(from_integer));
    printf("%08x %08x %08x %08x\n", bits32(fnegative_zero()), bits32(fsmallest_denormal()), bits32(fencodable()), bits32(fpool()));
    for (int i = 0; i < 4; i++) {
        double s = scale(inputs[i]);
        printf("%d %016llx %016llx %016llx\n", i, bits64(s), bits64(clamp(s - 101.0)), bits64(table(i)));
    }
    for (int i = 0; i < 3; i++)
        printf("%d %08x\n", i, bits32(fscale(finputs[i])));
    for (int i = 1; i <= 5; i++)
        touch(i);
    printf("%d %d %llx %u %d %d %lld\n", counter, half_word, wide_word, flag, record.first, record.second, record.third);
    /* Hexadecimal floating constants without a period (C99 6.4.4.2). */
    printf("%016llx %016llx %08x\n", bits64(0x1p-3), bits64(0X10P+2), bits32(0x3p1f));
    return 0;
}
