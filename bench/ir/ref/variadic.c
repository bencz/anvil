#include <stdarg.h>
#include <stdint.h>

int32_t kvsum(int32_t tag, ...)
{
    va_list arguments;
    va_start(arguments, tag);
    int32_t a = va_arg(arguments, int32_t);
    int32_t b = va_arg(arguments, int32_t);
    int32_t c = va_arg(arguments, int32_t);
    va_end(arguments);
    return (a + 3 * b + 5 * c) ^ tag;
}

double kvmix(int32_t tag, ...)
{
    va_list arguments;
    va_start(arguments, tag);
    int32_t x = va_arg(arguments, int32_t);
    double y = va_arg(arguments, double);
    int32_t z = va_arg(arguments, int32_t);
    double w = va_arg(arguments, double);
    va_end(arguments);
    return x * y + z * w + tag;
}
