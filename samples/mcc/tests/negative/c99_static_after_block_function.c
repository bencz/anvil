/* A block-scope declaration gives the function external linkage; a later
 * file-scope static declaration of it conflicts (C11 6.2.2p4 and p7). */
int caller(void)
{
    extern int helper(void);
    return helper();
}

static int helper(void)
{
    return 4;
}

int main(void)
{
    return caller();
}
