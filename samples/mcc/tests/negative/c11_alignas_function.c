/* No alignment specifier on a function (C11 6.7.5p2). */
_Alignas(16) int f(void);
int main(void) { return 0; }
