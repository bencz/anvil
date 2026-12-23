/* An array's element type must be complete, even in a declaration
 * that need not be (C11 6.7.6.2p1). */
struct node;
extern struct node nodes[];
int main(void) { return 0; }
