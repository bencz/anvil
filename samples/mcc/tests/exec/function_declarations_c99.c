/* Declarations of one function that differ: a block-scope declaration takes
 * the prototype of the visible one (the composite type, C11 6.2.7p4) or
 * gives its own, calls through declarations of different types reach one
 * function (an unsigned argument for an int parameter is defined when the
 * value fits, C11 6.5.2.2p6), a definition's parameter types differ from a
 * prototype's compatible ones, file-scope pointers take a function of
 * another type, and a definition keeps the internal linkage of its first
 * declaration. */
#include <stdio.h>

double scale(double value, int factor);
double sqrt();
int inc(int value);
int run(int (*callback)(int), int value);
int eleven();
static int two(void);

int (*eleven_pointer)() = eleven;
int (*eleven_table[])() = {eleven, eleven};

double apply(void)
{
    extern double scale();
    return scale(3, 2);
}

double root(double value)
{
    double sqrt(double);
    return sqrt(value);
}

int first(void)
{
    extern int seven();
    return seven(3u);
}

int second(void)
{
    extern int seven(int);
    return seven(4);
}

int positive(void)
{
    extern int magnitude();
    return magnitude(3u);
}

int negative(void)
{
    extern int magnitude(int);
    return magnitude(-4);
}

int use_run(void)
{
    return run(inc, 4);
}

int use_eleven(void)
{
    return eleven(1);
}

int main(void)
{
    printf("apply %.2f\n", apply());
    printf("root %.3f\n", root(2.0));
    printf("seven %d %d\n", first(), second());
    printf("magnitude %d %d\n", positive(), negative());
    printf("run %d\n", use_run());
    printf("eleven %d %d %d\n", use_eleven(), eleven_pointer(2), eleven_table[1](3));
    printf("two %d\n", two());
    return 0;
}

double scale(double value, int factor)
{
    return value * factor;
}

int inc(int value)
{
    return value + 1;
}

int run(int (*callback)(), int value)
{
    return callback(value) * 10;
}

int seven(int value)
{
    return value * 7;
}

int magnitude(int value)
{
    return value < 0 ? -value : value;
}

int eleven(int value)
{
    return value * 11;
}

int two(void)
{
    return 2;
}
