/* mcc-flags: -std=c11 -arch=s370-mvs -o /dev/null */
#include "float_range.c"
#include <float.h>
/* The HFP format's headers (includes/targets/hfp), not IEEE's. */
_Static_assert(FLT_RADIX == 16 && FLT_MANT_DIG == 6 && DBL_MANT_DIG == 14 && DBL_MAX_EXP == 63, "HFP's float.h");
