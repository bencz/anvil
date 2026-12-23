/* A member array needs a complete element type too (C11 6.7.6.2p1); the
 * error ends the compile normally and the members after it are read. */
struct node;
struct holder {
    struct node items[2];
    int count;
};
int main(void) { return 0; }
