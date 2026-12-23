/* An array whose size overflows the address space is an error, not a
 * crash. */
char huge[0x7fffffffffffffff][0x7fffffffffffffff];
int main(void) { return 0; }
