/* An enumerator declared in a block hides a file-scope one of the same
 * name, also in the constant expressions of static initializers (an
 * address constant's subscript, an arithmetic constant converted to
 * double), which are folded when the function's statics are emitted. */
#include <stdio.h>

enum { A = 1, B = 2 };

static int arr[8] = {10, 11, 12, 13, 14, 15, 16, 17};

static int pick(int which)
{
    enum { A = 5 };
    static int *p = &arr[A];
    static double x = A + 0;
    static long scaled = A * B;
    if (which)
        return *p;
    return (int)x + (int)scaled;
}

static int outer(void)
{
    static int *q = &arr[A];
    return *q;
}

int main(void)
{
    printf("%d %d %d\n", pick(1), pick(0), outer());
    {
        enum { B = 7 };
        static double y = B * 2;
        static int *r = arr + B;
        printf("%.1f %d\n", y, *r);
    }
    return 0;
}
