/* Conditions: when a branch, select or boolean that reads a compare holds.
 * A compare ends in one of four outcomes, its first operand less than,
 * greater than or equal to the second, or (FP) unordered with it; a
 * condition is the set of outcomes it holds for, in the order the compare
 * reads (signed, unsigned or FP).  The inverse is the complement among the
 * outcomes the order has, the swap (operands exchanged) exchanges less and
 * greater.
 *
 * A target describes the conditions its flags (condition register field,
 * condition code) decide in one test as a table of codes: a code's name,
 * the outcomes it holds for and the orders it reads them in, and a value of
 * the target's own (a mask, a bit).  The helpers find the one or two codes
 * a condition needs and lay out the branches that test them. */
#ifndef ANVIL_BACKEND_MIR_COND_H
#define ANVIL_BACKEND_MIR_COND_H

#include "mir_isel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { ANVIL_MIR_OUTCOME_LT = 1, ANVIL_MIR_OUTCOME_GT = 2, ANVIL_MIR_OUTCOME_EQ = 4, ANVIL_MIR_OUTCOME_UN = 8 };
/* Short names for the backends' condition-code tables. */
enum { MIR_LT = ANVIL_MIR_OUTCOME_LT, MIR_GT = ANVIL_MIR_OUTCOME_GT, MIR_EQ = ANVIL_MIR_OUTCOME_EQ, MIR_UN = ANVIL_MIR_OUTCOME_UN };

typedef enum { ANVIL_MIR_ORDER_SIGNED, ANVIL_MIR_ORDER_UNSIGNED, ANVIL_MIR_ORDER_FP } anvil_mir_order_t;

/* The orders a code reads its outcomes in, as a bit set. */
enum {
    ANVIL_MIR_ORDERS_SIGNED = 1u << ANVIL_MIR_ORDER_SIGNED,
    ANVIL_MIR_ORDERS_UNSIGNED = 1u << ANVIL_MIR_ORDER_UNSIGNED,
    ANVIL_MIR_ORDERS_INTEGER = ANVIL_MIR_ORDERS_SIGNED | ANVIL_MIR_ORDERS_UNSIGNED,
    ANVIL_MIR_ORDERS_FP = 1u << ANVIL_MIR_ORDER_FP
};

typedef struct {
    uint8_t outcomes;
    uint8_t order; /* anvil_mir_order_t */
} anvil_mir_cond_t;

/* The condition of compare `op` (CMP reads as !=; FCMP's predicate is
 * `imm`). */
bool anvil_mir_cond_of(anvil_mir_opcode_t op, int64_t imm, anvil_mir_cond_t *cond);
/* The condition of compare instruction `index`: an integer compare of FP
 * registers reads as IEEE's (!= holds for unordered operands, the others
 * do not). */
bool anvil_mir_cond_of_instr(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_cond_t *cond);
/* The condition != 0 of a boolean or integer in a register, as a compare
 * with zero leaves it. */
anvil_mir_cond_t anvil_mir_cond_nonzero(void);
/* The condition of the integer compare `op` (anvil_mir_cond_of), != 0 for
 * any other opcode. */
anvil_mir_cond_t anvil_mir_cond_of_compare(anvil_mir_opcode_t op);
/* The integer compare opcode whose condition is `cond` (CMP_EQ to CMP_UGE),
 * ANVIL_MIR_OP_INVALID where none is (an FP condition, an unsigned
 * equality). */
anvil_mir_opcode_t anvil_mir_cond_compare(anvil_mir_cond_t cond);
/* Every outcome of `order`. */
uint8_t anvil_mir_cond_all(anvil_mir_order_t order);
anvil_mir_cond_t anvil_mir_cond_inverse(anvil_mir_cond_t cond);
anvil_mir_cond_t anvil_mir_cond_swapped(anvil_mir_cond_t cond);
/* An integer order condition against the constant `c` (a compare of
 * `bits` bits) as the same test against the adjacent constant: x < c is
 * x <= c - 1, x <= c is x < c + 1, x > c is x >= c + 1 and x >= c is
 * x > c - 1.  False for equality, FP and an adjacent constant that wraps;
 * `*adjacent_c` is sign-extended from `bits` in the signed order,
 * zero-extended in the unsigned one. */
