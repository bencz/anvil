#include <stdio.h>

struct pair { int x; int y; };
struct wide { int a[5]; };

int sum3(int a, int b, int c);
int mixed(int a, char b, short c);
double scaled(double a, float b);
struct pair mkpair(int x, int y);
int pairsum(struct pair p);
int widesum(struct wide w);
int varsum(int n, ...);
double vardbl(int n, ...);
int callback(int a);
int halves(int high, int low);
int dynamic(int n);
int recurse(int n);
int lowchar(int value);         /* declared int: the driver reads R15 whole */
int lowhalf(int value);
int nothing(int *where);

int dmul(int a, int b)
{
    return a * b;
}

double dscale(double a, int b)
{
    return a * b;
}

struct pair dpair(int x, int y)
{
    struct pair p;
    p.x = x;
    p.y = y;
    return p;
}

static int failures = 0;

static void check(const char *name, long got, long expected)
{
    printf("ANVIL %s %ld %s\n", name, got, got == expected ? "OK" : "FAIL");
    if (got != expected)
        failures++;
}

int main(void)
{
    struct pair p;
    struct wide w;
    int i;
    check("sum3", sum3(1, 2, 3), 6);
    check("mixed", mixed(4, 5, 6), 456);
    check("scaled", (long)(scaled(2.5, 4.0f) * 10), 100);
    p = mkpair(7, 8);
    check("mkpair", p.x * 10 + p.y, 78);
    check("pairsum", pairsum(p), 78);
    for (i = 0; i < 5; i++)
        w.a[i] = i + 1;
    check("widesum", widesum(w), 57);
    check("varsum", varsum(4, 1, 2, 3, 4), 1234);
    check("vardbl", (long)(vardbl(3, 0.5, 1.25, 2.0) * 100), 375);
    check("callback", callback(5), 5000 + 600 + 15 + 5 + 7 + 4);
    check("halves", halves(3, 0x4000), 6 * 1000 + 0x8000);
    check("dynamic", dynamic(10), 5500 + 20);
    check("recurse", recurse(500), 500);
    check("lowchar", lowchar(0x1FF), -1);
    check("lowhalf", lowhalf(0x18000), 0x8000);
    i = 0;
    p.x = nothing(&i);
    check("nothing", p.x * 10 + i, 9);
    printf("ANVIL failures %d\n", failures);
    return failures;
}
