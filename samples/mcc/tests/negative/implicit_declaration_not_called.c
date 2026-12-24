/* C89 declares a function implicitly only for a call of an undeclared
 * identifier (C89 3.3.2.2): an undeclared name used as a value is an error. */
int apply(int (*handler)());

int main(void)
{
    return apply(undeclared_handler);
}
