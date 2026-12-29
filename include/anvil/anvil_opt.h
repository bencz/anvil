/*
 * ANVIL - Optimization Pass Infrastructure
 * 
 * Provides a framework for IR optimization passes that can be
 * enabled or disabled at compile time.
 */

#ifndef ANVIL_OPT_H
#define ANVIL_OPT_H

#include "anvil.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optimization levels */
typedef enum {
    ANVIL_OPT_NONE = 0,      /* No optimization (O0) */
    ANVIL_OPT_DEBUG = 1,     /* Debug-friendly optimizations (Og) - minimal IR cleanup */
    ANVIL_OPT_BASIC = 2,     /* Basic optimizations (O1) */
    ANVIL_OPT_STANDARD = 3,  /* Standard optimizations (O2) */
    ANVIL_OPT_AGGRESSIVE = 4 /* Aggressive optimizations (O3) */
} anvil_opt_level_t;

/* Individual optimization pass IDs */
typedef enum {
    ANVIL_PASS_CUSTOM = -1,      /* Sentinel required for custom passes */
    ANVIL_PASS_CONST_FOLD = 0,   /* Constant folding (O1+) */
    ANVIL_PASS_DCE,              /* Dead code elimination (O1+) */
    ANVIL_PASS_SIMPLIFY_CFG,     /* Simplify control flow graph (O2+) */
    ANVIL_PASS_STRENGTH_REDUCE,  /* Strength reduction (O2+) */
    ANVIL_PASS_COPY_PROP,        /* Copy propagation (Og+) */
    ANVIL_PASS_DEAD_STORE,       /* Dead store elimination (O2+) */
    ANVIL_PASS_LOAD_ELIM,        /* Redundant load elimination (O2+) */
    ANVIL_PASS_STORE_LOAD_PROP,  /* Store-load propagation (Og and O1; load elimination covers it from O2) */
    ANVIL_PASS_COMMON_SUBEXPR,   /* Common subexpression elimination (O2+) */
    ANVIL_PASS_MEM2REG,         /* Promote local scalar storage to SSA (O1+) */
    ANVIL_PASS_GVN,             /* Dominance-based integer value numbering (O2+) */
    ANVIL_PASS_SROA,            /* Split disjoint constant aggregate accesses (O2+) */
    ANVIL_PASS_LICM,            /* Hoist loop invariants, keep invariant cells in registers (O2+) */
    ANVIL_PASS_SCCP,            /* Sparse conditional integer constants (O2+) */
    ANVIL_PASS_KNOWN_BITS,      /* Known bits and value ranges folded (O2+) */
    ANVIL_PASS_INLINE,         /* Inlining of small internal functions and single call sites (O2+) */
    ANVIL_PASS_UNROLL,         /* Completely unroll small proven-trip loops (O2+) */
    ANVIL_PASS_VECTORIZE,      /* Pack independent memory streams with target costs (O3) */
    ANVIL_PASS_LOOP_VECTORIZE, /* Vector copies of counted loops and open searches (O2+) */
    ANVIL_PASS_LOOP_STRENGTH,  /* Pointer streams for strided loop addresses (O2+) */
    ANVIL_PASS_TAIL_RECURSION, /* Recursive returns as loops, with an accumulator (O2+) */
    ANVIL_PASS_RUNTIME_UNROLL, /* Small counted loops run several body copies per test (O2+) */
    ANVIL_PASS_LOOP_TABLE,     /* Loops storing constants per index become read-only tables (O2+) */
    ANVIL_PASS_SWITCH_TABLE,   /* Switches choosing constants become table lookups (O2+) */
    ANVIL_PASS_CLOSED_FORM,    /* Loops counting to zero that only add invariants run in closed form (O2+) */
    ANVIL_PASS_LOOP_IDIOM,     /* Loops filling or copying memory become block operations (O2+) */
    ANVIL_PASS_COUNT
} anvil_pass_id_t;

/* Pass manager handle */
typedef struct anvil_pass_manager anvil_pass_manager_t;

/* A pass must distinguish a valid no-change result from failure. */
typedef enum {
    ANVIL_PASS_RUN_ERROR = -1,
    ANVIL_PASS_RUN_UNCHANGED = 0,
    ANVIL_PASS_RUN_CHANGED = 1
} anvil_pass_result_t;

/* Custom-pass function signature. Built-in direct pass functions retain their
 * convenient bool (changed/no-change) API and are adapted by the manager. */
typedef anvil_pass_result_t (*anvil_pass_func_t)(anvil_func_t *func);

