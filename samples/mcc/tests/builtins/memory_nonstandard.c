/* Declarations of the routines' names without their standard shape are
 * ordinary functions: both calls stay, with or without -fno-builtin
 * (run_builtin_tests.sh). */

void *memcpy(void *to, const void *from);
int memcmp(const void *left, const void *right);

int call_nonstandard(char *to, const char *from)
{
    memcpy(to, from);
    return memcmp(to, from) + 1;
}
