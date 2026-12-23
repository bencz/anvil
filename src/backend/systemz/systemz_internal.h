/* Internal contracts shared by the SystemZ backend components. */

#ifndef ANVIL_SYSTEMZ_INTERNAL_H
#define ANVIL_SYSTEMZ_INTERNAL_H

#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "../common/aggregate_mir.h"
#include "../common/decimal_mir.h"
#include "../common/mir_cond.h"
#include "../common/mir_isel.h"
#include "../common/print_flags.h"
#include "../common/rotate_mask.h"
#include "../common/vector_isa.h"
#include "../common/runtime_helpers.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SYSTEMZ_INTERNAL_LABEL_CAP = 160 };

/* D(X,B) displacements: RX/RS forms take an unsigned 12-bit one; with the
 * long-displacement facility their RXY/RSY forms (LY, STY, ...) take a
 * signed 20-bit one. */
enum { SYSTEMZ_SHORT_DISP_MAX = 4095, SYSTEMZ_LONG_DISP_MIN = -524288, SYSTEMZ_LONG_DISP_MAX = 524287 };

static inline bool systemz_short_displacement(int64_t disp)
{
    return disp >= 0 && disp <= SYSTEMZ_SHORT_DISP_MAX;
}

/* The value an immediate has as the operand of a 32-bit or `wide` 64-bit
 * operation: the 32-bit forms read its low word, sign-extended. */
static inline int64_t systemz_imm_in_width(int64_t value, bool wide)
{
    return wide ? value : (int64_t)(int32_t)value;
}

/* A signed halfword immediate (RI and SIL forms). */
static inline bool systemz_simm16(int64_t value)
{
    return anvil_mir_isel_fits_int16(value);
}

/* Whether a compare of 32-bit or `wide` 64-bit operands holds `value`, an
 * operand of that width, in the instruction: CHI/CGHI a signed halfword
 * (immediate-and-relative facility), and with the extended-immediate
 * facility CFI/CLFI any 32-bit value, CGFI/CLGFI a sign- or zero-extended
 * word.  A 32-bit compare without them reads any value from the literal
 * pool (C, CL). */
static inline bool systemz_compare_immediate(int64_t value, bool wide, bool is_unsigned, anvil_cpu_features_t features)
{
    if (!is_unsigned && (features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(value))
        return true;
    return (features & ANVIL_FEATURE_ZARCH_EIMM) && (!wide || (is_unsigned ? value >= 0 && value <= (int64_t)UINT32_MAX : anvil_mir_isel_fits_int32(value)));
}

static inline bool systemz_displacement_fits(int64_t disp, anvil_cpu_features_t features)
{
    return systemz_short_displacement(disp) ||
           ((features & ANVIL_FEATURE_ZARCH_LONGDISP) && disp >= SYSTEMZ_LONG_DISP_MIN && disp <= SYSTEMZ_LONG_DISP_MAX);
}

/* anvil_backend_ops_t.indexed_displacement: D(X,B) on the context's CPU
 * (the index unscaled); vector accesses (VRX) take only the short form. */
bool anvil_systemz_indexed_displacement(anvil_backend_t *be, int64_t displacement, size_t access_bytes);
/* anvil_backend_ops_t.select_spreads_constant_adds: a select copies one arm
 * and loads the other on condition (LOCGR, or a branch around a copy),
 * and with the distinct-operands facility (z196) an add of a constant
 * writes another register in one AHIK; without it the add needs a copy. */
bool anvil_systemz_select_spreads_constant_adds(anvil_backend_t *be);
/* LOCR and LOCGR (load on condition, z196) select general registers;
 * before them a select copies one arm and branches around the other. */
static inline bool systemz_loads_on_condition(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_ZARCH_LOADSTORE) != 0;
}
/* anvil_backend_ops_t.select_branchless: integers where the CPU loads on
 * condition (systemz_loads_on_condition); FP values branch around a copy
 * (z14's WFMAXDB and WFMINDB bound the compared operands, never an arm
 * computed for the select). */
bool anvil_systemz_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query);

