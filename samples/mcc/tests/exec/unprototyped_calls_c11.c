/* Calls of functions declared without a prototype: internal functions,
 * callees chosen at run time, narrow member and enumeration arguments, and
 * a prototype declared after the calls. */
#include <stdio.h>

enum color { RED = 1, GREEN = 5, BLUE = 9 };

struct flags {
    unsigned char low;
    signed char high;
};

static double mix();
static long long combine();
static int first();
static int second();
static int (*choose())();

int main(void)
{
    const float weight = 0.125f;
    const char tag = 'k';
    enum color hue = BLUE;
    struct flags bits = {6, -9};
    int (*table[2])() = {first, second};
    long long total = 0;

    printf("mix %.5f\n", mix(weight, tag, hue));
    printf("combine %lld\n", combine(bits.low, bits.high, 1LL << 40, weight));
    for (int i = 0; i < 4; i++)
        total += table[i & 1](tag + i, weight * i);
    printf("table %lld\n", total);
    printf("conditional %d\n", (hue == BLUE ? table[0] : table[1])((short)-12, 3.5f));
    printf("chosen %d\n", choose(tag)((unsigned char)250, -0.5f));
    return 0;
}

static double mix(double w, int t, int h)
{
    return w * t + h;
}

static long long combine(int low, int high, long long big, double w);

static long long combine(int low, int high, long long big, double w)
{
    return big / 1024 + low * 100 + high + (long long)(w * 64);
}

static int first(int value, double scale)
{
    return (int)(value * scale) + 1;
}

static int second(int value, double scale)
{
    return value - (int)(scale * 8);
}

static int (*choose(int key))()
{
    if (key & 1)
        return first;
    return second;
}
