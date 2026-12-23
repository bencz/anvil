#include <stddef.h>
#include <stdint.h>

int64_t khinted(const int32_t *a, size_t n, int32_t limit, int64_t *over)
{
    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t x = a[i];
        if (__builtin_expect(x > limit, 0)) {
            *over += x;
            x = limit;
        }
        sum += x;
    }
    return sum;
}