/* The storage-and-immediate update of `bits` of storage at a base and
 * displacement `disp` (no index) by `op` with the constant `value`
 * (anvil_mir_fold_memory_updates): NI, OI and XI on a byte on every model
 * (NIY, OIY and XIY with a long displacement), and with the
 * general-instructions extension (z10) ALSI and ALGSI on a word and a
 * doubleword plus a signed byte (a subtract adds the negated constant).
 * The adds are logical, as the adds of registers (ALR, ALGR) are: never a
 * fixed-point overflow interruption, which ASI and AGSI may raise.  NULL
 * when none applies; *operand: the immediate as printed. */
static inline const char *systemz_storage_update(anvil_mir_opcode_t op, unsigned bits, int64_t value, int64_t disp, anvil_cpu_features_t features,
                                                 int64_t *operand)
{
    if (!systemz_displacement_fits(disp, features))
        return NULL;
    bool short_form = systemz_short_displacement(disp);
    if (bits == 8 && (op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR)) {
        *operand = (uint8_t)value;
        return op == ANVIL_MIR_OP_AND ? (short_form ? "NI" : "NIY") : op == ANVIL_MIR_OP_OR ? (short_form ? "OI" : "OIY") : (short_form ? "XI" : "XIY");
    }
    int64_t addend = bits == 32 ? (int32_t)value : value;
    if ((bits != 32 && bits != 64) || (op != ANVIL_MIR_OP_ADD && op != ANVIL_MIR_OP_SUB) || !(features & ANVIL_FEATURE_ZARCH_GIE) || addend == INT64_MIN)
        return NULL;
    addend = op == ANVIL_MIR_OP_SUB ? -addend : addend;
    if (addend < INT8_MIN || addend > INT8_MAX)
        return NULL;
    *operand = addend;
    return bits == 32 ? "ALSI" : "ALGSI";
}

/* BRCT decrements and tests 32 bits (BRCTG 64): a narrower counter would
 * count modulo 2^32, not its own width. */
enum { SYSTEMZ_NARROWEST_COUNTER = 32 };
/* Every HLASM module equates R0-R15 and F0-F15 to the register numbers. */
enum { SYSTEMZ_HLASM_EQUATED_REGISTERS = 16 };

