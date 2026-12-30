/* Internal contracts shared by the PowerPC backend components. */

#ifndef ANVIL_PPC_INTERNAL_H
#define ANVIL_PPC_INTERNAL_H

#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "../common/aggregate_mir.h"
#include "../common/decimal_mir.h"
#include "../common/dwarf.h"
#include "../common/gnu_data.h"
#include "../common/ir_lower.h"
#include "../common/vector_isa.h"

#include "../common/mir_cond.h"
#include "../common/mir_isel.h"
#include "../common/print_flags.h"
#include "../common/rotate_mask.h"
#include "../common/branch_reach.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ISA 2.07 vector work whose operands cross between general and vector
 * registers (mtvsrd, mfvsrd): GPR splats, reductions into a GPR, the BCD
 * operations' operands. */
#define PPC_FEATURES_VECTOR_MOVES (ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_POWER8_VEC | ANVIL_FEATURE_PPC_DIRECT_MOVE)

/* ppc_mir_emit_t.update_disps: no update form. */
#define PPC_NO_UPDATE INT32_MIN

/* Every instruction is 4 bytes, a prefixed one 8, with the nop the
 * assembler may put before it so that it does not cross a 64-byte boundary
 * 12; bc reaches +-32 KiB (BD, 14 bits of words).  r0 is the printer's
 * scratch register, never allocated.  The condition register holds eight
 * fields of four bits; mfocrf's FXM names field n by bit 0x80 >> n. */
enum {
    PPC_INSTRUCTION_BYTES = 4,
    PPC_PREFIXED_MOST_BYTES = 3 * PPC_INSTRUCTION_BYTES,
    PPC_CONDITIONAL_BRANCH_RANGE = 32 * 1024,
    PPC_SCRATCH_GPR = 0,
    PPC_CR_FIELD_BITS = 4,
    PPC_CR_FIELD_MASK = 0x80
};

/* DS-form instructions (ld, std, lwa) encode displacement / PPC_DS_MULTIPLE:
 * the displacement's low bits are the opcode's. */
enum { PPC_DS_MULTIPLE = 4 };
/* Each register file holds 32 (r0 to r31, f0 to f31, v0 to v31); the
 * nonvolatile general and floating registers start at r14 and f14, the
 * nonvolatile vector registers at v20; r1 is the stack pointer, r3 the first
 * argument register, r12 the last one a call clobbers (r13 is the ELF64
 * thread pointer, the ELF32 small data pointer) and r31 the frame pointer
 * of a function that needs one.  r11 is the printer's
 * temporary within one instruction (a frame size, a dynamic allocation's
 * size, a pooled FP constant's address; ppc_annotate_printer_scratch), and
 * r12 holds the caller's SP while a frame pointer is set up and released. */
enum {
    PPC_NUM_REGISTERS = 32,
    PPC_FIRST_NONVOLATILE = 14,
    PPC_FIRST_NONVOLATILE_VECTOR = 20,
    PPC_STACK_POINTER = 1,
    PPC_FIRST_ARG_GPR = 3,
    PPC_PRINTER_TEMP_GPR = 11,
    PPC_CALLER_SP_GPR = 12,
    PPC_LAST_VOLATILE_GPR = 12,
    PPC_FRAME_POINTER = 31
};

/* What a call clobbers under every PowerPC ELF ABI: r0 and r3 to r12, f0 to
 * f13, v0 to v19. */
#define PPC_CALL_GPR_CLOBBERS \
    ((UINT64_C(1) << PPC_SCRATCH_GPR) | ((UINT64_C(1) << (PPC_LAST_VOLATILE_GPR + 1)) - (UINT64_C(1) << PPC_FIRST_ARG_GPR)))
#define PPC_CALL_FPR_CLOBBERS ((UINT64_C(1) << PPC_FIRST_NONVOLATILE) - 1)
#define PPC_CALL_VECTOR_CLOBBERS ((UINT64_C(1) << PPC_FIRST_NONVOLATILE_VECTOR) - 1)

/* An FP select printed without a branch at `select` from the FP compare
 * before it (ppc_fp_select_plan): `op` on left and right giving the mask
 * xxsel reads (MASK) or the result (BOUND: xsmaxcdp, xsmincdp), or fsel
 * testing left (FSEL); `yes` where the condition holds, else `no`. */
