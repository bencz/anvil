/* An implicit declaration declares int f() (C89 3.3.2.2): a later
 * definition with another result type conflicts with it (C89 3.1.2.6). */
int main()
{
    return (int)implicit_result(1);
}

double implicit_result(int value)
{
    return value * 2.5;
}
