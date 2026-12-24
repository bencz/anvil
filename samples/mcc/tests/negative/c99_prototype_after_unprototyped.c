/* The composite of the unprototyped declaration and the prototype is the
 * prototype: the call after it has too few arguments. */
int f();
int f(int value);

int g(void)
{
    return f();
}
