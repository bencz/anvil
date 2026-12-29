/* Immutable, reference-counted CFG snapshots. build validates the function's
 * topology before reusing its cache. An acquired snapshot remains valid until
 * destroy, even if another query rebuilds the cache after a CFG mutation. */
#ifndef ANVIL_ANALYSIS_H
#define ANVIL_ANALYSIS_H

#include "anvil/anvil_internal.h"

typedef struct anvil_cfg {
    anvil_block_t **blocks;
    size_t count;
    size_t entry;
    size_t *successor_offsets;
    size_t *successors;
    size_t *predecessor_offsets;
    size_t *predecessors;
    size_t *rpo; /* Reachable RPO prefix, then unreachable blocks in list order. */
    size_t reachable_count;
    size_t *rpo_rank;
    size_t *idom;
    size_t *block_map;
    size_t map_capacity;
    size_t *source_offsets;
    size_t *source_targets;
    size_t *references;
    /* anvil_opt_cfg_build_layout: this acquirer's loop-contiguous order
     * (never shared through the cache; freed by destroy). */
    size_t *layout;
} anvil_opt_cfg_t;

/* A block graph in CSR form with its reverse postorder and immediate
 * dominators (anvil_graph_dominators): the common view of the IR CFG and
 * the MachineIR block graph for the analyses both use. */
typedef struct {
    size_t count;
    size_t entry;
    const size_t *successor_offsets;
    const size_t *successors;
    const size_t *predecessor_offsets;
    const size_t *predecessors;
    const size_t *rpo;
    size_t reachable_count;
    const size_t *rank;
    const size_t *idom;
} anvil_graph_t;

/* Whether `dominator` dominates `block` (false for a block the entry does
 * not reach). */
bool anvil_graph_dominates(const anvil_graph_t *graph, size_t dominator, size_t block);

/* The IR CFG `cfg` seen as a block graph (its arrays, which it keeps). */
anvil_graph_t anvil_opt_cfg_graph(const anvil_opt_cfg_t *cfg);

/* Reverse postorder from `entry` and immediate dominators of a graph of
 * `count` blocks in CSR form (Cooper, Harvey and Kennedy): `rpo` receives
 * the reachable blocks, `rank` each block's position in it and `idom` each
 * block's immediate dominator (the entry its own; SIZE_MAX in both for a
 * block the entry does not reach).  `scratch` holds 2 * count entries.
 * Returns how many blocks the entry reaches. */
size_t anvil_graph_dominators(size_t count, size_t entry, const size_t *successor_offsets, const size_t *successors,
                              const size_t *predecessor_offsets, const size_t *predecessors, size_t *rpo, size_t *rank, size_t *idom,
                              size_t *scratch);

bool anvil_opt_cfg_build(anvil_func_t *func, anvil_opt_cfg_t *cfg);
void anvil_opt_cfg_destroy(anvil_opt_cfg_t *cfg);
size_t anvil_opt_cfg_index(const anvil_opt_cfg_t *cfg, const anvil_block_t *block);
bool anvil_opt_cfg_dominates(const anvil_opt_cfg_t *cfg, size_t dominator, size_t block);
/* Whether the blocks the entry reaches form a cycle: every cycle has an
 * edge back to a block no later in reverse postorder. */
bool anvil_opt_cfg_has_cycle(const anvil_opt_cfg_t *cfg);

/* A depth-first numbering of a CFG snapshot's dominator tree, for
 * dominance in constant time (anvil_opt_cfg_dominates walks the tree):
 * `dominator` dominates `block` exactly when block's interval [enter,
 * leave] lies within dominator's.  SIZE_MAX in both for a block the entry
 * does not reach. */
typedef struct {
    size_t *enter;
    size_t *leave;
    size_t count;
} anvil_dominator_tree_t;

bool anvil_dominator_tree_build(const anvil_opt_cfg_t *cfg, anvil_dominator_tree_t *tree);
void anvil_dominator_tree_destroy(anvil_dominator_tree_t *tree);
bool anvil_dominator_tree_dominates(const anvil_dominator_tree_t *tree, size_t dominator, size_t block);
void anvil_func_invalidate_cfg(anvil_func_t *func);

/* Derived analyses use the snapshot's dense block indices. Keep the CFG alive
 * while querying them, and rebuild after changing control flow. */
typedef struct {
    size_t *offsets;
    size_t *blocks;
    size_t count;
} anvil_dominance_frontier_t;

bool anvil_dominance_frontier_build(const anvil_opt_cfg_t *cfg, anvil_dominance_frontier_t *frontier);
void anvil_dominance_frontier_destroy(anvil_dominance_frontier_t *frontier);

