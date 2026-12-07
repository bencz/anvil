/* <stdalign.h>, <assert.h> (assert taken anew from NDEBUG at each
 * inclusion, static_assert), <stdbool.h> without diagnostics, and a
 * conditional whose arms are void (C11 6.5.15p3). */
#include <assert.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdio.h>

static_assert(sizeof(char) == 1, "file scope");

struct tagged {
    char tag;
    alignas(16) int value;
    static_assert(alignof(int) <= 16, "member scope");
};

alignas(32) static char buffer[3];
static int effects;

static void bump(int by)
{
    effects += by;
}

#define NDEBUG
#include <assert.h>

static int checked(int x)
{
    assert(x < 0);
    return x;
}

#undef NDEBUG
#include <assert.h>

int main(int argc, char **argv)
{
    (void)argv;
    bool single = argc == 1;
    static_assert(__alignas_is_defined == 1, "block scope");
    assert(single);
    single ? bump(10) : bump(1);
    argc > 5 ? bump(100) : (void)0;
    printf("%d %d %lu %u %d %d %d\n", __alignas_is_defined, __alignof_is_defined, (unsigned long)alignof(struct tagged),
           (unsigned)((unsigned long)buffer & 31), effects, checked(3), single);
    return 0;
}
