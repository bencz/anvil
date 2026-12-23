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

/* loop_strength.c, after the optimization pipeline
 * (anvil_opt_prepare_codegen): pointer streams for targets whose accesses
 * advance their own base, then the counters they leave count to zero. */
anvil_pass_result_t anvil_opt_loop_strength_late(anvil_func_t *func);

#endif
