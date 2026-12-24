/* A declaration with linkage names the entity every earlier one of its
 * name with linkage declares, so it may not declare the other kind (C11
 * 6.2.2p4, 6.2.7p2): a file-scope function after a block-scope object, a
 * file-scope object after a block-scope function, and block-scope ones of
 * the two kinds in two blocks (min-errors: 3, max-errors: 5). */
int read_object(void)
{
    extern int first;
    return first;
}

int first(void)
{
    return 1;
}

int call_function(void)
{
    int second(void);
    return second();
}

int second;

int read_third(void)
{
    extern int third;
    return third;
}

int call_third(void)
{
    int third(void);
    return third();
}
