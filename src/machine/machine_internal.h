/*
 * ANVIL - Internal MachineIR structures.
 */

#ifndef ANVIL_MACHINE_INTERNAL_H
#define ANVIL_MACHINE_INTERNAL_H

#include "anvil/anvil_machine.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_internal.h"

typedef struct anvil_mir_instr {
    anvil_mir_opcode_t op;
    anvil_mir_vreg_t def;
    anvil_mir_vreg_t *uses;
    size_t num_uses;
    anvil_mir_block_t block;
    anvil_mir_block_t true_block;
    anvil_mir_block_t false_block;
    bool has_imm;
    int64_t imm;
    anvil_cc_t call_cc;
    anvil_memory_access_t memory_access;
    anvil_op_t ir_op;
    anvil_atomic_info_t atomic;
    unsigned named_gpr;
    unsigned named_fpr;
    size_t named_stack_bytes;
    unsigned call_effects;
    uint64_t clobbers[ANVIL_MIR_REG_CLASS_COUNT];
    uint64_t scratch[ANVIL_MIR_REG_CLASS_COUNT];
    char *symbol;
    int spill_slot;
    int frame_slot;
    uint8_t index_scale;
    uint8_t index_extend;
    bool symbol_got;
    uint32_t symbol_align;
    bool tail;
    anvil_fcmp_pred_t fcmp_pred;
    uint8_t widening;
    uint8_t vector_shape;
    /* anvil_mir_set_instr_result_reg: the printer forms the result in
     * result_reg of its class. */
    bool has_result_reg;
    uint8_t result_reg;
    /* anvil_mir_set_instr_operand_reg: the printer reads operand
     * operand_reg_index from operand_reg of its class. */
    bool has_operand_reg;
    uint8_t operand_reg;
    uint8_t operand_reg_index;
    /* anvil_mir_set_instr_prints_copy: an extension printed as a copy. */
    bool prints_copy;
    bool byte_reversed;
    bool no_zero_case;
    anvil_debug_loc_t loc;
    anvil_mir_opcode_t memory_update;
    /* anvil_mir_set_instr_memory_location: what a LOAD or STORE touches
     * lies within `memory_bytes` at `memory_location`; NULL: unknown. */
    const void *memory_location;
    size_t memory_bytes;
    /* BR_COND: anvil_mir_set_branch_probability (0: not known, even). */
    uint32_t true_probability;
} anvil_mir_instr_t;

typedef struct anvil_mir_block {
    char *name;
    size_t first_instr;
    size_t num_instrs;
    bool cold;          /* rarely runs (from the IR block) */
} anvil_mir_block_data_t;

typedef struct anvil_mir_string_literal {
    char *label;
    char *value;
} anvil_mir_string_literal_t;

struct anvil_mir_func {
    char *name;
    anvil_linkage_t linkage;
    anvil_cpu_features_t cpu_features;  /* of the CPU the function targets */
    anvil_cpu_model_t cpu_model;        /* the model it is tuned for */
    uint32_t stack_alignment;           /* anvil_mir_func_set_stack_alignment */
    anvil_debug_loc_t current_loc;      /* anvil_mir_func_set_debug_loc */
    const anvil_func_t *debug_source;   /* anvil_mir_func_set_debug_source */
    const anvil_sched_model_t *sched_model;  /* anvil_mir_func_set_sched_model */
    anvil_mir_disjoint_fn memory_disjoint;   /* anvil_mir_func_set_memory_disjoint */
    unsigned loop_align;                /* anvil_mir_func_set_loop_alignment */
    unsigned loop_align_max_skip;
    bool fp_environment_kept;           /* anvil_mir_func_set_fp_environment_kept */

    anvil_mir_block_data_t *blocks;
    size_t num_blocks;
    size_t cap_blocks;
    anvil_mir_block_t current_block;
    /* The block whose start holds the prologue (anvil_mir_split_early_return);
     * 0: the entry.  Blocks before it run without the frame. */
    anvil_mir_block_t frame_block;

