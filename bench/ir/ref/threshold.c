#include <stddef.h>
#include <stdint.h>

int64_t kthreshold(const double *a, size_t n, double lo, double hi, double *out)
{
    int64_t above = 0;
    double sum = 0.0;
    for (size_t i = 0; i < n; i++) {
        double x = a[i];
        if (x != x)
            continue;
        above += x > hi;
        double clamped = x > hi ? hi : x < lo ? lo : x;
        sum += clamped;
    }
    *out = sum;
    return above;
}
