/* C's effective-type rules as alias classes: accesses of different scalar
 * types are apart, a character access and a union's members touch any, and
 * one object read through signed and unsigned views of one type is one. */
#include <stdio.h>
#include <string.h>

struct scaled {
    int n;
    float scale;
};

union word {
    unsigned int bits;
    float real;
    unsigned char bytes[4];
};

struct holder {
    long tag;
    union {
        int whole;
        short halves[2];
    };
};

typedef int (*pick_t)(int);
static int identity(int x) { return x; }
static volatile pick_t pick = identity;

static void fill(struct scaled *s, float *f)
{
    for (int i = 0; i < s->n; i++)
        f[i] = s->scale * (float)i;
}

static int int_across_float(int *p, float *q)
{
    int a = *p;
    *q = 1.5f;
    return a + *p;
}

/* A character view may change any object. */
static int int_across_bytes(int *p, unsigned char *bytes)
{
    int a = *p;
    bytes[0] = (unsigned char)(bytes[0] + 1);
    return a + *p;
}

static unsigned signed_and_unsigned(int *p, unsigned *q)
{
    *p = -2;
    *q += 5;
    return (unsigned)*p;
}

static unsigned pun(union word *w, float value)
{
    w->real = value;
    return w->bits;
}

static int through_bytes(union word *w)
{
    w->bits = 0;
    w->bytes[pick(1)] = 0x80;
    return (int)(w->bits >> 8);
}

static int anonymous_member(struct holder *h)
{
    h->whole = 0;
    h->halves[pick(0)] = 7;
    h->halves[pick(1)] = 0;
    return h->whole;
}

static double copied(double value)
{
    unsigned long long bits;
    memcpy(&bits, &value, sizeof(bits));
    bits ^= 1ull << 63;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

int main(void)
{
    float f[40];
    struct scaled s = { 37, 0.25f };
    fill(&s, f);
    float total = 0.0f;
    for (int i = 0; i < s.n; i++)
        total += f[i];
    printf("fill %d %.2f %.2f\n", s.n, f[36], total);

    int x = 20;
    float y = 0.0f;
    int across = int_across_float(&x, &y);
    printf("across float %d %.1f\n", across, y);

    int z = 0x100;
    int bytes_sum = int_across_bytes(&z, (unsigned char *)&z);
    printf("across bytes %d\n", bytes_sum == 0x100 + z && z != 0x100);

    int shared = 0;
    printf("signed views %u\n", signed_and_unsigned(&shared, (unsigned *)&shared));

    union word w;
    printf("pun %08x\n", pun(&w, 1.0f));
    int r = through_bytes(&w);
    union word order;
    order.bits = 1;
    printf("bytes %d\n", r == (order.bytes[0] == 1 ? 0x80 : 0x8000));

    struct holder h = { 3, { 0 } };
    int whole = anonymous_member(&h);
    short low = 7;
    int expect;
    short halves[2] = { low, 0 };
    memcpy(&expect, halves, sizeof(expect));
    printf("anonymous %d\n", whole == expect);
    printf("copied %.3f\n", copied(2.5));
    return 0;
}
