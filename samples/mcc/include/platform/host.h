#ifndef MCC_PLATFORM_HOST_H
#define MCC_PLATFORM_HOST_H

#include "mcc.h"

typedef struct
{
    /* The target without -arch (the host's), MCC_ARCH_COUNT when there is none. */
    mcc_arch_t default_target;
    /* anvil_reloc_model_t of the host's C compiler, for the host's target
     * without -fPIC, -fPIE or -fno-pic (ANVIL_RELOC_DEFAULT: the target's). */
    int default_reloc_model;
    const char *(*last_path_separator)(const char *path);
    /* The working directory into `buffer` (NUL-terminated); false when it
     * does not fit `size` bytes or cannot be read. */
    bool (*current_directory)(char *buffer, size_t size);
} mcc_host_ops_t;

extern const mcc_host_ops_t mcc_host;

#endif
