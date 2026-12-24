/* Compiled after second.c, which defines count (run_multi_file_linkage.sh
 * expects it rejected): this unit declares count with external linkage, then
 * static, as one unit alone may not (C11 6.2.2p7). */
int count;
static int count;
