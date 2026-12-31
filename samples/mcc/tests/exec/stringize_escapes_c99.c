#include <stdio.h>
#include <string.h>

/* A stringized argument's value is its spelling read as a string literal
 * (C99 6.10.3.2p2): a backslash that is no part of a literal starts an
 * escape sequence, as it does in -E's output; a line break between two
 * tokens is one space; a long argument keeps every character. */
#define STR(x) #x
#define XSTR(x) STR(x)
#define X10(a) a a a a a a a a a a

static void show(const char *s, size_t size)
{
    printf("%d:", (int)size);
    for (size_t i = 0; i + 1 < size; i++)
        printf(" %d", (unsigned char)s[i]);
    printf("\n");
}

#define SHOW(x) show(STR(x), sizeof(STR(x)))

int main(void)
{
    SHOW(\n);
    SHOW(a\x41);
    SHOW(\101 \t\\);
    SHOW("\n" \n);
    SHOW(\u00e1\n);
    SHOW(x
         y);
    const char *long_one = XSTR(X10(X10(X10(X10(abcd)))));
    printf("%d %d %c\n", (int)sizeof(XSTR(X10(X10(X10(X10(abcd)))))), (int)strlen(long_one), long_one[49998]);
    return 0;
}
