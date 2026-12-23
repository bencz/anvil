/* A move of a run-time size: a memmove call, except on i386, whose C
 * library's memmove is slower than the expansion (the target model's
 * slow_library_move), and on the SystemZ family, which performs block
 * operations inline; under -fno-builtin the call stays as written.  The
 * call after it keeps the routine call out of return position. */
#include <stddef.h>

void *memmove(void *dst, const void *src, size_t n);
void note(void);

void shift(char *text, size_t n)
{
    memmove(text + 1, text, n);
    note();
}
