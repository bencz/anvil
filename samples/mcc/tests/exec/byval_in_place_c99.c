/* Structures passed by value that the caller leaves in memory: callees that
 * only read them (fields, a loop over an array member, a copy passed on,
 * a nested structure), next to callees that write their copy or let its
 * address go, which must leave the caller's object unchanged.  Integer
 * arguments ahead of them take the argument registers; calls go through
 * volatile function pointers so no call is inlined. */
#include <stdio.h>
#include <string.h>

typedef struct {
    long a, b, c, d;
} quad;

typedef struct {
    int tag;
    double weight;
    short values[6];
} record;

typedef struct {
    char name[5];
    unsigned char flags;
} label;

typedef struct {
    quad inner;
    label tail;
} nested;

static long sum_quad(quad q)
{
    return q.a + 2 * q.b + 3 * q.c + 4 * q.d;
}

static long late_quad(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, quad q)
{
    return r0 - r7 + q.a * q.d - q.b + q.c + r3 * r6;
}

static double weigh(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, record r, int scale)
{
    double total = r.tag * r.weight;
    for (int index = 0; index < 6; index++)
        total += r.values[index] * (index + scale);
    return total + (double)(r0 + r7);
}

static int pick(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, label l, int index)
{
    return l.name[index % 5] * 7 + l.flags + (int)(r1 - r5);
}

static long scribble(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, quad q)
{
    q.a += r0;
    q.d = q.a * 2;
    return q.a + q.d + r7;
}

static long *leaked;

static long escape(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, quad q)
{
    leaked = &q.b;
    *leaked += r2;
    return q.b + r4;
}

static long (*volatile late_quad_ptr)(long, long, long, long, long, long, long, long, quad) = late_quad;

static long pass_on(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, quad q)
{
    return late_quad_ptr(r7, r6, r5, r4, r3, r2, r1, r0, q) + sum_quad(q);
}

static long deep(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, nested n)
{
    return n.inner.a + n.inner.d * n.tail.flags + (long)strlen(n.tail.name) + r6;
}

static long compare_copy(long r0, long r1, long r2, long r3, long r4, long r5, long r6, long r7, quad q, quad *other)
{
    quad copy;
    memcpy(&copy, &q, sizeof(copy));
    return memcmp(&copy, other, sizeof(copy)) == 0 ? copy.c + r7 : -1;
}

typedef struct {
    long lo, mid, hi;
} triple;

typedef struct {
    long lo, hi;
} span;

/* After seven integers: a triple starts in the last argument register and
 * ends on the stack where the ABI splits it (64-bit PowerPC); a span skips
 * that register and lies whole on the stack where the ABI does not split
 * (ARM64). */
static long straddle(long r0, long r1, long r2, long r3, long r4, long r5, long r6, triple t)
{
    return t.lo * 3 + t.mid * 5 - t.hi + r6;
}

static long skip(long r0, long r1, long r2, long r3, long r4, long r5, long r6, span s, long last)
{
    return s.lo * 7 - s.hi + r0 + last;
}

static long (*volatile straddle_ptr)(long, long, long, long, long, long, long, triple) = straddle;
static long (*volatile skip_ptr)(long, long, long, long, long, long, long, span, long) = skip;
static long (*volatile sum_quad_ptr)(quad) = sum_quad;
static double (*volatile weigh_ptr)(long, long, long, long, long, long, long, long, record, int) = weigh;
static int (*volatile pick_ptr)(long, long, long, long, long, long, long, long, label, int) = pick;
static long (*volatile scribble_ptr)(long, long, long, long, long, long, long, long, quad) = scribble;
static long (*volatile escape_ptr)(long, long, long, long, long, long, long, long, quad) = escape;
static long (*volatile pass_on_ptr)(long, long, long, long, long, long, long, long, quad) = pass_on;
static long (*volatile deep_ptr)(long, long, long, long, long, long, long, long, nested) = deep;
static long (*volatile compare_copy_ptr)(long, long, long, long, long, long, long, long, quad, quad *) = compare_copy;

int main(void)
{
    quad q = {3, -5, 7, 11};
    record r = {4, 2.5, {1, -2, 3, -4, 5, -6}};
    label l = {"anvi", 9};
    nested n = {{100, 200, 300, 400}, {"abc", 3}};

    printf("sum %ld\n", sum_quad_ptr(q));
    printf("late %ld\n", late_quad_ptr(1, 2, 3, 4, 5, 6, 7, 8, q));
    printf("weigh %.2f\n", weigh_ptr(1, 2, 3, 4, 5, 6, 7, 8, r, 3));
    printf("pick %d %d\n", pick_ptr(1, 2, 3, 4, 5, 6, 7, 8, l, 2), pick_ptr(1, 2, 3, 4, 5, 6, 7, 8, l, 9));
    printf("scribble %ld\n", scribble_ptr(10, 20, 30, 40, 50, 60, 70, 80, q));
    printf("after scribble %ld %ld\n", q.a, q.d);
    printf("escape %ld\n", escape_ptr(1, 2, 3, 4, 5, 6, 7, 8, q));
    printf("after escape %ld\n", q.b);
    printf("pass on %ld\n", pass_on_ptr(1, 2, 3, 4, 5, 6, 7, 8, q));
    printf("deep %ld\n", deep_ptr(1, 2, 3, 4, 5, 6, 7, 8, n));
    printf("compare %ld\n", compare_copy_ptr(1, 2, 3, 4, 5, 6, 7, 8, q, &q));
    triple t = {13, -17, 19};
    span s = {23, -29};
    printf("straddle %ld\n", straddle_ptr(1, 2, 3, 4, 5, 6, 7, t));
    printf("skip %ld\n", skip_ptr(1, 2, 3, 4, 5, 6, 7, s, 31));
    long total = 0;
    for (int round = 0; round < 4; round++) {
        q.c += round;
        total += late_quad_ptr(round, 1, 2, 3, 4, 5, 6, round * 2, q);
    }
    printf("total %ld\n", total);
    return 0;
}
