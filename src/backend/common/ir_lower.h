/* IR-to-MachineIR lowering decisions shared by the backends: which MIR form
 * an IR vector operation, or a scalar one the target's operation table
 * prices, takes (the target's costs decide whether it has one), and which
 * casts leave a value unchanged.  Each backend still lowers operands and
 * records results its own way. */
#ifndef ANVIL_BACKEND_IR_LOWER_H
#define ANVIL_BACKEND_IR_LOWER_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_machine.h"
#include "aggregate_mir.h"
#include "lower_map.h"
#include "decimal_mir.h"
#include "wide_mir.h"

#include <stdbool.h>
#include <stdint.h>

/* select_classes of a target whose MIR SELECT takes every class. */
#define ANVIL_IR_SELECT_EVERY_CLASS (~0u)

/* The most operands a lane operation has (select: mask, then, else). */
enum { ANVIL_VECTOR_MAX_USES = 3 };

typedef struct {
    anvil_op_t operation;   /* the MIR VECTOR or SCALAR instruction's ir_op */
    anvil_fcmp_pred_t predicate;  /* FCMP */
    unsigned lane_bits;     /* its imm: the lane width, or a scalar's width */
    size_t num_uses;
    bool supported;         /* the target's vector costs accept it */
    bool scalar;            /* MIR SCALAR: the operation on single values */
    unsigned widening;      /* ACCUM_*: lanes of the last operand per result lane */
    anvil_vector_shape_t shape;  /* a lane conversion's: LANES, WIDEN_LOW, WIDEN_HIGH or NARROW */
} anvil_vector_mir_form_t;

/* False when `instr` is neither a lane-wise vector operation (vector loads
 * and stores lower as plain accesses of the vector's width) nor a scalar one the target
 * prices in the scalar shape (FMA, FSQRT); otherwise its MIR form, with
 * `supported` false when the target cannot run the vector form.  A shift by
 * a scalar amount is the UNIFORM shape: every lane shifts by that one
 * count.  A lane conversion (a cast between vectors, WIDEN_LOW/HIGH,
 * NARROW) is a VECTOR instruction of the cast's operation with the
 * result's lane width. */
bool anvil_vector_mir_form(anvil_ctx_t *ctx, const anvil_instr_t *instr, anvil_vector_mir_form_t *form);

/* Appends the form's instruction defining `def` from the lowered operands
 * `uses` (form->num_uses of them); false when the form is unsupported or a
 * vreg is missing. */
bool anvil_vector_mir_emit(anvil_mir_func_t *mir, const anvil_vector_mir_form_t *form, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses);

/* The state every backend's IR-to-MIR lowering shares, the first member of
 * its own lowering state (so a hook may cast it back): the function being
 * lowered, its MachineIR, what each IR value and block became
 * (lower_map.h), and the edge blocks made for PHI copies. */
