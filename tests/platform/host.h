#ifndef ANVIL_TEST_PLATFORM_HOST_H
#define ANVIL_TEST_PLATFORM_HOST_H

#include <anvil/anvil.h>

#include "host_target.h"

/* Assembly checks return 0 on success, 1 on failure, -1 when unavailable.
 * Runtime checks return the program exit status, or -1 when unavailable. */
typedef struct
{
    int (*cross_assemble)(const char *assembly, const char *target);
    /* A GNU assembler `tool` (on the path, or the host's `as` when `tool`
     * names the host's target) with its `flags`. */
    int (*gnu_assemble)(const char *assembly, const char *tool, const char *flags);
    int (*assemble_i386)(const char *assembly, const char *message);
    int (*run_i386)(const char *assembly, const char *driver, const char *message);
    /* x86-64 SysV code with a C driver, on an x86-64 host. */
    int (*run_x86_64)(const char *assembly, const char *driver, const char *message);
} anvil_test_host_ops_t;

extern const anvil_test_host_ops_t anvil_test_host;

#endif
