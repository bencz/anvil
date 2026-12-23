#include <stddef.h>

double kpoly(const double *c, size_t n, double x)
{
    double r = 0;
    for (size_t i = 0; i < n; i++)
        r = r * x + c[i];
    return r;
}
