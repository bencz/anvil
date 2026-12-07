/* An alignment is a power of two (C11 6.7.5p3). */
_Alignas(3) int value;
int main(void) { return value; }