/* Pass information */
typedef struct {
    anvil_pass_id_t id;
    const char *name;
    const char *description;
    anvil_pass_func_t run;
    anvil_opt_level_t min_level;  /* Minimum opt level to enable this pass */
} anvil_pass_info_t;

typedef struct {
    size_t runs;
    size_t changes;
    size_t failures;
    size_t instructions_before;
    size_t instructions_after;
    double cpu_seconds; /* Host process CPU time, including verification. */
} anvil_pass_statistics_t;

/* One event per pass/function invocation. Names and pointers are borrowed for
 * the callback duration. Observers must not mutate the IR or pass manager. */
typedef void (*anvil_pass_observer_t)(const anvil_func_t *func, const anvil_pass_info_t *pass,
                                     const anvil_pass_statistics_t *event, void *user_data);

/* ============================================================================
 * Pass Manager API
 * ============================================================================ */

/* Create a pass manager for a context */
anvil_pass_manager_t *anvil_pass_manager_create(anvil_ctx_t *ctx);

/* Destroy a pass manager */
void anvil_pass_manager_destroy(anvil_pass_manager_t *pm);

/* Set optimization level (enables/disables passes accordingly) */
anvil_error_t anvil_pass_manager_set_level(anvil_pass_manager_t *pm,
                                            anvil_opt_level_t level);

/* Get current optimization level */
anvil_opt_level_t anvil_pass_manager_get_level(anvil_pass_manager_t *pm);

/* Set/get the maximum number of fixpoint iterations. The default is 10.
 * A zero limit is invalid. */
anvil_error_t anvil_pass_manager_set_iteration_limit(
    anvil_pass_manager_t *pm, unsigned limit);
unsigned anvil_pass_manager_get_iteration_limit(
    const anvil_pass_manager_t *pm);

/* Enable a specific pass */
anvil_error_t anvil_pass_manager_enable(anvil_pass_manager_t *pm,
                                         anvil_pass_id_t pass);

/* Disable a specific pass */
anvil_error_t anvil_pass_manager_disable(anvil_pass_manager_t *pm,
                                          anvil_pass_id_t pass);

/* Check if a pass is enabled */
bool anvil_pass_manager_is_enabled(anvil_pass_manager_t *pm, anvil_pass_id_t pass);

/* A built-in pass's information (its name, such as "gvn", and its minimum level); NULL for an
 * invalid ID. anvil_pass_find returns the built-in pass of that name, ANVIL_PASS_CUSTOM if none. */
const anvil_pass_info_t *anvil_pass_get_info(anvil_pass_id_t pass);
anvil_pass_id_t anvil_pass_find(const char *name);

/* Collection is disabled by default. Installing an observer enables it.
 * Statistics accumulate across runs until explicitly reset. */
void anvil_pass_manager_collect_statistics(anvil_pass_manager_t *pm, bool enabled);
void anvil_pass_manager_set_observer(anvil_pass_manager_t *pm, anvil_pass_observer_t observer, void *user_data);
void anvil_pass_manager_reset_statistics(anvil_pass_manager_t *pm);
bool anvil_pass_manager_get_statistics(const anvil_pass_manager_t *pm, anvil_pass_id_t pass, anvil_pass_statistics_t *statistics);

/* Run all enabled passes. ERROR is also reflected in the context error state. */
anvil_pass_result_t anvil_pass_manager_run_func(anvil_pass_manager_t *pm,
                                                 anvil_func_t *func);

/* Run all enabled passes on a module */
anvil_pass_result_t anvil_pass_manager_run_module(anvil_pass_manager_t *pm,
                                                   anvil_module_t *mod);

/* Register a custom pass */
anvil_error_t anvil_pass_manager_register(anvil_pass_manager_t *pm, 
                                           const anvil_pass_info_t *pass);

/* ============================================================================
 * Context Integration API
 * ============================================================================ */

/* Set optimization level for context (creates pass manager if needed) */
anvil_error_t anvil_ctx_set_opt_level(anvil_ctx_t *ctx, anvil_opt_level_t level);

/* Get optimization level for context */
anvil_opt_level_t anvil_ctx_get_opt_level(anvil_ctx_t *ctx);

/* Get pass manager for context (creates if needed) */
anvil_pass_manager_t *anvil_ctx_get_pass_manager(anvil_ctx_t *ctx);

/* Run optimization passes on module before codegen */
anvil_error_t anvil_module_optimize(anvil_module_t *mod);

