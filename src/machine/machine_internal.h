/*
 * ANVIL - Internal MachineIR structures.
 */

#ifndef ANVIL_MACHINE_INTERNAL_H
#define ANVIL_MACHINE_INTERNAL_H

#include "anvil/anvil_machine.h"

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
    anvil_fcmp_pred_t fcmp_pred;
    uint8_t widening;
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
    anvil_mir_spill_slot_info_t *spill_slots;
    size_t num_spills;
    size_t cap_spills;
    size_t num_pinned_spills; /* Explicit interval-split storage survives reallocation. */
    /* Spill materialization keeps a compare and the select reading it
     * together (mir_bundle_continues) unless this is set: an allocation
     * whose reloads do not fit that way retries without. */
    bool unbundled_selects;
    FILE *dump;  /* written after allocation (anvil_ctx_set_mir_dump) */
    bool incoming_args_reloadable;  /* anvil_mir_func_set_incoming_args_reloadable */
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
};

bool anvil_mir_valid_vreg(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg);

/* A class's physical registers fit a 64-bit mask; a register's key among
 * every class's registers numbers them all at once. */
enum { ANVIL_MIR_CLASS_REGISTERS = 64, ANVIL_MIR_REGISTER_KEYS = ANVIL_MIR_REG_CLASS_COUNT * ANVIL_MIR_CLASS_REGISTERS };

static inline size_t anvil_mir_register_key(anvil_mir_reg_class_t reg_class, int reg)
{
    return (size_t)reg_class * ANVIL_MIR_CLASS_REGISTERS + (size_t)reg;
}
bool anvil_mir_prepare_assignments(anvil_mir_func_t *func);
/* Operations a two-address form computes into their first operand. */
bool anvil_mir_op_overwrites_first(anvil_mir_opcode_t op);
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

bool anvil_mir_compute_liveness(const anvil_mir_func_t *func, anvil_mir_liveness_t *result);
/* Spill weights' numerators: each vreg's definitions and uses, each counted
 * 8 per loop level around it (up to three levels; loops are the back edges
 * of the block order).  NULL without memory. */
double *anvil_mir_use_weights(const anvil_mir_func_t *func);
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
bool anvil_mir_split_spilled_intervals(anvil_mir_func_t *func, bool *changed);
/* anvil_mir_instr_recomputable in one instruction: not a constant or a
 * symbol address the target calls expensive (anvil_mir_func_set_recompute_costs). */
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
