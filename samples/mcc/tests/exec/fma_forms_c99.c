#include <stdio.h>

/* Multiply-adds whose result lands in the register of either multiplicand,
 * of the addend or of neither (-ffp-contract=fast fuses them where the
 * target has FMA: each picks the instruction form that keeps its operands
 * in place).  Every product is exact, so fused and separate results agree
 * with any compiler. */
static double first(double a, double b, double c)
{
    return a * b + c;
}

static double second(double a, double b, double c)
{
    return c * a + b;
}

static double addend(double a, double b, double c)
{
    return b * c + a;
}

static float single(float a, float b, float c)
{
    return a * b + c;
}

static double horner(const double *c, int n, double x)
{
    double r = 0;
    for (int i = 0; i < n; i++)
        r = r * x + c[i];
    return r;
}

static void axpy(double *y, const double *x, double a, int n)
{
    for (int i = 0; i < n; i++)
        y[i] = x[i] * a + y[i];
}

static void scale(double *y, const double *x, const double *z, int n)
{
    for (int i = 0; i < n; i++)
        y[i] = y[i] * x[i] + z[i];
}

/* The addend stays live after the multiply-add: the result takes a
 * multiplicand's register. */
static void keep(double *y, const double *x, const double *z, double *w, int n)
{
    for (int i = 0; i < n; i++) {
        double c = z[i];
        y[i] = y[i] * x[i] + c;
        w[i] = c;
    }
}

static double terms[64], xs[101], ys[101], zs[101], ws[101];

int main(void)
{
    for (int i = 0; i < 64; i++)
        terms[i] = (double)(i % 13) - 6.0;
    for (int i = 0; i < 101; i++) {
        xs[i] = (double)(i % 9) * 0.25;
        ys[i] = (double)(i % 7) - 3.0;
        zs[i] = (double)(i % 5) * 0.5;
    }
    for (int i = -3; i <= 3; i++) {
        double a = i * 0.5, b = 3.0 - i, c = i * i * 0.125;
        printf("%g %g %g %g\n", first(a, b, c), second(a, b, c), addend(a, b, c), (double)single((float)a, (float)b, (float)c));
    }
    printf("%.17g %.17g\n", horner(terms, 64, 0.5), horner(terms, 64, -0.25));
    axpy(ys, xs, 2.0, 101);
    scale(ys, xs, zs, 101);
    keep(ys, xs, zs, ws, 101);
    double sum = 0;
    for (int i = 0; i < 101; i++)
        sum += ys[i] * (i + 1) + ws[i];
    printf("%g\n", sum);
    return 0;
}
