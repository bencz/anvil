/* mcc-flags: -std=c11 -arch=x86_64 -o /dev/null */
/* A floating constant out of its type's range on the target has a warning
 * (C11 6.4.4p2 and, for a static initializer, 6.6p4), as clang and GCC
 * give, naming the literal's type: 1e40f past binary32 (HFP short holds
 * it), a decimal constant past the host's double, a literal inside a
 * folded initializer as a bare one; under HFP
 * (float_range_hfp.c) 1e300 too, past HFP's 7.2e75, which code generation
 * takes to HFP's largest magnitude, and a folded double past it (1e75 * 100:
 * IEEE's infinity holds it, so clang and GCC are silent).  7e75 fits both
 * formats' floats and doubles.  A double converted to a float object past
 * its range is undefined (C11 6.3.1.5): no diagnostic, as with clang and GCC. */
float single = 1e40f;
double past = 1e400;
double negative_past = -1e400;
double parenthesized = (1e400);
double large = 1e300;
double negative = -1e300;
double twice = 2 * 1e300;
double kept = 7e75;
double folded = 1e75 * 100;
float narrowed = 1e39;
float fits = 1.5f;

double load(void)
{
    return 1e300;
}
