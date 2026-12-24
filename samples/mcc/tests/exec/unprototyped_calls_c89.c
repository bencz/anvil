/* Calls of functions declared without a prototype: each argument is passed
 * after the default argument promotions (a float as a double, a char or a
 * short as an int), whatever the callee's declaration says.  An unsigned
 * argument for an int parameter, or a void pointer for a char pointer one,
 * is defined when the value fits (C11 6.5.2.2p6): those calls go through a
 * type other than the definition's. */
#include <stdio.h>

double scale();
int classify();
long widen();
double ldexp();
int toupper();
int seven();

/* seven is first declared with this call's type, then compared as the
 * int () its declaration gives the designator, and as int (int). */
int first_seven(void)
{
    return seven(3u);
}

int same_seven(int (*handler)())
{
    return handler == seven;
}

int prototyped_seven(int (*handler)(int))
{
    return handler == seven;
}

int block_eight(void)
{
    extern int eight();
    return eight((unsigned char)3);
}

int block_eight_is(int (*handler)())
{
    extern int eight(int);
    return handler == eight;
}

int eight(int);

int main(void)
{
    float half = 0.5f;
    float ratio = 2.5f;
    char shift = 3;
    char letter = 'q';
    short negative = -7;
    unsigned char high = 200;
    unsigned short wide = 65000;
    int (*pick)() = classify;
    int total;

    printf("scale %.4f\n", scale(ratio, shift));
    printf("scale %.4f\n", scale(half, (char)-2));
    printf("classify %d\n", classify(letter, negative, high));
    printf("pick %d\n", pick((char)'A', (short)300, (unsigned char)255));
    printf("widen %ld\n", widen(wide, high, negative, ratio));
    printf("ldexp %.4f\n", ldexp(ratio, shift));
    printf("toupper %c\n", toupper(letter));
    total = implicit_sum(letter, negative, 40000L);
    printf("implicit %d\n", total);
    printf("twice %d\n", twice_later());
    printf("measure %d\n", measure_text());
    printf("through %d\n", through_pointer());
    printf("seven %d %d %d %d\n", first_seven(), same_seven(seven), same_seven(0), prototyped_seven(seven));
    printf("eight %d %d %d\n", block_eight(), block_eight_is(eight), block_eight_is(seven));
    return 0;
}

int twice_later(void)
{
    unsigned count = 21;
    return twice(count);
}

int measure_text(void)
{
    extern int measure();
    static char text[] = "unprototyped";
    return measure((void *)text, 'u');
}

int twice();

int through_pointer(void)
{
    int (*doubler)() = twice;
    return doubler(5) + doubler((unsigned char)7);
}

int twice(int value)
{
    return value * 2;
}

int measure(char *text, int letter)
{
    int count = 0;
    while (*text) {
        if (*text == letter)
            count++;
        text++;
    }
    return count;
}

double scale(double value, int exponent)
{
    double result = value;
    while (exponent > 0) {
        result *= 2.0;
        exponent--;
    }
    while (exponent < 0) {
        result /= 2.0;
        exponent++;
    }
    return result;
}

int classify(int c, int s, int u)
{
    return c * 10000 + s * 100 + u;
}

long widen(int w, int h, int n, double r)
{
    return (long)w * 3 + h - n + (long)(r * 4.0);
}

int seven(int value)
{
    return value + 7;
}

int eight(int value)
{
    return value + 8;
}

int implicit_sum(int a, int b, long c)
{
    return a + b + (int)(c / 1000);
}
