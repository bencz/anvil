/* An error inside an initializer or an enumerator list is recovered at the
 * list's own '}', never at an enclosing block's: the statements after it
 * and the declarations after it parse without further errors, and a
 * typedef of a function type with a body is reported once
 * (min-errors: 5, max-errors: 5). */
void f(void)
{
    int x, y;
    int a[2] = { 1, ) };
    x = 1;
    y = 2;
    if (x) { y = 3; }
    return;
}
enum e { A, ) , B };
int b = { 1, ) };
int c[2][2] = { { 1, ] }, { 2 } };
typedef int F(void) { return 0; }
int after(void) { return 0; }
