/* __LINE__ and __FILE__ in a macro's replacement name the invocation's
 * line and file, also through an argument and a nested macro, spelled with
 * the space before them. */
#include <stdio.h>

#define HERE __LINE__
#define TWICE(x) ((x) * 2)
#define WHERE() TWICE(HERE)
#define FILE_TAIL(n) (__FILE__[sizeof __FILE__ - 1 - (n)])
#define STRING(x) #x
#define XSTRING(x) STRING(x)

static int line_of_call(int line)
{
    return line;
}

int main(void)
{
    int direct = __LINE__;
    int through = HERE;
    int nested = WHERE();
    int argument = line_of_call(__LINE__);
    printf("%d %d %d %d %c%c\n", direct, through, nested, argument, FILE_TAIL(2), FILE_TAIL(1));
    /* The spelling keeps the space before __LINE__. */
    printf("%s\n", XSTRING(line __LINE__));
    return 0;
}
