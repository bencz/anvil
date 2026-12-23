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
    /* Bit-fields laid out as Microsoft's C does: a run shares a storage
     * unit only while its declared types have one size, and a bit-field
     * never shares a unit with a member before it. */
    bool ms_bitfields;
    /* An unnamed bit-field's declared type raises the record's alignment
     * as a named one does (AAPCS64; elsewhere it is only padding). */
    bool unnamed_bitfields_align;
    /* A volatile bit-field is read and written through the naturally
     * aligned unit of its declared type holding it, where no other member
     * shares that unit (AAPCS64 8.1.8.5). */
    bool volatile_bitfield_containers;
    /* The C library's memmove is slower than ANVIL's expansion (the i386
     * glibc measured, 2.44 i686 with no variants chosen at run time: `rep
     * movsl` in both directions), so block moves are not sent to it
     * (docs/CODEGEN.md gives the measurements). */
    bool slow_library_move;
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
