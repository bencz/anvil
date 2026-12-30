#include "platform/host.h"

#include <direct.h>
#include <limits.h>

/* The target without -arch (the conditions of tests/platform/host_target.h,
 * compared by tests/check_host_conditions.py):
 * Windows x64 on an x86-64 Windows host; none
 * (MCC_ARCH_COUNT: -arch is needed) on another Windows host. */
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#define HOST_TARGET MCC_ARCH_X86_64_WINDOWS
#else
#define HOST_TARGET MCC_ARCH_COUNT
#endif

static const char *last_path_separator(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');

    if (backslash && (!slash || backslash > slash))
        return backslash;

    return slash;
}

static bool current_directory(char *buffer, size_t size)
{
    return size <= INT_MAX && _getcwd(buffer, (int)size) != NULL;
}

const mcc_host_ops_t mcc_host = {
    .default_target = HOST_TARGET,
    .default_reloc_model = ANVIL_RELOC_DEFAULT,
    .last_path_separator = last_path_separator,
    .current_directory = current_directory,
};
