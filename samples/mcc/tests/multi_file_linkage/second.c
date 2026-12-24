/* The second unit of first.c's compilation. */
#include "records.h"

int count = 5;

static int triple(int v)
{
    return v * 3;
}

int helper(int x, int y)
{
    return x * y;
}

int from_second(void)
{
    extern int triple(int);
    return triple(4) + helper(2, 5) + count;
}

double blend(double weight, int step)
{
    return weight * step + 1.0;
}

static int add_seven(int v)
{
    return v + 7;
}

int (*hook)(int) = add_seven;

struct record shared = {4, 5};

struct opaque {
    int hidden;
};

static struct opaque opaque_object = {42};
static struct chain tail = {2, 0};
static struct chain head = {1, &tail};

int record_sum(struct record *r)
{
    return r->a * 10 + r->b;
}

struct chain *chain_head(void)
{
    return &head;
}

struct opaque *opaque_value(void)
{
    return &opaque_object;
}

int opaque_read(struct opaque *o)
{
    return o->hidden;
}
