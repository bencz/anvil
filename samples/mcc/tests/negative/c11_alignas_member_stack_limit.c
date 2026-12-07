/* A member's _Alignas raises its record's alignment: an automatic object of
 * that record beyond the stack's alignment (16 on x86-64) is refused. */
struct wide { char c; _Alignas(64) char d; };
int main(void) { struct wide w = {0, 0}; return w.d; }
