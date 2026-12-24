/* Compiled after second.c, which defines the object count
 * (run_multi_file_linkage.sh expects it rejected): a block-scope function
 * declaration of count names it through its external linkage, so it may not
 * declare a function (C11 6.2.2p4, 6.2.7p2). */
int call_count(void)
{
    int count(void);
    return count();
}
