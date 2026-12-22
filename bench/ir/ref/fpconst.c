#include <stdint.h>

int32_t kfp_count;
static const double kfp_table[8] = { 0.5, 1.25, -2.0, 3.0, 0.125, -0.75, 100.0, 1.03125 };

double kfpconst(const int32_t *v, int32_t n)
{
    double acc = 0.0;
    float facc = 0.0f;
    for (int32_t i = 0; i < n; i++) {
        double x = v[i], y = x * 1.5 + kfp_table[v[i] & 7];
        y = y > 100.0 ? y - 100.0 : y;
        acc += y * 0.25;
        facc += (float)x * 0.0078125f;
        kfp_count += y < 0.0;
    }
    return acc + facc;
}
