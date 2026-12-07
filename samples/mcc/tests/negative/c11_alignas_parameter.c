/* No alignment specifier on a parameter (C11 6.7.5p2). */
int f(_Alignas(16) int x) { return x; }
int main(void) { return f(1); }