bool anvil_mir_cond_adjacent(anvil_mir_cond_t cond, int64_t c, unsigned bits, anvil_mir_cond_t *adjacent, int64_t *adjacent_c);
/* Holds for every outcome, or for none: no test needed. */
bool anvil_mir_cond_always(anvil_mir_cond_t cond);
bool anvil_mir_cond_never(anvil_mir_cond_t cond);

typedef struct {
    const char *name;
    uint8_t outcomes;
    uint8_t orders; /* ANVIL_MIR_ORDERS_* */
    int16_t value;  /* the target's */
} anvil_mir_cond_code_t;

typedef struct {
    const anvil_mir_cond_code_t *codes;
    size_t count;
} anvil_mir_cond_table_t;

/* The code deciding `cond` alone; NULL when there is none. */
const anvil_mir_cond_code_t *anvil_mir_cond_code(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond);
/* The code of `code`'s inverse in `order`. */
const anvil_mir_cond_code_t *anvil_mir_cond_code_inverse(const anvil_mir_cond_table_t *table, const anvil_mir_cond_code_t *code, anvil_mir_order_t order);

/* One or two codes the condition holds exactly when one of them does: the
 * first code of the table alone, else the first pair (in table order). */
typedef struct {
    const anvil_mir_cond_code_t *code[2];
    size_t count;
} anvil_mir_cond_union_t;
bool anvil_mir_cond_union(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, anvil_mir_cond_union_t *out);

/* How `cond`, or its inverse (*inverted), is one or two codes' union,
 * preferring one code: a select or boolean reads the result that way
 * round.  False when neither is. */
bool anvil_mir_cond_decide(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, anvil_mir_cond_union_t *out, bool *inverted);

/* A select of arm `taken` (1: then, 2: else) where one of `codes` holds,
 * of the other arm elsewhere, as conditional moves into the destination:
 * the first `skips` codes branch past the rest (the destination already
 * holds `taken`), then each remaining code is one conditional move
 * (destination = code ? taken : the other arm for the first, itself
 * after), or with none remaining the destination takes the other arm.
 * `dst_arms`: the arms in the destination's register (bit 0 then, bit 1
 * else); `avoid`: an arm that is never `taken` (an immediate a conditional
 * move cannot read; 0: none).  Two codes with the destination holding
 * `taken` alone: a branch on the first, a move on the second. */
typedef struct {
    unsigned taken;
    const anvil_mir_cond_code_t *codes[2];
    size_t count;
    size_t skips;
} anvil_mir_select_plan_t;
bool anvil_mir_select_plan(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, unsigned dst_arms, unsigned avoid, anvil_mir_select_plan_t *plan);

/* Whether a compare should exchange its operands so that the table decides
 * its condition in fewer codes. */
bool anvil_mir_cond_prefers_swap(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond);

/* A conditional branch to `true_block` on `cond`, else to `false_block`,
 * from `current` (layout targets: anvil_mir_layout_target): up to two
 * conditional branches, each on a code to a block, then an unconditional
 * jump (ANVIL_MIR_NO_BLOCK where the next block in the layout is the one
 * left).  A condition that always or never holds is the jump alone. */
typedef struct {
    const anvil_mir_cond_code_t *code[2];
    anvil_mir_block_t target[2];
    size_t steps;
    anvil_mir_block_t jump;
} anvil_mir_branch_plan_t;
bool anvil_mir_cond_branch_plan(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, const anvil_mir_layout_t *layout, anvil_mir_block_t current,
                                anvil_mir_block_t true_block, anvil_mir_block_t false_block, anvil_mir_branch_plan_t *plan);

/* A branch on a test with an inverse form (a register compared with zero,
 * a bit, a counter): on the inverse to `false_block` when the true block
 * comes next, else on the test to `true_block` and a jump (`jump`,
 * ANVIL_MIR_NO_BLOCK where it falls through). */
