/* The program tests/run_gdb.py debugs: it stops at the line marked BREAK. */
#include <stdio.h>

struct point {
    int x;
    int y;
};

enum shade { DARK, LIGHT };

union both {
    int whole;
    unsigned char bytes[4];
};

/* A record used before its definition, completed later. */
struct later *pending;

int scale = 3;
enum shade tint = LIGHT;
union both pair = {16909060};
const int limits[3] = {7, 8, 9};

struct later {
    int value;
};

struct later last = {42};

static int weigh(const struct point *at, int factor)
{
    int total = at->x * factor + at->y;
    total += scale; /* BREAK */
    return total;
}

int (*judge)(const struct point *, int) = weigh;

int main(void)
{
    struct point origin = {4, 5};
    int result = weigh(&origin, 2); /* CALLER */
    pending = &last;
    printf("%d\n", result + (judge == weigh ? 0 : 1));
    return result == 16 ? 0 : 1;
}
