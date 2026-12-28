#ifndef ANVIL_OPT_LOOP_UTILS_H
#define ANVIL_OPT_LOOP_UTILS_H

#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"

/* The loop must have an outside predecessor. On success, rebuild CFG and loop
 * snapshots before further queries. Allocation failures leave live IR intact. */
anvil_block_t *anvil_opt_create_preheader(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop);
/* Every loop entered from outside gets a preheader (the canonical form
 * simplify_cfg leaves and loop_strength's late step starts from): RUN_CHANGED
 * when one was made, RUN_ERROR on allocation failure (the IR stays valid). */
anvil_pass_result_t anvil_opt_ensure_preheaders(anvil_func_t *func);
/* Whether `block` is a loop's preheader (the header's one predecessor
 * outside the loop, with one successor: src/analysis/loops.c) that would
 * leave the loop without one if its edges went straight to the header: it
 * has several predecessors, or one with another successor. */
bool anvil_opt_preheader_needed(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_block_t *block);
/* Whether the empty `block` (a branch alone) takes a loop's exit edge from
 * a block with another successor into a block with PHIs and other
 * predecessors: the loop's dedicated exit, holding that edge's PHI copies.
 * Without it the edge is critical, and the lowering's edge block lands
 * apart from the loop's code, a jump out and back on every exit. */
bool anvil_opt_exit_copies_needed(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_block_t *block);
/* A rewrite of one loop for anvil_opt_rewrite_loops: true when it rewrote
 * `loop`; on allocation failure false with *failed set. `uses` is NULL
 * unless def-use chains were asked for. */
typedef bool (*anvil_opt_loop_rewrite_t)(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops,
                                         const anvil_def_use_t *uses, size_t loop, void *state, bool *failed);
/* Offers each loop to `rewrite` until it rewrites one, then rebuilds the CFG
 * and the loop analysis (and def-use chains with `def_use`) and starts
 * again, until no loop is rewritten: every loop in one run, so the
 * pipeline's fixpoint does not take one iteration per loop. A rewrite must
 * leave its loop in a form `rewrite` takes at most a bounded number of
 * times more (an unrolled or vectorized header is marked, a loop given a
 * preheader has one). RUN_ERROR on allocation failure. */
anvil_pass_result_t anvil_opt_rewrite_loops(anvil_func_t *func, bool def_use, anvil_opt_loop_rewrite_t rewrite, void *state);
/* A rewrite of one loop for anvil_opt_each_loop that adds no block, so the
 * analysis stays valid for the loops after it. */
typedef anvil_pass_result_t (*anvil_opt_loop_visit_t)(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop,
                                                      void *state);
/* `visit` on every loop over one CFG and loop analysis: RUN_CHANGED when a
 * loop changed, RUN_ERROR as soon as one fails. */
anvil_pass_result_t anvil_opt_each_loop(anvil_func_t *func, anvil_opt_loop_visit_t visit, void *state);
/* The constant c by which `step` advances `value` (value + c, c + value,
 * value - c), 0 when it is not such a step. */
int64_t anvil_opt_constant_step(const anvil_instr_t *step, const anvil_value_t *value);

/* Partial and runtime unrolling on the context's CPU, from its loop costs
 * (anvil_cpu_loop_costs; doc/OPTIMIZATION.md, "Unroll Policy").  A
 * factor_limit is at most ANVIL_OPT_UNROLL_FACTOR_LIMIT. */
enum { ANVIL_OPT_UNROLL_FACTOR_LIMIT = 8 };
/* A block memory loop's step (src/opt/mem_lower.c): MEM_LOOP_UNITS
 * accesses of each range, taken up to ANVIL_OPT_UNROLL_FACTOR_LIMIT times;
 * loop strength reduction's streams take that many addresses, so the
 * unrolled step's accesses advance their base. */
enum { ANVIL_OPT_MEM_LOOP_UNITS = 2, ANVIL_OPT_MEM_STEP_ACCESSES = ANVIL_OPT_MEM_LOOP_UNITS * ANVIL_OPT_UNROLL_FACTOR_LIMIT };
typedef struct {
    /* Most body copies per test, a power of two (1: no unrolling). */
    unsigned factor_limit;
    /* Instructions the copies and their loop control may reach: the loop
     * buffer, or UNROLL_FETCH_BUDGET without one. */
    unsigned budget;
    /* Instructions of one iteration's loop control: a step and a branch on
     * it, or a counter branch alone. */
    unsigned control;
    /* Issue slots the loop control costs per iteration: its instructions
     * and the slots the taken branch leaves empty. */
    unsigned overhead;
} anvil_unroll_policy_t;

