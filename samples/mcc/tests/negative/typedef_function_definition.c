/* A function definition takes its type from its declarator, never from a
 * typedef name of a function type (C11 6.9.1p2); declaring one is valid (min-errors: 2, max-errors: 2). */
typedef int unary(int);
unary declared;
unary defined { return 0; }
unary (grouped) { return 1; }
