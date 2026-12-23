#ifndef MCC_PLATFORM_HOST_H
#define MCC_PLATFORM_HOST_H

#include "mcc.h"

typedef struct
{
    mcc_arch_t default_target;
    const char *(*last_path_separator)(const char *path);
    /* The working directory into `buffer` (NUL-terminated); false when it
     * does not fit `size` bytes or cannot be read. */
    bool (*current_directory)(char *buffer, size_t size);
} mcc_host_ops_t;

extern const mcc_host_ops_t mcc_host;

#endif
