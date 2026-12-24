/* A function declarator after an object's takes no initializer, and a
 * function specifier applies to no object declared beside a function
 * (C11 6.7.9p3, 6.7.4p2) (min-errors: 2, max-errors: 2). */
int x, f(int) = 3;
inline int g(void), y;
