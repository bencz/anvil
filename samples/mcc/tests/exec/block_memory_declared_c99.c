/* memcpy, memset and memcmp declared by the program instead of
 * <string.h>: with the standard shape they are the C library's routines
 * (C11 7.1.4), and run as block operations. */
#include <stddef.h>
#include <stdio.h>

void *memcpy(void *to, const void *from, size_t count);
void *memset(void *to, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);

static unsigned char first[40], second[40];

int main(void)
{
    for (int i = 0; i < 40; i++)
        first[i] = (unsigned char)(i * 5);
    unsigned char *copied = memcpy(second, first, 23);
    memset(second + 23, 0xEE, 17);
    int sum = 0;
    for (int i = 0; i < 40; i++)
        sum += second[i];
    printf("%d %d %d\n", copied == second, sum, memcmp(first, second, 23));
    printf("%d\n", memcmp(first, second, 24) < 0);
    return 0;
}
