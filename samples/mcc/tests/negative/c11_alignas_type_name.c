/* A type name takes no alignment specifier (C11 6.7.7). */
int main(void) { return (int)sizeof(_Alignas(16) int); }
