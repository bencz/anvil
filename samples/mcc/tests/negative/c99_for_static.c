/* A for-loop declaration declares only automatic objects (C11 6.8.5p3). */
int main(void) { int s = 0; for (static int i = 0; i < 3; i++) s += i; return s; }
