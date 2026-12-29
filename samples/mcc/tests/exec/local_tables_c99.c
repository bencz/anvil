/* Automatic arrays and records of constants: read through constant and
 * variable indices, in a loop that rebuilds them, beside ones a path
 * changes, whose address a call sees, or that a recursive activation
 * compares with its caller's. */
#include <stdio.h>
#include <string.h>

struct entry {
    char tag;
    short weight;
    double scale;
};

static int weigh(unsigned v)
{
    const int table[8] = {3, 1, 4, 1, 5, 9, 2, 6};
    return table[v & 7];
}

static int rebuilt(const unsigned *data, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++) {
        int steps[8] = {2, 7, 1, 8, 2, 8, 1, 8};
        sum += steps[data[i] & 7] * (i + 1);
    }
    return sum;
}

static int changed(int flag, unsigned at)
{
    int t[4] = {10, 20, 30, 40};
    if (flag)
        t[2] = 99;
    return t[at & 3];
}

static int seen_by(const int *t)
{
    return t[0] + t[3];
}

static int passed(unsigned at)
{
    int t[4] = {5, 6, 7, 8};
    return seen_by(t) + t[at & 3];
}

static double records(unsigned at)
{
    const struct entry entries[3] = {{'a', 2, 0.5}, {'b', -3, 1.25}, {'c', 7, -2.0}};
    const struct entry *e = &entries[at % 3];
    return e->tag + e->weight * e->scale;
}

static int words(unsigned at)
{
    const char *names[4] = {"zero", "one", "two", "three"};
    const char text[] = "lookup";
    return (int)strlen(names[at & 3]) + text[at % 6];
}

static int distinct(int depth, const int *outer)
{
    const int mine[2] = {1, 2};
    int same = outer == mine;
    if (depth == 0)
        return same + mine[depth & 1];
    return same + distinct(depth - 1, mine) * 2;
}

static int partly(unsigned at)
{
    int t[6] = {4, 0, 9};
    return t[at % 6];
}

static float negatives(unsigned at)
{
    float t[4] = {-1.0f, 0.0f, -0.0f, 2.5f};
    return 1.0f / (t[at & 3] == 0.0f ? (at & 2 ? -1.0f : 1.0f) : t[at & 3]);
}

int main(void)
{
    unsigned data[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    int total = 0;
    for (unsigned v = 0; v < 20; v++)
        total += weigh(v) + changed((int)(v & 1), v) + passed(v) + words(v) + partly(v);
    double r = 0;
    for (unsigned v = 0; v < 7; v++)
        r += records(v) + negatives(v);
    printf("%d %d %.3f %d\n", total, rebuilt(data, 10), r, distinct(3, NULL));
    return 0;
}
