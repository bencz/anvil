/* Calls of defined functions too large to inline, whose effects the
 * optimizer infers: repeated calls that read only constants merge, and one
 * that starts a loop leaves it (one in the body of a loop tested first may
 * trap, its table index unproven, and stays), a call reading a global sees
 * a store made between two calls, a callee writing through its pointer
 * argument leaves other globals' values in registers and changes its own
 * target, a division that would trap stays in a loop that never runs, a
 * store a callee reads is not dead, and a variadic callee reads and writes
 * through the pointers it takes from its list. */
#include <stdarg.h>
#include <stdio.h>

static const unsigned table[16] = { 3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3 };
unsigned counter = 11, first[2] = { 7, 0 }, second = 8;
volatile unsigned ticks;

#define STEP(h, k) h = (h ^ (h >> 7)) * 2654435761u + table[(h + (k)) & 15]
#define STEPS(h) STEP(h, 1); STEP(h, 2); STEP(h, 3); STEP(h, 4); STEP(h, 5); STEP(h, 6); STEP(h, 7); STEP(h, 8)

unsigned mix(unsigned h)
{
    STEPS(h);
    STEPS(h);
    return h;
}

unsigned mix_counter(unsigned h)
{
    h += counter;
    STEPS(h);
    STEPS(h);
    return h;
}

void scatter(unsigned *p, unsigned h)
{
    STEPS(h);
    STEPS(h);
    p[0] = h;
    p[1] = h >> 3;
}

int divide(int a, int b)
{
    unsigned h = (unsigned)a;
    STEPS(h);
    STEPS(h);
    return (int)(h & 1023) / b + a / b;
}

unsigned read_ticks(unsigned h)
{
    h += ticks;
    STEPS(h);
    STEPS(h);
    return h;
}

unsigned read_listed(unsigned h, ...)
{
    va_list list;
    va_start(list, h);
    const unsigned *p = va_arg(list, const unsigned *);
    h += *p;
    va_end(list);
    STEPS(h);
    STEPS(h);
    return h;
}

void write_listed(unsigned h, ...)
{
    va_list list;
    va_start(list, h);
    unsigned *p = va_arg(list, unsigned *);
    STEPS(h);
    *p = h;
    va_end(list);
}

int main(void)
{
    unsigned pair[2] = { 0, 0 }, other[2] = { 0, 0 };
    unsigned x = mix(5), y = mix(5);
    printf("twice %u %u\n", x, y);

    unsigned sum = 0;
    for (int i = 0; i < 100; i++)
        sum += mix(9) ^ (unsigned)i;
    printf("hoisted %u\n", sum);

    unsigned started = 0;
    int k = 0;
    do
        started += mix(9) ^ (unsigned)k;
    while (++k < 100);
    printf("started %u\n", started);

    unsigned before = mix_counter(3);
    counter = 99;
    unsigned after = mix_counter(3);
    printf("counter %u %u\n", before, after);

    first[0] = 7;
    scatter(pair, 4);
    printf("argument %u %u %u\n", first[0], pair[0], pair[1]);
    scatter(first, 6);
    printf("target %u %u\n", first[0], first[1]);
    scatter(other, first[0]);
    printf("again %u %u\n", other[0], other[1]);

    int zero = (int)(counter - 99), quotient = 0;
    for (int i = 0; i < zero; i++)
        quotient += divide(1000, zero);
    printf("divide %d %d\n", quotient, divide(1000, 7));

    counter = 1;
    unsigned seen = mix_counter(0);
    counter = 2;
    printf("store %u %u\n", seen, counter);

    ticks = 1;
    unsigned t1 = read_ticks(1), t2 = read_ticks(1);
    printf("volatile %u %u\n", t1, t2);

    second = 8;
    for (int i = 0; i < 10; i++) {
        second += mix(i) & 3;
        scatter(other, second);
    }
    printf("cell %u %u\n", second, other[0]);

    counter = 5;
    unsigned listed = read_listed(2, &counter);
    counter = 6;
    printf("listed %u %u\n", listed, read_listed(2, &counter));
    second = 1;
    write_listed(9, &second);
    printf("written %u\n", second);
    return 0;
}
