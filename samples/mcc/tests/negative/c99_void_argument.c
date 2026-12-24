/* An argument is a value of a complete object type (C11 6.5.2.2p4), with a
 * prototype or without one. */
void nothing(void);
int f();

int g(void)
{
    return f(nothing());
}