typedef enum { PPC_FP_SELECT_MASK, PPC_FP_SELECT_BOUND, PPC_FP_SELECT_FSEL } ppc_fp_select_kind_t;

typedef struct {
    size_t select;
    ppc_fp_select_kind_t kind;
    char op[16];
    anvil_mir_vreg_t left, right, yes, no;
} ppc_fp_select_t;

typedef struct {
    const anvil_ppc_target_desc_t *desc;
    anvil_cpu_features_t features;  /* of the CPU being targeted */
    anvil_reloc_model_t reloc;      /* effective relocation model */
    const anvil_mir_func_t *mir;
    anvil_strbuf_t code;
    anvil_dwarf_lines_t lines;
    int *spill_offsets;
    size_t num_spill_offsets;
    int *frame_slot_offsets;
    size_t num_frame_slot_offsets;
    int gpr_save_offsets[PPC_NUM_REGISTERS];
    int fpr_save_offsets[PPC_NUM_REGISTERS];
    int vector_save_offsets[PPC_NUM_REGISTERS];
    int outgoing_size;
    int frame_size;
    /* The slot a move between a GPR and an FPR goes through (-1: none). */
    int fp_move_scratch_offset;
    /* Where a counter loop's cold calls keep CTR (-1: no such call). */
    int counter_save_offset;
    size_t label_counter;
    bool has_frame;
    /* The frame keeps LR in the caller's LR save word: the function calls
     * (not as a sibling call) or changes LR itself (ppc_changes_lr). */
    bool saves_lr;
    /* r31 holds the caller's SP (dynamic allocation moves r1, va_start's
     * homing addresses through it); otherwise frame accesses use r1. */
    bool frame_pointer;
    /* The prologue at the MIR's frame block (anvil_mir_isel_frameless_prefix). */
    bool wrapped;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout;    /* blocks printed, and where branches land */
    anvil_branch_reach_t reach;   /* conditional branches and the labels they reach */
    anvil_mir_block_t block;  /* being emitted (blocks print in order) */
    /* A counter loop's test folded into its branch, and its opcode: bdnz
     * to the block taken on a nonzero count, bdz to the other
     * (anvil_mir_counter_targets). */
    bool fused_counter;
    anvil_mir_opcode_t fused_counter_test;
    anvil_print_flags_t flags; /* what CR0 tells (record forms offered by arithmetic) */
    /* Per instruction: an access printed in its update form, the base
     * advanced by this displacement first (PPC_NO_UPDATE: none); the add
     * before it printed nothing. */
    int32_t *update_disps;
    /* anvil_mir_counter_loops roles: counters kept in CTR. */
    uint8_t *counter_roles;
    /* Little-endian: anvil_mir_lane_order_free, per instruction (NULL on
     * big-endian, whose widenings need no reordering). */
    bool *order_free;
    /* Whether the code reads r2 (the TOC): calls, runtime helpers, symbol
     * addresses and pooled constants; the ELFv2 global entry sets it up
     * only then (PC-relative code reads no TOC: there only `calls` marks
     * the entry). */
    bool uses_toc;
    /* Whether it calls (a function or a runtime helper). */
    bool calls;
    /* A shift or mask folded into the one reading it, which prints both
     * as one rotate-and-mask of `rotate_source`. */
    size_t rotate_target, rotate_skip;  /* rotate_skip: a zero extension between */
    anvil_mir_vreg_t rotate_source;
    anvil_rotate_mask_t rotate;
    /* A bit-field insert printed at its OR (insert.insert; SIZE_MAX: none
     * pending), its other members printing nothing. */
    anvil_bitfield_insert_t insert;
    /* A complement folded into the logic operation reading it (andc, orc,
     * eqv), or a logic operation into its complement (nand, nor, eqv): the
     * one printing both (SIZE_MAX: none), its record form and operands. */
    size_t complement_at;
    const char *complement_record;
    anvil_mir_vreg_t complement_operands[2];
    /* A product folded into the add at madd_target (`maddld d, a, b, c`):
     * its factors and the add's other operand. */
    size_t madd_target;
    anvil_mir_vreg_t madd_factors[2], madd_addend;
    /* A word sign extension folded into the shift left at extswsli_target
     * (`extswsli d, source, n`). */
    size_t extswsli_target;
    anvil_mir_vreg_t extswsli_source;
    /* A 64-bit product of two sign-extended words printed at widening_at
     * as mullw of the words (SIZE_MAX: none), the second extension
     * (widening_skip) printing nothing as the first. */
    size_t widening_at, widening_skip;
    anvil_mir_vreg_t widening_sources[2];
    /* Carry chains and steps (anvil_mir_isel_carry_next): CA is the carry
     * of addc, addic or subfc (for a subtract: 1 when nothing is
     * borrowed), which the step reads. */
    anvil_mir_isel_carry_state_t carry;
    /* Set by a compare whose flags the BR_COND and SELECT instructions
     * after it read (anvil_mir_isel_flag_readers): the CR bit holding its
     * condition (-1: none) and whether the condition is that bit clear,
     * until the reader at fused_last. */
    int fused_bit;
    bool fused_negated;
    size_t fused_last;
    /* An AND printed as andi. or andis. into r0 (anvil_mir_isel_and_test):
     * the compare at test_at prints nothing. */
    size_t test_at;
    ppc_fp_select_t fp_select;
    /* FP constants the code loads from memory, emitted after it. */
    anvil_gnu_literal_pool_t literals;
    /* Per vreg: some instruction reads more than its low word. */
    bool *read_wide;
    /* The function's natural loops: a mask that takes two instructions
     * stays in a register inside them (ppc_takes_immediate). */
    anvil_mir_natural_loops_t *loops;
    bool failed;
} ppc_mir_emit_t;

