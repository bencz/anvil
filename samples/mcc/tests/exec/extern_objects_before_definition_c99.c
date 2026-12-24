/* Objects declared with one compatible type (C11 6.2.7p2) before their
 * definition gives them another: a block-scope extern before the file-scope
 * definition, a file-scope extern declaration used before the definition
 * with an initializer, an array of function pointers, the address of such an
 * object in a constant initializer, a tentative definition completed by a
 * later one, and a pointer to an array of unknown size. */
#include <stdio.h>

int increment(int v)
{
    return v + 1;
}

int twice(int v)
{
    return v * 2;
}

static int through_block_extern(void)
{
    extern int (*later)();
    return later(4);
}

extern int (*declared)();
extern int (*table[2])();
int (**slot)() = &declared;

static int through_declaration(void)
{
    return declared(10) + table[1](3) * 100;
}

static int through_array_pointer(void)
{
    extern int (*rows)[];
    return (*rows)[2];
}

int (*tentative)();
int (*tentative)(int);

int (*later)(int) = twice;
int (*declared)(int) = increment;
int (*table[2])(int) = {increment, twice};
int data[3] = {7, 8, 9};
int (*rows)[3] = &data;

int main(void)
{
    tentative = increment;
    printf("block %d\n", through_block_extern());
    printf("declaration %d\n", through_declaration());
    printf("slot %d\n", (*slot)(20));
    printf("rows %d\n", through_array_pointer());
    printf("tentative %d\n", tentative(41));
    return 0;
}
