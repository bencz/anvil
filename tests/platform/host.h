#ifndef ANVIL_TEST_PLATFORM_HOST_H
#define ANVIL_TEST_PLATFORM_HOST_H

#include <anvil/anvil.h>

/* The host's target, from the predefined macros of the compiler that builds
 * the test (a Linux system; another has none): ANVIL_TEST_HOST_ARCH, its
 * name as tests/host_arch.sh gives it (ANVIL_TEST_HOST_NAME), and one
 * ANVIL_TEST_HOST_<target> macro for #if. */
#if defined(__linux__) && defined(__x86_64__)
#define ANVIL_TEST_HOST_X86_64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_X86_64
#define ANVIL_TEST_HOST_NAME "x86_64"
#elif defined(__linux__) && defined(__i386__)
#define ANVIL_TEST_HOST_X86 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_X86
#define ANVIL_TEST_HOST_NAME "x86"
#elif defined(__linux__) && defined(__aarch64__)
#define ANVIL_TEST_HOST_ARM64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_ARM64
#define ANVIL_TEST_HOST_NAME "arm64"
#elif defined(__linux__) && defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ANVIL_TEST_HOST_PPC64LE 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC64LE
#define ANVIL_TEST_HOST_NAME "ppc64le"
#elif defined(__linux__) && defined(__powerpc64__)
#define ANVIL_TEST_HOST_PPC64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC64
#define ANVIL_TEST_HOST_NAME "ppc64"
#elif defined(__linux__) && defined(__powerpc__)
#define ANVIL_TEST_HOST_PPC32 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC32
#define ANVIL_TEST_HOST_NAME "ppc32"
#elif defined(__linux__) && defined(__s390x__)
#define ANVIL_TEST_HOST_S390X 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_ZARCH
#define ANVIL_TEST_HOST_NAME "s390x"
#elif defined(__linux__) && defined(__m68k__)
#define ANVIL_TEST_HOST_M68K 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_M68K
#define ANVIL_TEST_HOST_NAME "m68k"
#else
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_NONE
#define ANVIL_TEST_HOST_NAME "none"
#endif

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