typedef struct {
    size_t header;
    size_t preheader;
    size_t parent;
    size_t depth;
    size_t member_count;
    size_t latch_count;
    size_t exit_edge_count;
} anvil_loop_info_t;

typedef struct {
    anvil_loop_info_t *loops;
    uint64_t *members;
    size_t count;
    size_t block_count;
    size_t words;
    /* Per block: the innermost loop containing it, and the loop it heads
     * (SIZE_MAX: none). */
    size_t *innermost;
    size_t *loop_of_header;
} anvil_loop_analysis_t;

/* Natural loops only: all backedges must be dominated by their header.
 * Irreducible cycles do not acquire an invented single-entry loop header.
 * Loops come in reverse postorder of their headers (an outer header before
 * the headers nested in it). */
bool anvil_loop_analysis_build(const anvil_opt_cfg_t *cfg, anvil_loop_analysis_t *analysis);
/* The same over any block graph; `ctx` (may be NULL) records an
 * allocation failure. */
bool anvil_graph_loop_analysis(anvil_ctx_t *ctx, const anvil_graph_t *graph, anvil_loop_analysis_t *analysis);
bool anvil_loop_contains(const anvil_loop_analysis_t *analysis, size_t loop, size_t block);
void anvil_loop_analysis_destroy(anvil_loop_analysis_t *analysis);

/* Fills `order` (cfg->count entries) with the blocks in reverse postorder
 * except that every natural loop's blocks are consecutive, header first:
 * plain RPO can place a loop's latch after all code reachable from the
 * loop's exit.  Cold blocks (anvil_branch_cold_blocks), and the blocks
 * they dominate, follow the rest of their innermost loop (or of the
 * function).  Each block still follows its dominators.  Back ends lower in
 * this order so live ranges and the emitted layout keep loops whole.
 * `loops` (of `cfg`) and `cold` (cfg->count entries) when the caller has
 * them, else NULL: they are built. */
bool anvil_opt_cfg_loop_layout(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const bool *cold, size_t *order);
/* Sets cfg->layout to that order (cfg->count entries). */
bool anvil_opt_cfg_build_layout(anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const bool *cold);

/* Branch probabilities and block frequencies (doc/OPTIMIZATION.md, "Branch
 * Probabilities and Block Frequencies").  A probability is a numerator over ANVIL_PROB_ONE; a
 * frequency counts how often a block runs per ANVIL_FREQ_ENTRY runs of the
 * function's entry (at least 1 for a reachable block, saturating). */
enum { ANVIL_PROB_BITS = 31 };
#define ANVIL_PROB_ONE (UINT32_C(1) << ANVIL_PROB_BITS)
#define ANVIL_FREQ_ENTRY (UINT64_C(1) << 16)
/* part / whole as a probability (0 when whole is 0; else 1 to
 * ANVIL_PROB_ONE). */
uint32_t anvil_probability_ratio(uint64_t part, uint64_t whole);
/* value * factor / 2^bits, saturating at UINT64_MAX; factor below
 * 2^(64 - bits), so a probability (bits ANVIL_PROB_BITS) or a frequency
 * ratio scales a frequency. */
uint64_t anvil_frequency_scale(uint64_t value, uint64_t factor, unsigned bits);
/* A block at most 1 / ANVIL_FREQ_COLD_RATIO as frequent as the entry is
 * cold: placement moves it out of the way. */
enum { ANVIL_FREQ_COLD_RATIO = 16 };

/* Block frequencies of a block graph whose successor edges (aligned with
 * graph->successors) have the probabilities `probability` (a block's
 * summing to ANVIL_PROB_ONE), through the loop nest `loops` built on the
 * same graph: each loop, innermost first, runs its header once per entry
 * plus once per return along its back edges, its blocks scaled by that
 * (at most ANVIL_LOOP_SCALE_MAX runs per entry); a retreating edge that is
 * no natural loop's back edge (an irreducible cycle's) adds its share to
 * its target alone, which passes none of it on; an edge entering such a
 * cycle carries its share as any other.  `frequency`
 * has graph->count entries (0 for unreachable blocks).  False without
 * memory (`ctx` records it; may be NULL). */
enum { ANVIL_LOOP_SCALE_MAX = 4096 };
bool anvil_graph_block_frequencies(anvil_ctx_t *ctx, const anvil_graph_t *graph, const anvil_loop_analysis_t *loops, const uint32_t *probability,
                                   uint64_t *frequency);

