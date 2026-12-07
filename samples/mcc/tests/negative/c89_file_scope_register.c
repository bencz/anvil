/* auto and register name automatic storage, which no file-scope object has (C11 6.9p2). */
register int value;
int main(void) { return value; }
