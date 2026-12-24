/* A block-scope declaration takes the composite type, the prototype, only
 * of an earlier declaration visible where it stands (C11 6.2.7p4): in
 * second() the prototype first() declares is not visible, so h has none
 * there and its call is checked against no parameter list.  second() is
 * not run with a nonzero argument (the call would not match h). */
#include <stdio.h>

int first(void)
{
    int h(int);
    return h(2);
}

int second(int run)
{
    int h();
    return run ? h(3, 4) : 0;
}

int h(int x)
{
    return x * 10;
}

int main(void)
{
    printf("%d %d\n", first(), second(0));
    return 0;
}
