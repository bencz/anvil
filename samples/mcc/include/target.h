#ifndef MCC_TARGET_H
#define MCC_TARGET_H

#include "mcc.h"

/* C data-model policy belongs to the generated target, never the host CRT. */
typedef struct
{
    const char *name;
    const char *value;
} mcc_target_macro_t;

/* A macro GCC predefines for some CPUs of the target: defined (as 1) when
 * the -mcpu model is `cpu` (ANVIL_CPU_GENERIC: any model) and it has every
 * feature of `needs` and none of `excludes`.  The C library's headers read
 * them (glibc's FPU state on m68k: fenv.h, fpu_control.h, sys/ucontext.h).
 * GCC's per-chip ColdFire names (__mcf5200__, __mcf_cpu_5475...) are left
 * out: no header of the C library reads them. */
typedef struct
{
    const char *name;
    anvil_cpu_model_t cpu;
    anvil_cpu_features_t needs;
    anvil_cpu_features_t excludes;
} mcc_cpu_macro_t;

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
    /* A bit-field's declared type neither keeps it within one of its
     * alignment units nor aligns the record: it starts where the member
     * before ended (GCC's m68k, which does not define
     * PCC_BITFIELD_TYPE_MATTERS).  A zero-width one then moves to a
     * boundary of empty_bitfield_align bytes whatever its type and aligns
     * the record to it (GCC's EMPTY_FIELD_BOUNDARY), and one as wide as an
     * integer type (8, 16, 32 or 64 bits) at a multiple of that type's
     * alignment, named or not, is laid out as such an integer, aligning the
     * record. */
    bool bitfield_type_ignored;
    size_t empty_bitfield_align;
    /* A volatile bit-field is read and written through the naturally
     * aligned unit of its declared type holding it, where no other member
     * shares that unit (AAPCS64 8.1.8.5). */
    bool volatile_bitfield_containers;
    /* The C library's memmove is slower than ANVIL's expansion (the i386
     * glibc measured, 2.44 i686 with no variants chosen at run time: `rep
     * movsl` in both directions), so block moves are not sent to it
     * (docs/CODEGEN.md gives the measurements). */
    bool slow_library_move;
    /* The execution character set (MCC_CHARSET_TARGET: UTF-8). */
    mcc_charset_t exec_charset;
    const char *size_type;
    const char *ptrdiff_type;
    const char *wchar_type;
    const char *include_subdirectory;
    /* The linkage of the C library those headers declare: they apply only
     * under it (ANVIL_ABI_DEFAULT: under every linkage). */
    anvil_abi_t include_abi;
    const mcc_target_macro_t *macros;
    size_t macro_count;
    const mcc_cpu_macro_t *cpu_macros;
    size_t cpu_macro_count;
} mcc_target_model_t;

const mcc_target_model_t *mcc_target_model(mcc_arch_t arch);
/* An ANVIL context for the selected target and its model's ABI, the one
 * source of its layout and limits (NULL, diagnosed, when it cannot be
 * made).  The caller destroys it. */
anvil_ctx_t *mcc_target_context(mcc_context_t *ctx);
/* The ABI the options select: the target name's linkage, or the
 * architecture's model. */
anvil_abi_t mcc_target_abi(const mcc_context_t *ctx);
/* The target's header subdirectory under the selected linkage, or NULL. */
const char *mcc_target_include_subdirectory(const mcc_context_t *ctx);
/* The header subdirectory of the target's floating-point format
 * (anvil_ctx_get_fp_format): <float.h>'s and <math.h>'s values; NULL for
 * IEEE 754, the default headers' format. */
const char *mcc_target_float_include_subdirectory(mcc_context_t *ctx);
/* The execution character set: -fexec-charset's, or the target's. */
mcc_charset_t mcc_exec_charset(const mcc_context_t *ctx);

#endif