anvil_unroll_policy_t anvil_opt_unroll_policy(anvil_ctx_t *ctx);
/* Body copies per test for a body of `cost` instructions: the fewest at
 * which the loop control costs at most 1/UNROLL_CONTROL_SHARE of an
 * iteration and the copies span UNROLL_SMALL_SPAN instructions
 * (loop_utils.c), within the limit and the budget (1: none). */
unsigned anvil_opt_unroll_factor(const anvil_unroll_policy_t *policy, unsigned cost);

/* Whether `value` is an instruction of a block of loop `loop`. */
bool anvil_opt_in_loop(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_value_t *value);

/* A counted loop: a header of PHIs, pure instructions, an integer
 * comparison and the branch into the body or out of the loop, and one body
 * block, which branches back; the preheader ends in a branch to the
 * header.  An induction variable steps by a constant per pass: an integer
 * PHI by an add or a sub of a constant, a pointer PHI by a GEP of one
 * constant index.  The loop leaves when the comparison of one of them (a
 * pointer through its ptrtoint) with an invariant `limit` fails:
 *
 *     step +1: v < n, v u< n, v != n; v <= n, v u<= n for a constant n
 *              below the largest value
 *     step -1: v > n, v u> n, v != n; v >= n, v u>= n for a constant n
 *              above the smallest value
 *     pointer: p != e, and p u< e (p u> e) stepping up (down)
 *
 * so its trip count is known when it starts (anvil_opt_counted_trips). */
enum { ANVIL_OPT_LOOP_IV_LIMIT = 8, ANVIL_OPT_LOOP_MADE_LIMIT = 8 };

typedef struct {
    anvil_instr_t *phi, *step;
    anvil_value_t *start;
    /* Per pass: units of an integer, or elements of `element` (NULL for an
     * integer) for a pointer. */
    int64_t amount;
    anvil_type_t *element;
    int64_t bytes;              /* a pointer's bytes per pass */
} anvil_opt_loop_iv_t;

typedef struct {
    anvil_block_t *preheader, *header, *body, *exit;
    anvil_instr_t *compare;
    /* The body runs while ivs[tested] (or its ptrtoint) `stay` limit. */
    anvil_op_t stay;
    size_t tested;
    anvil_value_t *limit;
    anvil_opt_loop_iv_t ivs[ANVIL_OPT_LOOP_IV_LIMIT];
    size_t iv_count;
    size_t phi_count;           /* the header's PHIs, induction variables or not */
} anvil_opt_counted_loop_t;

bool anvil_opt_counted_loop(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, anvil_opt_counted_loop_t *counted);
/* The passes the body makes, computed where the preheader ends: a value of
 * the tested integer's type, or the pointer-wide unsigned integer for a
 * pointer, read unsigned.  Each detached instruction is appended to `made`
 * (at `*count`, at most ANVIL_OPT_LOOP_MADE_LIMIT); NULL on failure. */
anvil_value_t *anvil_opt_counted_trips(anvil_ctx_t *ctx, const anvil_opt_counted_loop_t *counted, anvil_instr_t **made, size_t *count);
/* `iv` after `passes` passes (an unsigned integer of any width), the same
 * way: start + amount * passes, modulo its width. */
anvil_value_t *anvil_opt_iv_after(anvil_ctx_t *ctx, const anvil_opt_loop_iv_t *iv, anvil_value_t *passes, anvil_instr_t **made, size_t *count);
/* Unsigned integer `value` as `type`: extended with zeros, truncated, or
 * the same bits; appended to `made` when an instruction is needed. */
anvil_value_t *anvil_opt_unsigned_as(anvil_ctx_t *ctx, anvil_value_t *value, anvil_type_t *type, anvil_instr_t **made, size_t *count);

/* loop_strength.c, after the optimization pipeline
 * (anvil_opt_prepare_codegen): pointer streams for targets whose accesses
 * advance their own base, then the counters they leave count to zero. */
anvil_pass_result_t anvil_opt_loop_strength_late(anvil_func_t *func);

#endif
