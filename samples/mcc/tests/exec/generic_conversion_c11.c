/* A generic selection matches the type of its controlling expression after
 * lvalue conversion (C11 6.5.1.1p2, DR 481): qualifiers dropped, an array
 * or a function decayed to a pointer, a string literal to char *, a
 * bit-field read as its declared type; a pointer keeps its pointee's
 * qualifiers.  A selected bit-field is assigned, updated and incremented. */
#include <stdio.h>

struct bits {
    int bf : 4;
    unsigned u : 3;
};

typedef const int constant_int;

int main(void)
{
    const int c = 7;
    constant_int t = 8;
    volatile long v = 1;
    int arr[2] = {1, 2};
    const char text[] = "xy";
    struct bits s = {1, 2};
    int (*fp)(void) = main;
    printf("%d %d %d %d\n", _Generic(c, const int: 2, int: 1), _Generic(arr, int *: 1, default: 0),
           _Generic("ab", const char *: 4, char *: 1), _Generic(main, int (*)(void): 1, default: 3));
    printf("%d %d %d %d\n", _Generic(v, long: 5, default: 6), _Generic(text, const char *: 7, default: 8),
           _Generic(s.bf, int: 9, default: 10), _Generic(fp, int (*)(void): 11, default: 12));
    printf("%d %d %d\n", _Generic(&c, const int *: 13, int *: 14), _Generic(t, int: 15, default: 16),
           _Generic(&t, const int *: 17, default: 18));
    int x = 0;
    _Generic(x, int: s.bf) = 4;
    _Generic(x, int: s.bf, default: s.u) += 2;
    _Generic(x, long: s.bf, default: s.u) = 9;
    _Generic(x, int: s.bf)++;
    printf("%d %u\n", s.bf, s.u);
    return 0;
}