/* Machine placement of a struct, union or array passed (BYVAL) or returned
 * (SRET) by value. */
typedef enum {
    PPC_AGG_IMAGE,          /* argument: memory image over consecutive
                               parameter doublewords (GPRs, then the stack) */
    PPC_AGG_REGS,           /* homogeneous floating argument in FPRs, or a
                               result in r3/r4 or f1-f8 */
    PPC_AGG_REFERENCE,      /* argument: pointer to a caller-owned copy */
    PPC_AGG_INDIRECT        /* result: memory addressed by the hidden first
                               argument */
} ppc_agg_placement_t;

typedef struct {
    ppc_agg_placement_t placement;
    anvil_agg_part_t parts[8];      /* PPC_AGG_REGS */
    unsigned num_parts;
    bool fp;
    size_t size;
    size_t align;
    /* Its image's alignment in the parameter save area: 16 for an
     * aggregate aligned to 16 or more, otherwise (and for an ELFv2
     * homogeneous aggregate, its base element's) 8. */
    size_t slot_align;
} ppc_agg_plan_t;

/* Common start of every classification: rejects non-aggregates. */
static inline bool ppc_agg_plan_init(anvil_type_t *type, ppc_agg_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    if (!type || (type->kind != ANVIL_TYPE_STRUCT && type->kind != ANVIL_TYPE_ARRAY) || !type->size)
        return false;
    plan->size = type->size;
    plan->align = type->align ? type->align : 1;
    plan->slot_align = plan->align >= 16 ? 16 : 8;
    return true;
}

/* Argument assignment state, advanced by the ABI module one argument
 * piece at a time. */
typedef struct {
    size_t gpr;
    size_t fpr;
    int64_t stack;      /* offset of the next stack (or parameter save
                           area) word, as the ABI module defines it */
} ppc_arg_state_t;

typedef struct {
    int reg;            /* argument register, or -1 for memory */
    int64_t offset;     /* stack argument offset when reg < 0 */
} ppc_arg_loc_t;