/* The blocks that rarely run: those marked cold (anvil_block_set_cold),
 * those calling a cold or noreturn function (anvil_func_set_cold,
 * anvil_func_set_noreturn), and those every successor of which is such a
 * block.  `cold` has cfg->count entries. */
void anvil_branch_cold_blocks(const anvil_opt_cfg_t *cfg, bool *cold);

/* The probabilities of a function's branches: the front end's weights
 * where it gave them, static heuristics elsewhere. */
typedef struct {
    /* Per terminator successor (aligned with cfg->source_targets: a
     * switch's cases each have one, a branch whose two targets are one
     * block two). */
    uint32_t *source;
    bool *cold;       /* per block, anvil_branch_cold_blocks */
} anvil_branch_profile_t;

bool anvil_branch_profile_build(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, anvil_branch_profile_t *profile);
void anvil_branch_profile_destroy(anvil_branch_profile_t *profile);
/* The blocks' frequencies under `profile` (anvil_graph_block_frequencies
 * over the CFG, parallel successors adding up on their one edge);
 * `frequency` has cfg->count entries.  False without memory. */
bool anvil_branch_profile_frequencies(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_branch_profile_t *profile,
                                      uint64_t *frequency);
/* The probability that terminator successor `successor` of `block` (as
 * anvil_terminator_successor_count numbers them) is taken. */
uint32_t anvil_branch_profile_successor(const anvil_opt_cfg_t *cfg, const anvil_branch_profile_t *profile, size_t block, size_t successor);

/* Def-use snapshot indexed by live instructions, independent of sparse IDs.
 * Rebuild after replacing operands or inserting/removing instructions to
 * read exact users.  Until then it lists the users as of the build: a
 * reader added since is missing, and a listed one may no longer read the
 * value (check its operands); instructions only unlinked stay readable. */
typedef struct {
    anvil_instr_t **instructions;
    size_t count;
    size_t *use_offsets;
    size_t *users;
    size_t *value_map;
    size_t map_capacity;
} anvil_def_use_t;

bool anvil_def_use_build(anvil_func_t *func, anvil_def_use_t *graph);
void anvil_def_use_destroy(anvil_def_use_t *graph);
size_t anvil_def_use_definition(const anvil_def_use_t *graph, const anvil_value_t *value);
/* How many operands read `value` (0 when the function does not define it). */
size_t anvil_def_use_count(const anvil_def_use_t *graph, const anvil_value_t *value);
/* Whether an instruction listed as reading `value` at the build still does:
 * it is in a block and has `value` among its operands (true for a value the
 * function did not define at the build: its readers are unknown). */
bool anvil_def_use_still_read(const anvil_def_use_t *graph, const anvil_value_t *value);

typedef enum {
    ANVIL_ALIAS_MAY,
    ANVIL_ALIAS_NO,
    ANVIL_ALIAS_MUST,
} anvil_alias_result_t;

/* Constant address walks and bounded allocation identity, and addresses of
 * one base and one variable index value (the last GEP index, its constant
 * terms peeled where exact) apart by their constant offsets.  Unknown
 * offsets, escaping pointer values and unsupported address expressions stay
 * MAY. */
anvil_alias_result_t anvil_memory_alias(const anvil_value_t *left, size_t left_size, const anvil_value_t *right, size_t right_size);
/* A size not known at compile time: a range from its pointer to as far as
 * its object reaches (anvil_memory_alias then never answers MUST). */
#define ANVIL_MEMORY_SIZE_UNKNOWN SIZE_MAX
/* The range block memory operation `instr` accesses through `operand`
 * (ANVIL_MEM_OPERAND_DST, or _SRC but for a fill): its pointer and its
 * bytes (ANVIL_MEMORY_SIZE_UNKNOWN for a variable size).  False for any
 * other instruction or operand. */
bool anvil_memory_block_range(const anvil_instr_t *instr, size_t operand, const anvil_value_t **pointer, size_t *size);
/* Whether block memory operation `instr` may write (`write`; copy, move
 * and fill write their first range, never read-only memory) or read (copy
 * and move their second range, compare both) the `size` bytes at `pointer`
 * (0: an unknown size). */
bool anvil_memory_block_touches(const anvil_instr_t *instr, const anvil_value_t *pointer, size_t size, bool write);
/* Whether the `outer_size` bytes at `outer` include every one of the
 * `inner_size` bytes at `inner` (anvil_memory_within, at any offset). */
bool anvil_memory_covers(const anvil_value_t *outer, size_t outer_size, const anvil_value_t *inner, size_t inner_size);
/* anvil_memory_alias for a store and a later load with their alias classes
 * (NULL: none): where the addresses leave the answer MAY, without ranges
 * known to share bytes, disjoint classes answer NO, as the load does not
 * read what the store wrote (anvil_alias_class_t).  A known overlap stays
 * MAY: the classes are the front end's promise about the memory, not about
 * its addresses.  Not an answer for two stores, or a load and a later
 * store. */
