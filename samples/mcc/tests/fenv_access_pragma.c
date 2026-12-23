/* Unused products, kept only where #pragma STDC FENV_ACCESS ON reaches:
 * at file scope until DEFAULT, and opening a block of a function, which
 * then reads the FP environment throughout.  Two of the three products
 * stay. */
#pragma STDC FENV_ACCESS ON
double file_scope(double y)
{
    double unused = y * 3.0;
    (void)unused;
    return y;
}
#pragma STDC FENV_ACCESS DEFAULT

double after_default(double y)
{
    double unused = y * 5.0;
    (void)unused;
    return y;
}

double in_block(double y)
{
    {
#pragma STDC FENV_ACCESS ON
        double unused = y * 7.0;
        (void)unused;
    }
    return y;
}
