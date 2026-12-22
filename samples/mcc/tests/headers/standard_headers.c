/* The bundled standard headers on every target and language mode: each
 * compiles without a diagnostic, and the objects they declare (jmp_buf on
 * the alignment the target's stack allows) generate code. */
#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#include <stdalign.h>
#include <stdbool.h>
#endif

#if ULONG_MAX / 2 != LONG_MAX || LONG_MIN + LONG_MAX != -1
#error "LONG_MAX, LONG_MIN and ULONG_MAX do not describe one type"
#endif
#if (__SIZEOF_LONG__ == 4 && LONG_MAX != 2147483647L) || (__SIZEOF_LONG__ == 8 && LONG_MAX == 2147483647L)
#error "LONG_MAX does not follow the width of long"
#endif

static jmp_buf saved;

static int sum(int count, ...)
{
    va_list ap;
    int total = 0;
    int i;
    va_start(ap, count);
    for (i = 0; i < count; i++)
        total += va_arg(ap, int);
    va_end(ap);
    return total;
}

int main(void)
{
    jmp_buf local;
    char text[8];
    assert(CHAR_BIT == 8);
    if (setjmp(local) || setjmp(saved))
        return 1;
    strcpy(text, "ok");
    printf("%s %d %d\n", text, sum(2, 1, 2), (int)(CHAR_MAX - CHAR_MIN));
    return isdigit('7') ? EXIT_SUCCESS : EXIT_FAILURE;
}
