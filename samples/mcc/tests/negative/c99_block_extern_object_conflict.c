/* A block-scope extern names the static object, so its type must be
 * compatible with the object's (C11 6.2.2p4, 6.2.7p2). */
static int value;

int read_value(void)
{
    extern long value;
    return (int)value;
}
