/* mcc-flags: -std=c11 -Werror -fsyntax-only */
/* A warning -Werror makes an error does not end #line, as an error in its
 * operands does: the next line is line 50 of w.c (the separator a C23
 * feature). */
#line 5'0 "w.c"
int x = @;
