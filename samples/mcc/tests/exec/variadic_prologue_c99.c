/* Variadic prologues: callees whose named arguments use part, all or none
 * of the argument registers, called with and without floating-point
 * arguments, their va_list read here, restarted, copied, and handed to the
 * C library. */
#include <stdarg.h>
#include <stdio.h>

long integers_only(int count, ...)
{
    va_list arguments;
    va_start(arguments, count);
    long sum = 0;
    for (int index = 0; index < count; index++)
        sum = sum * 3 + va_arg(arguments, int);
    va_end(arguments);
    return sum;
}

double mixed(int a, double b, long c, double d, int count, ...)
{
    va_list arguments;
    va_start(arguments, count);
    double sum = a + b + (double)c + d;
    for (int index = 0; index < count; index++) {
        sum = sum * 2 + va_arg(arguments, double);
        sum -= va_arg(arguments, long);
    }
    va_end(arguments);
    return sum;
}

double integers_spent(long a, long b, long c, long d, long e, long f, long g, long h, ...)
{
    va_list arguments;
    va_start(arguments, h);
    double first = va_arg(arguments, double);
    long second = va_arg(arguments, long);
    double third = va_arg(arguments, double);
    va_end(arguments);
    return (double)(a + b + c + d + e + f + g + h) + first * 10 + (double)second + third / 4;
}

double floats_spent(double a, double b, double c, double d, double e, double f, double g, double h, int count, ...)
{
    va_list arguments;
    va_start(arguments, count);
    double sum = a + b + c + d + e + f + g + h;
    for (int index = 0; index < count; index++)
        sum = sum * 1.5 + va_arg(arguments, double);
    va_end(arguments);
    return sum;
}

int copied(int count, ...)
{
    va_list arguments, copy;
    va_start(arguments, count);
    va_copy(copy, arguments);
    int first = 0, second = 0;
    for (int index = 0; index < count; index++)
        first = first * 7 + va_arg(arguments, int);
    for (int index = 0; index < count; index++)
        second = second * 5 + va_arg(copy, int);
    va_end(copy);
    va_end(arguments);
    return first - second;
}

double restarted(int count, ...)
{
    va_list arguments;
    double first = 0, second = 0;
    va_start(arguments, count);
    for (int index = 0; index < count; index++)
        first += va_arg(arguments, double) * (index + 1);
    va_end(arguments);
    va_start(arguments, count);
    for (int index = 0; index < count; index++)
        second = second * 2 + va_arg(arguments, double);
    va_end(arguments);
    return first - second;
}

int print_into(char *buffer, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsprintf(buffer, format, arguments);
    va_end(arguments);
    return length;
}

long (*volatile integers_only_pointer)(int, ...) = integers_only;
double (*volatile mixed_pointer)(int, double, long, double, int, ...) = mixed;
double (*volatile integers_spent_pointer)(long, long, long, long, long, long, long, long, ...) = integers_spent;
double (*volatile floats_spent_pointer)(double, double, double, double, double, double, double, double, int, ...) = floats_spent;
int (*volatile copied_pointer)(int, ...) = copied;
double (*volatile restarted_pointer)(int, ...) = restarted;
int (*volatile print_pointer)(char *, const char *, ...) = print_into;

int main(void)
{
    printf("%ld\n", integers_only_pointer(0));
    printf("%ld\n", integers_only_pointer(3, 1, 2, 3));
    printf("%ld\n", integers_only_pointer(9, 1, -2, 3, -4, 5, -6, 7, -8, 9));
    printf("%.3f\n", mixed_pointer(1, 0.5, 2, 0.25, 0));
    printf("%.3f\n", mixed_pointer(1, 0.5, 2, 0.25, 3, 1.5, 10L, 2.5, 20L, 3.5, 30L));
    printf("%.3f\n", mixed_pointer(1, 0.5, 2, 0.25, 8, 1.0, 1L, 2.0, 2L, 3.0, 3L, 4.0, 4L, 5.0, 5L, 6.0, 6L, 7.0, 7L, 8.0, 8L));
    printf("%.3f\n", integers_spent_pointer(1, 2, 3, 4, 5, 6, 7, 8, 1.25, 9L, 2.5));
    printf("%.3f\n", floats_spent_pointer(1, 2, 3, 4, 5, 6, 7, 8, 0));
    printf("%.3f\n", floats_spent_pointer(1, 2, 3, 4, 5, 6, 7, 8, 3, 0.5, 0.25, 0.125));
    printf("%d\n", copied_pointer(5, 1, 2, 3, 4, 5));
    printf("%.3f\n", restarted_pointer(3, 1.5, 2.25, -4.0));
    printf("%.3f\n", restarted_pointer(10, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0));
    char buffer[128];
    int length = print_pointer(buffer, "%d %.2f %s %ld %.1f", 42, 3.25, "text", 7L, -1.5);
    printf("%d [%s]\n", length, buffer);
    length = print_pointer(buffer, "%d %d %d %d %d %d %d", 1, 2, 3, 4, 5, 6, 7);
    printf("%d [%s]\n", length, buffer);
    return 0;
}