typedef struct anvil_ppc_abi_ops {
    const char *name;
    anvil_abi_t abi;
    anvil_syntax_t syntax;
    void (*emit_function_header)(ppc_mir_emit_t *emit);
    /* `bl symbol`; `via_got`: the callee may live in another module and
     * the code is position-independent. */
    void (*emit_direct_call)(ppc_mir_emit_t *emit, const char *symbol, bool via_got);
    /* GPR dst = &symbol + addend, from the GOT when `got` (the addend then
     * added by ppc_emit_addi_large). */
    void (*emit_symbol_address)(ppc_mir_emit_t *emit, int dst, const char *symbol, int64_t addend, bool got);
    /* A symbol's address in two parts (ppc_symbol_splits): `addis dst,
     * symbol_high_base, S<symbol_high>` (`lis dst, S<symbol_high>` without
     * a base), then the low part `S<symbol_low>`, an addi's immediate or a
     * D-form access's displacement from dst.  Only in position-dependent
     * code when `split_static_only` (elsewhere PC-relative). */
    const char *symbol_high_base;
    const char *symbol_high;
    const char *symbol_low;
    bool split_static_only;
    /* Where the CPU has all of these features (none: never), symbol
     * addresses are PC-relative instead (ppc_pc_relative): no split, no
     * TOC pointer. */
    anvil_cpu_features_t pc_relative_features;
    /* CPU features the ABI's code never uses (ppc_usable_features): ISA
     * 3.1 prefixed instructions in the 32-bit ABI, which GCC and LLVM also
     * enable for 64-bit code only. */
    anvil_cpu_features_t unusable_features;
    void (*emit_indirect_call)(ppc_mir_emit_t *emit, const char *target_reg);
    bool (*classify_aggregate)(anvil_type_t *type, bool is_return, ppc_agg_plan_t *plan);

    /* Location of the next general word, floating value or (32-bit ABIs
     * only) 64-bit integer register pair; NULL when the ABI has none. */
    ppc_arg_loc_t (*assign_word)(const anvil_ppc_target_desc_t *desc, ppc_arg_state_t *state);
    ppc_arg_loc_t (*assign_fpr)(const anvil_ppc_target_desc_t *desc, ppc_arg_state_t *state, bool single);
    ppc_arg_loc_t (*assign_pair)(const anvil_ppc_target_desc_t *desc, ppc_arg_state_t *state, int *lo_reg);

    /* Variadic calls: unnamed floating arguments travel as general words
     * (the callee reads them from the parameter save area), the caller
     * provides that many bytes of save area, and an optional hook emits the
     * ABI's per-call setup just before the branch. */
    bool unnamed_fp_in_gprs;
    unsigned variadic_save_area;
    void (*emit_variadic_call_setup)(ppc_mir_emit_t *emit, bool fp_in_regs);
    /* A call whose result the function returns may release the frame and
     * jump to the callee (doc/BACKENDS.md, "Sibling Calls"). */
    bool sibling_calls;
    /* Sibling calls: whether the callee must share the caller's TOC (r2,
     * which nothing restores after the jump): a direct call of a function
     * the module defines (anvil_symbol_binds_locally). */
    bool sibling_shares_toc;
    /* The callee extends integer results narrower than this (bits) to it,
     * and the caller its integer arguments, by their type's signedness:
     * every PowerPC ELF ABI requires both (the 64-bit ones to 64 bits, `int`
     * included; ELF32 to the 32-bit word), so the other side relies on them
     * (anvil_mir_set_vreg_extended). */
    unsigned result_extend_bits;
    unsigned arg_extend_bits;
    /* Registers a call may change (volatile in every PowerPC ELF ABI:
     * r0, r3-r12, f0-f13, v0-v19). */
    uint64_t call_gpr_clobbers;
    uint64_t call_fpr_clobbers;
    uint64_t call_vector_clobbers;
    /* The alignment of the save area of the vector registers a call
     * preserves (16 in every PowerPC ELF ABI); at most the stack's
     * alignment, which the CFA has. */
    unsigned vector_save_alignment;

    /* Variadic callees: the MachineIR va_start for the named arguments'
     * state, the prologue's homing of argument registers (for each
     * va_start with a frame object of its own, else once, for the
     * instruction at `index`), va_start itself (into GPR `dst`), and the
     * IR expansions of va_arg and va_copy. */
    bool (*add_va_start)(anvil_mir_func_t *mir, anvil_mir_vreg_t def, const ppc_arg_state_t *named);
    void (*emit_va_register_save)(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *va_start);
    void (*emit_va_start)(ppc_mir_emit_t *emit, int dst, const anvil_mir_instr_info_t *va_start);
    anvil_value_t *(*build_va_arg)(anvil_backend_t *be, const anvil_ppc_target_desc_t *desc, anvil_value_t *storage, anvil_type_t *type,
                                   const char *name);
    anvil_value_t *(*build_va_copy)(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
    bool (*build_va_copy_into)(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
    /* The run-time library's helper names. */
    const anvil_runtime_helpers_t *runtime_helpers;
} ppc_abi_ops_t;

/* Emitter helpers for the ABI modules: `op reg, offset(base)` in any
 * displacement range (through r0 beyond the displacement field), and
 * dst = base + offset (neither r0; through r0 only for a 64-bit offset
 * beyond addis and addi). */
void ppc_emit_mem_access(ppc_mir_emit_t *emit, const char *op, const char *reg, const char *base, int64_t offset);
void ppc_emit_addi_large(ppc_mir_emit_t *emit, int dst, int base, int64_t offset);
extern const char *const ppc_gpr_names[PPC_NUM_REGISTERS];
extern const char *const ppc_fpr_names[PPC_NUM_REGISTERS];
/* A vector-class register as a VSX instruction names it (vs32 + n) and as an AltiVec one does (v n); an FPR's VSX
 * register (vs n). */
const char *ppc_vector_vsr(int vr);
const char *ppc_vector_vr(int vr);
const char *ppc_fpr_vsr(int fpr);

/* Variadic callee support (abi/varargs.c). */
bool ppc_elf64_add_va_start(anvil_mir_func_t *mir, anvil_mir_vreg_t def, const ppc_arg_state_t *named);
void ppc_elf64_emit_va_register_save(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *va_start);
void ppc_elf64_emit_va_start(ppc_mir_emit_t *emit, int dst, const anvil_mir_instr_info_t *va_start);
anvil_value_t *ppc_elf64_build_va_arg(anvil_backend_t *be, const anvil_ppc_target_desc_t *desc, anvil_value_t *storage, anvil_type_t *type,
                                      const char *name);
anvil_value_t *ppc_cursor_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool ppc_cursor_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
bool ppc_elf32_add_va_start(anvil_mir_func_t *mir, anvil_mir_vreg_t def, const ppc_arg_state_t *named);
void ppc_elf32_emit_va_register_save(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *va_start);
void ppc_elf32_emit_va_start(ppc_mir_emit_t *emit, int dst, const anvil_mir_instr_info_t *va_start);
anvil_value_t *ppc_elf32_build_va_arg(anvil_backend_t *be, const anvil_ppc_target_desc_t *desc, anvil_value_t *storage, anvil_type_t *type,
                                      const char *name);
anvil_value_t *ppc_elf32_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool ppc_elf32_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

/* Backend va hooks: dispatch to the selected variant's ABI. */
bool anvil_ppc_backend_reloc_model_supported(anvil_backend_t *be, anvil_reloc_model_t model);
anvil_value_t *anvil_ppc_backend_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
anvil_value_t *anvil_ppc_backend_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool anvil_ppc_backend_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

/* Parameter save area assignment shared by the 64-bit ELF ABIs. */
ppc_arg_loc_t ppc_elf64_assign_word(const anvil_ppc_target_desc_t *desc, ppc_arg_state_t *state);
/* TOC-relative address, or the TOC-addressed GOT entry. */
void ppc_elf64_emit_symbol_address(ppc_mir_emit_t *emit, int dst, const char *symbol, int64_t addend, bool got);
/* `symbol`, `+addend` when nonzero, then `suffix` (a relocation operator). */
void ppc_symbol_operand(ppc_mir_emit_t *emit, const char *symbol, int64_t addend, const char *suffix);
/* Whether the ABI addresses symbols from the instruction on a CPU with
 * `features` (ppc_abi_ops_t.pc_relative_features). */
bool ppc_pc_relative(const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features);
/* `features` without those the ABI never uses (ppc_abi_ops_t.unusable_features): what
 * lowering leaves in the MachineIR function, allocation and the printer read. */
anvil_cpu_features_t ppc_usable_features(const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features);
/* Whether the ABI and the relocation model build symbol addresses in two
 * parts (ppc_abi_ops_t.symbol_high), and both parts into dst. */
bool ppc_symbol_splits(const ppc_mir_emit_t *emit);
void ppc_emit_symbol_parts(ppc_mir_emit_t *emit, const char *dst, const char *symbol, int64_t addend);
/* Emits the code for one function at the given relocation model. */
bool ppc_emit_mir_reloc(const anvil_mir_func_t *mir, anvil_ppc_variant_t variant, anvil_cpu_features_t features,
                        anvil_reloc_model_t reloc, char **output, size_t *len);
ppc_arg_loc_t ppc_elf64_assign_fpr(const anvil_ppc_target_desc_t *desc, ppc_arg_state_t *state, bool single);

/* Whether `value` fits a signed 16-bit field: a D or DS form's
 * displacement, the immediate of li, addi, mulli and the compares. */
/* isel selects general registers (e500, POWER7 and later; not the G3,
 * the G4 or the 970), elsewhere a select copies one arm and branches
 * around the other. */
static inline bool ppc_isel_selects(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_PPC_ISEL) != 0;
}

/* POWER9 selects an FP value by the FP compare right before
 * (ppc_fp_select_plan): xsmaxcdp or xsmincdp for a bound, else an xscmp
 * mask chosen by xxsel. */
static inline bool ppc_vsx_fp_selects(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_PPC_POWER9_VEC) != 0;
}

