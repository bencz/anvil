/* An array element has a complete type (C11 6.7.6.2p1): an array of
 * unknown size is no element, written directly or through a grouped
 * declarator, while the unknown size itself may be the outermost
 * (min-errors: 2, max-errors: 2). */
extern int table[][3];
void takes(int rows[][3]);
struct record {
    int count;
    int (members[2])[];
};
void grouped(int (rows[2])[]);
int main(void) { return 0; }
