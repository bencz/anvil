#ifndef MCC_TARGET_H
#define MCC_TARGET_H

#include "mcc.h"

/* C data-model policy belongs to the generated target, never the host CRT. */
typedef struct
{
    const char *name;
    const char *value;
} mcc_target_macro_t;

typedef struct
{
    anvil_abi_t abi;
    bool long_matches_pointer;
    bool native_aggregate_plans;
    /* Plain char is unsigned (the psABI's choice; EBCDIC needs it, its
     * letters and digits lying above 0x7f). */
    bool char_is_unsigned;
    const char *size_type;
    const char *ptrdiff_type;
    const char *wchar_type;
    const char *include_subdirectory;
    const mcc_target_macro_t *macros;
    size_t macro_count;
} mcc_target_model_t;

const mcc_target_model_t *mcc_target_model(mcc_arch_t arch);
/* An ANVIL context for the selected target and its model's ABI, the one
 * source of its layout and limits (NULL, diagnosed, when it cannot be
 * made).  The caller destroys it. */
anvil_ctx_t *mcc_target_context(mcc_context_t *ctx);

#endif
