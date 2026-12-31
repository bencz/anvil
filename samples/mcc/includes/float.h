/*
 * MCC Standard Library - float.h
 * Floating-point characteristics: the target format's limits come from
 * <anvil_target_float.h>.
 */

#ifndef _FLOAT_H
#define _FLOAT_H

#include <anvil_target_float.h>

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
/* Every operation is evaluated in its type. */
#define FLT_EVAL_METHOD 0
#endif

#endif /* _FLOAT_H */
