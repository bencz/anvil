/* A tentative definition with internal linkage must have a complete type
 * (C11 6.9.2p3). */
static int hidden[];
int main(void) { return 0; }