typedef struct {
    const anvil_mainframe_target_desc_t *desc;
    const anvil_mir_func_t *mir;
    anvil_fp_format_t fp_format;
    anvil_cpu_features_t features;  /* of the CPU model being targeted */
    anvil_strbuf_t code;
    char func_label[96];

    int *frame_offsets;
    int *spill_offsets;
    int frame_size;
    int outgoing_values_offset;
    int outgoing_param_list_offset;
    int *call_arg_value_offsets;
    bool *call_arg_is_last;
    size_t *call_arg_counts;
    size_t max_call_args;
    unsigned label_counter;
    /* RET_VALUE_PART's vreg (the low word of a pair result), moved by RET. */
    anvil_mir_vreg_t ret_low_word;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout;   /* blocks printed, and where branches land */
    anvil_mir_block_t block;     /* being emitted (blocks print in order) */
    /* A compare whose condition code the BR_COND and SELECT instructions
     * after it read (anvil_mir_isel_flag_readers): the mask under which
     * its condition holds, until the reader at fused_last. */
    bool fused;
    unsigned fused_mask;
    size_t fused_last;
    anvil_print_flags_t flags;   /* what the condition code tells */
    /* anvil_mir_counter_loops roles: counters for BRCT/BRCTG, and the
     * counter register of the branch being printed and its test's opcode
     * (anvil_mir_counter_targets). */
    uint8_t *counter_roles;
    const char *counter_branch;
    anvil_mir_vreg_t counter_vreg;
    anvil_mir_opcode_t counter_test;
    /* A shift or mask folded into the one reading it, which prints both
     * as one RISBG of `rotate_source`. */
    size_t rotate_target, rotate_skip;  /* rotate_skip: a zero extension between */
    /* An extension its load already did (SIZE_MAX: none). */
    size_t extension_skip;
    /* A load read by the operation at load_target as its storage operand
     * (`AL R2,8(,R3)`, `C R2,8(,R3)`): the operation's other operand, the
     * compare's side of the load (load_is_lhs) and the address, long when
     * it needs a 20-bit displacement. */
    size_t load_target;
    anvil_mir_vreg_t load_other;
    /* A zero-extended word the add or subtract at widen_target adds
     * (subtracts) from its 32-bit register (ALGFR, SLGFR) to widen_other:
     * the extension prints nothing (SIZE_MAX: none). */
    size_t widen_target;
    anvil_mir_vreg_t widen_other, widen_source;
    /* Carry chains and steps (anvil_mir_isel_carry_next): the condition
     * code of a logical add, subtract or compare holds the carry (a
     * subtract's: no borrow), which ALCR or SLBR at the step reads. */
    anvil_mir_isel_carry_state_t carry;
    bool load_is_lhs;
    bool load_long;
    char load_address[64];
    /* The load at load_target compared with a constant in a
     * storage-immediate form (`CLI 0(R2),97`): its mnemonic (NULL: a
     * register compare) and immediate. */
    const char *load_compare_op;
    int64_t load_compare_immediate;
    /* x & c read only by `== 0` / `!= 0` feeding the branch: TMLL/TMLH,
     * the compare at tm_at prints nothing (SIZE_MAX: none). */
    size_t tm_at;
    /* An FP compare the select after it reads as a bound
     * (systemz_fp_bound): the compare prints nothing (SIZE_MAX: none). */
    size_t fp_bound_at;
    anvil_mir_fp_select_t fp_bound;
    anvil_mir_vreg_t rotate_source;
    anvil_rotate_mask_t rotate;
    /* A bit-field insert printed at its OR (insert.insert; SIZE_MAX: none
     * pending), its other members printing nothing. */
    anvil_bitfield_insert_t insert;
    /* A complement folded into the logic operation reading it (NCRK, OCRK,
     * NXRK), or a logic operation into its complement (NNRK, NORK, NXRK):
     * the one printing both (SIZE_MAX: none), its form and operands. */
    size_t complement_at;
    int complement_form;
    anvil_mir_vreg_t complement_operands[2];
    /* A 64-bit product of a sign-extended word (anvil_mir_isel_widening_multiply):
     * MSGFR at widening_at (SIZE_MAX: none) of the other factor and the
     * word, the extension printing nothing. */
    size_t widening_at;
    anvil_mir_vreg_t widening_factor, widening_word;
} systemz_emit_t;

/* These linkage emitters require the HLASM printer and a caller-owned arena.
 * They do not implement storage acquisition or Language Environment linkage.
 */
typedef struct anvil_systemz_abi_ops {
    const char *name;
    anvil_abi_t abi;
    /* Aggregates.  A BYVAL argument's parameter-list slot holds the address
     * of a copy the caller makes for that call (and the callee may modify);
     * an SRET result is written through the hidden first argument, which
     * the callee also returns in the result GPR when sret_returns_address. */
    bool sret_returns_address;
    /* 64-bit integers where GPRs hold 32 bits: an argument takes two
     * consecutive parameter-list entries (high word first, the words
     * contiguous in the value area); a result returns its high word in the
     * result GPR and its low word in pair_low_gpr (-1: no word pairs). */
    int pair_low_gpr;
    /* A call whose result the function returns may release the frame and
     * jump to the callee (doc/BACKENDS.md, "Sibling Calls").  None under
     * the MVS linkage: the parameter list R1 addresses lies in the caller's
     * storage, and a callee reusing the caller's save area (R13) would
     * overwrite the registers the caller's own caller left there. */
    bool sibling_calls;
    void (*emit_prologue)(systemz_emit_t *emit);
    void (*emit_epilogue)(systemz_emit_t *emit);
    /* The run-time library's helper names. */
    const anvil_runtime_helpers_t *runtime_helpers;
} systemz_abi_ops_t;

typedef struct anvil_systemz_asm_ops {
    const char *name;
    anvil_syntax_t syntax;
    bool (*emit_mir)(const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_fp_format_t fp_format,
                     anvil_cpu_features_t features, char **output, size_t *len);
    bool (*emit_globals)(anvil_strbuf_t *out, anvil_module_t *mod, anvil_fp_format_t fp_format, size_t pointer_size);
    /* Once per module, before the functions: section, addressing modes,
     * register equates and symbol bindings. */
    void (*emit_module_begin)(anvil_strbuf_t *out, const anvil_module_t *mod, const anvil_mainframe_target_desc_t *desc);
    void (*emit_module_end)(anvil_strbuf_t *out);
} systemz_asm_ops_t;

