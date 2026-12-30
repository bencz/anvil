/* Motorola 68000 family and ColdFire backend: the pieces its lowering, its
 * allocation setup and its GAS printer share. */
#ifndef ANVIL_M68K_INTERNAL_H
#define ANVIL_M68K_INTERNAL_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_m68k_mir.h"
#include "../common/aggregate_mir.h"
#include "../common/obj_format.h"
#include "../common/runtime_helpers.h"
#include "../common/vector_isa.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* General registers: the data registers d0-d7 are 0-7, the address
 * registers a0-a7 are 8-15 (a6 the frame pointer, a7 the stack pointer).
 * Floating registers fp0-fp7 are 0-7. */
enum {
    M68K_D0 = 0,
    M68K_D1 = 1,
    M68K_D2 = 2,
    M68K_D3 = 3,
    M68K_D4 = 4,
    M68K_D5 = 5,
    M68K_D6 = 6,
    M68K_D7 = 7,
    M68K_A0 = 8,
    M68K_A1 = 9,
    M68K_A2 = 10,
    M68K_A3 = 11,
    M68K_A4 = 12,
    M68K_A5 = 13,
    M68K_NUM_GPR = 16,
    M68K_NUM_FPR = 8,
};

/* The data registers: the only ones with byte, word and logical forms. */
#define M68K_DATA_REGS UINT64_C(0xff)
/* The address registers, which hold memory bases. */
#define M68K_ADDRESS_REGS UINT64_C(0xff00)
/* GCC keeps the stack pointer a multiple of 4 and realigns nothing below
 * that: the most a frame object is aligned to. */
#define M68K_STACK_ALIGNMENT 4u
/* A register, an argument's stack word and a spill slot. */
#define M68K_WORD_BYTES 4u
/* An FPU register as fmovem saves it: extended on the 680x0, a double on
 * ColdFire. */
#define M68K_FPR_SAVE_BYTES 12u
#define M68K_COLDFIRE_FPR_SAVE_BYTES 8u
/* Between a frame's base (fp) and the incoming arguments: the saved frame
 * pointer and the return address. */
#define M68K_FRAME_INCOMING_BYTES (2 * M68K_WORD_BYTES)
/* The slot a 68881 result is rounded through (a double, the widest). */
#define M68K_ROUND_SLOT_BYTES 8u

static inline bool m68k_is_data_reg(int reg)
{
    return reg >= M68K_D0 && reg < M68K_A0;
}

/* The Linux m68k SysV calling convention. */
typedef struct {
    const int *alloc_gpr;
    size_t num_alloc_gpr;
    const int *alloc_fpr;
    size_t num_alloc_fpr;
    const int *scratch_gpr;
    size_t num_scratch_gpr;
    const int *scratch_fpr;
    size_t num_scratch_fpr;
    uint64_t call_gpr_clobbers;
    uint64_t call_fpr_clobbers;
    unsigned stack_alignment;
    /* The address register that bases the frame slots of a frame the
     * prologue realigns (anvil_mir_frame_realignment), out of such a
     * function's allocation pool: a frame slot may then take up to
     * ANVIL_MIR_FRAME_ALIGN_MAX. */
    int realign_base_reg;
    /* Whether a call in return position may jump after the epilogue: the
     * caller pops the arguments and every callee takes them in the
     * caller-provided area, so a callee's that fit there may go there. */
    bool sibling_calls;
    const anvil_obj_format_t *format;
    const anvil_runtime_helpers_t *runtime_helpers;
} anvil_m68k_abi_t;

extern const anvil_m68k_abi_t anvil_m68k_sysv_abi;
extern const anvil_agg_target_t anvil_m68k_agg_target;

/* Floating values live in FPU registers (a model with an FPU); without one
 * they travel as integer words and run-time routines compute them. */
static inline bool anvil_m68k_has_fpu(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_M68K_FPU) != 0;
}

/* Floating results come back in fp0 with a 68881-family FPU; ColdFire and
 * FPU-less models return them as their integer image in d0 (d0:d1). */
static inline bool anvil_m68k_fp_result_in_fpr(anvil_cpu_features_t features)
{
    return anvil_m68k_has_fpu(features) && !(features & ANVIL_FEATURE_M68K_COLDFIRE);
}

/* An aggregate passed or returned by value: on the stack (its image,
 * right-justified in a word when smaller), in d0 (d0:d1) or fp0, or in
 * memory through the hidden pointer in a1. */
typedef enum { M68K_AGG_STACK, M68K_AGG_REGS, M68K_AGG_INDIRECT } m68k_agg_placement_t;

typedef struct {
    m68k_agg_placement_t placement;
    size_t size;
    size_t align;
    unsigned num_parts;
    anvil_agg_part_t parts[2];
} m68k_agg_plan_t;

bool anvil_m68k_classify_aggregate(anvil_type_t *type, bool is_return, anvil_cpu_features_t features, m68k_agg_plan_t *plan);
/* Bytes an argument of `type`, or an aggregate of `size` bytes, takes on
 * the stack (whole words). */
int64_t anvil_m68k_stack_slot_size(anvil_type_t *type);
int64_t anvil_m68k_stack_bytes(size_t size);
/* Word `offset` of an aggregate's stack or register image: a smaller
 * aggregate sits at the word's end. */
anvil_agg_part_t anvil_m68k_image_word(size_t size, size_t offset);

anvil_value_t *anvil_m68k_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
anvil_value_t *anvil_m68k_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool anvil_m68k_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

/* The scalar operations priced by table (m68k_scalar.c). */
extern const anvil_vector_isa_t m68k_scalar_isa[];
extern const size_t m68k_scalar_isa_count;
unsigned anvil_m68k_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);

/* Printer facts the allocation needs (asm/gas.c). */
bool anvil_m68k_annotate_printer(anvil_mir_func_t *mir);
bool anvil_m68k_mark_registerless(anvil_mir_func_t *mir);
/* Whether GNU as reads `name` in an operand as another symbol with a size:
 * its last dot-separated part is one letter b, w, l or s (any case); `x.w`
 * addresses x as an absolute short word, `x.b` and `x.s` are refused.
 * Such a name is printed in quotes (anvil_gnu_symbol_spelling). */
bool m68k_size_suffixed_name(const char *name);
/* anvil_mir_keeps_flags_fn of the printer (`user` unused; before
 * allocation no move has an address register yet). */
bool m68k_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
/* anvil_mir_tests_result_fn of the printer: a 32-bit add, subtract, and,
 * or or xor into a data register sets Z and N from its result (into an
 * address register it sets nothing, and the compare prints). */
bool m68k_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
bool anvil_m68k_address_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend);

anvil_error_t anvil_m68k_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);
anvil_error_t anvil_m68k_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);

#endif
