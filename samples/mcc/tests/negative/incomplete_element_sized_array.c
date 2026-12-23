/* An array's element type must be complete, the outer bound given or
 * not (C11 6.7.6.2p1). */
struct node;
extern struct node nodes[3];
int main(void) { return 0; }
