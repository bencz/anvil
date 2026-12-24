/* A block-scope extern declaration gives the object external linkage; a
 * later file-scope static declaration of it conflicts (C11 6.2.2p4 and p7). */
int reader(void)
{
    extern int total;
    return total;
}

static int total = 3;

int main(void)
{
    return reader();
}
