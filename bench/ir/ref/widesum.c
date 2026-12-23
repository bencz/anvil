#include <stddef.h>
#include <stdint.h>

int64_t kwidesum(const int32_t *a, size_t n)
{
    int64_t sum = 0;
    for (size_t i = 0; i < n; i++)
        sum += a[i];
    return sum;
}
