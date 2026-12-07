/*
 * MCC Standard Library - assert.h
 * Diagnostics.  Each inclusion defines assert anew from NDEBUG (C11 7.2p1);
 * the C library's report routine comes from <anvil_target_assert.h>.
 */

#ifndef _ASSERT_H
#define _ASSERT_H

#include <anvil_target_assert.h>

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define __MCC_ASSERT_FUNCTION __func__
#else
#define __MCC_ASSERT_FUNCTION 0
#endif

/* C23 makes static_assert a keyword. */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && __STDC_VERSION__ < 202311L
#define static_assert _Static_assert
#endif

#endif /* _ASSERT_H */

#undef assert
#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) ((expr) ? (void)0 : __mcc_assert_fail(#expr, __FILE__, __LINE__, __MCC_ASSERT_FUNCTION))
#endif
