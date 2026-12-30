#include "platform/host.h"

#include <unistd.h>

/* The target without -arch: the host MCC was built for, as its compiler
 * predefines it, or none (MCC_ARCH_COUNT: -arch is needed) on a host MCC
 * has no target for. */
#if defined(__APPLE__) && defined(__aarch64__)
#define HOST_TARGET MCC_ARCH_ARM64_MACOS
#elif defined(__APPLE__)
#define HOST_TARGET MCC_ARCH_COUNT
#elif defined(__x86_64__)
#define HOST_TARGET MCC_ARCH_X86_64
#elif defined(__i386__)
#define HOST_TARGET MCC_ARCH_X86
#elif defined(__aarch64__)
#define HOST_TARGET MCC_ARCH_ARM64
#elif defined(__powerpc64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define HOST_TARGET MCC_ARCH_PPC64LE
#elif defined(__powerpc64__)
#define HOST_TARGET MCC_ARCH_PPC64
#elif defined(__powerpc__)
#define HOST_TARGET MCC_ARCH_PPC32
#elif defined(__s390x__)
#define HOST_TARGET MCC_ARCH_S390X
#elif defined(__m68k__)
#define HOST_TARGET MCC_ARCH_M68K
#else
#define HOST_TARGET MCC_ARCH_COUNT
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
    .last_path_separator = last_path_separator,
    .current_directory = current_directory,
};
