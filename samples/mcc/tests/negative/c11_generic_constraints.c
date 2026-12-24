/* A generic selection's constraints (C11 6.5.1.1p2): no association
 * matches and there is no default one; two associations of compatible
 * types (int and signed, a typedef of int); every association is
 * analysed, so an undeclared name in one not selected is an error
 * (min-errors: 4, max-errors: 5). */
typedef int number;

int x;

int unmatched(void)
{
    return _Generic(x, long: 1, char: 2);
}

int duplicated(void)
{
    return _Generic(x, int: 1, signed: 2, default: 3) + _Generic(x, number: 1, int: 2);
}

int unselected(void)
{
    return _Generic(x, int: 1, long: undeclared_name);
}
