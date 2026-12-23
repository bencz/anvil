/* A leaf function whose only stack storage is a variable-length array: the
 * allocation moves the stack pointer, which must come back at the return
 * even though the function has no frame of its own.  Called many times so
 * a stack pointer left moved would exhaust or corrupt the stack.  Also
 * structs of one float member passed by value, which some ABIs pass as the
 * float and others as an integer. */
#include <stdio.h>

struct one_float {
    float f;
};

struct float_array {
    float f[1];
};

static long last_byte(long n)
{
    char area[n];
    for (long i = 0; i < n; i++)
        area[i] = (char)(i * 7);
    return area[n - 1];
}

static float scale_one(struct one_float value, float by)
{
    return value.f * by;
}

static float scale_array(struct float_array value, float by)
{
    return value.f[0] * by;
}

int main(void)
{
    long total = 0;
    for (long round = 0; round < 20000; round++)
        total += last_byte(1 + round % 97);
    printf("%ld\n", total);

    struct one_float one = {1.5f};
    struct float_array array = {{2.5f}};
    printf("%.2f %.2f\n", scale_one(one, 2.0f), scale_array(array, 4.0f));
    return 0;
}
