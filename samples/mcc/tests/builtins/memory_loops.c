/* Loops that fill and copy memory, at run-time sizes: loop idiom
 * recognition makes them a memset and a memcpy call (inline on the SystemZ
 * family), which -fno-builtin (and -ffreestanding) keeps loops.  The call
 * after each loop keeps the routine calls out of return position. */
static int target[256], source[256];

void note(void);

void clear(int n)
{
    for (int i = 0; i < n; i++)
        target[i] = 0;
    note();
}

void duplicate(int n)
{
    for (int i = 0; i < n; i++)
        target[i] = source[i];
    note();
}
