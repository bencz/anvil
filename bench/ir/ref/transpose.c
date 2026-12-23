#include <stdint.h>

void ktranspose(int32_t *m, int32_t count)
{
    for (int32_t k = 0; k < count; k++)
        for (int32_t i = 0; i < 4; i++)
            for (int32_t j = i + 1; j < 4; j++) {
                int32_t t = m[16 * k + 4 * i + j];
                m[16 * k + 4 * i + j] = m[16 * k + 4 * j + i];
                m[16 * k + 4 * j + i] = t;
            }
}
