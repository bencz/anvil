#include <stdint.h>

int32_t ktables_status;
int32_t ktables_hits;

int32_t ktables(const int32_t *data, int32_t n)
{
    uint32_t sum = 0;
    for (int32_t i = 0; i < n; i++) {
        int32_t t[8] = {3, 1, 4, 1, 5, 9, 2, 6};
        int32_t v = data[i];
        ktables_status = 1;
        if (v & 8) {
            sum += (uint32_t)v * 3u;
            ktables_hits++;
        } else {
            sum -= (uint32_t)v;
        }
        ktables_status = 0;
        sum += (uint32_t)t[v & 7];
    }
    return (int32_t)sum;
}
