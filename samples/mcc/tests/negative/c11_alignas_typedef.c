/* No alignment specifier on a typedef (C11 6.7.5p2). */
typedef _Alignas(16) int aligned_int;
int main(void) { return 0; }
