/* The third unit of first.c's compilation: a static function and a static
 * object named as second.c's external ones, and block-scope extern
 * declarations that name this unit's static object and the external one. */

static int count = 9;

static int helper(int x)
{
    return x + 100;
}

static int read_count(void)
{
    extern int count;
    return count;
}

int from_third(void)
{
    return helper(count) + read_count() * 1000;
}
