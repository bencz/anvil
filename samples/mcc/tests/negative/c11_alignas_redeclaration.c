/* Declarations of one object specify the same alignment (C11 6.7.5p7). */
_Alignas(16) int value;
_Alignas(32) int value;
int main(void) { return value; }
