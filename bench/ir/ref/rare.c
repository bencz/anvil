#include <stddef.h>
#include <stdint.h>

int32_t krepair(int32_t x);

int64_t krare(const int32_t *a, size_t n)
{
    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t x = a[i];
        if (__builtin_expect(x < 0, 0))
            x = krepair(x);
        sum += x;
    }
    return sum;
}