extern const systemz_abi_ops_t systemz_mvs_arena_31_abi_ops;
extern const systemz_abi_ops_t systemz_mvs_arena_64_abi_ops;
extern const systemz_asm_ops_t systemz_hlasm_ops;

extern const int systemz_alloc_gprs[9];
extern const int systemz_scratch_gprs[3];
extern const int systemz_s370_fprs[3];
extern const int systemz_s370_scratch_fprs[2];
extern const int systemz_s390_fprs[15];
extern const int systemz_s390_scratch_fprs[2];
/* R12 setup for the function entry (R15 = entry point) and the label of
 * its literal pool (emitted at the function's end). */
void systemz_emit_establish_base(systemz_emit_t *emit);

/* Variadic support (the MVS parameter list as a cursor). */
anvil_value_t *anvil_systemz_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
anvil_value_t *anvil_systemz_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool anvil_systemz_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
void systemz_emit_literal_pool(systemz_emit_t *emit);

/* The backend vtable entries every variant shares: each finds its target
 * descriptor through the vtable's architecture. */
anvil_error_t anvil_systemz_backend_init(anvil_backend_t *be, anvil_ctx_t *ctx);
void anvil_systemz_backend_cleanup(anvil_backend_t *be);
void anvil_systemz_backend_reset(anvil_backend_t *be);
anvil_error_t anvil_systemz_backend_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);
anvil_error_t anvil_systemz_backend_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);
bool anvil_systemz_backend_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned);
bool anvil_systemz_backend_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits);
/* Whether the add, sub, mul, and, or or xor `op` on 32-bit or `wide`
 * 64-bit operands takes `value`, an operand of that width, without
 * building it in a register: in the instruction, or for a 32-bit logical
 * operation from the literal pool. */
bool systemz_operation_immediate(anvil_op_t op, int64_t value, bool wide, anvil_cpu_features_t features, bool has_64bit_gprs);
bool anvil_systemz_backend_sibling_calls(anvil_backend_t *be);
anvil_mem_lowering_t anvil_systemz_backend_mem_lowering(anvil_backend_t *be, const anvil_mem_request_t *request);
size_t anvil_systemz_backend_max_stack_alignment(anvil_backend_t *be);
size_t anvil_systemz_backend_max_global_alignment(anvil_backend_t *be);
/* The widest vector the variant's table covers: none, its rows are scalar. */
size_t anvil_systemz_backend_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);

/* HLASM aligns data to a doubleword at most (DS 0D; a control section
 * starts on one). */
#define SYSTEMZ_HLASM_MAX_DATA_ALIGN 8

#define ANVIL_SYSTEMZ_BACKEND_OPS                                                  \
    .init = anvil_systemz_backend_init,                                            \
    .cleanup = anvil_systemz_backend_cleanup,                                      \
    .reset = anvil_systemz_backend_reset,                                          \
    .codegen_module = anvil_systemz_backend_codegen_module,                        \
    .codegen_func = anvil_systemz_backend_codegen_func,                            \
    .get_arch_info = anvil_backend_arch_info,                                      \
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET),    \
    .abi_support = (1u << ANVIL_ABI_MVS),                                          \
    .build_va_arg = anvil_systemz_build_va_arg,                                    \
    .build_va_copy = anvil_systemz_build_va_copy,                                  \
    .build_va_copy_into = anvil_systemz_build_va_copy_into,                        \
    .indexed_displacement = anvil_systemz_indexed_displacement,                    \
    .select_spreads_constant_adds = anvil_systemz_select_spreads_constant_adds,   \
    .select_branchless = anvil_systemz_select_branchless,                          \
    .compare_immediate = anvil_systemz_backend_compare_immediate,                  \
    .operation_immediate = anvil_systemz_backend_operation_immediate,              \
    .sibling_calls = anvil_systemz_backend_sibling_calls,                          \
    .max_stack_alignment = anvil_systemz_backend_max_stack_alignment,              \
    .preferred_vector_bytes = anvil_systemz_backend_preferred_vector_bytes,        \
    .mem_lowering = anvil_systemz_backend_mem_lowering,                            \
    .max_global_alignment = anvil_systemz_backend_max_global_alignment,            \
    .vector_operation_cost = anvil_systemz_vector_operation_cost,                  \
    .division_cost = anvil_systemz_division_cost

