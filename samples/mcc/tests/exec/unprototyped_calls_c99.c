/* Calls of functions declared without a prototype, with arguments the
 * registers do not hold (on the stack after the default argument
 * promotions), records by value and records returned; a standard routine
 * called before its prototype. */
#include <stdio.h>

struct pair {
    int first;
    double second;
};

struct small {
    float x;
    float y;
};

double sum_ten();
int sum_chars();
struct pair make_pair();
double pair_total();
double small_total();
int count_down();
int answer();
int truth();
double sqrt();
double root_after(double value);

typedef double (*reducer)();

int main(void)
{
    float f = 1.25f;
    char c = 'z';
    signed char m = -100;
    _Bool yes = 1;
    struct small point = {1.5f, -2.25f};
    reducer reduce = pair_total;

    printf("sum_ten %.4f\n", sum_ten(f, f, f, f, f, f, f, f, f, 0.5f));
    printf("sum_chars %d\n", sum_chars(c, m, c, m, c, m, c, m, c, m, (short)-30000));
    struct pair p = make_pair(c, f);
    printf("make_pair %d %.4f\n", p.first, p.second);
    printf("pair_total %.4f\n", pair_total(p, m));
    printf("reduce %.4f\n", reduce(make_pair(m, 0.75f), c));
    printf("small_total %.4f\n", small_total(point, f));
    printf("count_down %d\n", count_down(c));
    printf("answer %d\n", answer());
    printf("truth %d\n", truth(yes, (_Bool)0));
    printf("sqrt %.4f %.4f\n", sqrt(f * 5), root_after(6.25));
    return 0;
}

double sqrt(double);

double root_after(double value)
{
    return sqrt(value);
}

double sum_ten(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j)
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10;
}

int sum_chars(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k)
{
    return a - b + c - d + e - f + g - h + i - j + k;
}

struct pair make_pair(int first, double second)
{
    struct pair p = {first * 2, second / 4};
    return p;
}

double pair_total(struct pair p, int extra)
{
    return p.first + p.second + extra;
}

double small_total(struct small s, double scale)
{
    return (s.x + s.y) * scale;
}

int count_down(int n)
{
    return n <= 100 ? n : count_down(n - 7) + 1;
}

int answer(void)
{
    return 42;
}

int truth(int a, int b)
{
    return a * 2 + b;
}
