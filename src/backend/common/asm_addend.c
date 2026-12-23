#include "asm_addend.h"

#include <inttypes.h>
#include <stdio.h>

const char *anvil_asm_addend(char buffer[ANVIL_ASM_ADDEND_SIZE], int64_t addend)
{
    buffer[0] = '\0';
    if (addend)
        snprintf(buffer, ANVIL_ASM_ADDEND_SIZE, "%+" PRId64, addend);
    return buffer;
}