typedef struct anvil_ir_lower anvil_ir_lower_t;
struct anvil_ir_lower {
    anvil_func_t *func;
    anvil_mir_func_t *mir;
    anvil_lower_map_t values;
    anvil_lower_map_t addresses;
    anvil_lower_map_t blocks;
    size_t num_edge_blocks;
    /* A new vreg of the register class, width and signedness the target
     * gives `type` (NO_VREG for a type it cannot hold). */
    anvil_mir_vreg_t (*vreg_for_type)(anvil_ir_lower_t *lower, anvil_type_t *type);
    /* The parameters' registers, at the entry, by the target's ABI. */
    bool (*lower_params)(anvil_ir_lower_t *lower);
    /* What anvil_ir_lower_instr leaves to the target: calls, returns,
     * VA_START and atomics (false for anything it does not lower). */
    bool (*target_instr)(anvil_ir_lower_t *lower, anvil_instr_t *instr);
    /* Whether an access of `access_bytes` takes `displacement` (NULL:
     * any); one that does not reaches its address through a register of
     * its own. */
    bool (*displacement_fits)(const anvil_ir_lower_t *lower, int64_t displacement, size_t access_bytes);
    /* Word-pair targets (NULL on the others): whether values of `type`
     * travel as a pair of words, each such value's pair, the 64-bit
     * constants bitcasts pass on (materialized at each use, like the
     * constants themselves), and the run-time helper calls of 64-bit
     * operations. */
    bool (*pair_type)(const anvil_ir_lower_t *lower, anvil_type_t *type);
    anvil_lower_map_t pairs;
    anvil_lower_map_t constants;
    anvil_wide_target_t wide;
    /* A CPU without an FPU: a float lives in a general register, a double
     * in a pair (vreg_for_type, pair_type), and the floating operations
     * call the run-time library (wide.helpers, anvil_ir_lower_soft_float). */
    bool soft_float;
    /* Register classes (bit per anvil_mir_reg_class_t) in which the
     * target's MIR SELECT picks a value; a select in another class
     * branches. */
    unsigned select_classes;
    /* Classes whose MIR SELECT branches around a copy unless an FP compare
     * right before feeds it (anvil_mir_fp_select; it may branch then too).
     * There a scalar FP select by another condition with a constant arm
     * branches in the lowering, the constant, which no target takes without
     * a register, built in its arm's block: on its own path, not ahead of
     * the branch on both. */
    unsigned fp_compare_select_classes;
    /* The narrowest width a binary operation computes at (narrower
     * operands are extended to it; 0: any width). */
    unsigned narrowest_operation_bits;
    unsigned pointer_bits;
    /* The stack's alignment (the ABI descriptor's): the most a frame
     * object is aligned to. */
    unsigned stack_alignment;
    /* The frame slot the function's decimal operations share (they never
     * overlap; -1 until one needs it: anvil_ir_lower_decimal_area). */
    int decimal_area;
    /* BSWAPs folded into loads and stores (anvil_ir_plan_reversed_accesses):
     * each access with its BSWAP, and each such BSWAP. */
    anvil_lower_map_t reversed;
    /* Parameters narrower than the word their ABI has the caller extend
     * them to, read from memory as that word (anvil_ir_record_incoming_word):
     * each such parameter's word.  Not a fact on the narrowed vreg (as
     * anvil_mir_set_vreg_extended is for a register parameter): the word's
     * own vreg, the INCOMING_STACK_ARG's result, is what an argument passed
     * on in place must be (anvil_mir_optimize_before_allocation). */
    anvil_lower_map_t incoming_words;
    /* GEP indices x << c the GEP scales x for instead
     * (anvil_ir_plan_shifted_indices). */
    anvil_lower_map_t shifted_indices;
    /* Sibling calls: whether the function may make them
     * (anvil_func_makes_sibling_calls), the bytes of its incoming
     * stack-argument area (lower_params records them; a callee's stack
     * arguments must fit there), and the return the last one replaced,
     * which is not lowered. */
    bool sibling_calls;
    int64_t incoming_stack_bytes;
    const anvil_instr_t *sibling_exit;
    /* The function's CFG and branch profile while it is lowered. */
    const anvil_opt_cfg_t *cfg;
    const anvil_branch_profile_t *profile;
};

/* The probability that `terminator` (a BR_COND or SWITCH being lowered)
 * takes its successor `successor` (anvil_terminator_successor_count
 * numbers them); 0 when not known. */
uint32_t anvil_ir_successor_probability(const anvil_ir_lower_t *lower, const anvil_instr_t *terminator, size_t successor);

/* The bytes of each word of a pair. */
enum { ANVIL_IR_PAIR_WORD_BYTES = 4 };

/* Records that the parameter `value` arrived in memory as `word`, the
 * whole word its ABI has the caller extend it to by its type. */
bool anvil_ir_record_incoming_word(anvil_ir_lower_t *lower, const anvil_value_t *value, anvil_mir_vreg_t word);
/* `value`, lowered to `src`, extended to `bits` by `sign` as the ABI hands
 * it on (an argument, a result): the word it arrived in when recorded at
 * that width and signedness (the same image, no instruction), else a new
 * extension (NO_VREG on failure). */
