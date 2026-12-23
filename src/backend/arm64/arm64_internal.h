/*
 * ANVIL - ARM64 Backend Internal Definitions
 * 
 * Internal structures and helpers for the ARM64 code generator.
 */

#ifndef ARM64_INTERNAL_H
#define ARM64_INTERNAL_H

#include "anvil/anvil_internal.h"
#include "../common/dwarf.h"
#include "../common/obj_format.h"
#include "anvil/anvil_machine.h"
#include "../common/aggregate_mir.h"
#include "../common/ir_lower.h"
#include "../common/vector_isa.h"
#include <stdbool.h>
#include <stdint.h>

#define ARM64_X8   8   /* Indirect result location register */
#define ARM64_X16  16  /* IP0 - Intra-procedure scratch */
#define ARM64_X17  17  /* IP1, the second intra-procedure scratch */
#define ARM64_NUM_ARG_REGS  8
/* The frame record (x29, x30) x29 addresses; the caller's stack arguments
 * start right above it. */
#define ARM64_FRAME_RECORD_BYTES 16
/* The register numbers an operand spells: 0 to 31 for the b, h, s, d, q,
 * v, w, x and z registers, 0 to 15 for the SVE predicates. */
enum { ARM64_NUMBERED_REGISTERS = 32, ARM64_PREDICATE_REGISTERS = 16 };
/* x0 to x30: general register number 31 is sp or the zero register, by
 * instruction; the x and w name tables hold sp and the zero register after
 * x30 and w30. */
enum { ARM64_GENERAL_REGISTERS = ARM64_NUMBERED_REGISTERS - 1, ARM64_GENERAL_REGISTER_NAMES = ARM64_GENERAL_REGISTERS + 2 };

typedef enum {
    ARM64_AGG_REGS,         /* HFA in v registers, else 1..2 x registers;
                               arguments fall back to the stack when the
                               registers run out */
    ARM64_AGG_REFERENCE,    /* argument: pointer to a caller-owned copy */
    ARM64_AGG_INDIRECT      /* result: memory whose address is passed in x8 */
} arm64_agg_placement_t;

typedef struct {
    arm64_agg_placement_t placement;
    anvil_agg_part_t parts[4];
    unsigned num_parts;
    bool fp;                /* homogeneous floating aggregate */
    size_t size;
    size_t align;
} arm64_agg_plan_t;

/* Argument assignment state and result, advanced by the ABI one argument
 * at a time. */
typedef struct {
    size_t gpr;
    size_t fpr;
    int64_t stack;          /* offset of the next stack argument slot */
} arm64_arg_state_t;

typedef struct {
    int reg;                /* first x/v register number, or -1 for memory */
    int64_t offset;         /* stack argument offset when reg < 0 */
} arm64_arg_loc_t;

/* Procedure call standard and object format of one ARM64 ABI.  Linux
 * (abi/linux.c, AAPCS64 with ELF) and Darwin (abi/darwin.c, Apple's
 * AAPCS64 variant with Mach-O) each provide one; abi/aapcs64.c holds the
 * rules they share. */
