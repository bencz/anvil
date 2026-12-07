/* C11 requires the message of _Static_assert; C23 makes it optional. */
_Static_assert(sizeof(int) >= 2);
int main(void) { return 0; }
