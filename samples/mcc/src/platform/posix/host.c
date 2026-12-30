#include "platform/host.h"

#include <unistd.h>

/* The target without -arch: the host MCC was built for, as its compiler
 * predefines it, or none (MCC_ARCH_COUNT: -arch is needed) on a host MCC
 * has no target for.  The ELF targets are Linux's ABIs: x32, AArch64 ILP32
 * (ILP32 on a 64-bit processor), big-endian AArch64, little-endian 32-bit
 * PowerPC and big-endian ELFv2 PowerPC 64 are none of them, and the Apple
 * one is macOS's (not iOS's or watchOS's ILP32 one).  The same
 * conditions as tests/platform/host_target.h
 * (tests/check_host_conditions.py compares them). */
#if defined(__APPLE__) && defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__) && defined(__aarch64__) && !defined(__ILP32__)
#define HOST_TARGET MCC_ARCH_ARM64_MACOS
#elif defined(__linux__) && defined(__x86_64__) && !defined(__ILP32__)
#define HOST_TARGET MCC_ARCH_X86_64
#elif defined(__linux__) && defined(__i386__)
#define HOST_TARGET MCC_ARCH_X86
#elif defined(__linux__) && defined(__aarch64__) && !defined(__ILP32__) && !defined(__AARCH64EB__)
#define HOST_TARGET MCC_ARCH_ARM64
#elif defined(__linux__) && defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define HOST_TARGET MCC_ARCH_PPC64LE
#elif defined(__linux__) && defined(__powerpc64__) && (!defined(_CALL_ELF) || _CALL_ELF == 1)
#define HOST_TARGET MCC_ARCH_PPC64
#elif defined(__linux__) && defined(__powerpc__) && !defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define HOST_TARGET MCC_ARCH_PPC32
#elif defined(__linux__) && defined(__s390x__)
#define HOST_TARGET MCC_ARCH_S390X
#elif defined(__linux__) && defined(__m68k__)
#define HOST_TARGET MCC_ARCH_M68K
#else
#define HOST_TARGET MCC_ARCH_COUNT
#endif

/* The relocation model of the host's C compiler, which links MCC's output
 * there: position independent when MCC itself was built as a PIE. */
#if defined(__PIE__) || defined(__pie__)
#define HOST_RELOC_MODEL ANVIL_RELOC_PIE
#else
#define HOST_RELOC_MODEL ANVIL_RELOC_DEFAULT
#endif

static const char *last_path_separator(const char *path)
{
    return strrchr(path, '/');
}

static bool current_directory(char *buffer, size_t size)
{
    return getcwd(buffer, size) != NULL;
}

const mcc_host_ops_t mcc_host = {
    .default_target = HOST_TARGET,
    .default_reloc_model = HOST_RELOC_MODEL,
    .last_path_separator = last_path_separator,
    .current_directory = current_directory,
};
