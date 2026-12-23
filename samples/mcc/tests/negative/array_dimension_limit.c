/* An array declarator of more dimensions than MCC handles is an error, not
 * a crash. */
int deep[1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1][1];
int main(void) { return 0; }
