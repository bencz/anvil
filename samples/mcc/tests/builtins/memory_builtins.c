/* The __builtin_ forms of the memory routines: block operations ANVIL
 * expands inline, with or without -fno-builtin (run_builtin_tests.sh). */

void call_builtins(char *to, const char *from, char *third)
{
    __builtin_memcpy(to, from, 8);
    __builtin_memset(to, 0, 8);
    __builtin_memmove(third, to, 8);
    if (__builtin_memcmp(to, from, 8) == 0)
        third[0] = 1;
}
