/* Calls in return position, which the compiler may turn into jumps that
 * reuse the caller's frame: results passed on or ignored, arguments in
 * registers and on the stack (passed on in place, swapped, more of them
 * than the caller received, stack arguments swapped among themselves, narrow
 * ones passed on in place, swapped, to a register or returned), floating
 * and 64-bit values (ten doubles, past the four floating argument registers
 * of s390x and the eight of x86-64, ARM64 and PPC32), narrow integers,
 * calls through pointers, variadic callees, mutual recursion, calls that
 * must keep the frame (a local whose address escapes, setjmp),
 * aggregates by value, and calls on both arms of a conditional.  Every function lies on a cycle of calls through
 * keep(), which never runs, so that none is inlined. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>

static volatile int sink;
static volatile int never;
static int keep(int which);
int narrow(signed char c, unsigned short s);

static int add1(int x)
{
    if (never)
        return keep(0);
    sink = x;
    return x + 1;
}

int pass_on(int x)
{
    if (never)
        return keep(1);
    return add1(x * 3);
}

int eight(int a, int b, int c, int d, int e, int f, int g, int h)
{
    if (never)
        return keep(2);
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
}

int swap_eight(int a, int b, int c, int d, int e, int f, int g, int h)
{
    if (never)
        return keep(3);
    return eight(h, g, f, e, d, c, b, a);
}

int same_eight(int a, int b, int c, int d, int e, int f, int g, int h)
{
    if (never)
        return keep(4);
    return eight(a, b, c, d, e, f, g + 1, h);
}

int widen(int a)
{
    if (never)
        return keep(5);
    return eight(a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7);
}

int twelve(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l)
{
    if (never)
        return keep(25);
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k + 12 * l;
}

int swap_twelve(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l)
{
    if (never)
        return keep(26);
    return twelve(a, b, c, d, e, f, g, h, l, k, j, i);
}

int same_twelve(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l)
{
    if (never)
        return keep(27);
    return twelve(a, b, c, d, e, f, g, h + 1, i, j, k, l);
}

int narrow_twelve(int a, int b, int c, int d, int e, int f, int g, int h, signed char i, unsigned short j, short k, unsigned char l)
{
    if (never)
        return keep(29);
    return a + b + c + d + e + f + g + h + 9 * i + 10 * j + 11 * k + 12 * l;
}

int same_narrow(int a, int b, int c, int d, int e, int f, int g, int h, signed char i, unsigned short j, short k, unsigned char l)
{
    if (never)
        return keep(30);
    return narrow_twelve(a, b, c, d, e, f, g, h, i, j, k, l);
}

int swap_narrow(int a, int b, int c, int d, int e, int f, int g, int h, signed char i, unsigned short j, short k, unsigned char l)
{
    if (never)
        return keep(31);
    return narrow_twelve(a, b, c, d, e, f, g, h, (signed char)l, (unsigned short)k, (short)j, (unsigned char)i);
}

int narrow_to_register(int a, int b, int c, int d, int e, int f, int g, int h, signed char i, short k)
{
    if (never)
        return keep(32);
    return narrow(i, (unsigned short)k) + 1;
}

short return_narrow(int a, int b, int c, int d, int e, int f, int g, int h, signed char i, short k)
{
    if (never)
        return (short)keep(33);
    return a > 0 ? k : i;
}

double scale(double x, float y)
{
    if (never)
        return keep(6);
    return x * 2.0 + y;
}

double pass_double(double x, float y)
{
    if (never)
        return keep(7);
    return scale(x + 1.0, y);
}

void drop_double(double x)
{
    if (never)
        keep(8);
    scale(x, 1.0f);
}

double ten_doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j)
{
    if (never)
        return keep(34);
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
}

double swap_doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j)
{
    if (never)
        return keep(35);
    return ten_doubles(j, i, h, g, f, e, d, c, b, a);
}

double same_doubles(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j)
{
    if (never)
        return keep(36);
    return ten_doubles(a + 0.5, b, c, d, e, f, g, h, i, j);
}

long long mix64(long long a, long long b)
{
    if (never)
        return keep(9);
    return a * 3 - b;
}

long long swap64(long long a, long long b)
{
    if (never)
        return keep(10);
    return mix64(b, a);
}

int narrow(signed char c, unsigned short s)
{
    if (never)
        return keep(11);
    return c * 1000 + s;
}

int pass_narrow(signed char c, unsigned short s)
{
    if (never)
        return keep(12);
    return narrow(c, s);
}

static int (*volatile op)(int) = add1;

int through_pointer(int x)
{
    if (never)
        return keep(13);
    return op(x - 1);
}

int sum(int count, ...)
{
    if (never)
        return keep(14);
    va_list ap;
    va_start(ap, count);
    int total = 0;
    for (int i = 0; i < count; i++)
        total += va_arg(ap, int);
    va_end(ap);
    return total;
}

int pass_variadic(int a, int b)
{
    if (never)
        return keep(15);
    return sum(3, a, b, a * b);
}

int pass_variadic_many(int a, int b, int c, int d, int e, int f, int g, int h, int i)
{
    if (never)
        return keep(28);
    return sum(4, a + b, c * d, e - f, g + h + i);
}

void ignore_result(int x)
{
    if (never)
        keep(16);
    add1(x);
}

static int is_odd(unsigned n);

static int is_even(unsigned n)
{
    return n == 0 ? 1 : is_odd(n - 1);
}

static int is_odd(unsigned n)
{
    return n == 0 ? 0 : is_even(n - 1);
}

int read_through(const int *p)
{
    if (never)
        return keep(17);
    sink = *p;
    return *p * 2;
}

int escapes(int x)
{
    if (never)
        return keep(18);
    int local = x + 5;
    return read_through(&local);
}

static jmp_buf env;

int thrower(int x)
{
    if (never)
        return keep(19);
    if (x > 0)
        longjmp(env, x);
    return -1;
}

int catcher(int x)
{
    if (never)
        return keep(20);
    if (setjmp(env))
        return 100;
    return thrower(x);
}

struct pair {
    int a, b, c, d, e;
};

int pair_sum(struct pair p)
{
    if (never)
        return keep(21);
    return p.a + p.b + p.c + p.d + p.e;
}

int pass_pair(int x)
{
    if (never)
        return keep(22);
    struct pair p = {x, x + 1, x + 2, x + 3, x + 4};
    return pair_sum(p);
}

int choose(int c, int x)
{
    if (never)
        return keep(23);
    return c ? pass_on(x) : widen(x);
}

void choose_ignoring(int c, int x)
{
    if (never) {
        keep(24);
        return;
    }
    if (c)
        pass_on(x);
    else
        ignore_result(x);
}

static int keep(int which)
{
    struct pair p = {0, 0, 0, 0, 0};
    int x = 0;
    switch (which) {
    case 0:
        return add1(x);
    case 1:
        return pass_on(x);
    case 2:
        return eight(x, x, x, x, x, x, x, x);
    case 3:
        return swap_eight(x, x, x, x, x, x, x, x);
    case 4:
        return same_eight(x, x, x, x, x, x, x, x);
    case 5:
        return widen(x);
    case 6:
        return (int)scale(x, 0);
    case 7:
        return (int)pass_double(x, 0);
    case 8:
        return (drop_double(x), 0);
    case 9:
        return (int)mix64(x, x);
    case 10:
        return (int)swap64(x, x);
    case 11:
        return narrow(0, 0);
    case 12:
        return pass_narrow(0, 0);
    case 13:
        return through_pointer(x);
    case 14:
        return sum(0);
    case 15:
        return pass_variadic(x, x);
    case 16:
        return (ignore_result(x), 0);
    case 17:
        return read_through(&x);
    case 18:
        return escapes(x);
    case 19:
        return thrower(0);
    case 20:
        return catcher(0);
    case 21:
        return pair_sum(p);
    case 22:
        return pass_pair(x);
    case 23:
        return choose(x, x);
    case 25:
        return twelve(x, x, x, x, x, x, x, x, x, x, x, x);
    case 26:
        return swap_twelve(x, x, x, x, x, x, x, x, x, x, x, x);
    case 27:
        return same_twelve(x, x, x, x, x, x, x, x, x, x, x, x);
    case 28:
        return pass_variadic_many(x, x, x, x, x, x, x, x, x);
    case 29:
        return narrow_twelve(x, x, x, x, x, x, x, x, 0, 0, 0, 0);
    case 30:
        return same_narrow(x, x, x, x, x, x, x, x, 0, 0, 0, 0);
    case 31:
        return swap_narrow(x, x, x, x, x, x, x, x, 0, 0, 0, 0);
    case 32:
        return narrow_to_register(x, x, x, x, x, x, x, x, 0, 0);
    case 33:
        return return_narrow(x, x, x, x, x, x, x, x, 0, 0);
    case 24:
        return (choose_ignoring(x, x), 0);
    case 34:
        return (int)ten_doubles(x, x, x, x, x, x, x, x, x, x);
    case 35:
        return (int)swap_doubles(x, x, x, x, x, x, x, x, x, x);
    case 36:
        return (int)same_doubles(x, x, x, x, x, x, x, x, x, x);
    default:
        return 0;
    }
}

int main(void)
{
    printf("%d\n", pass_on(7));
    printf("%d %d %d\n", swap_eight(1, 2, 3, 4, 5, 6, 7, 8), same_eight(1, 2, 3, 4, 5, 6, 7, 8), widen(10));
    printf("%.3f\n", pass_double(1.5, 0.25f));
    drop_double(4.0);
    printf("%.2f %.2f\n", swap_doubles(1, 2, 3, 4, 5, 6, 7, 8, 9, 10), same_doubles(1, 2, 3, 4, 5, 6, 7, 8, 9, 10));
    printf("%lld\n", swap64(1234567890123LL, -42LL));
    printf("%d\n", pass_narrow(-7, 65000));
    printf("%d\n", through_pointer(41));
    printf("%d\n", pass_variadic(6, 7));
    printf("%d %d\n", swap_twelve(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12), same_twelve(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12));
    printf("%d\n", pass_variadic_many(1, 2, 3, 4, 5, 6, 7, 8, 9));
    printf("%d %d\n", same_narrow(1, 2, 3, 4, 5, 6, 7, 8, -100, 65000, -30000, 250), swap_narrow(1, 2, 3, 4, 5, 6, 7, 8, -100, 65000, -30000, 250));
    printf("%d %d %d\n", narrow_to_register(1, 2, 3, 4, 5, 6, 7, 8, -9, -2), return_narrow(1, 2, 3, 4, 5, 6, 7, 8, -9, -20000),
           return_narrow(-1, 2, 3, 4, 5, 6, 7, 8, -9, -20000));
    ignore_result(9);
    printf("%d\n", sink);
    printf("%d %d\n", is_even(20000), is_odd(20001));
    printf("%d\n", escapes(11));
    printf("%d %d\n", catcher(3), catcher(0));
    printf("%d\n", pass_pair(10));
    printf("%d %d\n", choose(1, 5), choose(0, 5));
    choose_ignoring(1, 6);
    printf("%d\n", sink);
    choose_ignoring(0, 13);
    printf("%d\n", sink);
    return 0;
}
