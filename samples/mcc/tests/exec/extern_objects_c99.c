/* File-scope objects reached through their address and through block-scope
 * extern declarations of another compatible type (C11 6.2.7p2): a pointer
 * object's address (&gp), a function pointer declared again without a
 * prototype, and a pointer to an array declared again with the array's
 * size unknown. */
#include <stdio.h>

int value = 7;
int *pointer = &value;
int data[3] = {4, 5, 6};
int (*array_pointer)[3] = &data;

int increment(int v)
{
    return v + 1;
}

int (*function_pointer)(int) = increment;

static int **address_of_pointer(void)
{
    return &pointer;
}

static int through_unprototyped(void)
{
    extern int (*function_pointer)();
    int (*copy)() = function_pointer;
    return function_pointer(5) * 10 + copy(1);
}

static int through_unknown_size(void)
{
    extern int (*array_pointer)[];
    return (*array_pointer)[1];
}

int main(void)
{
    int **twice = address_of_pointer();
    **twice += 1;
    printf("pointer %d %d\n", value, *pointer == 8);
    printf("function %d\n", through_unprototyped());
    printf("array %d\n", through_unknown_size());
    return 0;
}
