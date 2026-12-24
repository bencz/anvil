/* Block-scope declarations of one function in two functions name one
 * entity and must agree (C11 6.2.2p4, 6.2.7p2). */
int first(void)
{
    extern int shared(int);
    return shared(1);
}

int second(void)
{
    extern long shared();
    return (int)shared(2);
}