/* The VSX compare giving the mask of `cond` (`*inverted`: of its
 * complement, the arms then swapped), a quiet one where the function keeps
 * the FP environment; NULL where it takes more than one. */
const anvil_mir_cond_code_t *ppc_vsx_fp_mask_compare(bool quiet, anvil_mir_cond_t cond, bool *inverted);

static inline bool ppc_simm16(int64_t value)
{
    return anvil_mir_isel_fits_int16(value);
}

/* A signed 16-bit value shifted left 16: what lis loads and addis adds. */
static inline bool ppc_shifted_simm16(int64_t value)
{
    return (value & 0xffff) == 0 && anvil_mir_isel_fits_int32(value);
}

/* Whether `value` fits the 34-bit signed field of a prefixed form (ISA
 * 3.1: pli, paddi, the prefixed loads and stores). */
static inline bool ppc_simm34(int64_t value)
{
    return value >= -(INT64_C(1) << 33) && value < (INT64_C(1) << 33);
}

/* Register shape of a target for the shared aggregate helpers. */
static inline anvil_agg_target_t ppc_agg_target_of(const anvil_ppc_target_desc_t *desc)
{
    return (anvil_agg_target_t){desc->word_size, !desc->little_endian, 0};
}

/* Doubleword `index` of the parameter image of an aggregate of `size`
 * bytes.  A whole aggregate smaller than a doubleword is right-justified on
 * big-endian targets. */
