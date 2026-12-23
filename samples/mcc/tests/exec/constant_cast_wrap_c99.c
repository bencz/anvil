/* An integer cast in a constant expression converts the value as C does
 * (wrapped to the type's width): in static addresses and case labels. */
#include <stdio.h>

static int table[300];
static int *wrapped = &table[(unsigned char)300];
static int *signed_wrap = &table[(signed char)200 + 100];
static const char *text = "abcdefghij" + (unsigned char)259;

static int pick(int value)
{
    switch (value) {
    case (unsigned char)257:
        return 10;
    case (signed char)130:
        return 20;
    default:
        return 0;
    }
}

int main(void)
{
    printf("%d %d %c\n", (int)(wrapped - table), (int)(signed_wrap - table), *text);
    printf("%d %d %d\n", pick(1), pick(-126), pick(257));
    return 0;
}
