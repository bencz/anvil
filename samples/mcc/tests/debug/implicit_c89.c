/* A call before any declaration declares the function implicitly, without a
 * prototype; its definition is still described as written (prototyped). */
int caller(void) { return defined_after(); }

int defined_after(void) { return 1; }
