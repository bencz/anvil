/* A call before any declaration declares the function implicitly, without a
 * prototype; its definition is still described as written (prototyped). */
int caller(void) { return defined_after(2); }

int defined_after(int value) { return value; }