    anvil_mir_instr_t *instrs;
    size_t num_instrs;
    size_t cap_instrs;

    anvil_mir_vreg_info_t *vregs;
    size_t num_vregs;
    size_t cap_vregs;

    anvil_regalloc_assignment_t *assignments;
    /* Per register key, the key sharing its storage (the allocation's
     * anvil_regalloc_alias_t), SIZE_MAX for none; NULL: no aliases. */
    size_t *register_aliases;
    /* Per class, the registers calls preserve only in their low
     * `preserved_bits` (the allocation's class configs). */
    uint64_t partially_preserved[ANVIL_MIR_REG_CLASS_COUNT];
    uint16_t preserved_bits[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_spill_slot_info_t *spill_slots;
    size_t num_spills;
    size_t cap_spills;
    size_t num_pinned_spills; /* Explicit interval-split storage survives reallocation. */
    /* The steps of the last allocation's narrow-register search (holders
     * looked at, positions searched, values compared), which tests bound. */
    size_t narrow_search_steps;
    /* Spill materialization keeps a compare and the select reading it
     * together (mir_bundle_continues) unless this is set: an allocation
     * whose reloads do not fit that way retries without. */
    bool unbundled_selects;
    FILE *dump;  /* written after allocation (anvil_ctx_set_mir_dump) */
    bool incoming_args_reloadable;  /* anvil_mir_func_set_incoming_args_reloadable */
    int64_t frame_reach;            /* anvil_mir_func_set_frame_reach */
    bool keep_frame_memory;         /* anvil_mir_func_set_keep_frame_memory */
    bool writes_incoming_args;      /* a sibling call's stack argument (anvil_mir_set_instr_tail) */
    /* anvil_mir_func_set_recompute_costs */
    anvil_mir_expensive_constant_fn expensive_constant;
    void *expensive_user;
    bool symbol_addresses_expensive;

    anvil_mir_frame_slot_info_t *frame_slots;
    size_t num_frame_slots;
    size_t cap_frame_slots;

    anvil_mir_string_literal_t *string_literals;
    size_t num_string_literals;
    size_t cap_string_literals;

    /* anvil_mir_test_fail_alloc_after: anvil_mir_calloc fails once this
     * many have succeeded, or once the countdown shared with the function
     * runs out (NULL: none); both count every allocation. */
    anvil_alloc_fail_t alloc_fail;
    anvil_alloc_fail_t *shared_alloc_fail;
};

bool anvil_mir_valid_vreg(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg);
/* Per vreg, how many operands read it (saturating at UINT8_MAX); NULL
 * without memory.  The caller frees it. */
uint8_t *anvil_mir_use_counts(anvil_mir_func_t *func);

/* A class's physical registers fit a 64-bit mask; a register's key among
 * every class's registers numbers them all at once. */
enum { ANVIL_MIR_CLASS_REGISTERS = 64, ANVIL_MIR_REGISTER_KEYS = ANVIL_MIR_REG_CLASS_COUNT * ANVIL_MIR_CLASS_REGISTERS };

static inline size_t anvil_mir_register_key(anvil_mir_reg_class_t reg_class, int reg)
{
    return (size_t)reg_class * ANVIL_MIR_CLASS_REGISTERS + (size_t)reg;
}

static inline anvil_mir_reg_class_t anvil_mir_register_key_class(size_t key)
{
    return (anvil_mir_reg_class_t)(key / ANVIL_MIR_CLASS_REGISTERS);
}

static inline int anvil_mir_register_key_reg(size_t key)
{
    return (int)(key % ANVIL_MIR_CLASS_REGISTERS);
}

/* The register key sharing storage with `key` (func->register_aliases),
 * SIZE_MAX for none. */
static inline size_t anvil_mir_register_alias(const anvil_mir_func_t *func, size_t key)
{
    return func->register_aliases && key < ANVIL_MIR_REGISTER_KEYS ? func->register_aliases[key] : SIZE_MAX;
}

/* Sets the bit of register `key` and of its alias in `masks` (registers
 * per class). */
static inline void anvil_mir_mark_storage(const anvil_mir_func_t *func, size_t key, uint64_t masks[ANVIL_MIR_REG_CLASS_COUNT])
{
    masks[anvil_mir_register_key_class(key)] |= UINT64_C(1) << anvil_mir_register_key_reg(key);
    size_t alias = anvil_mir_register_alias(func, key);
    if (alias != SIZE_MAX)
        masks[anvil_mir_register_key_class(alias)] |= UINT64_C(1) << anvil_mir_register_key_reg(alias);
}

/* Adds to `masks` the alias of every register they name. */
void anvil_mir_mark_aliases(const anvil_mir_func_t *func, uint64_t masks[ANVIL_MIR_REG_CLASS_COUNT]);

/* The registers `instr` destroys in each class: its clobbers and printer
 * scratch, and their aliases. */
static inline void anvil_mir_instr_destroys(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, uint64_t masks[ANVIL_MIR_REG_CLASS_COUNT])
{
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
        masks[reg_class] = instr->clobbers[reg_class] | instr->scratch[reg_class];
    anvil_mir_mark_aliases(func, masks);
}

/* Whether register `a` of class `class_a` and `b` of `class_b` are one
 * storage: the same register, or aliases (anvil_mir_registers_overlap). */
static inline bool anvil_mir_same_storage(const anvil_mir_func_t *func, anvil_mir_reg_class_t class_a, int a, anvil_mir_reg_class_t class_b, int b)
{
    if (class_a == class_b && a == b)
        return true;
    if (!func->register_aliases || a < 0 || b < 0 || a >= ANVIL_MIR_CLASS_REGISTERS || b >= ANVIL_MIR_CLASS_REGISTERS)
        return false;
    return func->register_aliases[anvil_mir_register_key(class_a, a)] == anvil_mir_register_key(class_b, b);
}

/* Whether no register the configs list has an alias on `func` (spill
 * scratch and reload registers must not). */
bool anvil_mir_configs_alias_free(const anvil_mir_func_t *func, const anvil_regalloc_class_config_t *configs, size_t num_configs);

/* Narrow registers (a class config's narrow_bits and narrow_regs): whether
 * a value may live only in them (at most narrow_bits wide, or marked
 * narrow), and whether `reg` is one. */
static inline bool anvil_mir_value_narrow(uint16_t narrow_bits, const anvil_mir_vreg_info_t *info)
{
    return narrow_bits && (info->narrow || info->size_bits <= narrow_bits);
}

static inline bool anvil_mir_register_narrow(uint16_t narrow_bits, uint64_t narrow_regs, int reg)
{
    return narrow_bits && reg >= 0 && reg < ANVIL_MIR_CLASS_REGISTERS && (narrow_regs >> reg & 1);
}

/* Whether a value of `size_bits` in `reg` loses bits across a call, the
 * register preserved only in its low `preserved_bits` (a class config's
 * partially_preserved mask). */
static inline bool anvil_mir_loses_upper_bits(uint64_t partially_preserved, uint16_t preserved_bits, int reg, uint16_t size_bits)
{
    return reg >= 0 && reg < ANVIL_MIR_CLASS_REGISTERS && (partially_preserved >> reg & 1) && size_bits > preserved_bits;
}

/* The classes whose registers `instr` clobbers (bit per class): a call's. */
static inline unsigned anvil_mir_clobbered_classes(const anvil_mir_instr_t *instr)
{
    unsigned classes = 0;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        classes |= instr->clobbers[c] ? 1u << c : 0;
    return classes;
}

/* Whether calls clobbering the classes in `call_classes` destroy a value of
 * `size_bits` in register `reg` of `reg_class`, or in its alias, which they
 * preserve only in its low bits (the allocation's partially_preserved). */
static inline bool anvil_mir_call_loses_upper_bits(const anvil_mir_func_t *func, unsigned call_classes, anvil_mir_reg_class_t reg_class, int reg,
                                                   uint16_t size_bits)
{
    if (reg < 0 || reg >= ANVIL_MIR_CLASS_REGISTERS)
        return false;
    if ((call_classes >> reg_class & 1) &&
        anvil_mir_loses_upper_bits(func->partially_preserved[reg_class], func->preserved_bits[reg_class], reg, size_bits))
        return true;
    size_t alias = anvil_mir_register_alias(func, anvil_mir_register_key(reg_class, reg));
    if (alias == SIZE_MAX)
        return false;
    anvil_mir_reg_class_t other = anvil_mir_register_key_class(alias);
    return (call_classes >> other & 1) &&
           anvil_mir_loses_upper_bits(func->partially_preserved[other], func->preserved_bits[other], anvil_mir_register_key_reg(alias), size_bits);
}

bool anvil_mir_prepare_assignments(anvil_mir_func_t *func);
/* Operations a two-address form computes into their first operand. */
bool anvil_mir_op_overwrites_first(anvil_mir_opcode_t op);
/* How likely the branch at `index` goes to its true (side 0) or false
 * (side 1) target: a BR_COND's probability, an unconditional branch's
 * target always. */
uint32_t anvil_mir_successor_probability(const anvil_mir_func_t *func, size_t index, size_t side);
int anvil_mir_allocate_spill_slot(anvil_mir_func_t *func,
                                  anvil_mir_reg_class_t reg_class,
                                  uint16_t size_bits);

typedef struct
{
    size_t words_per_block;
    uint64_t *live_in;
    uint64_t *live_out;
    size_t *first_instr;
    size_t *last_instr;
} anvil_mir_liveness_t;

/* The block graph: each block's successors and predecessors (CSR), one
 * entry per branch target, so a conditional branch whose targets are one
 * block appears twice. */
typedef struct
{
    size_t *successor_offsets;
    size_t *predecessor_offsets;
    size_t *successors;
    size_t *predecessors;
} anvil_mir_cfg_t;

bool anvil_mir_cfg_build(const anvil_mir_func_t *func, anvil_mir_cfg_t *cfg);
void anvil_mir_cfg_destroy(anvil_mir_cfg_t *cfg);

/* Dominance over the block graph from the entry: reverse postorder and
 * immediate dominators (anvil_graph_dominators). */
typedef struct
{
    size_t *rpo;
    size_t reachable;
    size_t *rank;
    size_t *idom;
} anvil_mir_dominance_t;

bool anvil_mir_dominance_build(const anvil_mir_func_t *func, const anvil_mir_cfg_t *cfg, anvil_mir_dominance_t *dom);
void anvil_mir_dominance_destroy(anvil_mir_dominance_t *dom);

/* The natural loops of the block graph (anvil_graph_loop_analysis: a header
 * and every block reaching a branch back to it from a block it dominates
 * without passing it, cold branches included), with per loop whether it is
 * hot: some latch is not cold (a loop only a rare path repeats does not run
 * often). */
struct anvil_mir_natural_loops
{
    anvil_mir_cfg_t cfg;
    anvil_mir_dominance_t dom;
    anvil_loop_analysis_t loops;
    bool *hot;
};

/* False without memory or for a branch to no block. */
bool anvil_mir_loops_build(const anvil_mir_func_t *func, anvil_mir_natural_loops_t *loops);
void anvil_mir_loops_destroy(anvil_mir_natural_loops_t *loops);

/* The innermost hot loop containing `block` (SIZE_MAX: none). */
size_t anvil_mir_hot_loop_of(const anvil_mir_natural_loops_t *loops, size_t block);
/* Each block's frequency (anvil_graph_block_frequencies over the block
 * graph of `loops`: a BR goes to its block always, a BR_COND by its
 * probability).  NULL without memory. */
uint64_t *anvil_mir_block_frequencies(const anvil_mir_func_t *func, const anvil_mir_natural_loops_t *loops);

bool anvil_mir_compute_liveness(const anvil_mir_func_t *func, anvil_mir_liveness_t *result);
/* Spill weights' numerators: each vreg's definitions and uses, each counted
 * 8 per hot natural loop around it (up to three levels).
 * NULL without memory. */
uint64_t *anvil_mir_use_weights(const anvil_mir_func_t *func);
/* A value's spill density: its use weight over the positions it holds a
 * register at.  Compared exactly, by cross-multiplication. */
typedef struct {
    uint64_t weight;
    uint64_t length;
} anvil_mir_density_t;

/* The density of `weight` over `positions`, two more counted so an empty
 * interval has a length. */
static inline anvil_mir_density_t anvil_mir_density(uint64_t weight, uint64_t positions)
{
    return (anvil_mir_density_t){weight, positions + 2};
}

static inline int anvil_mir_density_compare(anvil_mir_density_t a, anvil_mir_density_t b)
{
    /* Products beyond 64 bits (never on functions of real size) compare
     * by quotients. */
    if ((b.length && a.weight > UINT64_MAX / b.length) || (a.length && b.weight > UINT64_MAX / a.length)) {
        uint64_t qa = a.length ? a.weight / a.length : UINT64_MAX, qb = b.length ? b.weight / b.length : UINT64_MAX;
        return qa < qb ? -1 : qa > qb;
    }
    uint64_t left = a.weight * b.length, right = b.weight * a.length;
    return left < right ? -1 : left > right;
}
/* Each value's definition when it is its only one and recomputable from
 * nothing (anvil_mir_instr_recomputable; not a live-in), NULL entries
 * otherwise.  NULL without memory. */
const anvil_mir_instr_t **anvil_mir_recompute_definitions(const anvil_mir_func_t *func);
void anvil_mir_liveness_destroy(anvil_mir_liveness_t *result);
bool anvil_mir_verify_clobbers(const anvil_mir_func_t *func, char *error, size_t error_len);
/* After allocation: every read of a value in a register finds it there
 * (no other value's write, clobber or printer scratch in between), and
 * every value live out of a block is in its register at the block's end. */
bool anvil_mir_verify_registers(const anvil_mir_func_t *func, char *error, size_t error_len);
/* Each value's definition when it has one, or when all of its definitions
 * are loads or all integer compares (one standing for them); NULL entries
 * otherwise.  NULL without memory. */
const anvil_mir_instr_t **anvil_mir_single_definitions(const anvil_mir_func_t *func);
/* Whether `instr` is a ZEXT/SEXT the register of its operand already holds
 * (`defs` from anvil_mir_single_definitions): a view, like a copy's. */
bool anvil_mir_extension_view(const anvil_mir_func_t *func, const anvil_mir_instr_t *const *defs, const anvil_mir_instr_t *instr);
/* Whether `instr` defines a value that may share its one operand's register
 * and read the same bits there: a copy, a truncation or an extension view.
 * The allocator's view sharing, the scratch relief and the register walk
 * all take this one definition. */
bool anvil_mir_register_view(const anvil_mir_func_t *func, const anvil_mir_instr_t *const *defs, const anvil_mir_instr_t *instr);
/* After allocation: the registers of `reg_class` instruction `instr` gives
 * new contents besides its result (clobbers and printer scratch), less the
 * scratch register it reads an operand from when that operand is there
 * (anvil_mir_set_instr_operand_reg: the printer writes it with the value it
 * holds). */
uint64_t anvil_mir_instr_overwrites(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, anvil_mir_reg_class_t reg_class);
/* The register a value is allocated to (anvil_mir_register_key), or
 * SIZE_MAX for a value in no register: spilled, unassigned or registerless. */
size_t anvil_mir_assigned_register(const anvil_mir_func_t *func, anvil_mir_vreg_t value);
/* After allocation, the contents of the registers through a block: the one
 * model the allocation verifier (anvil_mir_verify_registers) checks and the
 * held-register reuse (anvil_regalloc_allocate) rewrites by.  Each register
 * holds contents (a number; 0: unknown) and each value in a register the
 * contents it was given.  A definition gives its register new contents,
 * except a copy, truncation or extension view (anvil_mir_extension_view) in
 * the register of its operand, which keeps them (the register is
 * unchanged); clobbers and printer scratch (anvil_mir_instr_overwrites)
 * give their registers new contents.  Values live into the block start with
 * the contents of their register, those sharing one alike.  Each value in a
 * register also has an equal-value number: a copy of one class and width
 * takes its operand's, any other value its register's contents.  A value
 * holds the low bits of the contents its number names, so two values of one
 * width with the same number hold the same bits. */
typedef struct {
    const anvil_mir_func_t *func;
    anvil_mir_liveness_t liveness;
    const anvil_mir_instr_t **defs;
    /* Per register key: its contents, and the value they were last given to
     * (ANVIL_MIR_NO_VREG once something else writes the register). */
    size_t *holds;
    anvil_mir_vreg_t *owner;
    /* Per value, counting in `block` only when stamp is block + 1. */
    size_t *contents;
    size_t *equal;
    size_t *stamp;
    size_t block, next;
} anvil_mir_register_walk_t;
/* False without memory (nothing to destroy then). */
bool anvil_mir_register_walk_init(anvil_mir_register_walk_t *walk, const anvil_mir_func_t *func);
void anvil_mir_register_walk_destroy(anvil_mir_register_walk_t *walk);
/* Starts `block`, which has instructions: seeds its live-in values. */
void anvil_mir_register_walk_enter(anvil_mir_register_walk_t *walk, size_t block);
/* Applies `instr`, the block's next instruction: its overwrites, then its
 * definition. */
void anvil_mir_register_walk_step(anvil_mir_register_walk_t *walk, const anvil_mir_instr_t *instr);
/* A value's contents and equal-value number in the current block; 0 when it
 * has none there. */
size_t anvil_mir_register_walk_contents(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value);
size_t anvil_mir_register_walk_equal(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value);
/* Whether the register of a value with contents in the current block holds
 * other contents now. */
bool anvil_mir_register_walk_lost(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value);
bool anvil_mir_split_spilled_intervals(anvil_mir_func_t *func, bool *changed);
/* After allocation: a spilled value a loop refers to moves, inside the
 * loop, into a copy in a register nothing occupies there (the scratch
 * registers last), copied on the edges into the loop and back to the slot
 * on the edges out of it when the copy may hold a newer value, so the loop
 * reads and writes a register instead of the slot (doc/BACKENDS.md,
 * "Splitting around loops"). */
bool anvil_mir_split_around_loops(anvil_mir_func_t *func, const anvil_regalloc_class_config_t *configs, size_t num_configs,
                                  const anvil_regalloc_class_config_t *scratch_configs, size_t num_scratch_configs);
/* anvil_mir_instr_recomputable in one instruction: not a constant or a
 * symbol address the target calls expensive (anvil_mir_func_set_recompute_costs),
 * nor an FP constant. */
bool anvil_mir_instr_cheaply_recomputable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr);
/* From now on spill code may come between a compare and the SELECT after
 * it (func->unbundled_selects); such a compare, registerless because the
 * select read its flags, holds its boolean in a register again. */
void anvil_mir_unbundle_selects(anvil_mir_func_t *func);
/* Spills values that occupy scratch registers where a bundle's reloads do
 * not fit (anvil_mir_materialize_spills would fail there); *changed tells
 * whether any was. */
bool anvil_mir_spill_for_scratch(anvil_mir_func_t *func, const anvil_regalloc_class_config_t *scratch_configs,
                                 size_t num_scratch_configs, bool *changed);
/* split_class[c]: whether values of class c are split (no allocatable
 * register of the class survives the cold calls). */
bool anvil_mir_split_around_cold_calls(anvil_mir_func_t *func, const bool *split_class);

#endif /* ANVIL_MACHINE_INTERNAL_H */
