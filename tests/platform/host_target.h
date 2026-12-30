#ifndef ANVIL_TEST_PLATFORM_HOST_TARGET_H
#define ANVIL_TEST_PLATFORM_HOST_TARGET_H

/* The host's target, from the predefined macros of the compiler that builds
 * the tests, under the conditions of MCC's and cobcy's default targets
 * (samples/mcc/src/platform/posix/host.c and windows/host.c,
 * samples/cobcy/src/main.c, compared for every listed host by
 * tests/check_host_conditions.py): the ELF targets are Linux's ABIs, so x32,
 * AArch64 ILP32 (ILP32 on a 64-bit processor), big-endian AArch64,
 * little-endian 32-bit PowerPC and big-endian ELFv2 PowerPC 64 are none of
 * them; the Apple ARM64 target is macOS's (clang predefines
 * __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ there), not iOS's or
 * watchOS's ILP32 one.  tests/host_arch.sh preprocesses this file, so the
 * scripts see the same host.  ANVIL_TEST_HOST_NAME: the -arch name of MCC, cobcy and
 * bench/ir/run.sh ("" for none); ANVIL_TEST_HOST_RUNTIME: the runtime
 * generators' name (tests/target_name.h, "" for none); ANVIL_TEST_HOST_ARCH:
 * the anvil_arch_t constant (for arm64_macos and x86_64_windows with the
 * Darwin and Win64 ABIs); one ANVIL_TEST_HOST_<target> macro for #if on
 * the Linux targets.
 * The file includes nothing, for the preprocessor run of the scripts. */
#if defined(__APPLE__) && defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && defined(__aarch64__) && !defined(__ILP32__)
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_ARM64
#define ANVIL_TEST_HOST_NAME "arm64_macos"
#define ANVIL_TEST_HOST_RUNTIME ""
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_X86_64
#define ANVIL_TEST_HOST_NAME "x86_64_windows"
#define ANVIL_TEST_HOST_RUNTIME "win64"
#elif defined(__linux__) && defined(__x86_64__) && !defined(__ILP32__)
#define ANVIL_TEST_HOST_X86_64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_X86_64
#define ANVIL_TEST_HOST_NAME "x86_64"
#define ANVIL_TEST_HOST_RUNTIME "x86_64"
#elif defined(__linux__) && defined(__i386__)
#define ANVIL_TEST_HOST_X86 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_X86
#define ANVIL_TEST_HOST_NAME "x86"
#define ANVIL_TEST_HOST_RUNTIME "i386"
#elif defined(__linux__) && defined(__aarch64__) && !defined(__ILP32__) && !defined(__AARCH64EB__)
#define ANVIL_TEST_HOST_ARM64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_ARM64
#define ANVIL_TEST_HOST_NAME "arm64"
#define ANVIL_TEST_HOST_RUNTIME "aarch64"
#elif defined(__linux__) && defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ANVIL_TEST_HOST_PPC64LE 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC64LE
#define ANVIL_TEST_HOST_NAME "ppc64le"
#define ANVIL_TEST_HOST_RUNTIME "ppc64le"
#elif defined(__linux__) && defined(__powerpc64__) && (!defined(_CALL_ELF) || _CALL_ELF == 1)
#define ANVIL_TEST_HOST_PPC64 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC64
#define ANVIL_TEST_HOST_NAME "ppc64"
#define ANVIL_TEST_HOST_RUNTIME "ppc64"
#elif defined(__linux__) && defined(__powerpc__) && !defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define ANVIL_TEST_HOST_PPC32 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_PPC32
#define ANVIL_TEST_HOST_NAME "ppc32"
#define ANVIL_TEST_HOST_RUNTIME "ppc32"
#elif defined(__linux__) && defined(__s390x__)
#define ANVIL_TEST_HOST_S390X 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_ZARCH
#define ANVIL_TEST_HOST_NAME "s390x"
#define ANVIL_TEST_HOST_RUNTIME "s390x"
#elif defined(__linux__) && defined(__m68k__)
#define ANVIL_TEST_HOST_M68K 1
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_M68K
#define ANVIL_TEST_HOST_NAME "m68k"
#define ANVIL_TEST_HOST_RUNTIME "m68k"
#else
#define ANVIL_TEST_HOST_ARCH ANVIL_ARCH_NONE
#define ANVIL_TEST_HOST_NAME ""
#define ANVIL_TEST_HOST_RUNTIME ""
#endif

#endif
