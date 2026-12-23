#include <stdint.h>

double kfpselect(const double *v, const double *w, int32_t n)
{
    double up = 0.0, low = 0.0, picked = 0.0;
    for (int32_t i = 0; i < n; i++) {
        double x = v[i], y = w[i];
        up += x > 0.0 ? x : 0.0;
        low += x < y ? x : y;
        picked += x > y ? y : 0.25;
    }
    return up + low * 0.5 + picked * 0.25;
}
