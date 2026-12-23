/* The address of an element beyond 32 KiB of a global another module could
 * define: position-independent code loads the global's address from the GOT
 * and adds the offset, too large for a 16-bit immediate on PowerPC. */
#include <stdio.h>

int far_table[20000];
static int *const far_pointer = &far_table[12000];
static int *const near_pointer = &far_table[3];

int *far_element(void)
{
    return far_pointer;
}

int *near_element(void)
{
    return near_pointer;
}

int main(void)
{
    far_table[12000] = 7;
    far_table[3] = 5;
    printf("%d %d\n", *far_element(), (int)(far_element() - far_table));
    printf("%d %d\n", *near_element(), (int)(near_element() - far_table));
    return 0;
}
