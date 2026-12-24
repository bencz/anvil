/* `static` and type qualifiers in array brackets belong to a function
 * parameter (C11 6.7.6.2p1), never to a member (min-errors: 2, max-errors: 2). */
void takes(int values[static 3], int other[const 2]);
struct record {
    int first[static 3];
    int second[const 2];
};
int main(void) { return 0; }
