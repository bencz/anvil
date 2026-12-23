#include <stdint.h>

void kadjacent(int32_t *a, uint32_t *b, int32_t n, int32_t k)
{
    for (int32_t i = 0; i < n; i++)
        a[i] += k;
    for (int32_t j = 0; j < n; j++)
        b[j] += (uint32_t)(a[j] ^ k);
}
