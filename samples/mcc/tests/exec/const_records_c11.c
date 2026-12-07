/* Qualified struct, union and enum types are variants of one type: a
 * pointer to const declared before the struct is defined sees its full
 * layout, a const object does not make other objects of the type
 * read-only, and const tables of a struct type stay constant. */
#include <stdio.h>

struct point;
static const struct point *early;

struct point {
    int x;
    long weights[4];
};

union bits {
    unsigned word;
    unsigned char bytes[4];
};

enum colour { RED, GREEN = 5, BLUE };

typedef const struct point fixed_point;

static struct point writable;
static const struct point table[] = {{1, {1, 2, 3, 4}}, {2, {5, 6, 7, 8}}};
static fixed_point origin = {0, {9, 9, 9, 9}};
static const union bits pattern = {0x01020304u};

static long total(const struct point *p)
{
    long sum = p->x;
    for (int i = 0; i < 4; i++)
        sum += p->weights[i];
    return sum;
}

/* Takes a copy: changing it changes no caller's object. */
static long bump(struct point copy)
{
    copy.x += 100;
    return total(&copy);
}

static int shade(const enum colour c)
{
    switch (c) {
    case RED:
        return 1;
    case GREEN:
        return 2;
    default:
        return 3;
    }
}

int main(void)
{
    early = &table[1];
    writable.x = 7;
    for (int i = 0; i < 4; i++)
        writable.weights[i] = i * 10;
    const struct point *view = &writable;
    union bits copy = pattern;
    copy.bytes[0] ^= 0xffu;
    const enum colour mine = BLUE;
    printf("%lu %lu %ld %ld %ld %ld\n", (unsigned long)sizeof(*early), (unsigned long)sizeof(struct point), total(early), total(view), total(&origin),
           total(&table[0]));
    printf("%u %d %d %d\n", copy.word != pattern.word, shade(RED), shade(GREEN), shade(mine));
    writable.weights[3] = 99;
    struct point assigned;
    assigned = table[1];
    assigned.x = 3;
    writable = origin;
    printf("%ld %ld %ld %ld %ld\n", total(view), bump(table[0]), bump(origin), total(&assigned), total(&table[1]));
    return 0;
}
