#ifndef MCC_TARGET_ASSERT_H
#define MCC_TARGET_ASSERT_H

/* Darwin's libc reports a failed assertion with its function (NULL when
 * unknown), file, line and expression. */
extern void __assert_rtn(const char *function, const char *file, int line, const char *expr);

#define __mcc_assert_fail(expr, file, line, function) __assert_rtn(function, file, line, expr)

#endif
