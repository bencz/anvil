/* A variable-length array's storage is released where control leaves its
 * scope: the end of the block (each iteration of a loop), break, continue,
 * a goto out of the scope or back before the declaration, a break out of a
 * switch.  Each loop declares 1 KiB arrays 20000 times, 20 MB in all: a
 * stack that kept them would overflow.  The array of one iteration lies
 * where the previous one did, and an array still in scope keeps its
 * contents while inner ones come and go.  Every STRIDE-th byte is written
 * and read (each page of the stack is touched), so the test runs quickly
 * under an emulator too. */
#include <stdio.h>

#define ROUNDS 20000
#define STRIDE 64

static volatile long sink;

static long fill(char *area, long n, long seed)
{
    long sum = 0;
    for (long i = 0; i < n; i += STRIDE) {
        area[i] = (char)(seed + i);
        sum += area[i];
    }
    sink = sum;
    return sum;
}

static long block_end(long n)
{
    long total = 0;
    char *first = 0;
    int same = 1;
    for (long round = 0; round < ROUNDS; round++) {
        char area[n];
        total += fill(area, n, round);
        if (!first)
            first = area;
        same &= first == area;
    }
    printf("block end: %ld same %d\n", total, same);
    return total;
}

static long with_continue(long n)
{
    long total = 0;
    long round = 0;
    while (round < ROUNDS) {
        char area[n];
        round++;
        total += fill(area, n, round);
        if (round % 2)
            continue;
        total -= area[n / 2];
    }
    printf("continue: %ld\n", total);
    return total;
}

static long with_break(long n)
{
    long total = 0;
    for (long round = 0; round < ROUNDS; round++) {
        for (;;) {
            char area[n];
            total += fill(area, n, round);
            if (area[0] == (char)round)
                break;
        }
    }
    printf("break: %ld\n", total);
    return total;
}

static long do_continue(long n)
{
    long total = 0;
    long round = 0;
    do {
        char area[n];
        total += fill(area, n, round);
        if (round & 1)
            continue;
        total += area[STRIDE];
    } while (++round < ROUNDS);
    printf("do continue: %ld\n", total);
    return total;
}

static long goto_back(long n)
{
    long total = 0;
    long round = 0;
again:
    {
        char area[n];
        total += fill(area, n, round);
        if (++round < ROUNDS)
            goto again;
    }
    printf("goto back: %ld\n", total);
    return total;
}

static long goto_before_declaration(long n)
{
    long total = 0;
    long round = 0;
    char keep[n];
    fill(keep, n, 3);
    {
        char outer[16];
        outer[0] = 5;
    restart:;
        char area[n];
        total += fill(area, n, round) + outer[0];
        if (++round < ROUNDS)
            goto restart;
    }
    total += fill(keep, n, 3);
    printf("goto before declaration: %ld\n", total);
    return total;
}

static long goto_forward(long n)
{
    long total = 0;
    for (long round = 0; round < ROUNDS; round++) {
        {
            char area[n];
            total += fill(area, n, round);
            if (round % 3 == 0)
                goto next;
            {
                char inner[n];
                total += fill(inner, n, round + 1);
                if (round % 3 == 1)
                    goto next;
            }
            total++;
        }
    next:
        total--;
    }
    printf("goto forward: %ld\n", total);
    return total;
}

/* A forward goto out of an inner array's block to a label where an outer
 * array, declared once, stays in scope: only the inner one is released. */
static long goto_forward_kept(long n)
{
    long total = 0;
    char outer[n];
    total += fill(outer, n, 7);
    for (long round = 0; round < ROUNDS; round++) {
        {
            char inner[n];
            total += fill(inner, n, round);
            if (round & 1)
                goto skip;
            total++;
        }
    skip:
        total += outer[round * STRIDE % n];
    }
    printf("goto forward kept: %ld\n", total);
    return total;
}

/* A break out of an inner loop whose body holds an array, inside a loop
 * whose body holds another. */
static long inner_break(long n)
{
    long total = 0;
    for (long round = 0; round < ROUNDS; round++) {
        char outer[n];
        total += fill(outer, n, round);
        for (int k = 0;; k++) {
            char inner[n];
            total += fill(inner, n, k);
            if (k == 2)
                break;
        }
        total += outer[round * STRIDE % n];
    }
    printf("inner break: %ld\n", total);
    return total;
}

static long switch_break(long n)
{
    long total = 0;
    for (long round = 0; round < ROUNDS; round++) {
        switch (round % 3) {
        case 0: {
            char area[n];
            total += fill(area, n, round);
            break;
        }
        case 1: {
            char area[n * 2];
            total += fill(area, n * 2, round);
            if (round & 2)
                break;
            total += area[3 * STRIDE];
            break;
        }
        default:
            total--;
            break;
        }
    }
    printf("switch break: %ld\n", total);
    return total;
}

static long outer_kept(long n)
{
    char keep[n];
    for (long i = 0; i < n; i++)
        keep[i] = (char)(i * 3);
    long total = 0;
    for (long round = 0; round < ROUNDS; round++) {
        char area[n];
        total += fill(area, n, round);
    }
    for (long i = 0; i < n; i++)
        total += keep[i] == (char)(i * 3);
    printf("outer kept: %ld\n", total);
    return total;
}

static long for_declaration(long n)
{
    long total = 0;
    for (long round = 0; round < ROUNDS; round++)
        for (char area[n], *cursor = area; cursor < area + n; cursor += n / 4)
            total += fill(cursor, n / 4, round);
    printf("for declaration: %ld\n", total);
    return total;
}

int main(void)
{
    long n = 1024;
    long total = block_end(n) + with_continue(n) + with_break(n) + do_continue(n) + goto_back(n) + goto_before_declaration(n) + goto_forward(n) +
                 goto_forward_kept(n) + inner_break(n) + switch_break(n) + outer_kept(n) + for_declaration(n);
    printf("total %ld\n", total);
    return 0;
}
