/* _Noreturn is a function specifier (C11 6.7.4p2): an object cannot take it. */
_Noreturn int counter;

int main(void)
{
    return counter;
}
