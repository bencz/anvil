/* One type specifier names the type: two record names conflict. */
struct a { int x; };
struct b { int y; };
struct a struct b value;
int main(void) { return 0; }
