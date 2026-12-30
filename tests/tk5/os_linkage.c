/* The OS linkage under MVS 3.8: functions compiled by MCC (--target=s370-mvs)
 * that tests/tk5/os_linkage_driver.c, compiled by GCCMVS, calls; they call
 * back into the driver and into PDPCLIB.  tests/run_tk5.py runs the pair:
 *   mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o os_linkage.s tests/tk5/os_linkage.c
 *   run_tk5.py --tk5 DIR run --driver tests/tk5/os_linkage_driver.c
 *              --expect tests/tk5/os_linkage.expected os_linkage.s
 * The names the two compilers share have at most 8 characters: GCCMVS
 * truncates a longer one, ANVIL's Assembler XF spelling does not. */

#include <stdarg.h>
#include <stddef.h>

struct pair { int x; int y; };
struct wide { int a[5]; };

int dmul(int a, int b);
double dscale(double a, int b);
struct pair dpair(int x, int y);
int abs(int value);
size_t strlen(const char *text);

int sum3(int a, int b, int c)
{
    return a + b + c;
}

int mixed(int a, char b, short c)
{
    return a * 100 + b * 10 + c;
}

double scaled(double a, float b)
{
    return a * b;
}

struct pair mkpair(int x, int y)
{
    struct pair p;
    p.x = x;
    p.y = y;
    return p;
}

int pairsum(struct pair p)
{
    return p.x * 10 + p.y;
}

int widesum(struct wide w)
{
    int sum = 0;
    for (int i = 0; i < 5; i++)
        sum = sum * 2 + w.a[i];
    return sum;
}

int varsum(int n, ...)
{
    va_list ap;
    int sum = 0;
    va_start(ap, n);
    while (n-- > 0)
        sum = sum * 10 + va_arg(ap, int);
    va_end(ap);
    return sum;
}

double vardbl(int n, ...)
{
    va_list ap;
    double sum = 0;
    va_start(ap, n);
    while (n-- > 0)
        sum += va_arg(ap, double);
    va_end(ap);
    return sum;
}

/* Into the driver (GCCMVS) and PDPCLIB. */
int callback(int a)
{
    struct pair p = dpair(a, a + 1);
    return dmul(a, 3) + abs(-a) + (int)dscale(1.5, a) + p.x * 1000 + p.y * 100 + (int)strlen("four");
}

/* A 64-bit integer between two functions of this module: two words of the
 * list, the result in R15 and R0. */
long long addwide(long long a, long long b)
{
    return a + b;
}

int halves(int high, int low)
{
    long long a = ((long long)high << 32) | (unsigned)low;
    long long sum = addwide(a, a);
    return (int)(sum >> 32) * 1000 + (int)(sum & 0xFFFF);
}

/* A dynamic allocation: the next available byte moves past it, so the
 * call that follows takes its frame beyond it. */
int dynamic(int n)
{
    int values[n];
    for (int i = 0; i < n; i++)
        values[i] = i + 1;
    int product = dmul(n, 2);
    int sum = 0;
    for (int i = 0; i < n; i++)
        sum += values[i];
    return sum * 100 + product;
}

static int depth(int n)
{
    return n == 0 ? 0 : 1 + depth(n - 1);
}

int recurse(int n)
{
    return depth(n);
}

/* R15 is a return code: a narrow result extended to the word, zero from a
 * function with no result (the driver reads the register whole). */
signed char lowchar(int value)
{
    return (signed char)value;
}

unsigned short lowhalf(int value)
{
    return (unsigned short)value;
}

void nothing(int *where)
{
    *where = 9;
}
