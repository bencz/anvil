/* Short variadic calls from a hot loop: the callee's prologue (the argument
 * registers it homes) and va_start/va_arg, integers alone and mixed with
 * doubles. */
#include <stdarg.h>
#include <stdio.h>

int vsum(int tag, ...)
{
    va_list arguments;
    va_start(arguments, tag);
    int a = va_arg(arguments, int);
    int b = va_arg(arguments, int);
    int c = va_arg(arguments, int);
    va_end(arguments);
    return (a + 3 * b + 5 * c) ^ tag;
}

double vmix(int tag, ...)
{
    va_list arguments;
    va_start(arguments, tag);
    int x = va_arg(arguments, int);
    double y = va_arg(arguments, double);
    int z = va_arg(arguments, int);
    double w = va_arg(arguments, double);
    va_end(arguments);
    return x * y + z * w + tag;
}

int (*volatile vsum_pointer)(int, ...) = vsum;
double (*volatile vmix_pointer)(int, ...) = vmix;

int main(void)
{
    unsigned hash = 2166136261u;
    double total = 0;
    for (int i = 0; i < 30000000; i++) {
        hash = (hash ^ (unsigned)vsum_pointer(i, i & 255, (i >> 3) & 255, (i >> 7) & 255)) * 16777619u;
        total += vmix_pointer(i & 7, i & 15, 0.5 * (i & 31), (i >> 5) & 15, 0.25);
    }
    printf("variadic %u %.2f\n", hash, total);
    return 0;
}
