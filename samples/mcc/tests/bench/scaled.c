/* A loop of float stores bounded and scaled by int and float fields: C's
 * effective types keep the int field's read apart from the stores.  The
 * call goes through a volatile pointer, so the kernel stays a function of
 * two unknown pointers. */
#include <stdint.h>
#include <stdio.h>

struct S {
    int32_t n;
    float scale;
};

static void scaled(struct S *s, float *f)
{
    for (int32_t i = 0; i < s->n; i++)
        f[i] = s->scale * (float)i;
}

static void (*volatile kernel)(struct S *, float *) = scaled;

/* Every product is an integer below 2^24 times a multiple of 1/4, exact
 * in float whatever the order. */
#define N 4096
static float f[N];

int main(void)
{
    double total = 0.0;
    for (int rep = 0; rep < 60000; rep++) {
        struct S s = { N - (rep & 7), (float)((rep & 3) + 1) / 4.0f };
        kernel(&s, f);
        total += f[N - 8 - (rep & 7)];
    }
    double sum = 0.0;
    for (int i = 0; i < N; i++)
        sum += f[i];
    printf("scaled %lld %lld\n", (long long)total, (long long)sum);
    return 0;
}
