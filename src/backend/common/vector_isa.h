/* A target's vector instructions as data.  One table per backend lists, for
 * each IR lane operation it can run, the lane width, lane kind and operand
 * shape it covers, the CPU features it needs, its cost and its mnemonic.
 * The same table answers the cost hook (IR side), MIR legality and the
 * printer, so the three never disagree. */
#ifndef ANVIL_BACKEND_VECTOR_ISA_H
#define ANVIL_BACKEND_VECTOR_ISA_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"

#include <stdbool.h>
#include <stddef.h>

/* A width bit: 8 << k bits, for register classes (mir_legal.h) and the
 * vector widths a table row covers. */
#define ANVIL_MIR_WIDTH(bits)                                                                                                       \
    ((uint8_t)((bits) == 8     ? 1                                                                                                  \
               : (bits) == 16  ? 2                                                                                                  \
               : (bits) == 32  ? 4                                                                                                  \
               : (bits) == 64  ? 8                                                                                                  \
               : (bits) == 128 ? 16                                                                                                 \
               : (bits) == 256 ? 32                                                                                                 \
               : (bits) == 512 ? 64                                                                                                 \
                               : 0))

/* The widest vector a row may cover. */
#define ANVIL_VECTOR_ISA_MAX_BITS 512

typedef enum {
    ANVIL_VECTOR_LANES_ANY,    /* loads, stores: any element type */
    ANVIL_VECTOR_LANES_INT,
    ANVIL_VECTOR_LANES_FP
} anvil_vector_lane_kind_t;

typedef struct {
    anvil_op_t operation;
    unsigned lane_bits;              /* 8, 16, 32, 64; 0: any width */
    anvil_vector_lane_kind_t lanes;
    anvil_vector_shape_t shape;
    anvil_cpu_features_t features;   /* all required */
    unsigned cost;
    const char *mnemonic;
    /* The vector widths (ANVIL_MIR_WIDTH bits) the row's form covers; 0
     * on rows for single values. */
    uint8_t widths;
    /* How the printer forms the row: ANVIL_VECTOR_FORM_PLAIN, the mnemonic
     * applied to the operands, or one of the target's own sequences (its
     * printer's enumeration), for which the mnemonic names the sequence's
     * characteristic instruction. */
    unsigned form;
} anvil_vector_isa_t;

#define ANVIL_VECTOR_FORM_PLAIN 0u

/* What one vector operation asks of the table. */
typedef struct {
    anvil_op_t operation;
    unsigned lane_bits;
    bool floating;
    anvil_vector_shape_t shape;
    unsigned vector_bits;   /* the vectors' width; 0 on single values */
} anvil_vector_key_t;

/* The entry for `key` usable with `features`, or NULL. */
const anvil_vector_isa_t *anvil_vector_isa_find(const anvil_vector_isa_t *table, size_t count, const anvil_vector_key_t *key,
                                                anvil_cpu_features_t features);

/* The cost hook over a table: 0 unless the table covers `operation` and
 * `shape` on `type` (a vector of a width some row covers, or a scalar for
 * the scalar shape) with the context's CPU. */
unsigned anvil_vector_isa_cost(const anvil_vector_isa_t *table, size_t count, anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type,
                               anvil_vector_shape_t shape);

/* The preferred_vector_bytes hook over a table: the widest vector of
 * `element` lanes (two at least) a load row covers with the context's CPU,
 * in bytes; 0 when none does.  Whether each operation runs at that width
 * is the cost hook's answer. */
size_t anvil_vector_isa_widest_bytes(const anvil_vector_isa_t *table, size_t count, anvil_ctx_t *ctx, anvil_type_t *element);

/* The vector widths (ANVIL_MIR_WIDTH bits) the table's load rows cover with
 * `features`: the widths of vector registers MIR may hold. */
uint8_t anvil_vector_isa_load_widths(const anvil_vector_isa_t *table, size_t count, anvil_cpu_features_t features);

/* The key of MIR VECTOR or SCALAR instruction `index`: FP lanes for FP
 * operations and splats of an FPR scalar; UNIFORM when a non-splat's last
 * use is scalar; SCALAR for the scalar opcode; BSWAP in the LOAD or STORE
 * shape for a byte-reversed access.  A VECTOR instruction's vectors are its
 * widest operands. */
bool anvil_vector_mir_key(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_vector_key_t *key);

/* Whether `vreg`, used by instruction `index`, is a lane mask (each lane
 * all ones or zero) by every definition: a vector comparison, an
 * AND/OR/XOR of masks, a copy of one, or a splat of all ones or zero.  A
 * printer may then reduce it with a shorter idiom. */
bool anvil_vector_mir_is_mask(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg);

/* Whether MIR instruction `index` may touch a vreg of one of the widths in
 * `vector_widths` (ANVIL_MIR_WIDTH bits: vectors held in registers of the
 * general FP class): only vector operations, accesses, copies, spill code
 * and keep-alives do.  True when none of its operands is one. */
bool anvil_vector_mir_operands_legal(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, uint8_t vector_widths);

/* An integer lane compare `op` from the equality and greater-than compares
 * (signed or logical) a vector unit has: *swap exchanges the operands (a <
 * b is b > a), *complement inverts the result (!= of ==, >= of <, <= of
 * >). */
void anvil_vector_compare_from_eq_gt(anvil_op_t op, bool *swap, bool *complement);

/* The most rotations anvil_vector_fold_steps returns. */
enum { ANVIL_VECTOR_FOLD_STEPS_MAX = 4 };

/* A horizontal reduction of a 16-byte vector by folds: the vector combined
 * with itself rotated by half its bytes, then the running value with itself
 * moved by 4, 2 and 1 bytes, down to the lane width (a rotation leaves the
 * result in every lane, a shuffle or shift at least in the first).  Fills
 * `bytes` with the distances in order and returns their number;
 * `halves_only` stops after the first (a lane mask, whose OR any doubleword
 * shows). */
size_t anvil_vector_fold_steps(unsigned lane_bits, bool halves_only, unsigned bytes[ANVIL_VECTOR_FOLD_STEPS_MAX]);

/* Appends "\tMNEMONIC r0, r1, ..." for a three-address target, the
 * destination first; false when an operand name is missing (count <= 4). */
bool anvil_vector_isa_print(anvil_strbuf_t *code, const char *mnemonic, const char *const *operands, size_t count);

/* The table entry MIR VECTOR, SCALAR or byte-reversed access `index` needs,
 * or NULL. */
const anvil_vector_isa_t *anvil_vector_isa_for_mir(const anvil_vector_isa_t *table, size_t count, const anvil_mir_func_t *mir, size_t index,
                                                   const anvil_mir_instr_info_t *info, anvil_cpu_features_t features);

#endif
