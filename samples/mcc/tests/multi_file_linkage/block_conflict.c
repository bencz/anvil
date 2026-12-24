/* Compiled after second.c, which defines count (run_multi_file_linkage.sh
 * expects it rejected): the block-scope extern names second.c's count, with
 * external linkage, so this unit may not declare count static after it
 * (C11 6.2.2p4 and p7). */
int read_count(void)
{
    extern int count;
    return count;
}

static int count = 1;
