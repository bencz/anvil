#include "platform/host.h"

#include <unistd.h>

static const char *last_path_separator(const char *path)
{
    return strrchr(path, '/');
}

static bool current_directory(char *buffer, size_t size)
{
    return getcwd(buffer, size) != NULL;
}

const mcc_host_ops_t mcc_host = {
    .default_target = MCC_ARCH_X86_64,
    .last_path_separator = last_path_separator,
    .current_directory = current_directory,
};