static inline anvil_agg_part_t ppc_image_part(const anvil_ppc_target_desc_t *desc, size_t size, size_t index)
{
    anvil_agg_target_t target = ppc_agg_target_of(desc);
    anvil_agg_part_t part = anvil_agg_chunk(size, index * target.word, target);
    if (size < target.word && target.big_endian)
        part.pad = target.word - part.size;
    return part;
}

static inline size_t ppc_image_words(const anvil_ppc_target_desc_t *desc, size_t size)
{
    return (size + desc->word_size - 1) / desc->word_size;
}

/* Whether a conversion at `index` calls a run-time helper on a CPU with
 * `features` (the printer expands it into a call). */
bool ppc_conversion_calls_helper(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_cpu_features_t features);
/* Records on each instruction the registers the printer overwrites before
 * it has read every operand (anvil_mir_set_instr_scratch): r11 for a
 * floating constant read from the literal pool or a dynamic allocation,
 * f0 (and f13 through memory) for an inline integer <-> floating
 * conversion. */
bool ppc_annotate_printer_scratch(anvil_mir_func_t *mir, const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features);
/* How a floating constant reaches its register. */
typedef enum {
    PPC_FP_CONSTANT_ZERO,    /* +0.0: xxlxor (VSX) */
    PPC_FP_CONSTANT_SPLAT,   /* xxspltidp of its single-precision bits (ISA 3.1) */
    PPC_FP_CONSTANT_WORDS,   /* xxsplti32dx of each word (ISA 3.1) */
    PPC_FP_CONSTANT_POOL,    /* a load from the function's literal pool */
} ppc_fp_constant_t;
/* The form of the FP constant of `size_bits` bits a MOV's immediate `value` holds. */
ppc_fp_constant_t ppc_fp_constant_form(anvil_cpu_features_t features, uint16_t size_bits, int64_t value);
/* An allocated vreg's register, or NULL (the printer failed) for a spilled or unassigned one. */
const anvil_regalloc_assignment_t *ppc_assignment_checked(ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg);
/* General register `dst` set to frame slot `frame_slot`'s address plus `addend`. */
void ppc_emit_frame_slot_address(ppc_mir_emit_t *emit, int dst, int frame_slot, int64_t addend);

