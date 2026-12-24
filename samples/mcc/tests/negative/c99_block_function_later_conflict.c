/* A file-scope declaration after a block-scope one of the same function
 * must agree with it (C11 6.2.7p2). */
int caller(void)
{
    extern int later(int);
    return later(1);
}

long later(int value)
{
    return value;
}
