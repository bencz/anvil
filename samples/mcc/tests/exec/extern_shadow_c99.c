/* A block-scope declaration hides a local of the same name (C11 6.2.1p4):
 * an extern object names the file-scope one (6.2.2p4), with sized and
 * unsized arrays, a scalar written through the extern, an object with
 * internal linkage and the declaration reached by a jump; a function
 * declaration, with or without extern, names the function; an enumeration
 * constant, declared alone or by an object's type, is that constant. */
#include <stdio.h>

int c[4] = {3, 5, 7, 11};
int d[3] = {13, 17, 19};
int g = 9;
static int s = 4;

static int sized(int i)
{
    int c = 100;
    {
        extern int c[4];
        return c[i] + (int)sizeof(c);
    }
}

static int unsized(int i)
{
    int d = 200;
    {
        extern int d[];
        return d[i] + d[0];
    }
}

static int scalar(void)
{
    int g = 1;
    {
        extern int g;
        g += 2;
    }
    return g * 100 + g;
}

static int internal(void)
{
    int s = 50;
    {
        extern int s;
        s *= 3;
        return s;
    }
}

static int jumped(int skip)
{
    int c = 7;
    if (skip)
        goto inside;
    c = 8;
    {
        extern int c[4];
    inside:
        return c[1] + skip;
    }
}

int twice(int x)
{
    return 2 * x;
}

static int function(void)
{
    int twice = 3;
    {
        extern int twice(int);
        int first = twice(5);
        {
            int twice(int);
            int (*call)(int) = twice;
            return first + call(7);
        }
    }
}

static int enumerators(void)
{
    int red = 1, blue = 2;
    {
        enum { red = 5 };
        enum { green, blue } shade = blue;
        return red * 10 + blue + (int)shade;
    }
}

int main(void)
{
    int c = 1;
    {
        extern int c[4];
        printf("%d %d %d %d %d\n", sized(2), unsized(1), c[3], scalar(), internal());
    }
    printf("%d %d %d %d\n", c, g, s, jumped(1) + jumped(0));
    printf("%d %d\n", function(), enumerators());
    return 0;
}
