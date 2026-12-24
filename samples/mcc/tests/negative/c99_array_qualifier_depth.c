/* `static` and type qualifiers in array brackets belong only to the
 * outermost array derivation of a parameter (C11 6.7.6.2p1), which may be
 * written in parentheses; an inner dimension and a pointer's target array
 * never take them (min-errors: 3, max-errors: 3). */
void takes(int values[static 3], int (grouped)[const 2], int *pointers[restrict 4]);
void inner(int rows[2][static 3]);
void target(int (*row)[static 2]);
void nested(int (rows[2])[const 3]);
int main(void) { return 0; }
