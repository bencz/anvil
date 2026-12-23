#include <stdint.h>

/* The references build with -fno-builtin: the loops stay loops. */
int64_t kidioms(int32_t *a, uint8_t *text, int32_t n)
{
    for (int32_t i = 0; i < n; i++)
        a[i] = 0;
    for (int32_t i = 0; i < n; i++)
        text[i] = ' ';
    for (int32_t i = n - 1; i > 0; i--)
        a[i] = a[i - 1];
    a[0] = n;
    for (int32_t i = 0; i < n - 1; i++)
        a[i] = a[i + 1];
    return (int64_t)a[0] + a[n / 2] + text[n - 1];
}
