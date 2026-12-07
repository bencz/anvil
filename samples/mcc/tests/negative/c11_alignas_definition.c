/* _Alignas on a declaration must be on the object's definition too (C11 6.7.5p7). */
extern _Alignas(32) int value;
int value = 2;
int main(void) { return value; }