typedef struct arm64_abi_desc {
    anvil_abi_t abi;
    const char *name;

    /* Argument passing. */
    unsigned num_gpr_args;
    unsigned num_fpr_args;
    int indirect_result_reg;        /* address of a result in memory */
    int indirect_call_reg;          /* target of an indirect call */
    /* The caller extends integer arguments in registers narrower than this
     * (bits) to it, by their signedness; 0 when the ABI leaves the upper
     * bits unspecified. */
    unsigned arg_extend_bits;
    bool (*classify_aggregate)(anvil_type_t *type, bool is_return, arm64_agg_plan_t *plan);
    arm64_arg_loc_t (*assign_scalar)(const struct arm64_abi_desc *desc, arm64_arg_state_t *state,
                                     bool fp, unsigned size, bool unnamed);
    arm64_arg_loc_t (*assign_aggregate)(const struct arm64_abi_desc *desc, arm64_arg_state_t *state,
                                        const arm64_agg_plan_t *plan, bool unnamed);

    /* Variadic functions: the MachineIR form of va_start given what the
     * named parameters used, its prologue register save (NULL when the
     * ABI has none) and its emission, and the IR-level va_arg / va_copy. */
    bool (*add_va_start)(anvil_mir_func_t *mir, anvil_mir_vreg_t def, const arm64_arg_state_t *named);
    void (*emit_va_register_save)(anvil_strbuf_t *code, int frame_offset, const anvil_mir_instr_info_t *instr);
    void (*emit_va_start)(anvil_strbuf_t *code, const char *dst, int frame_offset,
                          const anvil_mir_instr_info_t *instr);
    anvil_value_t *(*build_va_arg)(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
    anvil_value_t *(*build_va_copy)(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
    bool (*build_va_copy_into)(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

    /* Object format and assembler spelling.  Symbols passed to the hooks
     * already carry symbol_prefix. */
    const char *symbol_prefix;
    const char *module_header;
    void (*emit_function_header)(anvil_strbuf_t *code, const char *symbol, anvil_linkage_t linkage);
    void (*emit_function_footer)(anvil_strbuf_t *code, const char *symbol);
    /* A symbol's 4 KB page, adrp's operand, and its offset in the page, an
     * add's or a load's or store's displacement (scaled by the access: the
     * address must be a multiple of its size): printf formats of the
     * symbol (with its addend). */
    const char *symbol_page;
    const char *symbol_page_offset;
    /* A symbol's address from its GOT entry, plus `addend`. */
    void (*emit_symbol_got)(anvil_strbuf_t *code, const char *dst, const char *symbol, int64_t addend);
    /* Relocation models the ABI can produce (bit per anvil_reloc_model_t)
     * and the one DEFAULT means. */
    unsigned reloc_models;
    anvil_reloc_model_t default_reloc;
    const anvil_obj_format_t *format;
    /* The callee extends integer results narrower than this (bits) to it;
     * 0 when the ABI leaves the upper bits unspecified. */
    unsigned result_extend_bits;
    /* Alignment SP keeps (bytes): the most a frame object can rely on. */
    unsigned stack_alignment;
    /* A call whose result the function returns may release the frame and
     * jump to the callee (doc/BACKENDS.md, "Sibling Calls"). */
    bool sibling_calls;
    /* The CPU every machine of the platform has (anvil_backend_ops_t.default_cpu). */
    anvil_cpu_model_t default_cpu;
} arm64_abi_desc_t;

const arm64_abi_desc_t *arm64_get_abi_desc(anvil_abi_t abi);
extern const arm64_abi_desc_t arm64_linux_abi;
extern const arm64_abi_desc_t arm64_darwin_abi;

/* Rules shared by both ABIs (abi/aapcs64.c). */
bool arm64_aapcs64_classify_aggregate(anvil_type_t *type, bool is_return, arm64_agg_plan_t *plan);
/* The next `count` consecutive x (or v) registers, else -1 after closing
 * that register class. */
int arm64_aapcs64_take_regs(size_t *next, unsigned limit, unsigned count);

/* AAPCS64 register convention (Linux and Darwin alike): the allocatable
 * pools, caller-saved first so values that do not cross a call need no
 * save, the spill scratch registers (part of the pools, reserved only for
 * a function whose reloads cannot be placed otherwise), and what a call
 * clobbers.  x9-x11 are an atomic sequence's printer scratch (declared on
 * the instruction); x16/x17 (printer temporaries), x18 (platform register)
 * and v30/v31 (vector temporaries) are never allocated. */
typedef struct {
    const int *gprs;
    int num_gprs;
    const int *fprs;
    int num_fprs;
    const int *scratch_gprs;
    int num_scratch_gprs;
    const int *scratch_fprs;
    int num_scratch_fprs;
    uint64_t call_gpr_clobbers;
    uint64_t call_fpr_clobbers;
    /* v8-v15 keep only their low 64 bits across a call. */
    uint64_t fpr_partially_preserved;
    uint16_t fpr_preserved_bits;
    int vector_temps[2];
} arm64_register_convention_t;

extern const arm64_register_convention_t arm64_aapcs64_registers;
/* Stack slot of an aggregate's memory image: doubleword slots, quadword
 * aligned for 16-byte aligned types. */
int64_t arm64_aapcs64_aggregate_stack(arm64_arg_state_t *state, const arm64_agg_plan_t *plan);
/* What an aggregate aligned to `align` is aligned to on the stack: 16 when
 * it is aligned to 16 or more, otherwise 8. */
size_t arm64_aapcs64_stack_align(size_t align);

/* Emission helpers shared with the ABI modules. */
/* reg = imm in the fewest instructions (MOVZ/MOVN with MOVKs, ORR of a
 * bitmask immediate, or ORR and one MOVK); a w register takes the low 32
 * bits. */
void arm64_emit_mov_imm(anvil_strbuf_t *code, const char *reg, int64_t imm);
/* Whether an assembler reads `name` (case aside) as a register where a
 * symbol may stand: the printers then quote it (anvil_gnu_symbol_spelling). */
bool arm64_register_name(const char *name);
/* ADD, SUB, CMP and CMN (immediate) take an unsigned 12-bit field, shifted
 * left by 0 or 12. */
enum { ARM64_ARITH_IMM_MAX = 4095, ARM64_ARITH_IMM_SHIFT = 12, ARM64_ARITH_IMM_TEXT = 32 };
/* LDR and STR (unsigned offset) take an unsigned 12-bit field counting
 * units of the access size. */
enum { ARM64_SCALED_OFFSET_MAX = 4095 };
/* The signed 9-bit offset of the unscaled, pre- and post-index accesses. */
enum { ARM64_UNSCALED_MIN = -256, ARM64_UNSCALED_MAX = 255 };
/* Whether that field holds `magnitude` (one shift or the other). */
bool arm64_arith_immediate(uint64_t magnitude);
/* The operand spelling `magnitude` there ("#5", "#3, lsl #12"); `buffer`
 * holds ARM64_ARITH_IMM_TEXT bytes. */
const char *arm64_arith_immediate_text(char buffer[ARM64_ARITH_IMM_TEXT], uint64_t magnitude);
/* dst = src + offset for 64-bit registers (sp allowed): one ADD or SUB when
 * the field holds |offset|, or |offset| >> 12 with the low 12 bits clear;
 * two below 2^24 when building |offset| would take more than one
 * instruction; otherwise through x16, which src may not then be (on a tie
 * the move, which does not wait for src).  A move, or nothing, for 0. */
void arm64_emit_add_offset(anvil_strbuf_t *code, const char *dst, const char *src, int64_t offset);
void arm64_emit_frame_access(anvil_strbuf_t *code, const char *op, const char *reg, int offset);

/* Register shape for the shared aggregate helpers. */
extern const anvil_agg_target_t arm64_agg_target;

typedef struct {
    /* Output buffers */
    anvil_strbuf_t code;
    anvil_strbuf_t data;
    
    /* Context reference for ABI detection */
    anvil_ctx_t *ctx;

} arm64_backend_t;

/* The ABI descriptor of the backend's context (NULL when unsupported). */
static inline const arm64_abi_desc_t *arm64_backend_abi(const arm64_backend_t *be) {
    return be->ctx ? arm64_get_abi_desc(be->ctx->abi) : NULL;
}

/* Register names */
/* NEON vector instructions (arm64_vector.c). */
extern const anvil_vector_isa_t arm64_vector_isa[];
/* The NEON printer's sequences (anvil_vector_isa_t.form). */
enum {
    /* A reduction by the row's across-lane instruction (addv, smaxv; addp
     * for doublewords) into a scalar register. */
    ARM64_FORM_ACROSS = ANVIL_VECTOR_FORM_PLAIN + 1,
    /* A reduction by halves: ext moves the upper half down and the row's
     * operation folds it in, down to one lane. */
    ARM64_FORM_HALVES,
};
extern const size_t arm64_vector_isa_count;
/* Whether cmp/cmn on `width`-bit registers (32 or 64) takes `value`, an
 * operand of that width, as its immediate. */
bool arm64_compare_immediate(int64_t value, unsigned width);
/* Whether the add, sub, mul, and, or or xor `op` on `width`-bit registers
 * (32 or 64) takes `value`, an operand of that width, as its immediate. */
bool arm64_operation_immediate(anvil_op_t op, int64_t value, unsigned width);
unsigned arm64_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
size_t arm64_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);

extern const char *arm64_xreg_names[ARM64_GENERAL_REGISTER_NAMES];  /* x0-x30, sp, xzr */
extern const char *arm64_wreg_names[ARM64_GENERAL_REGISTER_NAMES];  /* w0-w30, wsp, wzr */
extern const char *arm64_dreg_names[ARM64_NUMBERED_REGISTERS];  /* d0-d31 */
extern const char *arm64_qreg_names[ARM64_NUMBERED_REGISTERS];  /* q0-q31: 128-bit vectors */
extern const char *arm64_sreg_names[ARM64_NUMBERED_REGISTERS];  /* s0-s31 */

/* Type size calculation */


#endif /* ARM64_INTERNAL_H */
