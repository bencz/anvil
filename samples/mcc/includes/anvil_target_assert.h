#ifndef MCC_TARGET_ASSERT_H
#define MCC_TARGET_ASSERT_H

/* glibc reports a failed assertion with its expression, file, line and
 * function (NULL when unknown), then aborts. */
extern void __assert_fail(const char *expr, const char *file, unsigned int line, const char *function);

#define __mcc_assert_fail(expr, file, line, function) __assert_fail(expr, file, line, function)

#endif
