/* At -O2 the inliner removes the call to helper; -fdisable-pass=inline keeps it. */
static int helper(int x)
{
    return x * 3 + 1;
}

int entry(int x)
{
    return helper(x) + 2;
}