extern const anvil_mainframe_target_desc_t s370_target_desc;
extern const anvil_mainframe_target_desc_t s370_xa_target_desc;
extern const anvil_mainframe_target_desc_t s390_target_desc;
extern const anvil_mainframe_target_desc_t zarch_target_desc;

void systemz_uppercase(char *dest, const char *src, size_t max_len);
/* The HLASM spelling (at most 8 characters) of a source symbol, and
 * whether it differs from the plain uppercase name (an ALIAS then carries
 * the source spelling for externals). */
void systemz_symbol_name(char *dest, size_t max_len, const char *src);
bool systemz_symbol_is_renamed(const char *src);
void systemz_emit_external(anvil_strbuf_t *out, const char *directive, const char *src);
/* Reloads and recomputed values that spill materialization may place among
 * a call's stack arguments. */
bool systemz_is_call_preparation(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr);
void systemz_emit_load_imm(systemz_emit_t *emit, int reg, int64_t imm);
/* The physical register of an allocated vreg; general register `reg` set to frame byte `offset`'s address. */
int systemz_phys_reg(systemz_emit_t *emit, anvil_mir_vreg_t vreg);
/* A general register as HLASM names it (R0-R15). */
const char *systemz_gpr_name(int reg);
void systemz_emit_frame_address(systemz_emit_t *emit, int reg, int offset);

/* Decimal operations in the decimal instructions (asm/hlasm_decimal.c): whether they take `routine` on its
 * operands' types (as anvil_decimal_mir_imm orders them), the frame storage one works in, and its printing. */
bool systemz_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, bool has_64bit_gprs);
extern const size_t systemz_decimal_area_bytes;
/* Whether `call` of `routine` is the decimal instructions' (its operands' types into `operands`); whether a declaration is referenced other than by such calls (a decimal
 * routine every call of which the instructions perform needs no external reference). */
bool systemz_decimal_call_inline(const anvil_instr_t *call, anvil_decimal_routine_t routine, bool has_64bit_gprs, anvil_decimal_operand_t *operands);
bool systemz_declaration_referenced(const anvil_module_t *mod, const anvil_func_t *declared, bool has_64bit_gprs);
void systemz_emit_decimal(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
bool systemz_emit_mir_ex(const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_fp_format_t fp_format,
                         anvil_cpu_features_t features, char **output, size_t *len);
bool systemz_emit_globals(anvil_strbuf_t *out, anvil_module_t *mod, anvil_fp_format_t fp_format, size_t pointer_size);

bool anvil_systemz_mark_registerless(anvil_mir_func_t *mir, const anvil_mainframe_target_desc_t *desc, anvil_cpu_features_t features);
/* anvil_mir_keeps_flags_fn of the printer (`user`: the printer, or NULL
 * before allocation). */
bool systemz_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
/* anvil_mir_tests_result_fn of the printer: and, or and xor set the
 * condition code from their result, and so do adds and subtracts of an
 * immediate (AHI, AGHI, AFI). */
bool systemz_tests_result(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);

/* How the printer writes a scalar row (anvil_vector_isa_t.form): a high
 * half through the R0/R1 pair (the multiplicand copied into R1), or into
 * R0 from two distinct sources. */
enum {
    SYSTEMZ_FORM_HIGH_PAIR = ANVIL_VECTOR_FORM_PLAIN + 1,
    SYSTEMZ_FORM_HIGH_DISTINCT,
};

/* The scalar operations (systemz_scalar.c, gated by CPU features), and the
 * backends' cost hooks. */
const anvil_vector_isa_t *systemz_scalar_table(size_t *count);
unsigned anvil_systemz_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
unsigned anvil_systemz_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type);

#endif
