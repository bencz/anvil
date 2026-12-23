/* A pointer to an array of an incomplete element type: the array's element
 * must be complete (C11 6.7.6.2p1); the error ends the compile normally. */
struct node;
extern struct node (*rows)[4];
int main(void) { return 0; }
