#include <stdio.h>

/* A narrow string literal holds its characters in the execution character
 * set (UTF-8 here): a universal character name is its UTF-8 bytes, as the
 * source's own characters are; an octal or hexadecimal escape is the byte
 * it names; a u8 literal is UTF-8, and one u8 piece makes a concatenation
 * UTF-8 (C11 6.4.5p5). */
static void dump(const char *name, const char *text, size_t size)
{
    printf("%s %zu:", name, size);
    for (size_t i = 0; i < size; i++)
        printf(" %02x", (unsigned char)text[i]);
    printf("\n");
}

#define DUMP(name, literal) dump(name, literal, sizeof(literal))

int main(void)
{
    DUMP("ucn", "\u00e9\u20ac");
    DUMP("source", "é€");
    DUMP("u8", u8"\u00e9x");
    DUMP("mixed", "a" u8"\u00e9" "b");
    DUMP("numeric", "\x41\101\xe9\351");
    DUMP("escapes", "\n\t\v\b\r\f\a\\\'\"\?");
    printf("chars %d %d %d %d %d\n", 'A', '\101', '\x41', '\n', (int)sizeof('A'));
    return 0;
}
