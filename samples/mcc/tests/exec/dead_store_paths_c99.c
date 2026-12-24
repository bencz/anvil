/* Stores overwritten on every path go, the others stay: a flag set and
 * reset around a branch, read on one path or left set on a return, a
 * local table's zeros under its values, a local passed to a call before a
 * store and read by the call after it, a local written in a loop and read
 * after it, a local cell the next round reads through another address, a store a later narrower store only partly replaces, and an
 * int store across a float load (alias classes).  The calls go through
 * volatile pointers, so each function is compiled on its own. */
#include <stdio.h>

int status;
int hits;
float level = 1.5f;

int around(int v)
{
    status = 1;
    if (v & 1)
        hits++;
    status = v;
    return hits;
}

int read_on_one_path(int v)
{
    status = 7;
    int seen = 0;
    if (v & 2)
        seen = status;
    status = v;
    return seen;
}

int return_on_one_path(int v)
{
    status = 9;
    if (v & 4)
        return 1;
    status = v;
    return 0;
}

int table(unsigned v)
{
    int t[8] = { 3, 1, 4, 1, 5, 9, 2, 6 };
    return t[v & 7];
}

static int *kept;

void keep(int *p)
{
    kept = p;
}

int peek(void)
{
    return *kept;
}

int escaped(int v)
{
    int cell = 0;
    keep(&cell);
    cell = v;
    int seen = peek();
    cell = v + 1;
    return seen + peek() * 100;
}

int loop_last(int n)
{
    int t[2] = { 0, 0 };
    for (int i = 0; i < n; i++)
        t[i & 1] = i;
    return t[0] * 10 + t[1];
}

int next_round(int n)
{
    int t[3] = { 0, 0, 0 };
    int seen = 0;
    for (int i = 0; i < n; i++) {
        int *q = &t[i & 1];
        q[1] = i;
        seen += q[0];
    }
    return seen;
}

typedef union {
    unsigned whole;
    unsigned char low;
} cell_t;

unsigned partly(cell_t *c, unsigned v)
{
    c->whole = v;
    c->low = 0x5a;
    return c->whole;
}

int classes(int *p, float *f)
{
    *p = 1;
    float x = *f;
    *p = 2;
    return (int)(x * 2.0f) + *p;
}

int (*volatile around_call)(int) = around;
int (*volatile read_call)(int) = read_on_one_path;
int (*volatile return_call)(int) = return_on_one_path;
int (*volatile table_call)(unsigned) = table;
int (*volatile escaped_call)(int) = escaped;
int (*volatile loop_call)(int) = loop_last;
int (*volatile next_round_call)(int) = next_round;
unsigned (*volatile partly_call)(cell_t *, unsigned) = partly;
int (*volatile classes_call)(int *, float *) = classes;

int main(void)
{
    for (int v = 0; v < 8; v++) {
        int a = around_call(v);
        printf("around %d: %d %d\n", v, a, status);
        int r = read_call(v);
        printf("read %d: %d %d\n", v, r, status);
        int e = return_call(v);
        printf("return %d: %d %d\n", v, e, status);
        printf("table %d: %d\n", v, table_call((unsigned)v * 13u));
        printf("escaped %d: %d\n", v, escaped_call(v));
        printf("loop %d: %d\n", v, loop_call(v));
        printf("next round %d: %d\n", v, next_round_call(v));
    }
    cell_t c;
    printf("partly %x\n", partly_call(&c, 0x11223344u));
    int i = 0;
    int classed = classes_call(&i, &level);
    printf("classes %d %d\n", classed, i);
    return 0;
}
