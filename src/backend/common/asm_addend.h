/* The addend after a symbol in an address, spelled the same way by every
 * printer, GNU-syntax and HLASM alike. */
#ifndef ANVIL_BACKEND_ASM_ADDEND_H
#define ANVIL_BACKEND_ASM_ADDEND_H

#include <stdint.h>

/* Room for any anvil_asm_addend text. */
enum { ANVIL_ASM_ADDEND_SIZE = 24 };

/* What follows a symbol to address `addend` bytes from it ("+8", "-4"),
 * empty for none.  Returns `buffer`, of ANVIL_ASM_ADDEND_SIZE bytes. */
const char *anvil_asm_addend(char buffer[ANVIL_ASM_ADDEND_SIZE], int64_t addend);

#endif
