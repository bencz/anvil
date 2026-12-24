#include <stdio.h>

/* Read-modify-writes of memory at every width (`*p += x`, `p[i] -= 1`,
 * `flags &= mask`), through pointers that may alias, with a compare whose
 * result is read on both sides of an update, and with the shapes that must
 * stay a load and a store: the memory on the right of a subtract, another
 * write between, the loaded or computed value read again.  The objects are
 * reached through volatile pointers, so the accesses stay in memory after
 * inlining. */
typedef long long i64;

struct counters {
    unsigned char flags;
    short delta;
    int hits;
    i64 total;
};

static void bump(struct counters *c, int x)
{
    c->hits += 1;
    c->total -= x;
    c->delta += (short)(x * 3);
    c->flags ^= (unsigned char)x;
    c->flags &= 0xf7;
    c->flags |= 0x40;
}

static int both_sides(int *p, int x)
{
    int c = x < 7;
    int first = c ? x : 9;
    *p += 1;
    return first + (c ? 5 : x);
}

static int aliased(int *p, int *q, int x)
{
    int v = *p;
    *q = 100;
    *p = v + x;
    return *p;
}

static int reversed(int *p, int x)
{
    *p = x - *p;
    return *p;
}

static int value_read(int *p, int x)
{
    int v = *p + x;
    *p = v;
    return v * 2;
}

static int load_read(int *p, int x)
{
    int v = *p;
    *p = v ^ x;
    return v;
}

static void indexed(unsigned *table, const unsigned char *keys, int n)
{
    for (int i = 0; i < n; i++)
        table[keys[i] & 7] += keys[i];
}

static i64 wide_updates(i64 *p, i64 x)
{
    p[0] += x;
    p[1] -= 3;
    p[2] &= ~x;
    p[3] |= x << 20;
    p[4] ^= 0x123456789ll;
    return p[0] + p[1] + p[2] + p[3] + p[4];
}

static struct counters counters = {0x81, -5, 0, 1000};
static int cells[2] = {3, 10};
static unsigned table[8];
static i64 wide[5] = {1, 2, 0x7fffffffffffll, 4, 5};
static signed char bytes[300];
static struct counters *volatile counters_at = &counters;
static int *volatile cells_at = cells;
static unsigned *volatile table_at = table;
static i64 *volatile wide_at = wide;
static signed char *volatile bytes_at = bytes;

int main(void)
{
    for (int i = 0; i < 40; i++)
        bump(counters_at, i * 7 - 50);
    printf("counters: %u %d %d %lld\n", counters.flags, counters.delta, counters.hits, counters.total);

    int sum = 0;
    for (int x = 0; x < 12; x++)
        sum += both_sides(cells_at, x);
    printf("both sides: %d %d\n", sum, cells[0]);

    int *a = cells_at, *b = cells_at + 1;
    printf("aliased: %d", aliased(a, b, 5));
    printf(" %d\n", aliased(a, cells_at, 5));
    printf("reversed: %d", reversed(a, 1));
    printf(" value read: %d", value_read(b, 7));
    int old = load_read(b, 0x55);
    printf(" load read: %d %d\n", old, cells[1]);

    unsigned char keys[64];
    for (int i = 0; i < 64; i++)
        keys[i] = (unsigned char)(i * 37 + 11);
    indexed(table_at, keys, 64);
    for (int i = 0; i < 8; i++)
        printf("%u%c", table[i], i == 7 ? '\n' : ' ');

    i64 total = 0;
    for (int i = 0; i < 6; i++)
        total += wide_updates(wide_at, (i64)i * 1000003 - 7);
    printf("wide: %lld %lld %lld %lld %lld %lld\n", total, wide[0], wide[1], wide[2], wide[3], wide[4]);

    for (int i = 0; i < 300; i++)
        bytes[i] = (signed char)i;
    signed char *at = bytes_at;
    for (int i = 0; i < 300; i += 3)
        at[i] -= 100;
    int checksum = 0;
    for (int i = 0; i < 300; i++)
        checksum = checksum * 31 + bytes[i];
    printf("bytes: %d\n", checksum);
    return 0;
}
