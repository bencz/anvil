/* A file-scope definition after a block-scope extern of the same object
 * must agree with it (C11 6.2.7p2). */
int reader(void)
{
    extern int total;
    return total;
}

long total;
