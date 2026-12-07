#ifndef MCC_TARGET_ASSERT_H
#define MCC_TARGET_ASSERT_H

/* The UCRT reports a failed assertion with its expression, file and line. */
extern void _assert(const char *expr, const char *file, unsigned int line);

#define __mcc_assert_fail(expr, file, line, function) _assert(expr, file, line)

#endif
