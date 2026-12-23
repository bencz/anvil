/* Loads at joins: the swaps of a three-element sort reload nothing, a
 * value stored on one path and loaded on the other merges, a path through
 * an unknown call reloads at its end, a loop's header reads the value its
 * body stored, a call between a store and a load keeps the load, and a
 * union's halves read the parts of the 64-bit value stored there in the
 * target's byte order.  The calls go through volatile pointers, so each
 * function is compiled on its own. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int calls;

void touch(int *p)
{
    calls++;
    *p += 100;
}

void sort3(int *a)
{
    if (a[0] > a[1]) { int t = a[0]; a[0] = a[1]; a[1] = t; }
    if (a[1] > a[2]) { int t = a[1]; a[1] = a[2]; a[2] = t; }
    if (a[0] > a[1]) { int t = a[0]; a[0] = a[1]; a[1] = t; }
}

int merge_store(int *p, int c)
{
    int before = *p;
    if (c)
        *p = before * 3;
    return *p + before;
}

int merge_call(int *p, int c)
{
    if (c)
        touch(p);
    else
        *p = 7;
    return *p;
}

int loop_store(int *p, int n)
{
    *p = 0;
    while (*p < n)
        *p = *p + 3;
    return *p;
}

int loop_call(int *p, int n)
{
    int first = *p;
    while (*p < n)
        touch(p);
    return *p + first;
}

typedef union {
    uint64_t whole;
    uint32_t half[2];
    uint16_t quarter[4];
    uint8_t byte[8];
} parts_t;

uint32_t parts(parts_t *u, uint64_t v, int c)
{
    u->whole = v;
    uint32_t sum = c ? u->half[0] : u->half[1];
    return sum ^ u->quarter[2] ^ ((uint32_t)u->byte[7] << 24) ^ u->byte[1];
}

static uint32_t expected_parts(uint64_t v, int c)
{
    unsigned char bytes[8];
    memcpy(bytes, &v, sizeof(bytes));
    uint32_t half[2];
    uint16_t quarter[4];
    memcpy(half, bytes, sizeof(half));
    memcpy(quarter, bytes, sizeof(quarter));
    uint32_t sum = c ? half[0] : half[1];
    return sum ^ quarter[2] ^ ((uint32_t)bytes[7] << 24) ^ bytes[1];
}

void (*volatile sort3_call)(int *) = sort3;
int (*volatile merge_store_call)(int *, int) = merge_store;
int (*volatile merge_call_call)(int *, int) = merge_call;
int (*volatile loop_store_call)(int *, int) = loop_store;
int (*volatile loop_call_call)(int *, int) = loop_call;
uint32_t (*volatile parts_call)(parts_t *, uint64_t, int) = parts;

int main(void)
{
    static const int orders[6][3] = { {1, 2, 3}, {1, 3, 2}, {2, 1, 3}, {2, 3, 1}, {3, 1, 2}, {3, 2, 1} };
    for (int i = 0; i < 6; i++) {
        int a[3] = { orders[i][0], orders[i][1], orders[i][2] };
        sort3_call(a);
        printf("sort3 %d: %d %d %d\n", i, a[0], a[1], a[2]);
    }

    int cell = 5;
    printf("merge_store %d", merge_store_call(&cell, 1));
    printf(" %d %d\n", cell, merge_store_call(&cell, 0));
    cell = 1;
    printf("merge_call %d", merge_call_call(&cell, 1));
    printf(" %d calls %d\n", merge_call_call(&cell, 0), calls);
    printf("loop_store %d %d\n", loop_store_call(&cell, 10), loop_store_call(&cell, -1));
    cell = 3;
    printf("loop_call %d", loop_call_call(&cell, 250));
    printf(" calls %d\n", calls);

    parts_t u;
    uint64_t values[] = { 0x1122334455667788ull, 0xfedcba9876543210ull, 0 };
    int ok = 1;
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 2; c++)
            ok &= parts_call(&u, values[i], c) == expected_parts(values[i], c);
    printf("parts %s\n", ok ? "ok" : "wrong");
    return 0;
}
