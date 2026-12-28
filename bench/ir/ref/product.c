#include <stdint.h>

uint32_t kproduct(uint32_t n, uint32_t seed)
{
    return n == 0 ? seed : (2 * n + 1) * kproduct(n - 1, seed);
}
