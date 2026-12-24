/* A function declared without a storage class has external linkage, so a
 * later static declaration of it in the unit conflicts (C11 6.2.2p5 and
 * p7); static before it is allowed (the later one takes internal linkage). */
static int fine(void);
int fine(void)
{
    return 0;
}

int helper(void);
static int helper(void)
{
    return fine();
}
