/* _Alignas never weakens an object's alignment (C11 6.7.5p4). */
_Alignas(1) int value;
int main(void) { return value; }
