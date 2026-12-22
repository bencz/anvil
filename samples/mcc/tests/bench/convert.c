/* Conversions between integers and floating point and from f64 to f32,
 * element by element, in one loop. */
#include <stdio.h>

#define N 4096
static int words[N];
static float singles[N], out_singles[N];
static double doubles[N];

static void convert(int n)
{
    for (int i = 0; i < n; i++)
        out_singles[i] = (float)words[i] * 0.5f + (float)(doubles[i] * 0.25) + singles[i];
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        words[i] = (i * 37 + 11) % 1000 - 500;
        singles[i] = (float)((i * 53 + 7) % 200 - 100) * 0.75f;
        doubles[i] = (double)((i * 29 + 3) % 300 - 150) * 0.125;
    }
    double total = 0;
    for (int rep = 0; rep < 50000; rep++) {
        int n = N - (rep & 15);
        convert(n);
        total += out_singles[rep & 1023];
    }
    printf("convert %.3f\n", total);
    return 0;
}