/* Decimal operations in the BCD instructions (ppc_decimal.c): whether the CPU's take `routine` on its operands'
 * types (anvil_decimal_mir_imm's order) on a target of 64-bit registers, the scratch registers such an operation
 * writes, and its printing. */
bool ppc_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, anvil_cpu_features_t features, bool word64);
extern const uint64_t ppc_decimal_scratch_gprs;
extern const uint64_t ppc_decimal_scratch_fprs;
void ppc_emit_decimal(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info);

/* Backend operations shared by the three variants; the variant comes
 * from the backend's architecture. */
anvil_error_t anvil_ppc_backend_init(anvil_backend_t *be, anvil_ctx_t *ctx);
void anvil_ppc_backend_cleanup(anvil_backend_t *be);
void anvil_ppc_backend_reset(anvil_backend_t *be);
anvil_error_t anvil_ppc_backend_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);
anvil_error_t anvil_ppc_backend_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);
bool anvil_ppc_backend_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type);
bool anvil_ppc_backend_shift_subtract_multiplies(anvil_backend_t *be);
unsigned anvil_ppc_backend_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type);
bool anvil_ppc_backend_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query);
bool anvil_ppc_backend_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned);
size_t anvil_ppc_backend_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]);
bool anvil_ppc_backend_sibling_calls(anvil_backend_t *be);
size_t anvil_ppc_backend_max_stack_alignment(anvil_backend_t *be);
size_t anvil_ppc_backend_max_global_alignment(anvil_backend_t *be);
/* Whether cmpwi/cmpdi (signed) or cmplwi/cmpldi (unsigned) on 32-bit or
 * `wide` 64-bit operands take `value`, an operand of that width: a signed
 * or an unsigned 16-bit field. */
bool ppc_compare_immediate(int64_t value, bool wide, bool is_unsigned);
/* Whether the add, sub, mul, and, or, xor or shift `op` on 32-bit or
 * `wide` 64-bit operands takes `value`, an operand of that width, as its
 * immediate; `prefixed`: the ISA 3.1 prefixed forms (paddi of a 34-bit
 * value) are usable. */
bool ppc_operation_immediate(anvil_op_t op, int64_t value, bool wide, bool prefixed);
bool anvil_ppc_backend_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits);
unsigned anvil_ppc_backend_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
size_t anvil_ppc_backend_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);
/* VSX/AltiVec vector instructions (ppc_vector.c). */
extern const anvil_vector_isa_t ppc_vector_isa[];
/* The PowerPC printer's sequences (anvil_vector_isa_t.form).  A plain row
 * names AltiVec registers (v0-v31). */
enum {
    /* The mnemonic applied to the operands named as VSX registers (vs32-vs63,
     * the same AltiVec registers). */
    PPC_FORM_VSX = ANVIL_VECTOR_FORM_PLAIN + 1,
    /* xvmadda (the row's mnemonic), or xvmaddm when the target holds a
     * multiplicand; VSX registers. */
    PPC_FORM_FMA_VSX,
    /* Narrow lanes summed into wider ones (ACCUM_*): word sums by the
     * row's vsum4* against zero; */
    PPC_FORM_SUM_GROUPS,
    /* halfword or word sums of the even and odd products by ones (vmule*
     * and vmulo* by the lanes' width and sign; the row names the even
     * one); */
    PPC_FORM_SUM_PRODUCTS,
    /* the lanes are words already.  Into doublewords, every form's words
     * are unpacked with their signs or, the row's own unsigned words,
     * merged with zero. */
    PPC_FORM_WORDS,
};
/* The variant descriptor of a PowerPC backend. */
const anvil_ppc_target_desc_t *ppc_backend_desc(const anvil_backend_t *be);
/* Its entries (the doubleword-GPR forms need ANVIL_FEATURE_PPC_64BIT_MODE). */
extern const size_t ppc_vector_isa_count;

/* Decimal operations on packed fields of 8 bytes at most take the integer
 * expansion also where POWER8's bcdadd. and bcdsub. are there, which reach a
 * field only through the frame or direct moves around each operation (the
 * decimal kernel on a POWER9: 58.5 cycles an iteration in integers, 266 in
 * BCD; doc/BACKENDS.md, "Decimal arithmetic"). */
