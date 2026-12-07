/* C23 keywords spelled without the underscore: alignas, alignof,
 * static_assert (its message optional), bool, true and false. */
#include <stdio.h>

static_assert(sizeof(int) >= 2);
static_assert(alignof(char) == 1, "with a message");

struct cell {
    char tag;
    alignas(8) short value;
    static_assert(sizeof(short) <= 8);
};

alignas(16) static char storage[5];

int main(void)
{
    static_assert(true);
    alignas(16) bool flags[3] = {true, false, true};
    printf("%lu %lu %u %u %d\n", (unsigned long)sizeof(struct cell), (unsigned long)alignof(struct cell),
           (unsigned)((unsigned long)storage & 15), (unsigned)((unsigned long)flags & 15), flags[0] + flags[2]);
    return 0;
}
