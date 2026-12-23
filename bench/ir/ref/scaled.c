#include <stdint.h>

struct S {
    int32_t n;
    float scale;
};

void kscaled(struct S *s, float *f)
{
    for (int32_t i = 0; i < s->n; i++)
        f[i] = s->scale * (float)i;
}
