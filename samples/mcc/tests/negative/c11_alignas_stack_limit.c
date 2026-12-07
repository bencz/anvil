/* An automatic object aligned beyond what the target's stack gives (16 on
 * x86-64): refused rather than misplaced. */
int main(void) { _Alignas(32) char x = 0; return x; }
