/* An array whose element is a VLA is a VLA too (C11 6.7.6.2p4): sizeof of
 * such an object, of such a type name or of the object a pointer to one
 * designates is rejected like sizeof of a VLA, never a size of 0; so is a
 * compound literal of such a type (min-errors: 4, max-errors: 8). */
int object(int n)
{
    int plain[2][n];
    return sizeof plain;
}
int type_name(int n)
{
    return sizeof(int[2][n]);
}
int through_pointer(int n, int (*p)[2][n])
{
    return sizeof *p;
}
int literal(int n)
{
    return ((int[2][n]){{0}})[0][0];
}