#define ANVIL_PPC_BACKEND_OPS                                       \
    .init = anvil_ppc_backend_init,                                 \
    .cleanup = anvil_ppc_backend_cleanup,                           \
    .reset = anvil_ppc_backend_reset,                               \
    .codegen_module = anvil_ppc_backend_codegen_module,             \
    .codegen_func = anvil_ppc_backend_codegen_func,                 \
    .get_arch_info = anvil_backend_arch_info,                   \
    .atomic_is_lock_free = anvil_ppc_backend_atomic_is_lock_free,   \
    .vector_operation_cost = anvil_ppc_backend_vector_operation_cost, \
    .preferred_vector_bytes = anvil_ppc_backend_preferred_vector_bytes, \
    .shift_subtract_multiplies = anvil_ppc_backend_shift_subtract_multiplies, \
    .division_cost = anvil_ppc_backend_division_cost,                         \
    .decimal_lowering = anvil_decimal_integer_lowering,                       \
    .select_branchless = anvil_ppc_backend_select_branchless,                 \
    .compare_immediate = anvil_ppc_backend_compare_immediate,       \
    .aggregate_register_parts = anvil_ppc_backend_aggregate_register_parts, \
    .operation_immediate = anvil_ppc_backend_operation_immediate,   \
    .sibling_calls = anvil_ppc_backend_sibling_calls,               \
    .max_stack_alignment = anvil_ppc_backend_max_stack_alignment,   \
    .max_global_alignment = anvil_ppc_backend_max_global_alignment, \
    .build_va_arg = anvil_ppc_backend_build_va_arg,                 \
    .reloc_model_supported = anvil_ppc_backend_reloc_model_supported, \
    .build_va_copy = anvil_ppc_backend_build_va_copy,               \
    .build_va_copy_into = anvil_ppc_backend_build_va_copy_into,     \
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET), \
    .abi_support = (1u << ANVIL_ABI_SYSV)

extern const ppc_abi_ops_t ppc_elf32_abi_ops;
extern const ppc_abi_ops_t ppc_elfv1_abi_ops;
extern const ppc_abi_ops_t ppc_elfv2_abi_ops;

extern const int ppc_gpr_arg_regs[8];
extern const int ppc32_fpr_arg_regs[8];
extern const int ppc64_fpr_arg_regs[13];
extern const int ppc_alloc_gpr_regs[27];
extern const int ppc_alloc_fpr_regs[PPC_NUM_REGISTERS];
extern const int ppc_scratch_gpr_regs[3];
extern const int ppc_scratch_fpr_regs[2];
/* bc's BO operand for a branch where its CR bit is set, and where it is
 * clear (the counter ignored). */
enum { PPC_BO_BIT_SET = 12, PPC_BO_BIT_CLEAR = 4 };

/* AltiVec registers (v n = VSX register 32 + n): allocatable (v20 to v31
 * preserved by calls, the rest volatile), spill scratch, and the printer's
 * temporaries v0/v1; a vector register's bytes. */
enum { PPC_NUM_ALLOC_VECTOR_REGS = 28, PPC_NUM_SCRATCH_VECTOR_REGS = 2, PPC_VECTOR_TEMP = 0, PPC_VECTOR_TEMP2 = 1, PPC_VECTOR_BYTES = 16 };
/* The unit lxvd2x and stxvd2x keep in memory order and the little-endian
 * fixups swap: a doubleword. */
enum { PPC_DOUBLEWORD_BITS = 64 };
extern const int ppc_alloc_vector_regs[PPC_NUM_ALLOC_VECTOR_REGS];
extern const int ppc_scratch_vector_regs[PPC_NUM_SCRATCH_VECTOR_REGS];
extern const anvil_ppc_target_desc_t ppc32_target_desc;
extern const anvil_ppc_target_desc_t ppc64_target_desc;
extern const anvil_ppc_target_desc_t ppc64le_target_desc;

bool anvil_ppc_mark_registerless(anvil_mir_func_t *mir, const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features);
/* anvil_mir_keeps_flags_fn of the printer (`user` unused). */
bool ppc_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
/* anvil_mir_tests_result_fn of the printer: the record forms of add,
 * subtract, and, or and xor set CR0 from their result. */
bool ppc_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);

#endif
