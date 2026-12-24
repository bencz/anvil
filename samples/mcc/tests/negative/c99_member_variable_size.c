/* A member array has a size known when the record is laid out: a
 * non-constant bound or [*] makes no member (C11 6.7.2.1p9, 6.7.6.2p2; min-errors: 2, max-errors: 2). */
int n = 3;
struct buffer {
    int count;
    int data[n];
    int (*rows)[*];
};
int main(void) { return 0; }