/* ============================================================================
 * Built-in Pass Functions (for direct use or custom pipelines)
 * ============================================================================ */

/* Direct built-ins use the same changed/unchanged/error contract as managed
 * and custom passes. */

/* Constant folding: evaluate constant expressions at compile time */
anvil_pass_result_t anvil_pass_const_fold(anvil_func_t *func);

/* Dead code elimination: remove unused instructions */
anvil_pass_result_t anvil_pass_dce(anvil_func_t *func);

/* Simplify CFG: merge blocks, remove unreachable code; every loop entered
 * from outside is left a preheader */
anvil_pass_result_t anvil_pass_simplify_cfg(anvil_func_t *func);

/* Strength reduction: replace expensive ops with cheaper ones */
anvil_pass_result_t anvil_pass_strength_reduce(anvil_func_t *func);

/* Copy propagation: replace uses of copied values with original */
anvil_pass_result_t anvil_pass_copy_prop(anvil_func_t *func);

/* Dead store elimination: remove stores that are overwritten before read */
anvil_pass_result_t anvil_pass_dead_store(anvil_func_t *func);

/* Redundant load elimination: reuse loaded values */
anvil_pass_result_t anvil_pass_load_elim(anvil_func_t *func);

/* Common subexpression elimination: reuse computed values */
anvil_pass_result_t anvil_pass_cse(anvil_func_t *func);

/* Store-load propagation: replace load after store with stored value */
anvil_pass_result_t anvil_pass_store_load_prop(anvil_func_t *func);

/* Promote initialized, nonescaping, nonvolatile entry-block scalar allocas. */
anvil_pass_result_t anvil_pass_mem2reg(anvil_func_t *func);

/* Eliminate repeated integer expressions dominated by an available value. */
anvil_pass_result_t anvil_pass_gvn(anvil_func_t *func);

/* Scalarize nonescaping aggregate storage accessed at disjoint constant offsets. */
anvil_pass_result_t anvil_pass_sroa(anvil_func_t *func);

/* Hoist safe integer invariants in natural loops with existing preheaders. */
anvil_pass_result_t anvil_pass_licm(anvil_func_t *func);
anvil_pass_result_t anvil_pass_inline(anvil_func_t *func);
anvil_pass_result_t anvil_pass_unroll(anvil_func_t *func);
anvil_pass_result_t anvil_pass_vectorize(anvil_func_t *func);
anvil_pass_result_t anvil_pass_loop_vectorize(anvil_func_t *func);
/* In loops stepping an induction variable by one, `gep T base, i, ...` with
 * a loop-invariant base and sizeof(T) no scaled-index size becomes an
 * access through a pointer advancing by one T (no multiply per
 * iteration); narrow indices only where the header's i < n proves they do
 * not wrap. */
anvil_pass_result_t anvil_pass_loop_strength(anvil_func_t *func);
/* Returns of f(args) or x op f(args) of the function itself (op an integer
 * ADD, MUL, AND, OR or XOR) become jumps back to a loop over the
 * parameters, the x's accumulated from op's identity and combined with the
 * other returns (no allocas, variadic or by-value arguments). */
anvil_pass_result_t anvil_pass_tail_recursion(anvil_func_t *func);
anvil_pass_result_t anvil_pass_runtime_unroll(anvil_func_t *func);
anvil_pass_result_t anvil_pass_loop_table(anvil_func_t *func);
anvil_pass_result_t anvil_pass_switch_table(anvil_func_t *func);
anvil_pass_result_t anvil_pass_closed_form(anvil_func_t *func);
/* Counted loops that only fill or copy memory one element per iteration
 * become block memory operations (anvil_func_set_loop_idioms). */
anvil_pass_result_t anvil_pass_loop_idiom(anvil_func_t *func);

/* After optimization, before a backend lowers the module: recomputes each
 * address (GEP) in the other blocks that load or store through it, so the
 * backend can fold it into those accesses, among other rewrites, and marks
 * instructions for the backends (codegen_prepare.c).  The marks hold for
 * the IR as prepared: lower it before changing it.  anvil_module_codegen
 * prepares the module itself and clears the marks when it is done. */
bool anvil_opt_prepare_codegen(anvil_module_t *mod);

/* Propagate integer constants using executable edges and sparse SSA uses. */
anvil_pass_result_t anvil_pass_sccp(anvil_func_t *func);

/* Fold integer results proven constant by bit facts and unsigned bounds. */
anvil_pass_result_t anvil_pass_known_bits(anvil_func_t *func);

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_OPT_H */
