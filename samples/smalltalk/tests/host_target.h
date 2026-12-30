/* The target of the machine that runs the Smalltalk regressions. The tests
 * that link generated code with the host's C compiler and run it build that
 * code for this target; a host with no Smalltalk target builds it for
 * x86-64, checks it and reports the run as skipped. */
#ifndef ST_TEST_HOST_TARGET_H
#define ST_TEST_HOST_TARGET_H

#include <anvil/anvil.h>

#include "../../../tests/platform/host.h"

#include <stdbool.h>
#include <stdio.h>

#if defined(__linux__) && defined(__x86_64__)
#define ST_TEST_HOST_ARCH ANVIL_ARCH_X86_64
#define ST_TEST_HOST_NAME "x86_64"
#elif defined(__linux__) && defined(__aarch64__)
#define ST_TEST_HOST_ARCH ANVIL_ARCH_ARM64
#define ST_TEST_HOST_NAME "aarch64"
#elif defined(__linux__) && defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ST_TEST_HOST_ARCH ANVIL_ARCH_PPC64LE
#define ST_TEST_HOST_NAME "ppc64le"
#elif defined(__linux__) && defined(__powerpc64__)
#define ST_TEST_HOST_ARCH ANVIL_ARCH_PPC64
#define ST_TEST_HOST_NAME "ppc64"
#endif

#ifdef ST_TEST_HOST_ARCH
#define ST_TEST_HOST_RUNS 1
#else
#define ST_TEST_HOST_RUNS 0
#define ST_TEST_HOST_ARCH ANVIL_ARCH_NONE
#define ST_TEST_HOST_NAME "none"
#endif

/* The target the execution tests compile for: the host's, or x86-64 where
 * the host has none (that code is then built and checked, not run). */
static inline anvil_arch_t st_test_exec_arch(void)
{
    return ST_TEST_HOST_RUNS ? ST_TEST_HOST_ARCH : ANVIL_ARCH_X86_64;
}

static inline void st_test_skip_run(const char *what)
{
    printf("[skip] %s: not run (no Smalltalk target for this host)\n", what);
}

/* Whether the product toolchain links code this host runs: it links x86_64
 * SysV profiles alone (the manifest check of src/product/aot_toolchain.c).
 * Prints the skip line for `what` when it does not. */
static inline bool st_test_product_links_host(const char *what)
{
    if (ST_TEST_HOST_ARCH == ANVIL_ARCH_X86_64)
        return true;
    printf("[skip] %s: not run (the product toolchain links x86_64 profiles only; host: %s)\n", what, ST_TEST_HOST_NAME);
    return false;
}

/* Assembles `assembly` for the target `triple` through the tests' shared
 * assembler (tests/platform/host.h, Clang's integrated assembler). True when
 * it assembles, and when no assembler exists (the helper prints the skip). */
static inline bool st_test_cross_assemble(const char *assembly, const char *triple)
{
    return anvil_test_host.cross_assemble(assembly, triple) <= 0;
}

#endif
