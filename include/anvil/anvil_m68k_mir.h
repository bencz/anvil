/*
 * ANVIL - m68k family MachineIR lowering/emission helpers.
 *
 * Exposed for regression tests that check the lower/verify/allocate/emit
 * flow of the Motorola 68000 family and ColdFire back end.
 */

#ifndef ANVIL_M68K_MIR_H
#define ANVIL_M68K_MIR_H

#include "anvil.h"
#include "anvil_machine.h"

#ifdef __cplusplus
extern "C" {
#endif

anvil_mir_func_t *anvil_m68k_lower_func_to_mir(anvil_func_t *func);
bool anvil_m68k_verify_mir_legal(const anvil_mir_func_t *mir, char *error, size_t error_len);
bool anvil_m68k_regalloc_mir(anvil_mir_func_t *mir);
/* The function's assembly; `func` (may be NULL) gives its result type. */
bool anvil_m68k_emit_mir(const anvil_mir_func_t *mir, const anvil_func_t *func, char **output, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_M68K_MIR_H */
