/* A variable-length array's element type must be complete too (C11
 * 6.7.6.2p1). */
struct node;
int count(int n)
{
    struct node nodes[n];
    return (int)sizeof nodes;
}
int main(void) { return count(3); }
