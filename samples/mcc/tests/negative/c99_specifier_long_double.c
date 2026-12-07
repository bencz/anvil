/* 'double long' is long double (C11 6.7.2p2), which MCC does not lower:
 * refused, never taken as long. */
double long value;
int main(void) { return 0; }