typedef struct {
    bool inverted;
    anvil_mir_block_t target;
    anvil_mir_block_t jump;
} anvil_mir_layout_branch_t;
void anvil_mir_layout_branch(const anvil_mir_layout_t *layout, anvil_mir_block_t current, anvil_mir_block_t true_block, anvil_mir_block_t false_block,
                             anvil_mir_layout_branch_t *branch);

/* A lane-wise FP compare from the target's lane compares (`compares`,
 * operands swapped where a code's value is nonzero): one or two of them,
 * combined by OR, the result complemented when `invert` (where that takes
 * fewer instructions, or the compares hold no unordered outcome). */
typedef struct {
    anvil_mir_cond_union_t compares;
    bool invert;
    bool constant; /* FALSE or TRUE: no compare, every lane `invert` */
} anvil_mir_vector_fcmp_t;
bool anvil_mir_vector_fcmp(const anvil_mir_cond_table_t *compares, anvil_fcmp_pred_t pred, anvil_mir_vector_fcmp_t *plan);
/* The same for an FP condition. */
bool anvil_mir_vector_fcmp_of(const anvil_mir_cond_table_t *compares, anvil_mir_cond_t cond, anvil_mir_vector_fcmp_t *plan);

/* An FP select reading only the FP compare right before it
 * (anvil_mir_isel_feeds_next_select), which a target may print without a
 * branch: `yes` where `cond` holds for x against y, else `no`.  A bound
 * (`bound`) is C's left > right ? left : right (`max`) or left < right ?
 * left : right, a NaN or two equal values giving right: the select picks
 * the compare's operands by an order compare.  Equal values are one value
 * but for +0 and -0, so a select that takes the other operand where they
 * are equal is a bound only when one operand is a nonzero constant; a
 * target whose maximum and minimum do not give the second operand for two
 * zeros (`exact_zeros` false) takes a bound only then.  False for arms in
 * one register where the function keeps the FP environment: the compare
 * prints, for the flags it raises. */
typedef struct {
    size_t select;
    anvil_mir_cond_t cond;
    anvil_mir_vreg_t x, y, yes, no;
    bool bound, max;
    anvil_mir_vreg_t left, right;
} anvil_mir_fp_select_t;
bool anvil_mir_fp_select(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info, bool exact_zeros, anvil_mir_fp_select_t *plan);
/* Whether a select that is no bound takes a mask form of several
 * instructions rather than a branch around one copy.  MachineIR carries
 * no branch weights, so only where each arm is already there: a constant,
 * an argument, a loaded value or one the function uses besides.  An arm
 * computed for the select alone (work if-conversion moved ahead of the
 * branch) keeps the branch, which a predictable condition makes the
 * cheaper.  A one-instruction select (a conditional move) needs no such
 * choice. */
bool anvil_mir_fp_select_mask_wanted(const anvil_mir_isel_facts_t *facts, const anvil_mir_fp_select_t *plan);
/* Whether a select form needing a temporary register from its class's
 * allocatable pool, rather than one the printer keeps aside, fits at
 * instruction `index`: the temporary is one register more than the select
 * needs (`held`, anvil_mir_class_pressure), within the `pool`.  Where it
 * does not, the branch, which needs none, stays. */
bool anvil_mir_select_temp_fits(const size_t *held, size_t index, size_t pool);
/* The one compare of `table` giving the mask of `cond` (all ones where it
 * holds), or of its complement when *inverted comes back true; NULL where
 * either takes more. */
const anvil_mir_cond_code_t *anvil_mir_fp_mask_compare(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, bool *inverted);

/* The plan printed by a target whose lane compares name their result: each
 * compare (`into_temp` for the first of two, its operands swapped where
 * the code's value is nonzero), the OR of the temporary into the result,
 * the complement; a constant plan sets every lane to `ones`. */
typedef struct {
    void (*compare)(void *user, const anvil_mir_cond_code_t *code, bool into_temp);
    void (*or_temp)(void *user);
    void (*invert)(void *user);
    void (*constant)(void *user, bool ones);
} anvil_mir_vector_fcmp_ops_t;
bool anvil_mir_vector_fcmp_emit(const anvil_mir_cond_table_t *compares, anvil_fcmp_pred_t pred, const anvil_mir_vector_fcmp_ops_t *ops, void *user);

#endif
