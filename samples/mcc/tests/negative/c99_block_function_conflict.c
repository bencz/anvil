/* A block-scope declaration names the function the file-scope one declares,
 * so its type must be compatible with that one's (C11 6.2.7p2). */
int f(int value);

long g(void)
{
    extern long f();
    return f(1);
}