anvil_alias_result_t anvil_memory_alias_class(const anvil_value_t *store, size_t store_size, const anvil_alias_class_t *store_class,
                                              const anvil_value_t *load, size_t load_size, const anvil_alias_class_t *load_class);
/* Whether two alias classes are disjoint: in one tree, neither containing the
 * other (anvil_alias_class_contains), so a load of one never reads what a
 * store of the other wrote last. */
bool anvil_alias_classes_disjoint(const anvil_alias_class_t *first, const anvil_alias_class_t *second);
/* Whether the `inner_size` bytes at `inner` lie inside the `outer_size`
 * bytes at `outer`, at byte *offset from its start: one pointer value, or
 * one base and index value at constant offsets (the rule by which
 * anvil_memory_alias answers MUST, which is the case of offset 0 and equal
 * sizes); never for an unknown size.  Compared where the values hold one
 * address at both accesses: where one access dominates the other, or along
 * paths between them that do not run the values' definitions again. */
bool anvil_memory_within(const anvil_value_t *outer, size_t outer_size, const anvil_value_t *inner, size_t inner_size, size_t *offset);
/* `pointer` as `root` plus a constant byte offset, through GEPs with
 * constant indices, struct field addresses and pointer bitcasts; the root
 * is the first value that is none of those.  Two accesses through one root
 * (where one dominates the other) are apart by their offsets. */
bool anvil_memory_offset(const anvil_value_t *pointer, const anvil_value_t **root, int64_t *offset);
/* A GEP whose only variable index is its last one: that index with its
 * constant terms peeled (anvil_memory_index_term), the bytes they and the
 * other indices add to *offset, and the index's scale.  Two addresses with
 * one base and one index value are then apart by their offsets. */
bool anvil_memory_variable_index(const anvil_instr_t *instr, int64_t *offset, const anvil_value_t **index, size_t *scale);
/* An address as root + index * scale + offset (index NULL, scale 0: none). */
typedef struct {
    const anvil_value_t *root;
    const anvil_value_t *index;
    size_t scale;
    int64_t offset;
} anvil_memory_address_t;
/* `pointer` as above, except that the first GEP met (walking from
 * `pointer` to its root) whose only variable index is its last one records
 * that index, its constant terms peeled where exact, as the alias analysis
 * does: two addresses with one root, index and scale are apart by their
 * offsets. */
bool anvil_memory_indexed_offset(const anvil_value_t *pointer, anvil_memory_address_t *address);
/* Whether a GEP index computed by `term` (an integer operation) splits
 * into its operands as indices: the index is pointer-wide (the address
 * wraps alike) or the operation no-wrap (the GEP's extension of the index
 * distributes over it). */
bool anvil_memory_index_distributes(const anvil_instr_t *term, size_t pointer_size);
/* The constant a GEP index `term` (an add or sub of a constant integer)
 * adds to its other operand, in elements of `scale` bytes, when the index
 * distributes and the constant's bytes fit an int64_t. */
bool anvil_memory_index_term(const anvil_instr_t *term, size_t scale, size_t pointer_size, int64_t *amount);
/* The value `pointer` is based on through any address arithmetic (GEPs
 * with any indices, struct field addresses, pointer bitcasts, constant
 * addresses): the first value that is none of those.  Every address
 * computed from it stays inside that object (doc/IR.md). */
const anvil_value_t *anvil_memory_root(const anvil_value_t *pointer);
/* The one object, a global variable or a stack allocation, `pointer` is
 * based on through address arithmetic, PHIs and selects (a pointer that
 * merges addresses of one object stays in it; a cycle back to a merge adds
 * nothing); NULL when a path reaches anything else, two objects, or more
 * values than the search holds. */
const anvil_value_t *anvil_memory_object(const anvil_value_t *pointer);
/* Whether `first` and `second` are based on two different objects
 * (anvil_memory_object): no address into one reaches the other. */
bool anvil_memory_distinct_objects(const anvil_value_t *first, const anvil_value_t *second);
/* Whether the address `pointer` may be based on `object` through address
 * arithmetic, PHIs and selects (true when the search cannot tell; false for
 * a value that is not a pointer). */
