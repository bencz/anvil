/* mcc-flags: -std=c89 -Werror -fsyntax-only */
/* A warning -Werror makes an error does not stand for the parse error that
 * follows it: the missing } is still reported. */
int a[2] = { [0] = 1 ;
int b;
