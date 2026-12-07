/* _Alignas (C11 6.7.5): on members (their offsets, the record's alignment
 * and size), on objects of every storage duration, by a constant or a
 * type, the strictest of several, 0 without effect, and among the other
 * declaration specifiers in any order. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct padded {
    char tag;
    _Alignas(16) int value;
    char tail;
};

union cell {
    _Alignas(32) char byte;
    int word;
};

struct holder {
    char c;
    _Alignas(double) char d;
};

_Alignas(64) static char page[10] = "aligned";
static _Alignas(8) _Alignas(32) char strictest[3];
int _Alignas(16) static after = 5;
_Alignas(0) static int plain = 6;

static unsigned misaligned(const void *address, unsigned long align)
{
    return (unsigned)((uintptr_t)address & (align - 1));
}

static unsigned locals(int n)
{
    _Alignas(16) char automatic[3] = {1, 2, 3};
    static _Alignas(32) short persistent[2] = {4, 5};
    _Alignas(16) char varying[n];
    varying[0] = (char)n;
    return misaligned(automatic, 16) + misaligned(persistent, 32) + misaligned(varying, 16) + (unsigned)(automatic[2] + persistent[1] + varying[0]);
}

int main(void)
{
    printf("%lu %lu %lu %lu\n", (unsigned long)offsetof(struct padded, value), (unsigned long)offsetof(struct padded, tail),
           (unsigned long)sizeof(struct padded), (unsigned long)_Alignof(struct padded));
    printf("%lu %lu %lu %lu\n", (unsigned long)sizeof(union cell), (unsigned long)_Alignof(union cell),
           (unsigned long)offsetof(struct holder, d), (unsigned long)_Alignof(struct holder));
    printf("%u %u %u %s %d %d\n", misaligned(page, 64), misaligned(strictest, 32), misaligned(&after, 16), page, after, plain);
    printf("%u\n", locals(7));
    return 0;
}
