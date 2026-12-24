/* The second unit of first.c's compilation. */

int count = 5;

static int triple(int v)
{
    return v * 3;
}

int helper(int x, int y)
{
    return x * y;
}

int from_second(void)
{
    extern int triple(int);
    return triple(4) + helper(2, 5) + count;
}

double blend(double weight, int step)
{
    return weight * step + 1.0;
}

static int add_seven(int v)
{
    return v + 7;
}

int (*hook)(int) = add_seven;
