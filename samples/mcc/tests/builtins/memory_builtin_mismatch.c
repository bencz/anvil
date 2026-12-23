/* A memory builtin declared with another prototype than its routine's is
 * an error (run_builtin_tests.sh expects the compilation to fail). */

void *__builtin_memset(void *to, long value);

void clear(char *to)
{
    __builtin_memset(to, 0);
}
