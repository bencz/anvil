/* The address of a function designator (C11 6.5.3.2p3): assigned, in an
 * automatic initializer, through a typedef of the function type (6.7.8p3:
 * the typedef names a type, and a function can be declared by it), from a
 * block-scope declaration that hides a local of the same name, compared
 * with the decayed function and stored through a pointer and an array
 * element. */
#include <stdio.h>

typedef int unary(int);
typedef unary *unary_ptr;

unary thrice;

static int nineteen(void)
{
    return 19;
}

static int twenty_one(void)
{
    return 21;
}

int twice(int x)
{
    return 2 * x;
}

static int plus_one(int x)
{
    return x + 1;
}

unary *file_scope = &plus_one;

static int apply(unary *f, int x)
{
    return f(x);
}

int main(void)
{
    int (*k)(void) = &nineteen;
    int before = k();
    k = &twenty_one;
    int (*m)(int) = &twice;
    unary *u = &twice;
    unary_ptr table[2];
    table[0] = &plus_one;
    table[1] = &twice;
    unary_ptr chosen;
    unary_ptr *where = &chosen;
    *where = &plus_one;
    int twice_local = 5;
    printf("%d %d %d %d %d %d\n", before, k(), m(3), u(4), table[0](5), table[1](6));
    printf("%d %d %d\n", chosen(7), file_scope(8), apply(&thrice, 9));
    {
        int twice(int);
        int (*hidden)(int) = &twice;
        hidden = &twice;
        printf("%d %d %d\n", hidden(10), twice_local, hidden == twice && m == &twice && u == hidden);
    }
    return 0;
}

int thrice(int x)
{
    return 3 * x;
}