bool anvil_memory_based_on(const anvil_value_t *pointer, const anvil_value_t *object);
/* Whether `object`, a stack allocation, is reached only through its
 * function's own accesses: every address based on it (anvil_memory_based_on)
 * is the address of a load, a store or a block operation's range, the source
 * of address arithmetic, a PHI, a select, or a compare's operand; none is
 * stored, passed, returned or converted.  Nothing else (a callee, a handler,
 * a caller after an unwind) sees its bytes. */
bool anvil_memory_hidden(const anvil_value_t *object);
/* The uses of an address anvil_memory_hidden_with accepts beyond accesses,
 * address arithmetic and compares. */
enum {
    ANVIL_MEMORY_HIDDEN_MERGES = 1u << 0, /* a PHI or a select operand */
    ANVIL_MEMORY_HIDDEN_BLOCKS = 1u << 1, /* any range of a block operation, not only a fill's destination */
};
/* anvil_memory_hidden with only the uses `uses` (ANVIL_MEMORY_HIDDEN_*)
 * allows besides those every caller allows: an address of a load or a
 * store, the source of address arithmetic, a compare's operand and a fill's
 * destination.  Where it holds without merges, every address based on the
 * object has it as its root (anvil_memory_root). */
bool anvil_memory_hidden_with(const anvil_value_t *object, unsigned uses);
/* Whether `pointer` addresses a read-only global (anvil_global_set_constant)
 * through any address arithmetic, PHIs and selects (anvil_memory_object):
 * nothing writes the memory it reads. */
bool anvil_memory_read_only(const anvil_value_t *pointer);
/* Whether `func` only reads the object `pointer` (a parameter, say)
 * addresses: every use of it and of the addresses computed from it
 * (anvil_memory_root) is pointer arithmetic, the address of a load, the
 * source of a block copy or move, an operand of a block compare or a call's
 * by-value argument (the call passes a copy).  Then nothing in the function
 * writes the object or lets its address go elsewhere (a store of it, any
 * other call argument, a phi, a compare, a conversion to an integer). */
bool anvil_memory_only_read(const anvil_func_t *func, const anvil_value_t *pointer);
/* Succeeds only for a complete range inside a known stack/global object. */
bool anvil_memory_bounded_range(const anvil_value_t *pointer, size_t size, const anvil_value_t **object, size_t *offset);
/* Whether an access of `size` bytes at `pointer` cannot fault: its range
 * lies inside a stack object or a global that exists (a weak declaration
 * may resolve to nothing). */
bool anvil_memory_cannot_fault(const anvil_value_t *pointer, size_t size);
/* Whether `call` may read (`write`: write) the memory at `pointer`, by its
 * effects (anvil_instr_call_effects): not without READ_MEMORY (WRITE_MEMORY;
 * nothing writes read-only memory), and when the callee touches only
 * memory based on its pointer arguments (its contract or the module run
 * says so) only through an argument that may point into the same object. */
bool anvil_memory_call_touches(const anvil_instr_t *call, const anvil_value_t *pointer, bool write);
/* A load or a store, plain or masked: the memory it may touch, `*size`
 * bytes at `*pointer` (a masked access's whole vector: the passes treat it
 * as an access of that memory that no other access replaces or forwards),
 * and in `*write` whether it writes.  False for any other instruction and a
 * malformed one. */
bool anvil_memory_access_range(const anvil_instr_t *instr, anvil_value_t **pointer, size_t *size, bool *write);
/* What anvil_memory_instr_touches asks.  READS: whether the instruction may
 * read the location, an earlier write of `location_class` having left it;
 * WRITES: whether it may write it, for a later read of that class.  Classes
 * separate only a write from a later read (anvil_memory_alias_class): a
 * question about two writes passes no class.  VOLATILE: a volatile access
 * touches any memory. */
enum {
    ANVIL_MEMORY_READS = 1u << 0,
    ANVIL_MEMORY_WRITES = 1u << 1,
    ANVIL_MEMORY_VOLATILE = 1u << 2,
};
/* Whether `instr` may touch the `size` bytes at `pointer`
 * (ANVIL_MEMORY_SIZE_UNKNOWN: as far as its object reaches) as `query`
 * asks: a load or a store, plain or masked (a masked access by its whole
 * vector, with no class), a block operation (anvil_memory_block_touches), a
 * call (anvil_memory_call_touches; one with any of the effects `escaping`,
 * ANVIL_EFFECT_* bits, touches every location), an atomic (every location:
 * it may synchronize with another thread).  Nothing writes read-only memory
 * (anvil_memory_read_only); no other instruction touches any. */
bool anvil_memory_instr_touches(const anvil_instr_t *instr, const anvil_value_t *pointer, size_t size, const anvil_alias_class_t *location_class,
                                unsigned query, unsigned escaping);

#endif
