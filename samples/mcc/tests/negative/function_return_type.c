/* A function returns neither an array nor a function (C11 6.7.6.3p1),
 * through a grouped declarator, directly or through a typedef (min-errors: 4, max-errors: 4). */
typedef int triple[3];
int (rows(void))[3];
int (maker(void))(int);
int direct(void)(int);
triple named(void);
int main(void) { return 0; }
