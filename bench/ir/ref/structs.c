#include <stdint.h>

typedef struct {
    int32_t key, count;
    double weight;
    int64_t stamp;
} rec_t;

/* The builtins: the references build with -fno-builtin. */
int64_t kstructs(rec_t *out, const rec_t *in, int32_t n)
{
    int64_t sum = 0;
    for (int32_t i = 0; i < n; i++) {
        rec_t r;
        __builtin_memcpy(&r, &in[i], sizeof r);
        r.count += 1;
        r.stamp += r.key;
        r.weight = r.weight * 0.5 + 1.0;
        __builtin_memcpy(&out[i], &r, sizeof r);
        sum += r.stamp;
    }
    rec_t z;
    __builtin_memset(&z, 0, sizeof z);
    z.key = n;
    __builtin_memcpy(&out[n], &z, sizeof z);
    return sum;
}