anvil_mir_vreg_t anvil_ir_abi_extend(anvil_ir_lower_t *lower, const anvil_value_t *value, anvil_mir_vreg_t src, uint16_t bits, bool sign);

/* Whether values of `type` travel as a word pair. */
bool anvil_ir_is_pair(const anvil_ir_lower_t *lower, anvil_type_t *type);
/* A pair-type value's pair where the code being emitted reads it (a
 * constant materialized there). */
bool anvil_ir_value_pair(anvil_ir_lower_t *lower, anvil_value_t *value, anvil_wide_pair_t *pair);
/* The registers holding `value` where the code being emitted reads it:
 * one, or a word pair (high word first). */
bool anvil_ir_value_regs(anvil_ir_lower_t *lower, anvil_value_t *value, anvil_mir_vreg_t regs[2], size_t *count);
/* New registers for `value` (one, or a pair, high word first), and the
 * record that `value` is in them. */
bool anvil_ir_result_regs(anvil_ir_lower_t *lower, const anvil_value_t *value, anvil_mir_vreg_t regs[2], size_t *count);
bool anvil_ir_record_regs(anvil_ir_lower_t *lower, const anvil_value_t *value, const anvil_mir_vreg_t regs[2], size_t count);
/* The registers of every PHI result, made before any block is lowered
 * (an edge copy may reach a PHI before its block). */
bool anvil_ir_prepare_phis(anvil_ir_lower_t *lower);
/* A new 8-bit vreg for a boolean (a compare's result). */
anvil_mir_vreg_t anvil_ir_bool_vreg(anvil_ir_lower_t *lower);
/* An i1 in `def` from the low bit of the integer `value`. */
bool anvil_ir_low_bit(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, anvil_mir_vreg_t def);

/* The function `lower->func` in a new MIR function (NULL on failure): its
 * blocks, the parameters (lower_params), the PHI registers, then each
 * instruction in the layout order (anvil_ir_lower_instr), annotated with
 * its memory access and call effects.  The lowering's maps are freed. */
anvil_mir_func_t *anvil_ir_lower_function(anvil_ir_lower_t *lower);
/* One instruction: the shared forms (vector, word-pair, binary, unary and
 * conversion operations, stack objects, addresses, SELECT, loads, stores,
 * branches, switches), the target_instr hook for the rest. */
bool anvil_ir_lower_instr(anvil_ir_lower_t *lower, anvil_instr_t *instr);
/* An atomic operation as one MIR ATOMIC instruction (the last added):
 * its operands as uses, its result as the definition; refused (an error
 * on the context) for a value in a register pair (pair_type). */
