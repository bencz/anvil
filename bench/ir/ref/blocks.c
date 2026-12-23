#include <stddef.h>
#include <stdint.h>

/* The builtins: clang expands the constant sizes inline (the references
 * build with -fno-builtin) and calls the C library for the others. */
int32_t kblocks(uint8_t *dst, const uint8_t *src, size_t n)
{
    __builtin_memcpy(dst, src, 24);
    __builtin_memset(dst + 24, 0, 40);
    __builtin_memcpy(dst + 64, src, n);
    __builtin_memset(dst + 64 + n, 0x20, 16);
    return __builtin_memcmp(dst + 64, src + 1, n);
}
