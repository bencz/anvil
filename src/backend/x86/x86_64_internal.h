/*
 * ANVIL - x86-64 Backend Internal Definitions
 *
 * Register numbering, name tables, and ABI descriptors for the x86-64
 * MachineIR backend.
 */

#ifndef X86_64_INTERNAL_H
#define X86_64_INTERNAL_H

#include "../common/obj_format.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_x86_64_mir.h"
#include "../common/aggregate_mir.h"
#include "../common/ir_lower.h"
#include "../common/vector_isa.h"
#include <stdbool.h>
#include <stdint.h>

/* The return address and the saved %rbp between a frame and the caller's
 * area of stack arguments (Win64: its home slots). */
#define X86_64_FRAME_RECORD_BYTES 16

#define X64_RAX 0
#define X64_RCX 1
#define X64_RDX 2
#define X64_RBX 3
#define X64_RSP 4
#define X64_RBP 5
#define X64_RSI 6
#define X64_RDI 7
#define X64_R8 8
#define X64_R9 9
#define X64_R10 10
#define X64_R11 11
#define X64_R12 12
#define X64_R13 13
#define X64_R14 14
#define X64_R15 15

#define X64_NUM_GPR 16
/* xmm0 to xmm31: the ABIs' pools list the first sixteen, the EVEX forms
 * add the others (x64_vector_pool). */
#define X64_NUM_FPR 32
#define X64_ABI_FPRS 16
/* The register classes whose MIR SELECT x86-64 prints without a branch:
 * CMOVcc for general registers, the printer's FP selects. */
#define X64_SELECT_CLASSES ((1u << ANVIL_MIR_REG_GPR) | (1u << ANVIL_MIR_REG_FPR))

typedef struct {
    anvil_abi_t abi;
    const char *name;
    const char *sym_prefix;
    bool positional_args;
    bool is_darwin;
    bool is_win64;
    const anvil_obj_format_t *format;
    /* Position independence: the relocation models the ABI can produce
     * (bit per anvil_reloc_model_t), the one DEFAULT means, and how a call
     * names a symbol's PLT entry ("@PLT"; "" when the linker adds stubs). */
    unsigned reloc_models;
    anvil_reloc_model_t default_reloc;
    const char *plt_suffix;
    /* A call whose result the function returns may release the frame and
     * jump to the callee (doc/BACKENDS.md, "Sibling Calls"). */
    bool sibling_calls;
    /* Before an epilogue's indirect jump (a sibling call): Win64's unwinder
     * takes `jmp` through a register for an epilogue's end only with a
     * REX.W prefix ("rex64 "); "" elsewhere. */
    const char *tail_jump_prefix;
    /* Callers widen i1/i8/i16 arguments to 32 bits (what Clang-built and
     * Apple callees assume). */
    bool caller_extends_narrow_args;
    int shadow_space;
    /* Alignment RSP has at every call (bytes): the most a frame object can rely on. */
    unsigned stack_alignment;
    const int *int_arg_regs;
    int num_int_arg_regs;
    const int *fp_arg_regs;
    int num_fp_arg_regs;
    int int_ret_reg;
    int int_ret_hi_reg;
    int fp_ret_reg;
    int indirect_call_reg;
    uint64_t call_gpr_clobbers;
    uint64_t call_fpr_clobbers;
    /* Win64: xmm6 to xmm15 keep only their low 128 bits across a call (the
     * upper bits of ymm and zmm registers are volatile). */
    uint64_t fpr_partially_preserved;
    uint16_t fpr_preserved_bits;
    const int *alloc_gpr_regs;
    int num_alloc_gpr_regs;
    const int *alloc_fpr_regs;
    int num_alloc_fpr_regs;
    const int *scratch_gpr_regs;
    int num_scratch_gpr_regs;
    const int *scratch_fpr_regs;
    int num_scratch_fpr_regs;
    /* Volatile XMM registers neither allocated nor used for spill reloads:
     * the printer's temporaries.  (Its GPR temporaries are allocatable and
     * declared per instruction instead.) */
    int sse_temps[2];
} anvil_x64_abi_desc_t;

const anvil_x64_abi_desc_t *anvil_x64_get_abi_desc(anvil_abi_t abi);
/* The ABI code of convention `cc` follows: the convention's (Darwin keeps
 * its own for SysV), else the context's (SysV by default); for a function
 * definition, its type's convention. */
