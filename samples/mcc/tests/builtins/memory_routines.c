/* Calls of memcpy, memset, memmove and memcmp: block operations ANVIL
 * expands inline, or the calls as written under -fno-builtin
 * (run_builtin_tests.sh). */
#include <string.h>

void call_routines(char *to, const char *from, char *third)
{
    memcpy(to, from, 8);
    memset(to, 0, 8);
    memmove(third, to, 8);
    if (memcmp(to, from, 8) == 0)
        third[0] = 1;
}
