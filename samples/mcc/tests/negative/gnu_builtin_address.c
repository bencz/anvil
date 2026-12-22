/* A bit builtin is computed inline: it has no address, so its name may
 * stand only as a call's callee. */
int main(void)
{
    int (*count)(unsigned) = __builtin_popcount;
    return count(1u);
}
