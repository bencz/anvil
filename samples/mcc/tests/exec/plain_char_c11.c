/* Plain char takes its signedness from the target's ABI (signed on x86 and
 * Darwin, unsigned on AArch64 Linux, PowerPC and SystemZ) and is a type of
 * its own beside signed char and unsigned char; a character constant holds
 * the char its byte makes (C11 6.4.4.4p10), a prefixed one its code; a
 * string initializes an array of any character type. */
#include <limits.h>
#include <stdio.h>

#define KIND(x) _Generic((x), char: "char", signed char: "signed char", unsigned char: "unsigned char", default: "other")

static int classify(char c)
{
    switch (c) {
    case 'a':
        return 1;
    case -1:
        return 2;
    case (char)200:
        return 3;
    }
    return 0;
}

static long sum(const char *bytes, int count)
{
    long total = 0;
    for (int i = 0; i < count; i++)
        total += bytes[i];
    return total;
}

int main(void)
{
    char high = (char)200;
    char bytes[4] = {(char)0x80, (char)0xff, 0x7f, 1};
    signed char s = -1;
    signed char from_string[] = "\xff";
    unsigned char unsigned_string[] = "\xff";
    unsigned char u = 255;
    int is_unsigned = (char)-1 > 0;
#ifdef __CHAR_UNSIGNED__
    int macro = 1;
#else
    int macro = 0;
#endif
    printf("%d %d %d %d %d %d\n", is_unsigned, macro, CHAR_MIN, CHAR_MAX, from_string[0], unsigned_string[0]);
    printf("%d %d %d %d\n", '\xff', '\200', (int)high, high < 0);
    printf("%ld %d %d %d\n", sum(bytes, 4), classify('a'), classify(high), classify((char)-1));
    printf("%s %s %s %s\n", KIND(high), KIND(s), KIND(u), KIND('a'));
    printf("%d %d\n", s == (signed char)high, u == (unsigned char)high);
    /* A prefixed constant keeps its code, whatever char's signedness. */
    printf("%ld %ld %ld %ld\n", (long)L'\x100', (long)L'\xff', (long)u'\x4e2d', (long)U'\xff');
    return 0;
}
