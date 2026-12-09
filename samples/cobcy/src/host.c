/* The operating-system services the compiler's copy of coblib's data
 * routines needs: coblib's MOVE builds the initial image of every record at
 * compile time, so the bytes are those the run time would store. */
#include "cobcy.h"
#include "../coblib/cob_internal.h"

#include <stdlib.h>

void *cob_os_alloc(size_t size)
{
    return xcalloc(1, size);
}

void cob_os_free(void *memory)
{
    free(memory);
}

_Noreturn void cob_runtime_error(const char *message)
{
    fatal_error("while encoding an initial value: %s", message);
}

_Noreturn void cob_runtime_error_name(const char *before, const char *name, const char *after)
{
    fatal_error("while encoding an initial value: %s%s%s", before, name ? name : "", after ? after : "");
}
