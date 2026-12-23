/* A member array declarator of more dimensions than MCC handles is one
 * error, and the members after it are read. */
struct deep {
    int cells[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1];
    int count;
};
int main(void) { return 0; }
