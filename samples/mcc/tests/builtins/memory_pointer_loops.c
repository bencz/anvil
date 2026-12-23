/* Copies through pointers stepped in lockstep, of elements wider than a
 * byte, with and without restrict and const: each compiles on every target,
 * whether loop idiom recognition takes it or -fno-builtin keeps it a loop
 * (the late lockstep rewrite once addressed an int through a byte index,
 * which the verifier rejects). */
void copy_ints(int *d, int *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

void copy_restricted(int *restrict d, const int *restrict s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

void copy_const(short *d, const short *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}

void copy_wide(long long *d, const long long *s, long n)
{
    while (n-- > 0)
        *d++ = *s++;
}