bool anvil_ir_lower_atomic(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* An access instruction at `displacement` from its address (the last
 * use). */
bool anvil_ir_add_access(anvil_ir_lower_t *lower, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t *uses, size_t num_uses, int64_t displacement);
/* SELECT: per word, the target's MIR SELECT in the classes it selects in
 * a register, a branch to copies in either arm otherwise. */
bool anvil_ir_lower_select(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* defs[w] = cond ? then_regs[w] : else_regs[w] for `words` words, by the
 * target's MIR SELECT, or by branching (lowering then continues in a new
 * block of IR block `parent`). */
bool anvil_ir_select_words(anvil_ir_lower_t *lower, const anvil_block_t *parent, anvil_mir_vreg_t cond, const anvil_mir_vreg_t *then_regs,
                           const anvil_mir_vreg_t *else_regs, const anvil_mir_vreg_t *defs, size_t words);
/* The image of the double `value` (a floating register) in a new word pair,
 * the high word carrying the signedness `is_unsigned` gives, through a frame
 * object in the target's byte order; and back, from `words` into `value`. */
bool anvil_ir_fp_to_words(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, bool is_unsigned, anvil_wide_pair_t *words);
bool anvil_ir_words_to_fp(anvil_ir_lower_t *lower, anvil_wide_pair_t words, anvil_mir_vreg_t value);
/* Whether `instr` is an operation, conversion, load or store on word
 * pairs, which anvil_ir_lower_pair_instr lowers through the 64-bit
 * legalizer (wide_mir.h), loads and stores word by word in the target's
 * byte order. */
bool anvil_ir_pair_instr(const anvil_ir_lower_t *lower, const anvil_instr_t *instr);
bool anvil_ir_lower_pair_instr(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* Whether `instr` is a floating-point operation, compare, conversion or
 * bitcast of a soft-float target, which anvil_ir_lower_soft_float lowers
 * to the run-time routines (ir_lower_soft_float.c). */
bool anvil_ir_soft_float_instr(const anvil_ir_lower_t *lower, const anvil_instr_t *instr);
bool anvil_ir_lower_soft_float(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* Whether `compare` is an integer compare of word pairs that only the
 * conditional branch right after it reads: it is not computed, and
 * anvil_ir_lower_pair_branch lowers that branch as branches on the high
 * words, then the low words (anvil_wide_compare_tests), instead of
 * combining flags into a boolean. */
bool anvil_ir_pair_branch_compare(const anvil_ir_lower_t *lower, const anvil_instr_t *compare);
bool anvil_ir_lower_pair_branch(anvil_ir_lower_t *lower, const anvil_instr_t *branch);

/* `value` in a register where the code being emitted reads it: the vreg it
 * was lowered to, or, materialized at each use (a register from the first
 * use need not dominate the others), a constant address's base plus its
 * offset, a constant (an FP one by its bits), a string literal's, a
 * relocated constant's, a function's or a global's address. */
anvil_mir_vreg_t anvil_ir_lower_value(anvil_ir_lower_t *lower, anvil_value_t *value);
/* `base` + `offset` in a new pointer-wide vreg (`base` itself for 0). */
bool anvil_ir_add_offset(anvil_ir_lower_t *lower, anvil_mir_vreg_t base, int64_t offset, anvil_mir_vreg_t *result);
/* The address of `symbol` in a new pointer-wide vreg, through the GOT
 * where the relocation model requires it for `source`. */
anvil_mir_vreg_t anvil_ir_symbol_address(anvil_ir_lower_t *lower, const char *symbol, const anvil_value_t *source);
/* Marks the last instruction (it names `source`, a global or function) to
 * reach it through the GOT/TOC where the relocation model requires. */
bool anvil_ir_mark_symbol(anvil_ir_lower_t *lower, const anvil_value_t *source);
/* Marks the last instruction, a call of a run-time helper, to go through
 * the PLT whenever the code is position-independent. */
bool anvil_ir_mark_helper_call(anvil_ir_lower_t *lower);

/* Control flow, the same on every target.  An edge into a block with PHIs
 * carries their values as one parallel copy: on an unconditional branch in
 * the branching block itself, on a conditional one or a switch case in a
 * block of its own made for the edge (anvil_ir_edge_target, which leaves
 * the current block as it was).  Switches from ANVIL_SWITCH_TREE_MIN_CASES
 * constant cases on a one-register selector take the shared compare tree,
 * smaller ones a chain of compares. */
anvil_mir_block_t anvil_ir_edge_target(anvil_ir_lower_t *lower, anvil_block_t *from, anvil_block_t *to);
/* A new MIR block named after `from` and `what`; the current block stays. */
anvil_mir_block_t anvil_ir_new_block(anvil_ir_lower_t *lower, const anvil_block_t *from, const char *what);
bool anvil_ir_lower_branch(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
bool anvil_ir_lower_cond_branch(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
bool anvil_ir_lower_switch(anvil_ir_lower_t *lower, const anvil_instr_t *instr);

/* CTPOP, CTLZ, CTTZ and BSWAP of an integer (one register or a word
 * pair), in the target's SCALAR forms where its table prices the width,
 * built from other forms and the generic sequences otherwise
 * (ir_lower_bits.c). */
bool anvil_ir_bit_instr(const anvil_instr_t *instr);
bool anvil_ir_lower_bit_instr(anvil_ir_lower_t *lower, const anvil_instr_t *bit);
/* The de Bruijn lookup of a `bits`-bit trailing count (32 or 64,
 * ANVIL_BIT_ROUTE_TABLE): returns the multiplier m and fills `table`, a
 * string of `bits` bytes, where for x != 0 the byte at
 * ((x & -x) * m mod 2^bits) >> *shift (bits - log2(bits)) is x's count
 * plus one. */
enum { ANVIL_IR_TRAILING_TABLE_BYTES = 65 };
uint64_t anvil_ir_trailing_table(unsigned bits, char table[ANVIL_IR_TRAILING_TABLE_BYTES], unsigned *shift);
/* Records which BSWAPs fold into accesses: one of a 32- or 64-bit load
 * nothing else reads, or whose result is read only by a store writing it,
 * where the target prices BSWAP in the LOAD or STORE shape. */
bool anvil_ir_plan_reversed_accesses(anvil_ir_lower_t *lower);
/* The BSWAP a load or store performs as a byte-reversed access, or NULL. */
const anvil_instr_t *anvil_ir_reversed_access(const anvil_ir_lower_t *lower, const anvil_instr_t *access);

/* Records the GEP indices computed as x << c (a constant c), as wide as a
 * pointer, in the GEP's block, that nothing else reads: the GEP scales x by
 * 2^c more instead of reading the shift. */
bool anvil_ir_plan_shifted_indices(anvil_ir_lower_t *lower);

/* Frees what anvil_ir_lower_t owns (the maps). */
void anvil_ir_lower_destroy(anvil_ir_lower_t *lower);

/* A GPR value at `bits`: itself, or a new vreg truncated or extended by
 * its own signedness; NO_VREG for any other class. */
anvil_mir_vreg_t anvil_ir_resize(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, uint16_t bits);
/* A GPR value at the pointer width, extended by `sign_extend` (an index)
 * or truncated. */
anvil_mir_vreg_t anvil_ir_pointer_width(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, bool sign_extend);
/* GPR operands of a binary operation resized to its result's width. */
bool anvil_ir_match_operand_sizes(anvil_ir_lower_t *lower, anvil_mir_vreg_t *lhs, anvil_mir_vreg_t *rhs, anvil_mir_vreg_t def);
/* An integer `value` at the address width, extended by `sign_extend` (a
 * word pair by its low word). */
anvil_mir_vreg_t anvil_ir_address_word(anvil_ir_lower_t *lower, anvil_value_t *value, bool sign_extend);
/* ALLOCA: a frame slot of the allocated type's size and alignment (capped
 * at the stack's), or, with an element count, a dynamic allocation of
 * count elements. */
bool anvil_ir_lower_alloca(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* STACK_SAVE and STACK_RESTORE, whose MIR operations the printers emit. */
bool anvil_ir_lower_stack_extent(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* GEP and STRUCT_GEP from their base pointer in a register: a constant
 * address is recorded as base + offset (the accesses take the offset as
 * their displacement); a variable index adds its scaled value (a 64-bit
 * index on a word-pair target by its low word, the address's width), the
 * constant parts summed into one offset. */
bool anvil_ir_lower_gep(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
bool anvil_ir_lower_struct_gep(anvil_ir_lower_t *lower, const anvil_instr_t *instr);
/* The register and displacement a load or store of `access_bytes` through
 * `pointer` uses; for accesses spanning `span` bytes past the first, a
 * displacement the target does not take at both ends is added to the
 * register instead. */
bool anvil_ir_lower_memory_address(anvil_ir_lower_t *lower, anvil_value_t *pointer, size_t access_bytes, anvil_mir_vreg_t *base, int64_t *displacement);
bool anvil_ir_access_address(anvil_ir_lower_t *lower, anvil_value_t *pointer, int64_t span, size_t access_bytes, anvil_mir_vreg_t *base,
                             int64_t *displacement);

/* The MIR opcode of an IR operation: two operands (integer and FP
 * arithmetic, shifts, compares), one (negations, NOT, FABS), or a
 * conversion; false for any other operation. */
bool anvil_ir_binary_op(anvil_op_t op, anvil_mir_opcode_t *mir_op);
bool anvil_ir_unary_op(anvil_op_t op, anvil_mir_opcode_t *mir_op);
bool anvil_ir_cast_op(anvil_op_t op, anvil_mir_opcode_t *mir_op);

/* A call's direct target: the function's or function global's symbol
 * (NULL: an indirect call), and whether there is one (the callee's
 * function type: anvil_sem_callee_func_type). */
const char *anvil_ir_call_symbol(const anvil_value_t *callee);
bool anvil_ir_call_is_direct(const anvil_value_t *callee);

/* Sibling calls, decided while a call is lowered.  The return a sibling
 * call of `call` replaces, or NULL when the call cannot be one: the
 * function may make them (sibling_calls), the call passes no argument by
 * value or result pointer, and the return right after it (NOPs aside)
 * returns its result, or nothing (a result the callee leaves is then
 * ignored).  Codegen preparation moved returns reached by a branch into
 * such calls' blocks (anvil_opt_prepare_codegen).  The target adds its ABI's rules: the
 * conventions agree, the stack arguments fit (anvil_ir_sibling_args_fit),
 * the callee can be reached without this frame, a result left for a
 * function returning nothing is harmless. */
const anvil_instr_t *anvil_ir_sibling_exit(const anvil_ir_lower_t *lower, const anvil_instr_t *call);
/* Whether the bytes the stack arguments added from instruction `first`
 * store, and `reserved` bytes from the area's start the callee may use
 * besides them, fit the function's incoming stack-argument area. */
bool anvil_ir_sibling_args_fit(const anvil_ir_lower_t *lower, size_t first, int64_t reserved);

/* A BYVAL parameter the caller left in the incoming stack-argument area,
 * `offset` bytes in: the object is the caller's copy, read in place, when
 * the function only reads it (anvil_memory_only_read) and the area, which
 * starts aligned to the stack (stack_alignment), aligns it to the type's
 * alignment `align`.  Then *object receives the address (a word of
 * `target`) of an incoming frame slot over those bytes; otherwise it
 * stays ANVIL_MIR_NO_VREG and the lowerer copies the argument into an
 * object of its own.  False on allocation failure.  Nothing else writes
 * the area: a function with by-value parameters makes no sibling call
 * (anvil_func_frame_reusable), whose stack arguments would. */
bool anvil_ir_byval_in_place(anvil_ir_lower_t *lower, const anvil_value_t *param, size_t size, size_t align, int64_t offset,
                             anvil_agg_target_t target, anvil_mir_vreg_t *object);
/* Ends the CALL just added (without a result) as a sibling call replacing
 * `exit`: it and the stack arguments from instruction `first` are marked
 * (anvil_mir_set_instr_tail) and the RET follows, with `ret_imm` when
 * `has_ret_imm` (the target's return immediate). */
bool anvil_ir_finish_sibling_call(anvil_ir_lower_t *lower, const anvil_instr_t *exit, size_t first, bool has_ret_imm, int64_t ret_imm);

/* The MIR block lowering IR `block` (the function's first block reuses the
 * MIR entry), cold like it. */
anvil_mir_block_t anvil_mir_block_for(anvil_mir_func_t *mir, const anvil_block_t *block, bool first);

/* A cast whose result is its operand's value in the same register: a
 * pointer reinterpreted as another pointer. */
bool anvil_cast_keeps_value(const anvil_instr_t *instr);

/* The function's decimal scratch area, a frame slot of `area_bytes` at the stack's alignment made on first use; -1 on
 * a failure. */
int anvil_ir_lower_decimal_area(anvil_ir_lower_t *lower, size_t area_bytes);
/* An ANVIL_MIR_OP_DECIMAL in place of `call`, a call of decimal routine `routine` on `operands` (decimal_mir.h): its
 * operands' addresses (and from_int's integer) as uses, the decimal area of `area_bytes` and a def of the call's
 * result, which must take one register.  False on a failure; the caller sets the instruction's scratch registers
 * after it. */
bool anvil_ir_lower_decimal(anvil_ir_lower_t *lower, anvil_instr_t *call, anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands,
                            size_t area_bytes);

#endif