anvil_abi_t anvil_x64_cc_abi(anvil_abi_t context_abi, anvil_cc_t cc);
anvil_abi_t anvil_x64_function_abi(anvil_abi_t context_abi, const anvil_func_t *func);

/* Records on each instruction the GPRs the printer uses as temporaries
 * printing it (anvil_mir_set_instr_scratch). */
bool x64_annotate_printer_scratch(anvil_mir_func_t *mir, const anvil_x64_abi_desc_t *desc);

/* Machine placement of a struct or array passed (BYVAL) or returned (SRET)
 * by value under the descriptor's ABI. */
typedef enum {
    X64_AGG_REGS,           /* parts in argument / return registers */
    X64_AGG_STACK,          /* copied into the stack argument area */
    X64_AGG_REFERENCE,      /* pointer to a caller-owned copy */
    X64_AGG_HIDDEN_POINTER  /* result written through the caller's pointer,
                               which is passed first and returned in RAX */
} x64_agg_placement_t;

/* One eightbyte: fp selects the SSE class (XMM) over INTEGER (GPR). */
typedef anvil_agg_part_t x64_agg_part_t;

typedef struct {
    x64_agg_placement_t placement;
    x64_agg_part_t parts[2];
    unsigned num_parts;
    unsigned num_gpr;
    unsigned num_fpr;
    size_t size;
    size_t align;
} x64_agg_plan_t;

/* SysV/Darwin (psABI 3.2.3) or Win64 classification of an aggregate.  For
 * arguments X64_AGG_REGS assumes enough free registers; callers fall back to
 * X64_AGG_STACK when they are not available. */
bool x64_classify_aggregate(const anvil_x64_abi_desc_t *desc, anvil_type_t *type,
                            bool is_return, x64_agg_plan_t *plan);

/* Argument assignment state, advanced one argument at a time. */
typedef struct {
    size_t gpr;
    size_t fpr;
    size_t position;        /* positional ABIs: argument slots used */
    int64_t stack;          /* offset of the next stack argument */
} x64_arg_state_t;

typedef struct {
    int reg;                /* argument register, or -1 for memory */
    int shadow_reg;         /* positional ABIs: the integer register of a
                               floating argument's slot (variadic copies) */
    int64_t offset;         /* stack argument offset when reg < 0 */
} x64_arg_loc_t;

/* Location of the next scalar argument. */
x64_arg_loc_t x64_assign_scalar(const anvil_x64_abi_desc_t *desc, x64_arg_state_t *state, bool fp);

/* Location of a BYVAL aggregate classified X64_AGG_REGS or X64_AGG_STACK:
 * regs[part] for every part when they all fit (reg >= 0), else the stack
 * offset of its memory image. */
/* What an aggregate's memory image is aligned to among the stack
 * arguments: 16 for an aggregate aligned to 16 or more, otherwise 8. */
size_t x64_aggregate_stack_align(const x64_agg_plan_t *plan);
x64_arg_loc_t x64_assign_aggregate(const anvil_x64_abi_desc_t *desc, x64_arg_state_t *state,
                                   const x64_agg_plan_t *plan, int regs[2]);

typedef struct {
    anvil_strbuf_t code;
    anvil_strbuf_t data;
    anvil_ctx_t *ctx;
    anvil_syntax_t syntax;
} x64_backend_t;

anvil_value_t *anvil_x64_build_va_arg(anvil_backend_t *be, anvil_value_t *cursor_storage, anvil_type_t *type, const char *name);
anvil_value_t *anvil_x64_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool anvil_x64_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

anvil_error_t x64_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);

anvil_error_t x64_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);

/* The shared SSE table's cost (x86_sse_isa.c, read in x86_64_legal.c). */
unsigned x64_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
size_t x64_widest_vector_bytes(anvil_backend_t *be, anvil_type_t *element);
unsigned x64_register_count(anvil_backend_t *be, anvil_register_file_t file);

anvil_error_t x64_classify_abi_value(anvil_backend_t *be, anvil_type_t *type, bool is_return, anvil_abi_value_plan_t *plan);
size_t x64_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]);

/* General registers' width and byte order for the shared aggregate helpers. */
extern const anvil_agg_target_t x64_agg_target;

/* Before allocation: the values gas64.c never puts in a register
 * (anvil_mir_isel_mark_registerless under its immediate rules). */
bool anvil_x64_mark_registerless(anvil_mir_func_t *mir);

#endif
