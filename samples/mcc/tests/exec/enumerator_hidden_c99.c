/* An ordinary identifier hides the enumerator of its name from the end of
 * its declarator to the end of its scope: array bounds read the object
 * (variable length), not the enumerator, and the enumerator is visible
 * again outside (C11 6.2.1p4).  SPAN measures an array, variable length
 * or not. */
#include <stdio.h>

#define SPAN(array) ((int)((char *)(&(array) + 1) - (char *)&(array)))

enum { N = 4, M = 6 };

static int local(void)
{
    int N = 3;
    int a[N];
    return SPAN(a);
}

static int same_declaration(void)
{
    int M = 2, b[M];
    return SPAN(b);
}

static int parameter(int N)
{
    char c[N];
    return SPAN(c);
}

static int prototype(int N, char (*p)[N])
{
    return SPAN(*p);
}

static int loop(void)
{
    int total = 0;
    for (int N = 1; N < 3; N++) {
        char d[N];
        total += SPAN(d);
    }
    char e[N];
    return total * 100 + SPAN(e);
}

static int inner_block(void)
{
    int sizes = 0;
    {
        long N = 5;
        char f[N];
        sizes = SPAN(f);
    }
    char g[N];
    return sizes * 100 + SPAN(g);
}

int declared_before(int N);
static char after_prototype[N];

int main(void)
{
    char buffer[7];
    printf("%d %d %d\n", local(), same_declaration(), parameter(9));
    printf("%d %d %d\n", prototype(7, &buffer), loop(), inner_block());
    printf("%d\n", SPAN(after_prototype));
    return 0;
}

int declared_before(int N)
{
    return N;
}
