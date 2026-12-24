/* Identifiers with linkage under a local of their name, and function
 * designators as values: a block-scope extern names the file-scope object
 * or function whatever local it hides (C11 6.2.2p4), &f and *f are the
 * function's address (6.3.2.1p4, 6.5.3.2), in code and in a file-scope
 * initializer, and so is a function pointer dereferenced any number of
 * times. */
#include <stdio.h>

int count = 5;

int scale(int value)
{
    return value * 4;
}

int eleven(int value)
{
    return value + 11;
}

int (*const initialized[])(int) = { *eleven, &*scale, **eleven };

static int hidden_count(void)
{
    int count = 1;
    {
        extern int count;
        return count * 10;
    }
}

static int hidden_function(void)
{
    int scale = 3;
    int result = scale;
    {
        extern int scale(int);
        int (*pointer)(int) = scale;
        result = result * 100 + pointer(2) + scale(1) * 10;
    }
    return result;
}

static int (*address_of(void))(int)
{
    return &eleven;
}

static int apply(int (*function)(int), int value)
{
    return function(value);
}

int main(void)
{
    int (*pointer)(int) = &eleven;
    int (**indirect)(int) = &pointer;
    printf("hidden %d %d\n", hidden_count(), hidden_function());
    printf("address %d %d %d\n", pointer(1), address_of()(2), apply(&scale, 3));
    printf("same %d %d %d\n", pointer == &eleven, pointer == eleven, &scale == pointer);
    printf("initialized %d %d %d\n", initialized[0](1), initialized[1](2), initialized[2](3));
    printf("calls %d %d %d %d\n", (&eleven)(1), (*eleven)(2), (**indirect)(3), (***indirect)(4) + (*pointer)(5));
    return 0;
}
