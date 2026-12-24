/* A function near the inliner's size limit calling a small static function
 * hundreds of times with constants (the shape of a csmith program's safe-math
 * helpers, tests/fuzz_csmith.py): each copy folds away, so every fixpoint
 * iteration made room for a few more, and -O2 failed with "Optimization
 * pipeline did not converge". */
#include <stdio.h>

static unsigned fold(unsigned a)
{
    unsigned t = a;
    t += a << 1;
    t ^= a >> 2;
    t += a * 3u;
    t ^= a + 7u;
    t += a << 3;
    t ^= a >> 1;
    t += a * 5u;
    t ^= a + 11u;
    t += a << 2;
    t ^= a >> 3;
    t += a * 9u;
    t ^= a + 13u;
    return t;
}

#define CALLS4(k) (fold(k) + fold((k) + 1) + fold((k) + 2) + fold((k) + 3))
#define CALLS16(k) (CALLS4(k) + CALLS4((k) + 4) + CALLS4((k) + 8) + CALLS4((k) + 12))
#define CALLS64(k) (CALLS16(k) + CALLS16((k) + 16) + CALLS16((k) + 32) + CALLS16((k) + 48))

static unsigned many(void)
{
    return CALLS64(0u) + CALLS64(64u) + CALLS64(128u) + CALLS64(192u) + CALLS64(256u) + CALLS64(320u) + CALLS16(384u);
}

int main(void)
{
    printf("%u\n", many());
    return 0;
}
