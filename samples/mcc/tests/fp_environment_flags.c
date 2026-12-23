/* An unused product: dropped where the FP environment is not read (MCC's
 * default, -fno-rounding-math, -ffp-model=precise), kept where it is
 * (-frounding-math, -ffp-model=strict: the flags it raises are observable). */
double keep(double y)
{
    double unused = y * 3.0;
    (void)unused;
    return y;
}
