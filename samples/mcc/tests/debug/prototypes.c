/* Whether -g describes each function as prototyped (run_debug_info_tests.sh):
 * before C23 `()` declares none; a definition is described as written, even
 * after a compatible declaration without a prototype. */
int unprototyped() { return 1; }

int declared_first();

int declared_first(int x) { return x; }

int prototyped(void) { return unprototyped(); }
