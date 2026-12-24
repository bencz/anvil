/* Work both sides of a branch share: a load of one address both begin
 * with, stores to one address both end with (of one value or of two), two
 * such stores in one order, and the shapes that keep their sides: other
 * addresses, a store before the load, the stores in another order, a store
 * on one side only, volatile accesses and a shift after a call on both
 * sides (the call may not return, a count at the width is undefined). */
#include <stdio.h>

static volatile int sink;

void g(void)
{
    sink++;
}

int hoist_load(const int *p, int c)
{
    int x;
    if (c)
        x = *p + 1;
    else
        x = *p * 3;
    return x;
}

void sink_store(int *p, int n, int c)
{
    if (c)
        *p = n + 1;
    else
        *p = n * 3;
}

void sink_two(int *p, int *q, int n, int c)
{
    if (c) {
        *p = n;
        *q = 1;
    } else {
        *p = n + 2;
        *q = 2;
    }
}

int sink_same(int *p, int n, int c)
{
    int x;
    if (c) {
        x = n + 1;
        *p = n;
    } else {
        x = n * 3;
        *p = n;
    }
    return x;
}

void other_address(int *p, int *q, int n, int c)
{
    if (c)
        *p = n;
    else
        *q = n;
}

int store_first(int *p, int *q, int c)
{
    int x;
    if (c) {
        *q = 1;
        x = *p;
    } else {
        x = *p;
    }
    return x;
}

void other_order(int *p, int *q, int n, int c)
{
    if (c) {
        *p = n;
        *q = 1;
    } else {
        *q = 2;
        *p = n + 2;
    }
}

void one_side(int *p, int n, int c)
{
    if (c)
        *p = n;
}

int volatile_loads(volatile int *p, int c)
{
    int x;
    if (c)
        x = *p + 1;
    else
        x = *p - 1;
    return x;
}

unsigned shift_after_call(unsigned n, int c)
{
    unsigned x;
    if (c) {
        g();
        x = n << (n & 31);
    } else {
        g();
        x = n << (n & 31);
    }
    return x;
}

int main(void)
{
    int cells[2] = { 5, 9 };
    volatile int v = 4;
    unsigned sum = 0;
    for (int c = 0; c < 2; c++) {
        cells[0] = 5;
        cells[1] = 9;
        sum = sum * 31u + (unsigned)hoist_load(&cells[0], c);
        sink_store(&cells[0], 7 + c, c);
        sum = sum * 31u + (unsigned)cells[0];
        sink_two(&cells[0], &cells[1], 11, c);
        sum = sum * 31u + (unsigned)cells[0] + (unsigned)cells[1] * 7u;
        sum = sum * 31u + (unsigned)sink_same(&cells[1], 13, c) + (unsigned)cells[1];
        other_address(&cells[0], &cells[1], 17 + c, c);
        sum = sum * 31u + (unsigned)cells[0] + (unsigned)cells[1] * 7u;
        cells[0] = 21;
        sum = sum * 31u + (unsigned)store_first(&cells[0], &cells[0], c);
        other_order(&cells[0], &cells[0], 23, c);
        sum = sum * 31u + (unsigned)cells[0];
        one_side(&cells[1], 29, c);
        sum = sum * 31u + (unsigned)cells[1];
        sum = sum * 31u + (unsigned)volatile_loads(&v, c);
        sum = sum * 31u + shift_after_call(6u + (unsigned)c, c);
    }
    printf("merge sides %u %d\n", sum, (int)sink);
    return 0;
}
