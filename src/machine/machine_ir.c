/*
 * ANVIL - MachineIR container implementation.
 */

#include "machine_internal.h"
#include "anvil/anvil_internal.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *mir_strdup(const char *str)
{
    if (!str) str = "";

    size_t len = strlen(str) + 1;
    char *copy = malloc(len);
    if (!copy) return NULL;

    memcpy(copy, str, len);
    return copy;
}

anvil_mir_func_t *anvil_mir_func_create(const char *name)
{
    anvil_mir_func_t *func = calloc(1, sizeof(*func));
    if (!func) return NULL;

    func->name = mir_strdup(name ? name : "mir_func");
    if (!func->name) {
        free(func);
        return NULL;
    }

    func->linkage = ANVIL_LINK_EXTERNAL;
    func->current_block = ANVIL_MIR_NO_BLOCK;
    func->loop_align = 1;
    if (anvil_mir_add_block(func, "entry") == ANVIL_MIR_NO_BLOCK) {
        free(func->name);
        free(func);
        return NULL;
    }

    return func;
}

void anvil_mir_test_fail_alloc_after(anvil_mir_func_t *func, size_t successes)
{
    if (!func)
        return;
    func->alloc_fail.enabled = true;
    func->alloc_fail.after = successes;
}

void anvil_mir_test_disable_alloc_fail(anvil_mir_func_t *func)
{
    if (func)
        func->alloc_fail.enabled = false;
}

void anvil_mir_func_share_alloc_fail(anvil_mir_func_t *func, anvil_alloc_fail_t *shared)
{
    if (func)
        func->shared_alloc_fail = shared;
}

/* Functions are only ever allocated mutable (anvil_mir_func_create), so
 * the countdown may change through a const view. */
static bool mir_alloc_fails(const anvil_mir_func_t *func)
{
    anvil_mir_func_t *counted = (anvil_mir_func_t *)func;
    return anvil_alloc_fail_next(&counted->alloc_fail) || (func->shared_alloc_fail && anvil_alloc_fail_next(func->shared_alloc_fail));
}

void *anvil_mir_calloc(const anvil_mir_func_t *func, size_t count, size_t size)
{
    return mir_alloc_fails(func) ? NULL : calloc(count, size);
}

void *anvil_mir_realloc(const anvil_mir_func_t *func, void *ptr, size_t size)
{
    return mir_alloc_fails(func) ? NULL : realloc(ptr, size);
}

void anvil_mir_func_destroy(anvil_mir_func_t *func)
{
    if (!func) return;

    for (size_t i = 0; i < func->num_instrs; i++) {
        free(func->instrs[i].uses);
        free(func->instrs[i].symbol);
    }
    free(func->instrs);
    for (size_t i = 0; i < func->num_blocks; i++) {
        free(func->blocks[i].name);
    }
    free(func->blocks);
    for (size_t i = 0; i < func->num_string_literals; i++) {
        free(func->string_literals[i].label);
        free(func->string_literals[i].value);
    }
    free(func->string_literals);
    free(func->vregs);
    free(func->assignments);
    free(func->register_aliases);
    free(func->spill_slots);
    free(func->frame_slots);
    free(func->name);
    free(func);
}

const char *anvil_mir_func_name(const anvil_mir_func_t *func)
{
    return func ? func->name : NULL;
}

void anvil_mir_func_set_linkage(anvil_mir_func_t *func, anvil_linkage_t linkage)
{
    if (func)
        func->linkage = linkage;
}

anvil_linkage_t anvil_mir_func_linkage(const anvil_mir_func_t *func)
{
    return func ? func->linkage : ANVIL_LINK_EXTERNAL;
}

void anvil_mir_func_set_cpu_features(anvil_mir_func_t *func, anvil_cpu_features_t features)
{
    if (func)
        func->cpu_features = features;
}

void anvil_mir_func_set_stack_alignment(anvil_mir_func_t *func, uint32_t alignment)
{
    if (func)
        func->stack_alignment = alignment;
}

uint32_t anvil_mir_func_stack_alignment(const anvil_mir_func_t *func)
{
    return func ? func->stack_alignment : 0;
}

void anvil_mir_func_set_cpu_model(anvil_mir_func_t *func, anvil_cpu_model_t model)
{
    if (func)
        func->cpu_model = model;
}

void anvil_mir_func_set_fp_environment_kept(anvil_mir_func_t *func, bool kept)
{
    if (func)
        func->fp_environment_kept = kept;
}

bool anvil_mir_func_fp_environment_kept(const anvil_mir_func_t *func)
{
    return func && func->fp_environment_kept;
}

void anvil_mir_func_set_dump(anvil_mir_func_t *func, FILE *out)
{
    if (func)
        func->dump = out;
}

FILE *anvil_mir_func_dump(const anvil_mir_func_t *func)
{
    return func ? func->dump : NULL;
}

void anvil_mir_func_set_incoming_args_reloadable(anvil_mir_func_t *func, bool reloadable)
{
    if (func)
        func->incoming_args_reloadable = reloadable;
}

void anvil_mir_func_set_frame_reach(anvil_mir_func_t *func, int64_t bytes)
{
    if (func)
        func->frame_reach = bytes;
}

void anvil_mir_func_set_keep_frame_memory(anvil_mir_func_t *func, bool keep)
{
    if (func)
        func->keep_frame_memory = keep;
}

void anvil_mir_func_set_recompute_costs(anvil_mir_func_t *func, anvil_mir_expensive_constant_fn expensive, void *user, bool symbol_addresses_expensive)
{
    if (func) {
        func->expensive_constant = expensive;
        func->expensive_user = user;
        func->symbol_addresses_expensive = symbol_addresses_expensive;
    }
}

void anvil_mir_func_set_debug_loc(anvil_mir_func_t *func, anvil_debug_loc_t loc)
{
    if (func)
        func->current_loc = loc;
}

anvil_debug_loc_t anvil_mir_instr_debug_loc(const anvil_mir_func_t *func, size_t index)
{
    if (!func || index >= func->num_instrs)
        return ANVIL_DEBUG_NO_LOC;
    return func->instrs[index].loc;
}

void anvil_mir_func_set_debug_source(anvil_mir_func_t *func, const anvil_func_t *source)
{
    if (func)
        func->debug_source = source;
}

const anvil_func_t *anvil_mir_func_debug_source(const anvil_mir_func_t *func)
{
    return func ? func->debug_source : NULL;
}

void anvil_mir_func_set_sched_model(anvil_mir_func_t *func, const anvil_sched_model_t *model)
{
    if (func)
        func->sched_model = model;
}

const anvil_sched_model_t *anvil_mir_func_sched_model(const anvil_mir_func_t *func)
{
    return func ? func->sched_model : NULL;
}

void anvil_mir_func_set_memory_disjoint(anvil_mir_func_t *func, anvil_mir_disjoint_fn disjoint)
{
    if (func)
        func->memory_disjoint = disjoint;
}

const void *anvil_mir_get_instr_memory_location(const anvil_mir_func_t *func, size_t index, size_t *bytes)
{
    if (!func || index >= func->num_instrs)
        return NULL;
    if (bytes)
        *bytes = func->instrs[index].memory_bytes;
    return func->instrs[index].memory_location;
}

bool anvil_mir_set_instr_memory_location(anvil_mir_func_t *func, size_t index, const void *location, size_t bytes)
{
    if (!func || index >= func->num_instrs || (func->instrs[index].op != ANVIL_MIR_OP_LOAD && func->instrs[index].op != ANVIL_MIR_OP_STORE) ||
        (location && !bytes))
        return false;
    func->instrs[index].memory_location = location;
    func->instrs[index].memory_bytes = location ? bytes : 0;
    return true;
}

void anvil_mir_func_set_loop_alignment(anvil_mir_func_t *func, unsigned bytes, unsigned max_skip)
{
    if (!func || !bytes || (bytes & (bytes - 1)))
        return;
    func->loop_align = bytes;
    func->loop_align_max_skip = max_skip;
}

unsigned anvil_mir_func_loop_alignment(const anvil_mir_func_t *func, unsigned *max_skip)
{
    if (max_skip)
        *max_skip = func ? func->loop_align_max_skip : 0;
    return func ? func->loop_align : 1;
}

anvil_cpu_features_t anvil_mir_func_cpu_features(const anvil_mir_func_t *func)
{
    return func ? func->cpu_features : 0;
}

anvil_cpu_model_t anvil_mir_func_cpu_model(const anvil_mir_func_t *func)
{
    return func ? func->cpu_model : ANVIL_CPU_GENERIC;
}

static bool mir_valid_block(const anvil_mir_func_t *func,
                            anvil_mir_block_t block)
{
    return func && block != ANVIL_MIR_NO_BLOCK && (size_t)block < func->num_blocks;
}

static bool reserve_blocks(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_blocks) return true;

    size_t new_cap = func->cap_blocks ? func->cap_blocks * 2 : 8;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_block_data_t *grown = realloc(func->blocks,
                                            new_cap * sizeof(*grown));
    if (!grown) return false;

    func->blocks = grown;
    func->cap_blocks = new_cap;
    return true;
}

anvil_mir_block_t anvil_mir_add_block(anvil_mir_func_t *func,
                                      const char *name)
{
    if (!func || func->num_blocks >= UINT32_MAX) return ANVIL_MIR_NO_BLOCK;
    if (!reserve_blocks(func, func->num_blocks + 1)) return ANVIL_MIR_NO_BLOCK;

    char *name_copy = mir_strdup(name ? name : "");
    if (!name_copy) return ANVIL_MIR_NO_BLOCK;

    anvil_mir_block_t block = (anvil_mir_block_t)func->num_blocks++;
    func->blocks[block].name = name_copy;
    func->blocks[block].first_instr = SIZE_MAX;
    func->blocks[block].num_instrs = 0;
    func->blocks[block].cold = false;
    func->current_block = block;
    return block;
}

bool anvil_mir_set_current_block(anvil_mir_func_t *func,
                                 anvil_mir_block_t block)
{
    if (!mir_valid_block(func, block)) return false;
    func->current_block = block;
    return true;
}

anvil_mir_block_t anvil_mir_current_block(const anvil_mir_func_t *func)
{
    return func ? func->current_block : ANVIL_MIR_NO_BLOCK;
}

size_t anvil_mir_num_blocks(const anvil_mir_func_t *func)
{
    return func ? func->num_blocks : 0;
}

/* The blocks a branch goes to (one for BR, two for BR_COND, equal or not),
 * in `targets`; how many. */
static size_t mir_branch_targets(const anvil_mir_instr_t *instr, anvil_mir_block_t targets[2])
{
    if (instr->op == ANVIL_MIR_OP_BR) {
        targets[0] = instr->true_block;
        return 1;
    }
    if (instr->op != ANVIL_MIR_OP_BR_COND)
        return 0;
    targets[0] = instr->true_block;
    targets[1] = instr->false_block;
    return 2;
}

static void mir_block_lasts(const anvil_mir_func_t *func, size_t *last);
static bool mir_op_is_terminator(anvil_mir_opcode_t op);

/* A loop's first printed block is aligned only where what falls into it
 * from the block printed before runs at most 1 / MIR_ALIGN_FALL_IN_RATIO
 * as often as it: the padding runs on every fall-in. */
enum { MIR_ALIGN_FALL_IN_RATIO = 5 };

/* How often block `from` (its last instruction `last`, SIZE_MAX: none)
 * goes on into `top` without a branch: its fall-through or the side of its
 * branch that lands there (`forward`: where a branch lands). */
static uint64_t mir_fall_in_frequency(const anvil_mir_func_t *func, const anvil_mir_block_t *forward, size_t last, uint64_t from_frequency, size_t top)
{
    const anvil_mir_instr_t *instr = last != SIZE_MAX ? &func->instrs[last] : NULL;
    if (!instr || !mir_op_is_terminator(instr->op))
        return from_frequency;
    uint64_t fall = 0;
    const anvil_mir_block_t targets[] = {instr->true_block, instr->false_block};
    for (size_t side = 0; side < 2; side++) {
        if (targets[side] < func->num_blocks && forward[targets[side]] == top)
            fall += anvil_frequency_scale(from_frequency, anvil_mir_successor_probability(func, last, side), ANVIL_PROB_BITS);
    }
    return fall;
}

bool anvil_mir_loop_header_blocks(const anvil_mir_func_t *func, bool *headers)
{
    if (!func || !headers)
        return false;
    size_t blocks = func->num_blocks ? func->num_blocks : 1;
    anvil_mir_block_t *forward = anvil_mir_calloc(func, blocks, sizeof(*forward));
    size_t *lasts = anvil_mir_calloc(func, blocks, sizeof(*lasts));
    anvil_mir_natural_loops_t loops;
    if (!forward || !lasts || !anvil_mir_block_forwards(func, forward) || !anvil_mir_loops_build(func, &loops)) {
        free(forward);
        free(lasts);
        return false;
    }
    uint64_t *frequency = anvil_mir_block_frequencies(func, &loops);
    if (!frequency) {
        free(forward);
        free(lasts);
        anvil_mir_loops_destroy(&loops);
        return false;
    }
    mir_block_lasts(func, lasts);
    for (size_t block = 0; block < func->num_blocks; block++)
        headers[block] = false;
    for (size_t loop = 0; loop < loops.loops.count; loop++) {
        if (!loops.hot[loop])
            continue;
        size_t top = 0;
        while (top < func->num_blocks && (!anvil_loop_contains(&loops.loops, loop, top) || forward[top] != top))
            top++;
        if (top >= func->num_blocks)
            continue;
        size_t before = top;
        while (before-- > 0 && forward[before] != before)
            ;
        uint64_t fall = before < top ? mir_fall_in_frequency(func, forward, lasts[before], frequency[before], top) : 0;
        headers[top] = fall <= frequency[top] / MIR_ALIGN_FALL_IN_RATIO;
    }
    free(frequency);
    free(forward);
    free(lasts);
    anvil_mir_loops_destroy(&loops);
    return true;
}

bool anvil_mir_has_returning_call(const anvil_mir_func_t *func)
{
    for (size_t index = 0; func && index < func->num_instrs; index++)
        if (func->instrs[index].op == ANVIL_MIR_OP_CALL && !func->instrs[index].tail)
            return true;
    return false;
}

bool anvil_mir_needs_frame_record(const anvil_mir_func_t *func)
{
    if (!func || anvil_mir_has_returning_call(func))
        return true;
    for (size_t index = 0; index < func->num_instrs; index++) {
        switch (func->instrs[index].op) {
        case ANVIL_MIR_OP_CALL_STACK_ARG:
        case ANVIL_MIR_OP_VA_START:
            return true;
        default:
            if (anvil_mir_op_moves_stack_pointer(func->instrs[index].op))
                return true;
            break;
        }
    }
    return false;
}

bool anvil_mir_op_moves_stack_pointer(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_DYN_ALLOCA || op == ANVIL_MIR_OP_STACK_RESTORE;
}

bool anvil_mir_moves_stack_pointer(const anvil_mir_func_t *func)
{
    for (size_t index = 0; func && index < func->num_instrs; index++)
        if (anvil_mir_op_moves_stack_pointer(func->instrs[index].op))
            return true;
    return false;
}

bool anvil_mir_has_op(const anvil_mir_func_t *func, anvil_mir_opcode_t op)
{
    for (size_t index = 0; func && index < func->num_instrs; index++)
        if (func->instrs[index].op == op)
            return true;
    return false;
}

bool anvil_mir_set_block_cold(anvil_mir_func_t *func, anvil_mir_block_t block, bool cold)
{
    if (!mir_valid_block(func, block)) return false;
    func->blocks[block].cold = cold;
    return true;
}

bool anvil_mir_get_block_info(const anvil_mir_func_t *func,
                              anvil_mir_block_t block,
                              anvil_mir_block_info_t *out_info)
{
    if (!mir_valid_block(func, block) || !out_info) return false;

    const anvil_mir_block_data_t *data = &func->blocks[block];
    out_info->name = data->name;
    out_info->first_instr = data->first_instr == SIZE_MAX ? 0 : data->first_instr;
    out_info->num_instrs = data->num_instrs;
    out_info->cold = data->cold;
    return true;
}

bool anvil_mir_valid_vreg(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    return func && vreg != ANVIL_MIR_NO_VREG && (size_t)vreg < func->num_vregs;
}

static bool valid_reg_class(anvil_mir_reg_class_t reg_class)
{
    return reg_class >= ANVIL_MIR_REG_GPR &&
           reg_class < ANVIL_MIR_REG_CLASS_COUNT;
}

static bool reserve_vregs(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_vregs) return true;

    size_t new_cap = func->cap_vregs ? func->cap_vregs * 2 : 16;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_vreg_info_t *grown = realloc(func->vregs,
                                           new_cap * sizeof(*grown));
    if (!grown) return false;

    func->vregs = grown;
    func->cap_vregs = new_cap;
    return true;
}

/* The record of a new value: fixed to `fixed_reg`, or -1 for none; no ABI
 * extension, live-in or registerless mark. */
static anvil_mir_vreg_info_t new_vreg_info(anvil_mir_reg_class_t reg_class, uint16_t size_bits, bool is_signed, int fixed_reg)
{
    return (anvil_mir_vreg_info_t){ .reg_class = reg_class, .size_bits = size_bits, .is_signed = is_signed, .has_fixed_reg = fixed_reg >= 0,
                                     .fixed_phys_reg = fixed_reg };
}

anvil_mir_vreg_t anvil_mir_add_vreg_typed(anvil_mir_func_t *func,
                                          anvil_mir_reg_class_t reg_class,
                                          uint16_t size_bits,
                                          bool is_signed)
{
    if (!func || func->num_vregs >= UINT32_MAX) return ANVIL_MIR_NO_VREG;
    if (!valid_reg_class(reg_class) || size_bits == 0) return ANVIL_MIR_NO_VREG;
    if (!reserve_vregs(func, func->num_vregs + 1)) return ANVIL_MIR_NO_VREG;

    anvil_mir_clear_allocations(func);

    anvil_mir_vreg_t vreg = (anvil_mir_vreg_t)func->num_vregs++;
    func->vregs[vreg] = new_vreg_info(reg_class, size_bits, is_signed, -1);
    return vreg;
}

anvil_mir_vreg_t anvil_mir_add_vreg_ex(anvil_mir_func_t *func,
                                       anvil_mir_reg_class_t reg_class,
                                       uint16_t size_bits)
{
    return anvil_mir_add_vreg_typed(func, reg_class, size_bits, false);
}

anvil_mir_vreg_t anvil_mir_add_vreg(anvil_mir_func_t *func)
{
    return anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
}

const anvil_mir_vreg_info_t *
anvil_mir_get_vreg_info(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    if (!anvil_mir_valid_vreg(func, vreg)) return NULL;
    return &func->vregs[vreg];
}

bool anvil_mir_set_vreg_signed(anvil_mir_func_t *func,
                               anvil_mir_vreg_t vreg,
                               bool is_signed)
{
    if (!anvil_mir_valid_vreg(func, vreg)) return false;
    func->vregs[vreg].is_signed = is_signed;
    return true;
}

bool anvil_mir_set_live_in(anvil_mir_func_t *func, anvil_mir_vreg_t vreg,
                           bool is_live_in)
{
    if (!anvil_mir_valid_vreg(func, vreg)) return false;
    anvil_mir_clear_allocations(func);
    func->vregs[vreg].is_live_in = is_live_in;
    return true;
}

bool anvil_mir_set_vreg_extended(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, uint16_t bits, bool sign)
{
    if (!anvil_mir_valid_vreg(func, vreg) || func->vregs[vreg].reg_class != ANVIL_MIR_REG_GPR)
        return false;
    func->vregs[vreg].extended_bits = bits;
    func->vregs[vreg].extended_signed = sign;
    return true;
}

bool anvil_mir_set_registerless(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, bool registerless)
{
    if (!anvil_mir_valid_vreg(func, vreg))
        return false;
    anvil_mir_clear_allocations(func);
    func->vregs[vreg].registerless = registerless;
    return true;
}

bool anvil_mir_set_narrow(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, bool narrow)
{
    if (!anvil_mir_valid_vreg(func, vreg))
        return false;
    anvil_mir_clear_allocations(func);
    func->vregs[vreg].narrow = narrow;
    return true;
}

bool anvil_mir_set_fixed_reg(anvil_mir_func_t *func, anvil_mir_vreg_t vreg,
                             int phys_reg)
{
    if (!anvil_mir_valid_vreg(func, vreg) || phys_reg < 0) return false;

    anvil_mir_clear_allocations(func);
    func->vregs[vreg].has_fixed_reg = true;
    func->vregs[vreg].fixed_phys_reg = phys_reg;
    return true;
}

bool anvil_mir_clear_fixed_reg(anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    if (!anvil_mir_valid_vreg(func, vreg)) return false;

    anvil_mir_clear_allocations(func);
    func->vregs[vreg].has_fixed_reg = false;
    func->vregs[vreg].fixed_phys_reg = -1;
    return true;
}

static bool reserve_instrs(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_instrs) return true;

    size_t new_cap = func->cap_instrs ? func->cap_instrs * 2 : 16;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_instr_t *grown = realloc(func->instrs,
                                       new_cap * sizeof(*grown));
    if (!grown) return false;

    func->instrs = grown;
    func->cap_instrs = new_cap;
    return true;
}

static bool add_instr_full(anvil_mir_func_t *func, anvil_mir_opcode_t op,
                           anvil_mir_vreg_t def,
                           const anvil_mir_vreg_t *uses,
                           size_t num_uses,
                           bool has_imm,
                           int64_t imm,
                           const char *symbol,
                           anvil_mir_block_t true_block,
                           anvil_mir_block_t false_block)
{
    if (!func || op == ANVIL_MIR_OP_INVALID) return false;
    if (!mir_valid_block(func, func->current_block)) return false;
    if (def != ANVIL_MIR_NO_VREG && !anvil_mir_valid_vreg(func, def)) {
        return false;
    }
    if (true_block != ANVIL_MIR_NO_BLOCK && !mir_valid_block(func, true_block)) {
        return false;
    }
    if (false_block != ANVIL_MIR_NO_BLOCK && !mir_valid_block(func, false_block)) {
        return false;
    }
    if (num_uses > 0 && !uses) return false;

    for (size_t i = 0; i < num_uses; i++) {
        if (!anvil_mir_valid_vreg(func, uses[i])) return false;
    }

    anvil_mir_vreg_t *uses_copy = NULL;
    if (num_uses > 0) {
        uses_copy = malloc(num_uses * sizeof(*uses_copy));
        if (!uses_copy) return false;
        memcpy(uses_copy, uses, num_uses * sizeof(*uses_copy));
    }

    char *symbol_copy = NULL;
    if (symbol) {
        symbol_copy = mir_strdup(symbol);
        if (!symbol_copy) {
            free(uses_copy);
            return false;
        }
    }

    if (!reserve_instrs(func, func->num_instrs + 1)) {
        free(uses_copy);
        free(symbol_copy);
        return false;
    }

    size_t instr_index = func->num_instrs++;
    anvil_mir_instr_t *instr = &func->instrs[instr_index];
    memset(instr, 0, sizeof(*instr));
    instr->op = op;
    instr->def = def;
    instr->uses = uses_copy;
    instr->num_uses = num_uses;
    instr->block = func->current_block;
    instr->true_block = true_block;
    instr->false_block = false_block;
    instr->has_imm = has_imm;
    instr->imm = imm;
    instr->call_cc = ANVIL_CC_DEFAULT;
    instr->memory_access = (anvil_memory_access_t){ 0 };
    instr->call_effects = op == ANVIL_MIR_OP_CALL ? ANVIL_EFFECT_ALL : 0;
    memset(instr->clobbers, 0, sizeof(instr->clobbers));
    instr->symbol = symbol_copy;
    instr->spill_slot = -1;
    instr->frame_slot = -1;
    instr->loc = func->current_loc;

    anvil_mir_block_data_t *block = &func->blocks[func->current_block];
    if (block->num_instrs == 0) {
        block->first_instr = instr_index;
    }
    block->num_instrs++;

    anvil_mir_clear_allocations(func);
    return true;
}

bool anvil_mir_add_instr(anvil_mir_func_t *func, anvil_mir_opcode_t op,
                         anvil_mir_vreg_t def,
                         const anvil_mir_vreg_t *uses,
                         size_t num_uses)
{
    if (op == ANVIL_MIR_OP_CALL) return false;
    return add_instr_full(func, op, def, uses, num_uses, false, 0, NULL,
                          ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_instr_imm(anvil_mir_func_t *func, anvil_mir_opcode_t op,
                             anvil_mir_vreg_t def, int64_t imm)
{
    if (op == ANVIL_MIR_OP_CALL) return false;
    return add_instr_full(func, op, def, NULL, 0, true, imm, NULL,
                          ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_instr_imm_uses(anvil_mir_func_t *func,
                                  anvil_mir_opcode_t op,
                                  anvil_mir_vreg_t def,
                                  const anvil_mir_vreg_t *uses,
                                  size_t num_uses,
                                  int64_t imm)
{
    if (op == ANVIL_MIR_OP_CALL) return false;
    return add_instr_full(func, op, def, uses, num_uses, true, imm, NULL,
                          ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_instr_symbol(anvil_mir_func_t *func,
                                anvil_mir_opcode_t op,
                                anvil_mir_vreg_t def,
                                const anvil_mir_vreg_t *uses,
                                size_t num_uses,
                                const char *symbol)
{
    if (op == ANVIL_MIR_OP_CALL) return false;
    return add_instr_full(func, op, def, uses, num_uses, false, 0, symbol,
                          ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_instr_symbol_imm(anvil_mir_func_t *func,
                                    anvil_mir_opcode_t op,
                                    anvil_mir_vreg_t def,
                                    const anvil_mir_vreg_t *uses,
                                    size_t num_uses,
                                    const char *symbol,
                                    int64_t imm)
{
    if (op == ANVIL_MIR_OP_CALL) return false;
    return add_instr_full(func, op, def, uses, num_uses, true, imm,
                          symbol, ANVIL_MIR_NO_BLOCK,
                          ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_call(anvil_mir_func_t *func,
                        anvil_mir_vreg_t def,
                        const anvil_mir_vreg_t *uses,
                        size_t num_uses,
                        const char *symbol,
                        anvil_cc_t call_cc,
                        bool has_abi_imm,
                        int64_t abi_imm)
{
    if (call_cc <= ANVIL_CC_DEFAULT || (unsigned)call_cc >= ANVIL_CC_COUNT) return false;
    if (!add_instr_full(func, ANVIL_MIR_OP_CALL, def, uses, num_uses,
                        has_abi_imm, abi_imm, symbol,
                        ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK)) {
        return false;
    }
    func->instrs[func->num_instrs - 1].call_cc = call_cc;
    return true;
}

static bool reserve_frame_slots(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_frame_slots) return true;

    size_t new_cap = func->cap_frame_slots ? func->cap_frame_slots * 2 : 8;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_frame_slot_info_t *grown =
        realloc(func->frame_slots, new_cap * sizeof(*grown));
    if (!grown) return false;

    func->frame_slots = grown;
    func->cap_frame_slots = new_cap;
    return true;
}

int anvil_mir_add_frame_slot(anvil_mir_func_t *func,
                             size_t size_bytes,
                             uint32_t align_bytes)
{
    if (!func || size_bytes == 0 || size_bytes > (size_t)INT_MAX || align_bytes == 0 ||
        (align_bytes & (align_bytes - 1)) != 0) return -1;
    if (func->num_frame_slots > (size_t)INT_MAX) return -1;
    if (!reserve_frame_slots(func, func->num_frame_slots + 1)) return -1;

    int slot = (int)func->num_frame_slots++;
    func->frame_slots[slot] = (anvil_mir_frame_slot_info_t){.size_bytes = size_bytes, .align_bytes = align_bytes};
    return slot;
}

bool anvil_mir_set_frame_slot_source(anvil_mir_func_t *func, int frame_slot, const anvil_value_t *source)
{
    if (!func || frame_slot < 0 || (size_t)frame_slot >= func->num_frame_slots)
        return false;
    func->frame_slots[frame_slot].source = source;
    return true;
}

int anvil_mir_add_incoming_slot(anvil_mir_func_t *func, size_t size_bytes, uint32_t align_bytes, int64_t offset)
{
    if (offset < 0 || offset > INT_MAX - (int64_t)size_bytes)
        return -1;
    int slot = anvil_mir_add_frame_slot(func, size_bytes, align_bytes);
    if (slot >= 0) {
        func->frame_slots[slot].incoming = true;
        func->frame_slots[slot].incoming_offset = offset;
    }
    return slot;
}

bool anvil_mir_has_local_frame_slots(const anvil_mir_func_t *func)
{
    for (size_t slot = 0; func && slot < func->num_frame_slots; slot++)
        if (!func->frame_slots[slot].incoming && func->frame_slots[slot].size_bytes)
            return true;
    return false;
}

uint32_t anvil_mir_frame_realignment(const anvil_mir_func_t *func, uint32_t default_align)
{
    uint32_t stack_alignment = anvil_mir_func_stack_alignment(func);
    uint32_t largest = 0;
    for (size_t slot = 0; func && slot < func->num_frame_slots; slot++) {
        const anvil_mir_frame_slot_info_t *info = &func->frame_slots[slot];
        uint32_t align = info->align_bytes ? info->align_bytes : default_align;
        if (!info->incoming && info->size_bytes && align > largest)
            largest = align;
    }
    return stack_alignment && largest > stack_alignment ? largest : 0;
}

bool anvil_mir_slot_is_own(const anvil_mir_func_t *func, int slot)
{
    anvil_mir_frame_slot_info_t info;
    return slot < 0 || (anvil_mir_get_frame_slot_info(func, slot, &info) && !info.incoming);
}

bool anvil_mir_layout_frame_slots(const anvil_mir_func_t *func,
                                  int start,
                                  uint32_t default_align,
                                  uint32_t max_align,
                                  uint32_t base_misalign,
                                  bool record_end,
                                  int *offsets,
                                  int *end)
{
    if (!func || start < 0 || !end || (func->num_frame_slots && !offsets))
        return false;
    int64_t offset = start;
    for (size_t i = 0; i < func->num_frame_slots; i++) {
        const anvil_mir_frame_slot_info_t *slot = &func->frame_slots[i];
        if (slot->incoming) {
            offsets[i] = 0;
            continue;
        }
        uint32_t align = slot->align_bytes ? slot->align_bytes : default_align;
        if (align == 0)
            align = 1;
        if (align > max_align)
            return false;
        /* base + offset, or base - end, a multiple of `align`. */
        int64_t skew = (int64_t)(base_misalign % align);
        int64_t slot_end;
        if (record_end) {
            slot_end = ((offset + (int64_t)slot->size_bytes - skew + align - 1) & ~(int64_t)(align - 1)) + skew;
            offset = slot_end - (int64_t)slot->size_bytes;
        } else {
            offset = ((offset + skew + align - 1) & ~(int64_t)(align - 1)) - skew;
            slot_end = offset + (int64_t)slot->size_bytes;
        }
        if (slot_end > INT_MAX)
            return false;
        offsets[i] = (int)(record_end ? slot_end : offset);
        offset = slot_end;
    }
    *end = (int)offset;
    return true;
}

static int64_t round_up(int64_t value, int64_t unit)
{
    return (value + unit - 1) / unit * unit;
}

bool anvil_mir_layout_spill_slots(const anvil_mir_func_t *func, int start, uint32_t unit, uint32_t max_align, bool record_end, int *offsets, int *end)
{
    if (!func || start < 0 || !end || (func->num_spills && !offsets))
        return false;
    int64_t offset = start;
    for (size_t i = 0; i < func->num_spills; i++) {
        int64_t size = anvil_mir_size_bytes(func->spill_slots[i].size_bits);
        int64_t align = unit ? unit : size < max_align ? size : max_align;
        if (align <= 0)
            align = 1;
        offset = round_up(offset, align);
        int64_t slot_end = offset + (unit ? round_up(size, unit) : size);
        if (slot_end > INT_MAX)
            return false;
        offsets[i] = (int)(record_end ? slot_end : offset);
        offset = slot_end;
    }
    *end = (int)offset;
    return true;
}

bool anvil_mir_layout_slots(const anvil_mir_func_t *func, int start, const anvil_mir_slot_rules_t *rules, int **frame_offsets, size_t *num_frame,
                            int **spill_offsets, size_t *num_spill, int *end)
{
    if (!func || !rules)
        return false;
    size_t frames = anvil_mir_num_frame_slots(func), spills = anvil_mir_num_spills(func);
    int *frame = calloc(frames ? frames : 1, sizeof(*frame));
    int *spill = calloc(spills ? spills : 1, sizeof(*spill));
    int offset;
    if (!frame || !spill ||
        !anvil_mir_layout_frame_slots(func, start, rules->frame_default_align, rules->frame_max_align, rules->frame_base_misalign, rules->record_end, frame,
                                      &offset) ||
        !anvil_mir_layout_spill_slots(func, offset, rules->spill_unit, rules->spill_max_align, rules->record_end, spill, &offset)) {
        free(frame);
        free(spill);
        return false;
    }
    /* Address = base - offset when record_end, base + offset otherwise. */
    for (size_t i = 0; i < frames; i++) {
        const anvil_mir_frame_slot_info_t *slot = &func->frame_slots[i];
        int64_t place = (int64_t)rules->incoming_base + slot->incoming_offset;
        if (slot->incoming && place > INT_MAX) {
            free(frame);
            free(spill);
            return false;
        }
        if (slot->incoming)
            frame[i] = (int)(rules->record_end ? -place : place);
    }
    *frame_offsets = frame;
    *num_frame = frames;
    *spill_offsets = spill;
    *num_spill = spills;
    *end = offset;
    return true;
}

bool anvil_mir_layout_realigned_slots(const anvil_mir_func_t *func, const anvil_mir_slot_rules_t *rules, uint32_t realign, int outgoing, int **frame_offsets,
                                      size_t *num_frame, int **spill_offsets, size_t *num_spill, int *area)
{
    if (!rules || !realign || realign > ANVIL_MIR_FRAME_ALIGN_MAX)
        return false;
    anvil_mir_slot_rules_t aligned = *rules;
    aligned.frame_max_align = realign;
    aligned.frame_base_misalign = 0;
    int end;
    if (!anvil_mir_layout_slots(func, 0, &aligned, frame_offsets, num_frame, spill_offsets, num_spill, &end))
        return false;
    if (anvil_add_align_int(end, outgoing, (int)realign, area))
        return true;
    free(*frame_offsets);
    free(*spill_offsets);
    *frame_offsets = *spill_offsets = NULL;
    return false;
}

/* The end of stack argument `instr`'s slot (at its immediate, of value
 * `value`'s size rounded to slots, at least one), refused for a malformed
 * argument or past INT_MAX. */
static bool mir_stack_slot_end(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, anvil_mir_vreg_t value, uint32_t slot_bytes, int64_t *end)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(func, value);
    if (!info || !instr->has_imm || instr->imm < 0 || instr->imm > INT_MAX)
        return false;
    int64_t size = round_up(anvil_mir_size_bytes(info->size_bits), slot_bytes);
    *end = instr->imm + (size > slot_bytes ? size : slot_bytes);
    return *end <= INT_MAX;
}

/* The bytes the stack arguments from `first` on reach (sibling calls'
 * included when `tail`). */
static bool mir_stack_args_reach(const anvil_mir_func_t *func, size_t first, bool tail, uint32_t slot_bytes, int *bytes)
{
    if (!func || !bytes || !slot_bytes)
        return false;
    int64_t reach = 0;
    for (size_t i = first; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op != ANVIL_MIR_OP_CALL_STACK_ARG || (instr->tail && !tail))
            continue;
        int64_t slot_end;
        if (instr->num_uses != 1 || !mir_stack_slot_end(func, instr, instr->uses[0], slot_bytes, &slot_end))
            return false;
        if (slot_end > reach)
            reach = slot_end;
    }
    *bytes = (int)reach;
    return true;
}

bool anvil_mir_outgoing_stack_bytes(const anvil_mir_func_t *func, uint32_t slot_bytes, int *bytes)
{
    return mir_stack_args_reach(func, 0, false, slot_bytes, bytes);
}

bool anvil_mir_stack_args_reach(const anvil_mir_func_t *func, size_t first, uint32_t slot_bytes, int *bytes)
{
    return mir_stack_args_reach(func, first, true, slot_bytes, bytes);
}

bool anvil_mir_incoming_area_reach(const anvil_mir_func_t *func, uint32_t slot_bytes, int *bytes)
{
    if (!func || !bytes || !slot_bytes)
        return false;
    int64_t reach = 0;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        int64_t end;
        if (instr->op == ANVIL_MIR_OP_VA_START) {
            end = instr->named_stack_bytes > INT_MAX ? (int64_t)INT_MAX + 1 : (int64_t)instr->named_stack_bytes;
        } else if (instr->op == ANVIL_MIR_OP_INCOMING_STACK_ARG || (instr->op == ANVIL_MIR_OP_CALL_STACK_ARG && instr->tail)) {
            anvil_mir_vreg_t value = instr->op == ANVIL_MIR_OP_INCOMING_STACK_ARG ? instr->def : instr->num_uses == 1 ? instr->uses[0] : ANVIL_MIR_NO_VREG;
            if (!mir_stack_slot_end(func, instr, value, slot_bytes, &end))
                return false;
        } else {
            continue;
        }
        if (end > INT_MAX)
            return false;
        if (end > reach)
            reach = end;
    }
    for (size_t i = 0; i < func->num_frame_slots; i++) {
        const anvil_mir_frame_slot_info_t *slot = &func->frame_slots[i];
        if (!slot->incoming)
            continue;
        if (slot->incoming_offset < 0 || slot->incoming_offset > INT_MAX || slot->size_bytes > (size_t)INT_MAX - (size_t)slot->incoming_offset)
            return false;
        if (slot->incoming_offset + (int64_t)slot->size_bytes > reach)
            reach = slot->incoming_offset + (int64_t)slot->size_bytes;
    }
    *bytes = (int)reach;
    return true;
}

bool anvil_mir_outgoing_area(const anvil_mir_func_t *func, uint32_t slot_bytes, int home_bytes, uint32_t align, int *bytes)
{
    int size = 0;
    if (!anvil_mir_outgoing_stack_bytes(func, slot_bytes, &size) || !align)
        return false;
    bool calls = anvil_mir_has_returning_call(func);
    if (!calls && size > 0)
        return false;
    return anvil_add_align_int(size, calls ? home_bytes : 0, (int)align, bytes);
}

bool anvil_mir_add_decimal(anvil_mir_func_t *func, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses, size_t count, int64_t imm, int frame_slot)
{
    if (!func || frame_slot < 0 || (size_t)frame_slot >= func->num_frame_slots ||
        !add_instr_full(func, ANVIL_MIR_OP_DECIMAL, def, uses, count, true, imm, NULL, ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK))
        return false;
    func->instrs[func->num_instrs - 1].frame_slot = frame_slot;
    return true;
}

bool anvil_mir_add_frame_addr(anvil_mir_func_t *func,
                              anvil_mir_vreg_t def,
                              int frame_slot)
{
    if (!func || frame_slot < 0 ||
        (size_t)frame_slot >= func->num_frame_slots) {
        return false;
    }
    if (!add_instr_full(func, ANVIL_MIR_OP_FRAME_ADDR, def, NULL, 0,
                        false, 0, NULL,
                        ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK)) {
        return false;
    }

    func->instrs[func->num_instrs - 1].frame_slot = frame_slot;
    return true;
}

static bool reserve_string_literals(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_string_literals) return true;

    size_t new_cap = func->cap_string_literals
        ? func->cap_string_literals * 2
        : 8;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_string_literal_t *grown =
        realloc(func->string_literals, new_cap * sizeof(*grown));
    if (!grown) return false;

    func->string_literals = grown;
    func->cap_string_literals = new_cap;
    return true;
}

int anvil_mir_add_string_literal(anvil_mir_func_t *func,
                                 const char *value,
                                 const char **out_label)
{
    if (!func || func->num_string_literals > (size_t)INT_MAX) return -1;
    if (!reserve_string_literals(func, func->num_string_literals + 1)) {
        return -1;
    }

    /* ".L.", the function name's length and the name, "_str." and the
     * index: unique across the module like the block labels
     * (anvil_obj_emit_block_label), whose index follows a '_' instead. */
    const char *name = func->name ? func->name : "";
    int needed = snprintf(NULL, 0, ".L.%zu%s_str.%zu", strlen(name), name, func->num_string_literals);
    if (needed < 0)
        return -1;
    char *label = malloc((size_t)needed + 1);
    if (!label)
        return -1;
    snprintf(label, (size_t)needed + 1, ".L.%zu%s_str.%zu", strlen(name), name, func->num_string_literals);

    char *value_copy = mir_strdup(value ? value : "");
    if (!value_copy) {
        free(label);
        return -1;
    }

    size_t index = func->num_string_literals++;
    func->string_literals[index].label = label;
    func->string_literals[index].value = value_copy;
    if (out_label) *out_label = func->string_literals[index].label;
    return (int)index;
}

bool anvil_mir_add_branch(anvil_mir_func_t *func,
                          anvil_mir_block_t target)
{
    return add_instr_full(func, ANVIL_MIR_OP_BR, ANVIL_MIR_NO_VREG,
                          NULL, 0, false, 0, NULL,
                          target, ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_add_cond_branch(anvil_mir_func_t *func,
                               anvil_mir_vreg_t cond,
                               anvil_mir_block_t true_block,
                               anvil_mir_block_t false_block)
{
    anvil_mir_vreg_t uses[] = { cond };
    return add_instr_full(func, ANVIL_MIR_OP_BR_COND, ANVIL_MIR_NO_VREG,
                          uses, 1, false, 0, NULL,
                          true_block, false_block);
}

bool anvil_mir_set_branch_probability(anvil_mir_func_t *func, size_t index, uint32_t probability)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_BR_COND)
        return false;
    if (probability > ANVIL_PROB_ONE - 1)
        probability = ANVIL_PROB_ONE - 1;
    func->instrs[index].true_probability = probability;
    return true;
}

bool anvil_mir_note_branch_probability(anvil_mir_func_t *func, uint32_t probability)
{
    return func && func->num_instrs && anvil_mir_set_branch_probability(func, func->num_instrs - 1, probability);
}

uint32_t anvil_mir_branch_probability(const anvil_mir_func_t *func, size_t index)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_BR_COND)
        return 0;
    uint32_t probability = func->instrs[index].true_probability;
    return probability ? probability : ANVIL_PROB_ONE / 2;
}

uint32_t anvil_mir_successor_probability(const anvil_mir_func_t *func, size_t index, size_t side)
{
    if (func->instrs[index].op != ANVIL_MIR_OP_BR_COND)
        return side ? 0 : ANVIL_PROB_ONE;
    uint32_t taken = anvil_mir_branch_probability(func, index);
    return side ? ANVIL_PROB_ONE - taken : taken;
}

size_t anvil_mir_num_vregs(const anvil_mir_func_t *func)
{
    return func ? func->num_vregs : 0;
}

uint16_t anvil_mir_widest_vreg_bits(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class)
{
    uint16_t widest = 0;
    for (size_t vreg = 0; func && vreg < func->num_vregs; vreg++) {
        if (func->vregs[vreg].reg_class == reg_class && func->vregs[vreg].size_bits > widest)
            widest = func->vregs[vreg].size_bits;
    }
    return widest;
}

size_t anvil_mir_num_instrs(const anvil_mir_func_t *func)
{
    return func ? func->num_instrs : 0;
}

bool anvil_mir_get_instr_info(const anvil_mir_func_t *func, size_t index,
                              anvil_mir_instr_info_t *out_info)
{
    if (!func || !out_info || index >= func->num_instrs) return false;

    const anvil_mir_instr_t *instr = &func->instrs[index];
    out_info->op = instr->op;
    out_info->def = instr->def;
    out_info->num_uses = instr->num_uses;
    out_info->block = instr->block;
    out_info->true_block = instr->true_block;
    out_info->false_block = instr->false_block;
    out_info->has_imm = instr->has_imm;
    out_info->imm = instr->imm;
    out_info->index_scale = instr->index_scale;
    out_info->index_extend = instr->index_extend;
    out_info->symbol_got = instr->symbol_got;
    out_info->symbol_align = instr->symbol_align;
    out_info->tail = instr->tail;
    out_info->fcmp_pred = instr->fcmp_pred;
    out_info->widening = instr->widening;
    out_info->byte_reversed = instr->byte_reversed;
    out_info->memory_update = instr->memory_update;
    out_info->no_zero_case = instr->no_zero_case;
    out_info->vector_shape = instr->vector_shape;
    out_info->call_cc = instr->call_cc;
    out_info->memory_access = instr->memory_access;
    out_info->ir_op = instr->ir_op;
    out_info->atomic = instr->atomic;
    out_info->named_gpr = instr->named_gpr;
    out_info->named_fpr = instr->named_fpr;
    out_info->named_stack_bytes = instr->named_stack_bytes;
    out_info->call_effects = instr->call_effects;
    memcpy(out_info->clobbers, instr->clobbers, sizeof(out_info->clobbers));
    memcpy(out_info->scratch, instr->scratch, sizeof(out_info->scratch));
    out_info->symbol = instr->symbol;
    out_info->spill_slot = instr->spill_slot;
    out_info->frame_slot = instr->frame_slot;
    out_info->result_reg = instr->has_result_reg ? instr->result_reg : -1;
    return true;
}

bool anvil_mir_add_va_start(anvil_mir_func_t *func, anvil_mir_vreg_t def, int frame_slot, unsigned named_gpr, unsigned named_fpr, size_t named_stack_bytes)
{
    if (!func || frame_slot < 0 || (size_t)frame_slot >= func->num_frame_slots ||
        !anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_VA_START, def, 0))
        return false;

    anvil_mir_instr_t *instruction = &func->instrs[func->num_instrs - 1];
    instruction->frame_slot = frame_slot;
    instruction->named_gpr = named_gpr;
    instruction->named_fpr = named_fpr;
    instruction->named_stack_bytes = named_stack_bytes;
    return true;
}

bool anvil_mir_add_atomic(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def,
                          const anvil_mir_vreg_t *uses, size_t count, const anvil_atomic_info_t *info)
{
    if (!anvil_atomic_info_valid(operation, info) || !anvil_mir_add_instr(func, ANVIL_MIR_OP_ATOMIC, def, uses, count))
        return false;

    anvil_mir_instr_t *instr = &func->instrs[func->num_instrs - 1];
    instr->ir_op = operation;
    instr->atomic = *info;
    return true;
}

static bool add_ir_operation(anvil_mir_func_t *func, anvil_mir_opcode_t op, anvil_op_t operation, anvil_mir_vreg_t def,
                             const anvil_mir_vreg_t *uses, size_t count, unsigned bits)
{
    if (!anvil_mir_add_instr_imm_uses(func, op, def, uses, count, (int64_t)bits))
        return false;
    func->instrs[func->num_instrs - 1].ir_op = operation;
    return true;
}

bool anvil_mir_add_vector(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses,
                          size_t count, unsigned lane_bits)
{
    return add_ir_operation(func, ANVIL_MIR_OP_VECTOR, operation, def, uses, count, lane_bits);
}

bool anvil_mir_add_scalar(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses,
                          size_t count, unsigned bits)
{
    return add_ir_operation(func, ANVIL_MIR_OP_SCALAR, operation, def, uses, count, bits);
}

bool anvil_mir_annotate_call_effects(anvil_mir_func_t *func, size_t first, unsigned effects)
{
    if (!func || first > func->num_instrs || (effects & ~ANVIL_EFFECT_ALL))
        return false;

    for (size_t index = first; index < func->num_instrs; index++)
    {
        if (func->instrs[index].op == ANVIL_MIR_OP_CALL)
            func->instrs[index].call_effects = effects;
    }

    return true;
}

bool anvil_mir_set_instr_clobbers(anvil_mir_func_t *func, size_t index, anvil_mir_reg_class_t reg_class, uint64_t mask)
{
    if (!func || index >= func->num_instrs || (unsigned)reg_class >= ANVIL_MIR_REG_CLASS_COUNT || func->assignments)
        return false;

    func->instrs[index].clobbers[reg_class] = mask;
    return true;
}

bool anvil_mir_set_instr_scratch(anvil_mir_func_t *func, size_t index, anvil_mir_reg_class_t reg_class, uint64_t mask)
{
    if (!func || index >= func->num_instrs || (unsigned)reg_class >= ANVIL_MIR_REG_CLASS_COUNT || func->assignments)
        return false;

    func->instrs[index].scratch[reg_class] = mask;
    return true;
}

bool anvil_mir_set_instr_result_reg(anvil_mir_func_t *func, size_t index, int reg)
{
    if (!func || index >= func->num_instrs || reg >= ANVIL_MIR_CLASS_REGISTERS || func->assignments || func->instrs[index].def == ANVIL_MIR_NO_VREG)
        return false;
    func->instrs[index].has_result_reg = reg >= 0;
    func->instrs[index].result_reg = reg >= 0 ? (uint8_t)reg : 0;
    return true;
}

bool anvil_mir_set_instr_operand_reg(anvil_mir_func_t *func, size_t index, size_t operand, int reg)
{
    if (!func || index >= func->num_instrs || reg >= ANVIL_MIR_CLASS_REGISTERS || func->assignments || operand >= func->instrs[index].num_uses || operand > UINT8_MAX)
        return false;
    func->instrs[index].has_operand_reg = reg >= 0;
    func->instrs[index].operand_reg = reg >= 0 ? (uint8_t)reg : 0;
    func->instrs[index].operand_reg_index = reg >= 0 ? (uint8_t)operand : 0;
    return true;
}

bool anvil_mir_set_instr_prints_copy(anvil_mir_func_t *func, size_t index, bool prints_copy)
{
    if (!func || index >= func->num_instrs || func->assignments)
        return false;
    const anvil_mir_instr_t *instr = &func->instrs[index];
    if (prints_copy && ((instr->op != ANVIL_MIR_OP_ZEXT && instr->op != ANVIL_MIR_OP_SEXT) || instr->num_uses != 1 || instr->def == ANVIL_MIR_NO_VREG))
        return false;
    func->instrs[index].prints_copy = prints_copy;
    return true;
}

bool anvil_mir_annotate_memory(anvil_mir_func_t *func, size_t first, const anvil_memory_access_t *access)
{
    if (!func || !access || first > func->num_instrs)
        return false;

    size_t alignment = access->alignment;
    if (alignment && (alignment & (alignment - 1)) != 0)
        return false;

    if (!alignment && !access->is_volatile)
        return true;

    for (size_t index = first; index < func->num_instrs; index++)
    {
        anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->op != ANVIL_MIR_OP_LOAD && instr->op != ANVIL_MIR_OP_STORE)
            continue;

        instr->memory_access = *access;
        if (instr->op == ANVIL_MIR_OP_STORE && instr->num_uses == 0)
            return false;

        anvil_mir_vreg_t value = instr->op == ANVIL_MIR_OP_LOAD ? instr->def : instr->uses[0];
        if (!anvil_mir_valid_vreg(func, value))
            return false;

        size_t width = (size_t)anvil_mir_size_bytes(func->vregs[value].size_bits);
        while (instr->memory_access.alignment > width)
            instr->memory_access.alignment /= 2;
    }

    return true;
}

anvil_mir_vreg_t anvil_mir_get_instr_use(const anvil_mir_func_t *func,
                                         size_t instr_index,
                                         size_t use_index)
{
    if (!func || instr_index >= func->num_instrs) return ANVIL_MIR_NO_VREG;

    const anvil_mir_instr_t *instr = &func->instrs[instr_index];
    if (use_index >= instr->num_uses) return ANVIL_MIR_NO_VREG;
    return instr->uses[use_index];
}

static bool mir_vregs_coalescible(const anvil_mir_func_t *func,
                                  anvil_mir_vreg_t dst,
                                  anvil_mir_vreg_t src)
{
    if (!anvil_mir_valid_vreg(func, dst) ||
        !anvil_mir_valid_vreg(func, src) ||
        dst == src) {
        return false;
    }

    const anvil_mir_vreg_info_t *dst_info = &func->vregs[dst];
    const anvil_mir_vreg_info_t *src_info = &func->vregs[src];
    if (dst_info->has_fixed_reg || src_info->has_fixed_reg) return false;
    return dst_info->reg_class == src_info->reg_class &&
           dst_info->size_bits == src_info->size_bits &&
           dst_info->narrow == src_info->narrow;
}

static void recompute_block_instr_ranges(anvil_mir_func_t *func);

static bool instr_has_clobbers(const anvil_mir_instr_t *instr)
{
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
    {
        if (instr->clobbers[reg_class])
            return true;
    }

    return false;
}

static void remove_instr_at(anvil_mir_func_t *func, size_t index)
{
    if (!func || index >= func->num_instrs) return;
    free(func->instrs[index].uses);
    free(func->instrs[index].symbol);
    if (index + 1 < func->num_instrs) {
        memmove(&func->instrs[index], &func->instrs[index + 1],
                (func->num_instrs - index - 1) * sizeof(*func->instrs));
    }
    func->num_instrs--;
    recompute_block_instr_ranges(func);
}

static void remove_instr_at(anvil_mir_func_t *func, size_t index);

/* For the COPY at `copy` (x = COPY t, t defined once): when t's definition
 * is earlier in the same block, every use of t lies between it and the copy,
 * and x is neither read nor written strictly between them, the definition
 * writes x instead and the copy goes. */
static bool mir_op_is_terminator(anvil_mir_opcode_t op);

/* The index of `block`'s last instruction (blocks may interleave in the
 * array; within one, array order is execution order), or SIZE_MAX. */
static size_t mir_block_last(const anvil_mir_func_t *func, anvil_mir_block_t block)
{
    for (size_t i = func->num_instrs; i-- > 0;)
        if (func->instrs[i].block == block)
            return i;
    return SIZE_MAX;
}

/* Every block's last instruction at once (`last`, room for num_blocks),
 * SIZE_MAX for an empty block. */
static void mir_block_lasts(const anvil_mir_func_t *func, size_t *last)
{
    for (size_t b = 0; b < func->num_blocks; b++)
        last[b] = SIZE_MAX;
    for (size_t i = 0; i < func->num_instrs; i++)
        if (mir_valid_block(func, func->instrs[i].block))
            last[func->instrs[i].block] = i;
}

static size_t mir_block_first(const anvil_mir_func_t *func, anvil_mir_block_t block)
{
    for (size_t i = 0; i < func->num_instrs; i++)
        if (func->instrs[i].block == block)
            return i;
    return SIZE_MAX;
}

/* The block whose only successor is `block` and which is `block`'s only
 * predecessor (an unconditional branch into it, or falling into it: a
 * block without a terminator continues with the next non-empty one), or
 * NO_BLOCK: the two then run as one straight line.  `lasts` as
 * mir_block_lasts gives them. */
static anvil_mir_block_t mir_straight_predecessor(const anvil_mir_func_t *func, anvil_mir_block_t block, const size_t *lasts)
{
    anvil_mir_block_t found = ANVIL_MIR_NO_BLOCK;
    size_t edges = 0;
    anvil_mir_block_t previous = ANVIL_MIR_NO_BLOCK;
    for (size_t b = 0; b < func->num_blocks; b++) {
        size_t last = lasts[b];
        if (last == SIZE_MAX)
            continue;
        const anvil_mir_instr_t *instr = &func->instrs[last];
        if (instr->op == ANVIL_MIR_OP_BR && instr->true_block == block) {
            edges++;
            found = (anvil_mir_block_t)b;
        } else if (instr->op == ANVIL_MIR_OP_BR_COND && (instr->true_block == block || instr->false_block == block)) {
            edges += 2;
        }
        if (b < block)
            previous = (anvil_mir_block_t)b;
    }
    /* Falling in from the nearest non-empty block before. */
    if (previous != ANVIL_MIR_NO_BLOCK && !mir_op_is_terminator(func->instrs[lasts[previous]].op)) {
        bool between_targeted = false;
        for (size_t i = 0; i < func->num_instrs; i++) {
            const anvil_mir_instr_t *instr = &func->instrs[i];
            if (instr->op == ANVIL_MIR_OP_BR || instr->op == ANVIL_MIR_OP_BR_COND)
                between_targeted |= (instr->true_block > previous && instr->true_block < block) ||
                                    (instr->op == ANVIL_MIR_OP_BR_COND && instr->false_block > previous && instr->false_block < block);
        }
        edges += between_targeted ? 2 : 1;
        found = previous;
    }
    return edges == 1 && block != 0 && found != block ? found : ANVIL_MIR_NO_BLOCK;
}

/* The block whose conditional branch is `block`'s only way in (named
 * once, no other branch or fall-through reaching it), and the branch's
 * other target; NO_BLOCK when there is none.  `lasts` as mir_block_lasts
 * gives them. */
static anvil_mir_block_t mir_branch_predecessor(const anvil_mir_func_t *func, anvil_mir_block_t block, anvil_mir_block_t *other, const size_t *lasts)
{
    anvil_mir_block_t found = ANVIL_MIR_NO_BLOCK, previous = ANVIL_MIR_NO_BLOCK;
    size_t edges = 0;
    for (size_t b = 0; b < func->num_blocks; b++) {
        size_t last = lasts[b];
        if (last == SIZE_MAX)
            continue;
        const anvil_mir_instr_t *instr = &func->instrs[last];
        if (instr->op == ANVIL_MIR_OP_BR && instr->true_block == block)
            edges += 2;
        else if (instr->op == ANVIL_MIR_OP_BR_COND && (instr->true_block == block || instr->false_block == block)) {
            edges += instr->true_block == instr->false_block ? 2 : 1;
            found = (anvil_mir_block_t)b;
            *other = instr->true_block == block ? instr->false_block : instr->true_block;
        }
        if (b < block)
            previous = (anvil_mir_block_t)b;
    }
    if (previous != ANVIL_MIR_NO_BLOCK && !mir_op_is_terminator(func->instrs[lasts[previous]].op))
        edges += 2;
    return edges == 1 && block != 0 && found != block ? found : ANVIL_MIR_NO_BLOCK;
}

/* Whether `block` (reached from `from`) ends jumping back to a block laid
 * out no later than `from`: a loop's back edge. */
static bool mir_back_edge_block(const anvil_mir_func_t *func, anvil_mir_block_t block, anvil_mir_block_t from)
{
    size_t last = mir_block_last(func, block);
    return last != SIZE_MAX && func->instrs[last].op == ANVIL_MIR_OP_BR && func->instrs[last].true_block <= from;
}

static bool mir_block_defines(const anvil_mir_func_t *func, anvil_mir_block_t block, anvil_mir_vreg_t vreg)
{
    for (size_t i = 0; i < func->num_instrs; i++)
        if (func->instrs[i].block == block && func->instrs[i].def == vreg)
            return true;
    return false;
}

/* `liveness` (NULL: unknown) admits a predecessor ending in a conditional
 * branch, when x is not live into the branch's other target: x then takes
 * t's value on that path too, harmlessly (a loop's back-edge copy of its
 * step, where only the edge block reads x).  Only for a back edge whose
 * branch's other target does not define x: x then joins no other PHI
 * move's source in that block. */
static bool mir_retarget_copy_source(anvil_mir_func_t *func, size_t copy, const anvil_mir_liveness_t *liveness, size_t *lasts)
{
    const anvil_mir_instr_t *move = &func->instrs[copy];
    anvil_mir_vreg_t dst = move->def, src = move->uses[0];
    anvil_mir_block_t block = move->block;
    /* The window from t's definition to the copy: within the copy's block,
     * or from a straight predecessor into it. */
    size_t def = SIZE_MAX;
    for (size_t j = copy; j-- > 0;) {
        if (func->instrs[j].block == block && func->instrs[j].def == src) {
            def = j;
            break;
        }
    }
    anvil_mir_block_t before = ANVIL_MIR_NO_BLOCK;
    if (def == SIZE_MAX) {
        mir_block_lasts(func, lasts);
        before = mir_straight_predecessor(func, block, lasts);
        anvil_mir_block_t other = ANVIL_MIR_NO_BLOCK;
        if (before == ANVIL_MIR_NO_BLOCK && liveness && liveness->words_per_block && block < func->num_blocks &&
            (before = mir_branch_predecessor(func, block, &other, lasts)) != ANVIL_MIR_NO_BLOCK &&
            (other >= func->num_blocks || ((liveness->live_in[other * liveness->words_per_block + dst / 64] >> (dst % 64)) & 1) ||
             !mir_back_edge_block(func, block, before) || mir_block_defines(func, other, dst)))
            before = ANVIL_MIR_NO_BLOCK;
        if (before == ANVIL_MIR_NO_BLOCK)
            return false;
        for (size_t j = func->num_instrs; j-- > 0;) {
            if (func->instrs[j].block == before && func->instrs[j].def == src) {
                def = j;
                break;
            }
        }
        if (def == SIZE_MAX)
            return false;
    }
    if (func->vregs[src].is_live_in || instr_has_clobbers(&func->instrs[def]))
        return false;
#define IN_WINDOW(j)                                                                                     \
    (before == ANVIL_MIR_NO_BLOCK ? func->instrs[j].block == block && (j) > def && (j) <= copy          \
                                  : (func->instrs[j].block == before && (j) > def) ||                    \
                                        (func->instrs[j].block == block && (j) <= copy))

    /* t is read nowhere outside the window. */
    for (size_t j = 0; j < func->num_instrs; j++) {
        const anvil_mir_instr_t *other = &func->instrs[j];
        bool inside = IN_WINDOW(j);
        for (size_t u = 0; u < other->num_uses && !inside; u++)
            if (other->uses[u] == src)
                return false;
    }
    /* x keeps its old value until the copy: nothing in between touches it. */
    for (size_t j = 0; j < func->num_instrs; j++) {
        if (j == copy || j == def || !IN_WINDOW(j))
            continue;
        const anvil_mir_instr_t *other = &func->instrs[j];
        if (other->def == dst)
            return false;
        for (size_t u = 0; u < other->num_uses; u++)
            if (other->uses[u] == dst)
                return false;
    }

    func->instrs[def].def = dst;
    for (size_t j = 0; j < func->num_instrs; j++) {
        if (j == copy || !IN_WINDOW(j))
            continue;
        anvil_mir_instr_t *other = &func->instrs[j];
        for (size_t u = 0; u < other->num_uses; u++)
            if (other->uses[u] == src)
                other->uses[u] = dst;
    }
#undef IN_WINDOW
    remove_instr_at(func, copy);
    return true;
}

/* A block reached only from the block laid out before it (falling into
 * it, or that block's final unconditional branch, which goes) joins that
 * block when all of the earlier block's instructions come first in the
 * array: one straight line for the block-local passes and the printers (a
 * loop test copied into the latch, say). */
static bool mir_merge_straight_blocks(anvil_mir_func_t *func)
{
    bool merged = false;
    size_t *lasts = malloc((func->num_blocks ? func->num_blocks : 1) * sizeof(*lasts));
    if (!lasts)
        return false;
    mir_block_lasts(func, lasts);
    for (size_t b = 1; b < func->num_blocks; b++) {
        size_t first = mir_block_first(func, (anvil_mir_block_t)b);
        anvil_mir_block_t before = mir_straight_predecessor(func, (anvil_mir_block_t)b, lasts);
        if (first == SIZE_MAX || before == ANVIL_MIR_NO_BLOCK || before > b || func->blocks[before].cold != func->blocks[b].cold)
            continue;
        size_t last = lasts[before];
        if (last == SIZE_MAX || last > first)
            continue;
        for (size_t i = first; i < func->num_instrs; i++)
            if (func->instrs[i].block == (anvil_mir_block_t)b)
                func->instrs[i].block = before;
        if (func->instrs[last].op == ANVIL_MIR_OP_BR)
            remove_instr_at(func, last);
        mir_block_lasts(func, lasts);
        merged = true;
    }
    free(lasts);
    if (!merged)
        return true;
    /* The emptied blocks go (MachineIR blocks are all reachable and
     * non-empty); the rest keep their order, the entry first. */
    anvil_mir_block_t *renumber = malloc(func->num_blocks * sizeof(*renumber));
    bool *used = calloc(func->num_blocks, sizeof(*used));
    if (!renumber || !used) {
        free(renumber);
        free(used);
        return false;
    }
    used[0] = true;
    for (size_t i = 0; i < func->num_instrs; i++)
        if (mir_valid_block(func, func->instrs[i].block))
            used[func->instrs[i].block] = true;
    size_t kept = 0;
    for (size_t b = 0; b < func->num_blocks; b++) {
        if (!used[b]) {
            free(func->blocks[b].name);
            renumber[b] = ANVIL_MIR_NO_BLOCK;
            continue;
        }
        renumber[b] = (anvil_mir_block_t)kept;
        func->blocks[kept++] = func->blocks[b];
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        if (mir_valid_block(func, instr->block))
            instr->block = renumber[instr->block];
        if (instr->op == ANVIL_MIR_OP_BR || instr->op == ANVIL_MIR_OP_BR_COND) {
            if (instr->true_block != ANVIL_MIR_NO_BLOCK)
                instr->true_block = renumber[instr->true_block];
            if (instr->op == ANVIL_MIR_OP_BR_COND && instr->false_block != ANVIL_MIR_NO_BLOCK)
                instr->false_block = renumber[instr->false_block];
        }
    }
    if (mir_valid_block(func, func->current_block))
        func->current_block = renumber[func->current_block] != ANVIL_MIR_NO_BLOCK ? renumber[func->current_block] : 0;
    if (mir_valid_block(func, func->frame_block))
        func->frame_block = renumber[func->frame_block] != ANVIL_MIR_NO_BLOCK ? renumber[func->frame_block] : 0;
    func->num_blocks = kept;
    free(renumber);
    free(used);
    recompute_block_instr_ranges(func);
    anvil_mir_clear_allocations(func);
    return true;
}

static bool mir_coalesce(anvil_mir_func_t *func, bool phi_moves_only)
{
    if (!func) return false;
    if (func->num_vregs == 0 || func->num_instrs == 0) return true;
    /* Blocks in layout order by now (callers order them first). */
    if (!phi_moves_only && !mir_merge_straight_blocks(func))
        return false;

    size_t *def_counts = calloc(func->num_vregs, sizeof(*def_counts));
    size_t *lasts = malloc(func->num_blocks * sizeof(*lasts));
    if (!def_counts || !lasts) {
        free(def_counts);
        free(lasts);
        return false;
    }

    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_vreg_t def = func->instrs[i].def;
        if (anvil_mir_valid_vreg(func, def)) {
            def_counts[def]++;
        }
    }

    bool changed = false;
    anvil_mir_liveness_t liveness;
    bool have_liveness = false, no_liveness = false, liveness_stale = false;
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op != ANVIL_MIR_OP_COPY || instr->num_uses != 1) continue;
        if (instr_has_clobbers(instr))
            continue;

        anvil_mir_vreg_t dst = instr->def;
        anvil_mir_vreg_t src = instr->uses[0];
        if (!mir_vregs_coalescible(func, dst, src)) continue;

        /* `t = op ...; x = COPY t` with x defined elsewhere too (a PHI move):
         * op may write x directly when t lives only from op to the copy and
         * nothing in between reads or writes x. */
        if (def_counts[src] == 1 && def_counts[dst] > 1 && (!have_liveness || liveness_stale) && !no_liveness) {
            /* Block live-ins, for copies after a conditional branch, as
             * of now: every rewrite moves some value's live range. */
            if (have_liveness)
                anvil_mir_liveness_destroy(&liveness);
            have_liveness = anvil_mir_compute_liveness(func, &liveness);
            no_liveness = !have_liveness;
            liveness_stale = false;
        }
        if (def_counts[src] == 1 && def_counts[dst] > 1 && mir_retarget_copy_source(func, i, have_liveness ? &liveness : NULL, lasts)) {
            def_counts[src] = 0;
            i--;
            changed = liveness_stale = true;
            continue;
        }
        if (phi_moves_only || def_counts[dst] != 1 || def_counts[src] != 1) continue;

        /*
         * Without dominator information, a textual instruction order is not
         * enough to prove that a COPY reaches a use in another block.  Keep
         * this pass deliberately local: instruction order within one block
         * gives us the dominance proof we need, while cross-block copies are
         * left for a future CFG-aware coalescer.
         */
        bool all_uses_after_copy_in_block = true;
        for (size_t j = 0; j < func->num_instrs; j++) {
            for (size_t u = 0; u < func->instrs[j].num_uses; u++) {
                if (func->instrs[j].uses[u] != dst) continue;
                if (j <= i || func->instrs[j].block != instr->block) {
                    all_uses_after_copy_in_block = false;
                    break;
                }
            }
            if (!all_uses_after_copy_in_block) break;
        }
        if (!all_uses_after_copy_in_block) continue;

        bool rewrote_use = false;
        for (size_t j = i + 1; j < func->num_instrs; j++) {
            if (func->instrs[j].block != instr->block) continue;
            for (size_t u = 0; u < func->instrs[j].num_uses; u++) {
                if (func->instrs[j].uses[u] == dst) {
                    func->instrs[j].uses[u] = src;
                    rewrote_use = true;
                }
            }
        }

        if (rewrote_use) {
            remove_instr_at(func, i);
            i--;
            changed = liveness_stale = true;
        }
    }

    free(def_counts);
    free(lasts);
    if (have_liveness)
        anvil_mir_liveness_destroy(&liveness);
    if (changed) anvil_mir_clear_allocations(func);
    return true;
}

bool anvil_mir_coalesce_copies(anvil_mir_func_t *func)
{
    return mir_coalesce(func, false);
}

static bool mir_verify_index_scale(const anvil_mir_instr_t *instr, size_t index, char *error, size_t error_len)
{
    uint8_t scale = instr->index_scale;
    if (scale == 0 || scale == 1 || scale == 2 || scale == 4 || scale == 8)
        return true;
    return anvil_format_failure(error, error_len, "MachineIR memory instruction %zu has index scale %u", index, scale);
}

static bool mir_op_is_terminator(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_RET ||
           op == ANVIL_MIR_OP_BR ||
           op == ANVIL_MIR_OP_BR_COND;
}

static bool mir_verify_num_uses(const anvil_mir_instr_t *instr,
                                size_t expected,
                                size_t index,
                                char *error,
                                size_t error_len)
{
    if (instr->num_uses == expected) return true;
    return anvil_format_failure(error, error_len,
                           "instruction %zu has %zu uses, expected %zu",
                           index, instr->num_uses, expected);
}

static bool mir_verify_has_def(const anvil_mir_instr_t *instr,
                               size_t index,
                               char *error,
                               size_t error_len)
{
    if (instr->def != ANVIL_MIR_NO_VREG) return true;
    return anvil_format_failure(error, error_len,
                           "instruction %zu requires a definition", index);
}

static bool mir_verify_no_def(const anvil_mir_instr_t *instr,
                              size_t index,
                              char *error,
                              size_t error_len)
{
    if (instr->def == ANVIL_MIR_NO_VREG) return true;
    return anvil_format_failure(error, error_len,
                           "instruction %zu must not define a vreg", index);
}

static const anvil_mir_vreg_info_t *mir_verify_vreg_info(
    const anvil_mir_func_t *func,
    anvil_mir_vreg_t vreg,
    size_t index,
    char *error,
    size_t error_len)
{
    if (anvil_mir_valid_vreg(func, vreg)) return &func->vregs[vreg];
    anvil_format_failure(error, error_len,
                    "instruction %zu references invalid vreg %u",
                    index, vreg);
    return NULL;
}

static bool mir_verify_def_class(const anvil_mir_func_t *func,
                                 const anvil_mir_instr_t *instr,
                                 size_t index,
                                 anvil_mir_reg_class_t reg_class,
                                 char *error,
                                 size_t error_len)
{
    const anvil_mir_vreg_info_t *info =
        mir_verify_vreg_info(func, instr->def, index, error, error_len);
    if (!info) return false;
    if (info->reg_class == reg_class) return true;
    return anvil_format_failure(error, error_len,
                           "instruction %zu definition has wrong register class",
                           index);
}

static bool mir_verify_use_class(const anvil_mir_func_t *func,
                                 const anvil_mir_instr_t *instr,
                                 size_t index,
                                 size_t use_index,
                                 anvil_mir_reg_class_t reg_class,
                                 char *error,
                                 size_t error_len)
{
    const anvil_mir_vreg_info_t *info =
        mir_verify_vreg_info(func, instr->uses[use_index], index,
                             error, error_len);
    if (!info) return false;
    if (info->reg_class == reg_class) return true;
    return anvil_format_failure(error, error_len,
                           "instruction %zu use %zu has wrong register class",
                           index, use_index);
}

static bool mir_verify_same_class_uses(const anvil_mir_func_t *func,
                                       const anvil_mir_instr_t *instr,
                                       size_t index,
                                       bool def_must_match,
                                       char *error,
                                       size_t error_len)
{
    if (instr->num_uses == 0) return true;

    const anvil_mir_vreg_info_t *first =
        mir_verify_vreg_info(func, instr->uses[0], index, error, error_len);
    if (!first) return false;

    for (size_t u = 1; u < instr->num_uses; u++) {
        const anvil_mir_vreg_info_t *info =
            mir_verify_vreg_info(func, instr->uses[u], index, error, error_len);
        if (!info) return false;
        if (info->reg_class != first->reg_class ||
            info->size_bits != first->size_bits) {
            return anvil_format_failure(error, error_len,
                                   "instruction %zu register class mismatch",
                                   index);
        }
    }

    if (def_must_match) {
        const anvil_mir_vreg_info_t *def =
            mir_verify_vreg_info(func, instr->def, index, error, error_len);
        if (!def) return false;
        if (def->reg_class != first->reg_class ||
            def->size_bits != first->size_bits) {
            return anvil_format_failure(error, error_len,
                                   "instruction %zu register class mismatch",
                                   index);
        }
    }

    return true;
}

static bool mir_verify_cast(const anvil_mir_func_t *func,
                            const anvil_mir_instr_t *instr,
                            size_t index, char *error, size_t error_len)
{
    if (!mir_verify_has_def(instr, index, error, error_len) ||
        !mir_verify_num_uses(instr, 1, index, error, error_len)) return false;
    const anvil_mir_vreg_info_t *dst =
        mir_verify_vreg_info(func, instr->def, index, error, error_len);
    const anvil_mir_vreg_info_t *src =
        mir_verify_vreg_info(func, instr->uses[0], index, error, error_len);
    if (!dst || !src) return false;
    bool valid = false;
    switch (instr->op) {
        case ANVIL_MIR_OP_ZEXT:
        case ANVIL_MIR_OP_SEXT:
            valid = src->reg_class == ANVIL_MIR_REG_GPR &&
                    dst->reg_class == ANVIL_MIR_REG_GPR &&
                    src->size_bits < dst->size_bits;
            break;
        case ANVIL_MIR_OP_TRUNC:
            valid = src->reg_class == ANVIL_MIR_REG_GPR &&
                    dst->reg_class == ANVIL_MIR_REG_GPR &&
                    src->size_bits > dst->size_bits;
            break;
        case ANVIL_MIR_OP_BITCAST:
            valid = src->size_bits == dst->size_bits;
            break;
        case ANVIL_MIR_OP_SITOFP:
        case ANVIL_MIR_OP_UITOFP:
            valid = src->reg_class == ANVIL_MIR_REG_GPR &&
                    dst->reg_class == ANVIL_MIR_REG_FPR;
            break;
        case ANVIL_MIR_OP_FPTOSI:
        case ANVIL_MIR_OP_FPTOUI:
            valid = src->reg_class == ANVIL_MIR_REG_FPR &&
                    dst->reg_class == ANVIL_MIR_REG_GPR;
            break;
        case ANVIL_MIR_OP_FPEXT:
            valid = src->reg_class == ANVIL_MIR_REG_FPR &&
                    dst->reg_class == ANVIL_MIR_REG_FPR &&
                    src->size_bits < dst->size_bits;
            break;
        case ANVIL_MIR_OP_FPTRUNC:
            valid = src->reg_class == ANVIL_MIR_REG_FPR &&
                    dst->reg_class == ANVIL_MIR_REG_FPR &&
                    src->size_bits > dst->size_bits;
            break;
        default:
            break;
    }
    return valid || anvil_format_failure(error, error_len,
                                    "instruction %zu has invalid cast widths or classes",
                                    index);
}

static bool mir_verify_blocks(const anvil_mir_func_t *func,
                              char *error, size_t error_len)
{
    bool *saw_instr = calloc(func->num_blocks, sizeof(*saw_instr));
    bool *saw_terminator = calloc(func->num_blocks, sizeof(*saw_terminator));
    if (!saw_instr || !saw_terminator) {
        free(saw_instr); free(saw_terminator);
        return anvil_format_failure(error, error_len,
                               "out of memory verifying MachineIR blocks");
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_block_t block = func->instrs[i].block;
        if (saw_terminator[block]) {
            const char *name = func->blocks[block].name
                ? func->blocks[block].name
                : "";
            free(saw_instr); free(saw_terminator);
            return anvil_format_failure(error, error_len,
                                   "block %s has instructions after terminator",
                                   name);
        }
        saw_instr[block] = true;
        saw_terminator[block] = mir_op_is_terminator(func->instrs[i].op);
    }
    for (size_t block = 0; block < func->num_blocks; block++) {
        if (!saw_instr[block] || saw_terminator[block]) continue;
        const char *name = func->blocks[block].name
            ? func->blocks[block].name : "";
        free(saw_instr); free(saw_terminator);
        return anvil_format_failure(error, error_len,
                               "block %s is missing a terminator", name);
    }
    free(saw_instr); free(saw_terminator);
    return true;
}

static bool mir_verify_atomic(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, size_t index, char *error, size_t error_len)
{
    if (!anvil_atomic_info_valid(instr->ir_op, &instr->atomic) || instr->has_imm || instr->symbol)
        return anvil_format_failure(error, error_len, "instruction %zu has invalid atomic metadata", index);

    size_t count = 0;
    switch (instr->ir_op)
    {
        case ANVIL_OP_ATOMIC_LOAD:
            count = 1;
            break;
        case ANVIL_OP_ATOMIC_STORE:
        case ANVIL_OP_ATOMIC_RMW:
            count = 2;
            break;
        case ANVIL_OP_ATOMIC_CMPXCHG:
            count = 3;
            break;
        default:
            break;
    }

    bool has_result = instr->ir_op != ANVIL_OP_ATOMIC_STORE && instr->ir_op != ANVIL_OP_ATOMIC_FENCE;
    if (instr->num_uses != count || (instr->def != ANVIL_MIR_NO_VREG) != has_result)
        return anvil_format_failure(error, error_len, "instruction %zu has invalid atomic operands", index);

    if (!count)
        return true;

    const anvil_mir_vreg_info_t *pointer = &func->vregs[instr->uses[0]];
    if (pointer->reg_class != ANVIL_MIR_REG_GPR || (pointer->size_bits != 32 && pointer->size_bits != 64))
        return anvil_format_failure(error, error_len, "instruction %zu has invalid atomic address", index);

    const anvil_mir_vreg_info_t *value = &func->vregs[has_result ? instr->def : instr->uses[1]];
    if (value->reg_class != ANVIL_MIR_REG_GPR ||
        (value->size_bits != 8 && value->size_bits != 16 && value->size_bits != 32 && value->size_bits != 64))
        return anvil_format_failure(error, error_len, "instruction %zu has invalid atomic value width", index);

    for (size_t operand = 1; operand < count; operand++)
    {
        const anvil_mir_vreg_info_t *input = &func->vregs[instr->uses[operand]];
        if (input->reg_class != value->reg_class || input->size_bits != value->size_bits)
            return anvil_format_failure(error, error_len, "instruction %zu has mismatched atomic value widths", index);
    }

    return true;
}

/* A bit count whose zero case an instruction may leave out. */
static bool mir_leaves_zero_count(const anvil_mir_instr_t *instr)
{
    return instr->op == ANVIL_MIR_OP_SCALAR && (instr->ir_op == ANVIL_OP_CTLZ || instr->ir_op == ANVIL_OP_CTTZ);
}

/* The integer operations a store may apply to the memory it writes. */
static bool mir_updates_memory_by(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_SUB || op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR;
}

/* A memory update: a store of a general-register value, its bytes in
 * memory's order, by one of those operations. */
static bool mir_valid_memory_update(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    return instr->op == ANVIL_MIR_OP_STORE && mir_updates_memory_by(instr->memory_update) && !instr->byte_reversed && instr->num_uses > 0 &&
           instr->uses[0] < func->num_vregs && func->vregs[instr->uses[0]].reg_class == ANVIL_MIR_REG_GPR;
}

static bool mir_verify_instr(const anvil_mir_func_t *func,
                             const anvil_mir_instr_t *instr,
                             size_t index,
                             char *error,
                             size_t error_len)
{
    size_t alignment = instr->memory_access.alignment;
    if ((instr->call_effects & ~ANVIL_EFFECT_ALL) || (instr->call_effects && instr->op != ANVIL_MIR_OP_CALL))
        return anvil_format_failure(error, error_len, "instruction %zu has invalid call effects", index);

    if ((alignment || instr->memory_access.is_volatile) &&
        instr->op != ANVIL_MIR_OP_LOAD && instr->op != ANVIL_MIR_OP_STORE)
    {
        return anvil_format_failure(error, error_len, "instruction %zu has memory attributes on a non-memory operation", index);
    }

    if (alignment && (alignment & (alignment - 1)) != 0)
        return anvil_format_failure(error, error_len, "instruction %zu has invalid memory alignment", index);

    if (instr->byte_reversed && instr->op != ANVIL_MIR_OP_LOAD && instr->op != ANVIL_MIR_OP_STORE)
        return anvil_format_failure(error, error_len, "instruction %zu reverses the bytes of no memory access", index);

    if (instr->memory_update != ANVIL_MIR_OP_INVALID && !mir_valid_memory_update(func, instr))
        return anvil_format_failure(error, error_len, "instruction %zu updates memory by no store's operation", index);

    if (instr->no_zero_case && !mir_leaves_zero_count(instr))
        return anvil_format_failure(error, error_len, "instruction %zu drops the zero case of no bit count", index);

    if (!mir_valid_block(func, instr->block)) {
        return anvil_format_failure(error, error_len,
                               "instruction %zu references invalid block",
                               index);
    }

    if (instr->def != ANVIL_MIR_NO_VREG &&
        !mir_verify_vreg_info(func, instr->def, index, error, error_len)) {
        return false;
    }
    for (size_t u = 0; u < instr->num_uses; u++) {
        if (!mir_verify_vreg_info(func, instr->uses[u], index,
                                  error, error_len)) {
            return false;
        }
    }

    switch (instr->op) {
        case ANVIL_MIR_OP_MOV:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len);

        case ANVIL_MIR_OP_VECTOR: {
            /* The width is the widest operand's (as anvil_vector_mir_key
             * reads it), a power of two of two lanes or more: the def
             * (a reduction's is one lane).  Every other use is a scalar of
             * at most 64 bits (broadcast value or uniform count); a vector
             * def's vector uses share its class.  A masked access reads
             * memory at a general register (the load's first use, the
             * store's second; the store defines nothing) under its last
             * use, a count or a lane mask.  Which widths and forms an
             * operation accepts is the target's legality. */
            bool masked_store = instr->ir_op == ANVIL_OP_MASKED_STORE;
            bool masked = masked_store || instr->ir_op == ANVIL_OP_MASKED_LOAD;
            if (masked_store ? !mir_verify_no_def(instr, index, error, error_len) : !mir_verify_has_def(instr, index, error, error_len))
                return false;
            if (masked && (instr->num_uses != (masked_store ? 3u : 2u) ||
                           !mir_verify_use_class(func, instr, index, masked_store ? 1 : 0, ANVIL_MIR_REG_GPR, error, error_len)))
                return anvil_format_failure(error, error_len, "masked vector access %zu needs an address and a control", index);
            bool reduction = anvil_op_is_reduction(instr->ir_op);
            uint16_t def_bits = masked_store ? 0 : func->vregs[instr->def].size_bits;
            if (!instr->has_imm || (instr->imm != 8 && instr->imm != 16 && instr->imm != 32 && instr->imm != 64) ||
                instr->num_uses == 0 || instr->num_uses > 3 || (reduction && def_bits != instr->imm))
                return anvil_format_failure(error, error_len, "vector instruction %zu needs %s and 8-64 bit lanes", index,
                                            masked_store ? "uses" : "a vector def");
            uint16_t vector_bits = def_bits;
            for (size_t u = 0; u < instr->num_uses; u++) {
                const anvil_mir_vreg_info_t *use = mir_verify_vreg_info(func, instr->uses[u], index, error, error_len);
                if (!use)
                    return false;
                if (use->size_bits > vector_bits)
                    vector_bits = use->size_bits;
            }
            if (vector_bits < 2 * instr->imm || (vector_bits & (vector_bits - 1)))
                return anvil_format_failure(error, error_len, "vector instruction %zu needs a vector of two lanes or more", index);
            anvil_mir_reg_class_t vector_class = masked_store ? func->vregs[instr->uses[0]].reg_class : func->vregs[instr->def].reg_class;
            for (size_t u = 0; u < instr->num_uses; u++) {
                const anvil_mir_vreg_info_t *use = &func->vregs[instr->uses[u]];
                bool vector = use->size_bits == vector_bits;
                if (!vector && use->size_bits > 64)
                    return anvil_format_failure(error, error_len, "vector instruction %zu mixes vector widths", index);
                if (vector && !reduction && use->reg_class != vector_class)
                    return anvil_format_failure(error, error_len, "vector instruction %zu mixes register classes", index);
            }
            if (masked_store && func->vregs[instr->uses[0]].size_bits != vector_bits)
                return anvil_format_failure(error, error_len, "masked vector store %zu stores a vector", index);
            return true;
        }

        case ANVIL_MIR_OP_DECIMAL:
            /* Up to three addresses and an integer, all general registers; scratch storage in the frame. */
            if (!mir_verify_has_def(instr, index, error, error_len) || !instr->has_imm || instr->num_uses == 0 || instr->num_uses > 4 ||
                instr->frame_slot < 0 || (size_t)instr->frame_slot >= func->num_frame_slots ||
                func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR)
                return anvil_format_failure(error, error_len, "decimal instruction %zu needs 1-4 general uses, a def and a frame slot", index);
            for (size_t u = 0; u < instr->num_uses; u++) {
                const anvil_mir_vreg_info_t *use = mir_verify_vreg_info(func, instr->uses[u], index, error, error_len);
                if (!use)
                    return false;
                if (use->reg_class != ANVIL_MIR_REG_GPR)
                    return anvil_format_failure(error, error_len, "decimal instruction %zu takes general registers", index);
            }
            return true;

        case ANVIL_MIR_OP_SCALAR:
            if (!mir_verify_has_def(instr, index, error, error_len) || !instr->has_imm || instr->num_uses == 0 || instr->num_uses > 3 ||
                func->vregs[instr->def].size_bits != instr->imm)
                return anvil_format_failure(error, error_len, "scalar instruction %zu needs 1-3 uses and its width as imm", index);
            /* A rotate's count is any general register, as a shift's. */
            if (instr->ir_op == ANVIL_OP_ROTL) {
                const anvil_mir_vreg_info_t *value = mir_verify_vreg_info(func, instr->uses[0], index, error, error_len);
                const anvil_mir_vreg_info_t *count = instr->num_uses == 2 ? mir_verify_vreg_info(func, instr->uses[1], index, error, error_len) : NULL;
                if (value && count && value->reg_class == ANVIL_MIR_REG_GPR && count->reg_class == ANVIL_MIR_REG_GPR &&
                    func->vregs[instr->def].reg_class == ANVIL_MIR_REG_GPR && value->size_bits == instr->imm)
                    return true;
                return anvil_format_failure(error, error_len, "rotate %zu needs a value of its width and a general count", index);
            }
            return mir_verify_same_class_uses(func, instr, index, true, error, error_len);

        case ANVIL_MIR_OP_COPY:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_same_class_uses(func, instr, index, true,
                                              error, error_len);

        case ANVIL_MIR_OP_NOT:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index,
                                        ANVIL_MIR_REG_GPR, error, error_len) &&
                   mir_verify_same_class_uses(func, instr, index, true,
                                              error, error_len);

        case ANVIL_MIR_OP_NEG:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_same_class_uses(func, instr, index, true,
                                              error, error_len);

        case ANVIL_MIR_OP_FABS:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index,
                                        ANVIL_MIR_REG_FPR, error, error_len) &&
                   mir_verify_same_class_uses(func, instr, index, true,
                                              error, error_len);

        case ANVIL_MIR_OP_ZEXT:
        case ANVIL_MIR_OP_SEXT:
        case ANVIL_MIR_OP_TRUNC:
        case ANVIL_MIR_OP_BITCAST:
        case ANVIL_MIR_OP_SITOFP:
        case ANVIL_MIR_OP_UITOFP:
        case ANVIL_MIR_OP_FPTOSI:
        case ANVIL_MIR_OP_FPTOUI:
        case ANVIL_MIR_OP_FPEXT:
        case ANVIL_MIR_OP_FPTRUNC:
            return mir_verify_cast(func, instr, index, error, error_len);

        case ANVIL_MIR_OP_ADD:
        case ANVIL_MIR_OP_SUB:
        case ANVIL_MIR_OP_MUL:
        case ANVIL_MIR_OP_DIV:
        case ANVIL_MIR_OP_SDIV:
        case ANVIL_MIR_OP_UDIV:
        case ANVIL_MIR_OP_FDIV:
        case ANVIL_MIR_OP_SMOD:
        case ANVIL_MIR_OP_UMOD:
        case ANVIL_MIR_OP_AND:
        case ANVIL_MIR_OP_OR:
        case ANVIL_MIR_OP_XOR:
        case ANVIL_MIR_OP_SHL:
        case ANVIL_MIR_OP_SHR:
        case ANVIL_MIR_OP_SAR:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 2, index, error, error_len) &&
                   mir_verify_same_class_uses(func, instr, index, true,
                                              error, error_len);

        case ANVIL_MIR_OP_CMP:
        case ANVIL_MIR_OP_CMP_EQ:
        case ANVIL_MIR_OP_CMP_NE:
        case ANVIL_MIR_OP_CMP_LT:
        case ANVIL_MIR_OP_CMP_LE:
        case ANVIL_MIR_OP_CMP_GT:
        case ANVIL_MIR_OP_CMP_GE:
        case ANVIL_MIR_OP_CMP_ULT:
        case ANVIL_MIR_OP_CMP_ULE:
        case ANVIL_MIR_OP_CMP_UGT:
        case ANVIL_MIR_OP_CMP_UGE: {
            if (!mir_verify_has_def(instr, index, error, error_len) ||
                !mir_verify_num_uses(instr, 2, index, error, error_len) ||
                !mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR,
                                      error, error_len) ||
                !mir_verify_same_class_uses(func, instr, index, false,
                                            error, error_len)) return false;
            return func->vregs[instr->def].size_bits == 8 ||
                   anvil_format_failure(error, error_len,
                       "instruction %zu comparison result must be GPR8", index);
        }

        case ANVIL_MIR_OP_FCMP: {
            if (!mir_verify_has_def(instr, index, error, error_len) ||
                !mir_verify_num_uses(instr, 2, index, error, error_len) ||
                !mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR,
                                      error, error_len) ||
                !instr->has_imm || instr->imm < 0 || instr->imm > 15) return false;
            const anvil_mir_vreg_info_t *def = &func->vregs[instr->def];
            const anvil_mir_vreg_info_t *lhs = &func->vregs[instr->uses[0]];
            const anvil_mir_vreg_info_t *rhs = &func->vregs[instr->uses[1]];
            return (def->size_bits == 8 &&
                    lhs->reg_class == ANVIL_MIR_REG_FPR &&
                    rhs->reg_class == ANVIL_MIR_REG_FPR &&
                    lhs->size_bits == rhs->size_bits) ||
                   anvil_format_failure(error, error_len,
                       "instruction %zu has invalid FCMP classes or widths", index);
        }

        case ANVIL_MIR_OP_SELECT:
            if (!mir_verify_has_def(instr, index, error, error_len) ||
                !mir_verify_num_uses(instr, 3, index, error, error_len) ||
                !mir_verify_use_class(func, instr, index, 0,
                                      ANVIL_MIR_REG_GPR, error, error_len)) {
                return false;
            } else {
                const anvil_mir_vreg_info_t *def =
                    mir_verify_vreg_info(func, instr->def, index,
                                         error, error_len);
                const anvil_mir_vreg_info_t *then_info =
                    mir_verify_vreg_info(func, instr->uses[1], index,
                                         error, error_len);
                const anvil_mir_vreg_info_t *else_info =
                    mir_verify_vreg_info(func, instr->uses[2], index,
                                         error, error_len);
                const anvil_mir_vreg_info_t *cond_info =
                    mir_verify_vreg_info(func, instr->uses[0], index,
                                         error, error_len);
                if (!def || !then_info || !else_info || !cond_info) return false;
                if (cond_info->size_bits != 8)
                    return anvil_format_failure(error, error_len,
                        "instruction %zu select condition must be GPR8", index);
                if (def->reg_class == then_info->reg_class &&
                    def->reg_class == else_info->reg_class) {
                    return true;
                }
                return anvil_format_failure(error, error_len,
                                       "instruction %zu register class mismatch",
                                       index);
            }

        case ANVIL_MIR_OP_SYMBOL_ADDR:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR,
                                        error, error_len) &&
                   instr->symbol && instr->symbol[0];

        case ANVIL_MIR_OP_LOAD:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_index_scale(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, instr->index_scale ? 2 : 1, index, error, error_len) &&
                   mir_verify_use_class(func, instr, index, 0,
                                        ANVIL_MIR_REG_GPR, error, error_len) &&
                   (!instr->index_scale || mir_verify_use_class(func, instr, index, 1, ANVIL_MIR_REG_GPR, error, error_len));

        case ANVIL_MIR_OP_STORE:
            return mir_verify_no_def(instr, index, error, error_len) &&
                   mir_verify_index_scale(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, instr->index_scale ? 3 : 2, index, error, error_len) &&
                   mir_verify_use_class(func, instr, index, 1,
                                        ANVIL_MIR_REG_GPR, error, error_len) &&
                   (!instr->index_scale || mir_verify_use_class(func, instr, index, 2, ANVIL_MIR_REG_GPR, error, error_len));

        case ANVIL_MIR_OP_FRAME_ADDR:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR,
                                        error, error_len) &&
                   instr->frame_slot >= 0 &&
                   (size_t)instr->frame_slot < func->num_frame_slots;

        case ANVIL_MIR_OP_DYN_ALLOCA:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR,
                                        error, error_len) &&
                   mir_verify_use_class(func, instr, index, 0,
                                        ANVIL_MIR_REG_GPR, error, error_len) &&
                   instr->has_imm && instr->imm > 0;

        case ANVIL_MIR_OP_STACK_SAVE:
            return mir_verify_has_def(instr, index, error, error_len) && mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   mir_verify_def_class(func, instr, index, ANVIL_MIR_REG_GPR, error, error_len);

        case ANVIL_MIR_OP_STACK_RESTORE:
            return mir_verify_no_def(instr, index, error, error_len) && mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   mir_verify_use_class(func, instr, index, 0, ANVIL_MIR_REG_GPR, error, error_len);

        case ANVIL_MIR_OP_ATOMIC:
            return mir_verify_atomic(func, instr, index, error, error_len);

        case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        case ANVIL_MIR_OP_VA_START:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   instr->has_imm && instr->imm >= 0;

        case ANVIL_MIR_OP_CALL:
            if (instr->call_cc <= ANVIL_CC_DEFAULT ||
                (unsigned)instr->call_cc >= ANVIL_CC_COUNT) {
                return anvil_format_failure(error, error_len,
                    "instruction %zu has an invalid calling convention",
                    index);
            }
            /* The immediate is an ABI-specific payload checked by each
               target's legalizer. */
            if (instr->has_imm && instr->imm < 0) {
                return anvil_format_failure(error, error_len,
                    "instruction %zu has a negative call ABI payload",
                    index);
            }
            /* A sibling call: the function's return comes next. */
            if (instr->tail && (instr->def != ANVIL_MIR_NO_VREG || index + 1 >= func->num_instrs ||
                                func->instrs[index + 1].block != instr->block || func->instrs[index + 1].op != ANVIL_MIR_OP_RET ||
                                func->instrs[index + 1].num_uses != 0))
                return anvil_format_failure(error, error_len, "instruction %zu: a sibling call has no result and the return follows it", index);
            if (instr->symbol && instr->symbol[0]) {
                return mir_verify_num_uses(instr, instr->num_uses, index,
                                           error, error_len);
            }
            return instr->num_uses >= 1 &&
                   mir_verify_use_class(func, instr, index, 0,
                                        ANVIL_MIR_REG_GPR, error, error_len);

        case ANVIL_MIR_OP_CALL_STACK_ARG: {
            /* A sibling call's arguments (stored into the incoming area)
             * belong to the block's next call, a sibling call; others to
             * an ordinary one. */
            size_t call = index + 1;
            while (call < func->num_instrs && func->instrs[call].block == instr->block && func->instrs[call].op != ANVIL_MIR_OP_CALL)
                call++;
            bool reaches = call < func->num_instrs && func->instrs[call].block == instr->block;
            if (instr->tail ? !reaches || !func->instrs[call].tail : reaches && func->instrs[call].tail)
                return anvil_format_failure(error, error_len, "instruction %zu: a stack argument and its call disagree on being a sibling call", index);
            return mir_verify_no_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   instr->has_imm && instr->imm >= 0;
        }

        case ANVIL_MIR_OP_RET:
            return mir_verify_no_def(instr, index, error, error_len) &&
                   instr->num_uses <= 1;

        case ANVIL_MIR_OP_BR:
            return mir_verify_no_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   mir_valid_block(func, instr->true_block);

        case ANVIL_MIR_OP_BR_COND:
            if (!mir_verify_no_def(instr, index, error, error_len) ||
                !mir_verify_num_uses(instr, 1, index, error, error_len) ||
                !mir_verify_use_class(func, instr, index, 0,
                                      ANVIL_MIR_REG_GPR, error, error_len) ||
                !mir_valid_block(func, instr->true_block) ||
                !mir_valid_block(func, instr->false_block)) return false;
            return func->vregs[instr->uses[0]].size_bits == 8 ||
                   anvil_format_failure(error, error_len,
                       "instruction %zu branch condition must be GPR8", index);

        case ANVIL_MIR_OP_SPILL_LOAD:
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   instr->spill_slot >= 0 &&
                   (size_t)instr->spill_slot < func->num_spills;

        case ANVIL_MIR_OP_SPILL_STORE:
            return mir_verify_no_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   instr->spill_slot >= 0 &&
                   (size_t)instr->spill_slot < func->num_spills;

        case ANVIL_MIR_OP_KEEPALIVE:
            return mir_verify_no_def(instr, index, error, error_len) &&
                   instr->num_uses > 0 && !instr->symbol;

        case ANVIL_MIR_OP_CALL_RESULT: {
            const anvil_mir_vreg_info_t *def =
                mir_verify_vreg_info(func, instr->def, index, error, error_len);
            size_t bundle_start = index;
            while (bundle_start > 0 &&
                   func->instrs[bundle_start - 1].block == instr->block &&
                   func->instrs[bundle_start - 1].op ==
                       ANVIL_MIR_OP_CALL_RESULT) {
                bundle_start--;
            }
            /* Where the value comes from (a fixed result register, or a
               location the emitter reads) is the target legalizer's
               contract. */
            return mir_verify_has_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 0, index, error, error_len) &&
                   def && bundle_start > 0 &&
                   func->instrs[bundle_start - 1].block == instr->block &&
                   func->instrs[bundle_start - 1].op == ANVIL_MIR_OP_CALL;
        }

        case ANVIL_MIR_OP_RET_VALUE_PART: {
            size_t bundle_end = index + 1;
            while (bundle_end < func->num_instrs &&
                   func->instrs[bundle_end].block == instr->block &&
                   func->instrs[bundle_end].op ==
                       ANVIL_MIR_OP_RET_VALUE_PART) {
                bundle_end++;
            }
            return mir_verify_no_def(instr, index, error, error_len) &&
                   mir_verify_num_uses(instr, 1, index, error, error_len) &&
                   bundle_end < func->num_instrs &&
                   func->instrs[bundle_end].block == instr->block &&
                   func->instrs[bundle_end].op == ANVIL_MIR_OP_RET;
        }

        case ANVIL_MIR_OP_INVALID:
        default:
            return anvil_format_failure(error, error_len,
                                   "instruction %zu has invalid opcode", index);
    }
}

static bool mir_verify_cfg_and_assignment(const anvil_mir_func_t *func,
                                          char *error, size_t error_len)
{
    size_t blocks = func->num_blocks;
    size_t vregs = func->num_vregs;
    if (blocks == 0 || vregs > SIZE_MAX - 63) {
        return anvil_format_failure(error, error_len, "MachineIR CFG is too large");
    }
    size_t words = vregs == 0 ? 0 : (vregs + 63) / 64;
    if (blocks > SIZE_MAX / (2 * sizeof(anvil_mir_block_t)) ||
        blocks > SIZE_MAX / (2 * sizeof(size_t)) ||
        blocks > SIZE_MAX / sizeof(size_t) ||
        blocks == SIZE_MAX ||
        blocks + 1 > SIZE_MAX / sizeof(size_t) ||
        (words && blocks > (SIZE_MAX / sizeof(uint64_t)) / words)) {
        return anvil_format_failure(error, error_len, "MachineIR CFG is too large");
    }
    anvil_mir_block_t *succ = malloc(blocks * 2 * sizeof(*succ));
    uint8_t *succ_count = calloc(blocks, sizeof(*succ_count));
    size_t *pred_count = calloc(blocks, sizeof(*pred_count));
    size_t *pred_offset = calloc(blocks + 1, sizeof(*pred_offset));
    size_t *last_instr = malloc(blocks * sizeof(*last_instr));
    bool *reachable = calloc(blocks, sizeof(*reachable));
    bool *seen_block = calloc(blocks, sizeof(*seen_block));
    size_t *queue = malloc(blocks * sizeof(*queue));
    if (!succ || !succ_count || !pred_count || !pred_offset || !last_instr ||
        !reachable || !seen_block || !queue) {
        free(succ); free(succ_count); free(pred_count); free(pred_offset);
        free(last_instr); free(reachable); free(seen_block); free(queue);
        return anvil_format_failure(error, error_len, "out of memory verifying MachineIR CFG");
    }
    for (size_t b = 0; b < blocks; b++) last_instr[b] = SIZE_MAX;
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_block_t block = func->instrs[i].block;
        seen_block[block] = true;
        last_instr[block] = i;
    }
    for (size_t b = 0; b < blocks; b++) {
        size_t last = last_instr[b];
        if (last == SIZE_MAX) continue;
        const anvil_mir_instr_t *term = &func->instrs[last];
        if (term->op == ANVIL_MIR_OP_BR) {
            succ[b * 2] = term->true_block;
            succ_count[b] = 1;
        } else if (term->op == ANVIL_MIR_OP_BR_COND) {
            succ[b * 2] = term->true_block;
            succ_count[b] = 1;
            if (term->false_block != term->true_block) {
                succ[b * 2 + 1] = term->false_block;
                succ_count[b] = 2;
            }
        }
        for (size_t s = 0; s < succ_count[b]; s++) {
            pred_count[succ[b * 2 + s]]++;
        }
    }
    size_t edge_count = 0;
    for (size_t b = 0; b < blocks; b++) {
        pred_offset[b] = edge_count;
        if (pred_count[b] > SIZE_MAX - edge_count) {
            free(succ); free(succ_count); free(pred_count); free(pred_offset);
            free(last_instr); free(reachable); free(seen_block); free(queue);
            return anvil_format_failure(error, error_len, "MachineIR CFG is too large");
        }
        edge_count += pred_count[b];
    }
    pred_offset[blocks] = edge_count;
    size_t *pred = edge_count ? malloc(edge_count * sizeof(*pred)) : NULL;
    size_t *pred_cursor = calloc(blocks, sizeof(*pred_cursor));
    if ((edge_count && !pred) || !pred_cursor) {
        free(succ); free(succ_count); free(pred_count); free(pred_offset);
        free(last_instr); free(reachable); free(seen_block); free(queue);
        free(pred); free(pred_cursor);
        return anvil_format_failure(error, error_len, "out of memory verifying MachineIR CFG");
    }
    for (size_t from = 0; from < blocks; from++) {
        for (size_t s = 0; s < succ_count[from]; s++) {
            size_t to = succ[from * 2 + s];
            pred[pred_offset[to] + pred_cursor[to]++] = from;
        }
    }
    reachable[0] = true;
    size_t qhead = 0, qtail = 0;
    queue[qtail++] = 0;
    while (qhead < qtail) {
        size_t from = queue[qhead++];
        for (size_t s = 0; s < succ_count[from]; s++) {
            size_t to = succ[from * 2 + s];
            if (!reachable[to]) {
                reachable[to] = true;
                queue[qtail++] = to;
            }
        }
    }
    for (size_t b = 0; b < blocks; b++) {
        if (!reachable[b]) {
            free(succ); free(succ_count); free(pred_count); free(pred_offset);
            free(last_instr); free(reachable); free(seen_block); free(queue);
            free(pred); free(pred_cursor);
            return anvil_format_failure(error, error_len, "block %s is unreachable",
                func->blocks[b].name ? func->blocks[b].name : "");
        }
        if (!seen_block[b]) {
            free(succ); free(succ_count); free(pred_count); free(pred_offset);
            free(last_instr); free(reachable); free(seen_block); free(queue);
            free(pred); free(pred_cursor);
            return anvil_format_failure(error, error_len, "reachable block %s is empty",
                func->blocks[b].name ? func->blocks[b].name : "");
        }
    }
    free(last_instr); free(reachable); free(seen_block); free(pred_cursor);

    if (vregs == 0) {
        free(succ); free(succ_count); free(pred_count); free(pred_offset);
        free(queue); free(pred);
        return true;
    }
    uint64_t *in = calloc(blocks * words, sizeof(*in));
    uint64_t *out = calloc(blocks * words, sizeof(*out));
    uint64_t *gen = calloc(blocks * words, sizeof(*gen));
    uint64_t *state = malloc(words * sizeof(*state));
    bool *queued = calloc(blocks, sizeof(*queued));
    if (!in || !out || !gen || !state || !queued) {
        free(succ); free(succ_count); free(pred_count); free(pred_offset);
        free(queue); free(pred); free(in); free(out); free(gen); free(state);
        free(queued);
        return anvil_format_failure(error, error_len,
                               "out of memory verifying MachineIR dataflow");
    }
    uint64_t final_mask = vregs % 64 ? (UINT64_C(1) << (vregs % 64)) - 1
                                     : UINT64_MAX;
    for (size_t b = 1; b < blocks; b++) {
        for (size_t w = 0; w < words; w++) in[b * words + w] = UINT64_MAX;
        in[b * words + words - 1] &= final_mask;
    }
    for (size_t v = 0; v < vregs; v++) {
        if (func->vregs[v].is_live_in) {
            in[v / 64] |= UINT64_C(1) << (v % 64);
        }
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def != ANVIL_MIR_NO_VREG) {
            gen[(size_t)instr->block * words + instr->def / 64] |=
                UINT64_C(1) << (instr->def % 64);
        }
    }
    /* Must-def analysis uses the greatest fixed point for loop headers: all
       non-entry facts start true and are removed by predecessor intersections. */
    for (size_t b = 0; b < blocks; b++) {
        for (size_t w = 0; w < words; w++) {
            out[b * words + w] = in[b * words + w] | gen[b * words + w];
        }
    }
    qhead = 0; qtail = 0;
    for (size_t b = 0; b < blocks; b++) {
        queue[b] = b;
        queued[b] = true;
    }
    size_t qcount = blocks;
    while (qcount > 0) {
        size_t b = queue[qhead];
        qhead = (qhead + 1) % blocks;
        qcount--;
        queued[b] = false;
        if (b != 0) {
            memcpy(state, &out[pred[pred_offset[b]] * words],
                   words * sizeof(*state));
            for (size_t pi = pred_offset[b] + 1; pi < pred_offset[b + 1]; pi++) {
                const uint64_t *pred_out = &out[pred[pi] * words];
                for (size_t w = 0; w < words; w++) state[w] &= pred_out[w];
            }
            memcpy(&in[b * words], state, words * sizeof(*state));
        }
        bool changed = false;
        for (size_t w = 0; w < words; w++) {
            uint64_t next = in[b * words + w] | gen[b * words + w];
            if (out[b * words + w] != next) {
                out[b * words + w] = next;
                changed = true;
            }
        }
        if (changed) {
            for (size_t s = 0; s < succ_count[b]; s++) {
                size_t to = succ[b * 2 + s];
                if (!queued[to]) {
                    queue[qtail] = to;
                    qtail = (qtail + 1) % blocks;
                    qcount++;
                    queued[to] = true;
                }
            }
        }
    }

    uint64_t *block_state = malloc(blocks * words * sizeof(*block_state));
    if (!block_state) {
        free(succ); free(succ_count); free(pred_count); free(pred_offset);
        free(queue); free(pred); free(in); free(out); free(gen); free(state);
        free(queued);
        return anvil_format_failure(error, error_len,
                               "out of memory verifying MachineIR dataflow");
    }
    memcpy(block_state, in, blocks * words * sizeof(*block_state));
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        uint64_t *block_bits = &block_state[(size_t)instr->block * words];
        for (size_t u = 0; u < instr->num_uses; u++) {
            anvil_mir_vreg_t use = instr->uses[u];
            if ((block_bits[use / 64] & (UINT64_C(1) << (use % 64))) == 0) {
                free(succ); free(succ_count); free(pred_count); free(pred_offset);
                free(queue); free(pred); free(in); free(out); free(gen); free(state);
                free(queued); free(block_state);
                return anvil_format_failure(error, error_len,
                    "instruction %zu uses vreg %u before definite assignment",
                    i, use);
            }
        }
        if (instr->def != ANVIL_MIR_NO_VREG) {
            block_bits[instr->def / 64] |= UINT64_C(1) << (instr->def % 64);
        }
    }
    free(succ); free(succ_count); free(pred_count); free(pred_offset);
    free(queue); free(pred); free(in); free(out); free(gen); free(state);
    free(queued); free(block_state);
    return true;
}

bool anvil_mir_verify(const anvil_mir_func_t *func,
                      char *error,
                      size_t error_len)
{
    if (error && error_len > 0) error[0] = '\0';
    if (!func) {
        return anvil_format_failure(error, error_len, "MachineIR function is null");
    }
    if (func->num_blocks == 0) {
        return anvil_format_failure(error, error_len, "MachineIR has no blocks");
    }

    for (size_t i = 0; i < func->num_vregs; i++) {
        const anvil_mir_vreg_info_t *info = &func->vregs[i];
        if (!valid_reg_class(info->reg_class) || info->size_bits == 0) {
            return anvil_format_failure(error, error_len,
                                   "vreg %zu has invalid metadata", i);
        }
        if (info->has_fixed_reg && info->fixed_phys_reg < 0) {
            return anvil_format_failure(error, error_len,
                                   "vreg %zu has invalid fixed register", i);
        }
        if (info->is_live_in && !info->has_fixed_reg) {
            return anvil_format_failure(error, error_len,
                                   "vreg %zu is a live-in without a fixed register", i);
        }
    }

    for (size_t i = 0; i < func->num_instrs; i++) {
        if (!mir_verify_instr(func, &func->instrs[i], i, error, error_len)) {
            if (error && error_len > 0 && error[0] == '\0') {
                snprintf(error, error_len,
                         "instruction %zu failed MachineIR verification", i);
            }
            return false;
        }
    }

    if (!mir_verify_blocks(func, error, error_len)) return false;
    return mir_verify_cfg_and_assignment(func, error, error_len) && anvil_mir_verify_clobbers(func, error, error_len) &&
           anvil_mir_verify_registers(func, error, error_len);
}

static void free_instr_contents(anvil_mir_instr_t *instr)
{
    if (!instr) return;
    free(instr->uses);
    free(instr->symbol);
}

static void free_instr_array(anvil_mir_instr_t *instrs, size_t count)
{
    if (!instrs) return;
    for (size_t i = 0; i < count; i++) {
        free_instr_contents(&instrs[i]);
    }
    free(instrs);
}

static bool reserve_spill_slots(anvil_mir_func_t *func, size_t needed)
{
    if (needed <= func->cap_spills) return true;

    size_t new_cap = func->cap_spills ? func->cap_spills * 2 : 8;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_spill_slot_info_t *grown =
        realloc(func->spill_slots, new_cap * sizeof(*grown));
    if (!grown) return false;

    func->spill_slots = grown;
    func->cap_spills = new_cap;
    return true;
}

int anvil_mir_allocate_spill_slot(anvil_mir_func_t *func,
                                  anvil_mir_reg_class_t reg_class,
                                  uint16_t size_bits)
{
    if (!func || !valid_reg_class(reg_class) || size_bits == 0) return -1;
    if (func->num_spills > (size_t)INT_MAX) return -1;
    if (!reserve_spill_slots(func, func->num_spills + 1)) return -1;

    int slot = (int)func->num_spills++;
    func->spill_slots[slot].reg_class = reg_class;
    func->spill_slots[slot].size_bits = size_bits;
    return slot;
}

bool anvil_mir_get_spill_slot_info(const anvil_mir_func_t *func,
                                   int spill_slot,
                                   anvil_mir_spill_slot_info_t *out_info)
{
    if (!func || !out_info || spill_slot < 0 ||
        (size_t)spill_slot >= func->num_spills) {
        return false;
    }

    *out_info = func->spill_slots[spill_slot];
    return true;
}

size_t anvil_mir_num_frame_slots(const anvil_mir_func_t *func)
{
    return func ? func->num_frame_slots : 0;
}

bool anvil_mir_get_frame_slot_info(const anvil_mir_func_t *func,
                                   int frame_slot,
                                   anvil_mir_frame_slot_info_t *out_info)
{
    if (!func || !out_info || frame_slot < 0 ||
        (size_t)frame_slot >= func->num_frame_slots) {
        return false;
    }

    *out_info = func->frame_slots[frame_slot];
    return true;
}

size_t anvil_mir_num_string_literals(const anvil_mir_func_t *func)
{
    return func ? func->num_string_literals : 0;
}

bool anvil_mir_get_string_literal_info(
    const anvil_mir_func_t *func,
    size_t index,
    anvil_mir_string_literal_info_t *out_info)
{
    if (!func || !out_info || index >= func->num_string_literals) {
        return false;
    }

    out_info->label = func->string_literals[index].label;
    out_info->value = func->string_literals[index].value;
    return true;
}

static const anvil_regalloc_class_config_t *
spill_config_for_class(const anvil_regalloc_class_config_t *configs,
                       size_t num_configs,
                       anvil_mir_reg_class_t reg_class)
{
    for (size_t i = 0; i < num_configs; i++) {
        if (configs[i].reg_class == reg_class) return &configs[i];
    }
    return NULL;
}

static bool assignment_is_spilled(const anvil_mir_func_t *func,
                                  anvil_mir_vreg_t vreg)
{
    return anvil_mir_valid_vreg(func, vreg) &&
           func->assignments &&
           func->assignments[vreg].spilled;
}

/* Allocated values that sit in a register reloads may take. Ranges follow
 * CFG liveness, so a value carried around a loop occupies its register for
 * the loop. */
typedef struct {
    anvil_mir_vreg_t vreg;
    anvil_mir_reg_class_t reg_class;
    int phys_reg;   /* -1: no longer there (spilled to make room) */
    size_t key;     /* anvil_mir_register_key of the register it was found in */
    size_t first;
    size_t last;
} scratch_occupant_t;

/* Items sorted by key, then first; reach[i] is the largest `last` among the
 * items of i's register up to i still there, so whether a register is
 * occupied anywhere in a range is two binary searches. */
typedef struct {
    scratch_occupant_t *items;
    size_t *reach;
    size_t count;
} scratch_occupancy_t;

static void scratch_occupancy_destroy(scratch_occupancy_t *occupancy)
{
    free(occupancy->items);
    free(occupancy->reach);
    occupancy->items = NULL;
    occupancy->reach = NULL;
    occupancy->count = 0;
}

static int compare_occupants(const void *left, const void *right)
{
    const scratch_occupant_t *a = left, *b = right;
    if (a->key != b->key)
        return a->key < b->key ? -1 : 1;
    if (a->first != b->first)
        return a->first < b->first ? -1 : 1;
    return a->vreg < b->vreg ? -1 : a->vreg > b->vreg;
}

/* The first item of register `key` (count when none). */
static size_t occupancy_group(const scratch_occupancy_t *occupancy, size_t key)
{
    size_t low = 0, high = occupancy->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (occupancy->items[middle].key < key)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static void occupancy_reach_group(scratch_occupancy_t *occupancy, size_t start)
{
    size_t reach = 0;
    bool any = false;
    for (size_t index = start; index < occupancy->count && occupancy->items[index].key == occupancy->items[start].key; index++) {
        const scratch_occupant_t *item = &occupancy->items[index];
        if (item->phys_reg >= 0 && (!any || item->last > reach)) {
            reach = item->last;
            any = true;
        }
        occupancy->reach[index] = any ? reach : SIZE_MAX;
    }
}

/* `item` left its register (spilled to make room). */
static void occupancy_vacate(scratch_occupancy_t *occupancy, scratch_occupant_t *item)
{
    item->phys_reg = -1;
    occupancy_reach_group(occupancy, occupancy_group(occupancy, item->key));
}

bool anvil_mir_configs_alias_free(const anvil_mir_func_t *func, const anvil_regalloc_class_config_t *configs, size_t num_configs)
{
    anvil_mir_reg_class_t other_class;
    int other_reg;
    for (size_t c = 0; c < num_configs; c++)
        for (size_t index = 0; index < (size_t)(configs[c].num_phys_regs > 0 ? configs[c].num_phys_regs : 0); index++)
            if (anvil_mir_get_register_alias(func, configs[c].reg_class, anvil_regalloc_config_register(&configs[c], (int)index), &other_class, &other_reg))
                return false;
    return true;
}

/* Also refuses reload configs naming a register with an alias: the
 * occupancy and the reload choices see one class at a time. */
static bool build_scratch_occupancy(const anvil_mir_func_t *func, const anvil_regalloc_class_config_t *configs,
                                    size_t num_configs, scratch_occupancy_t *out)
{
    out->items = NULL;
    out->reach = NULL;
    out->count = 0;
    if (!anvil_mir_configs_alias_free(func, configs, num_configs))
        return false;
    size_t *slot = malloc((func->num_vregs ? func->num_vregs : 1) * sizeof(*slot));
    if (!slot)
        return false;

    size_t count = 0;
    for (size_t value = 0; value < func->num_vregs; value++) {
        const anvil_regalloc_assignment_t *assignment = &func->assignments[value];
        slot[value] = SIZE_MAX;
        if (!func->vregs[value].registerless && !assignment->spilled && assignment->phys_reg >= 0 &&
            anvil_regalloc_config_has_register(spill_config_for_class(configs, num_configs, assignment->reg_class), assignment->phys_reg))
            slot[value] = count++;
    }

    if (!count) {
        free(slot);
        return true;
    }

    out->items = calloc(count, sizeof(*out->items));
    if (!out->items) {
        free(slot);
        return false;
    }

    for (size_t value = 0; value < func->num_vregs; value++) {
        if (slot[value] == SIZE_MAX)
            continue;
        scratch_occupant_t *item = &out->items[slot[value]];
        item->vreg = (anvil_mir_vreg_t)value;
        item->reg_class = func->assignments[value].reg_class;
        item->phys_reg = func->assignments[value].phys_reg;
        item->key = anvil_mir_register_key(item->reg_class, item->phys_reg);
        item->first = SIZE_MAX;
        item->last = 0;
    }

#define NOTE_OCCUPANT(value, index)                                         \
    do {                                                                     \
        if (slot[value] != SIZE_MAX) {                                       \
            scratch_occupant_t *item = &out->items[slot[value]];             \
            if ((index) < item->first) item->first = (index);                \
            if ((index) > item->last) item->last = (index);                  \
        }                                                                    \
    } while (0)

    for (size_t index = 0; index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->def != ANVIL_MIR_NO_VREG)
            NOTE_OCCUPANT(instr->def, index);
        for (size_t u = 0; u < instr->num_uses; u++)
            NOTE_OCCUPANT(instr->uses[u], index);
    }

    anvil_mir_liveness_t liveness;
    bool ok = func->num_blocks == 0 || anvil_mir_compute_liveness(func, &liveness);
    for (size_t block = 0; ok && block < func->num_blocks; block++) {
        if (liveness.first_instr[block] == SIZE_MAX)
            continue;
        size_t row = block * liveness.words_per_block;
        for (size_t value = 0; value < func->num_vregs; value++) {
            uint64_t bit = UINT64_C(1) << (value % 64);
            if (slot[value] == SIZE_MAX)
                continue;
            if (liveness.live_in[row + value / 64] & bit)
                NOTE_OCCUPANT(value, liveness.first_instr[block]);
            if (liveness.live_out[row + value / 64] & bit)
                NOTE_OCCUPANT(value, liveness.last_instr[block]);
        }
    }
#undef NOTE_OCCUPANT

    if (ok && func->num_blocks)
        anvil_mir_liveness_destroy(&liveness);
    free(slot);
    out->reach = ok ? malloc(count * sizeof(*out->reach)) : NULL;
    if (!out->reach) {
        free(out->items);
        out->items = NULL;
        return false;
    }

    out->count = count;
    qsort(out->items, count, sizeof(*out->items), compare_occupants);
    for (size_t index = 0; index < count; index++)
        if (!index || out->items[index].key != out->items[index - 1].key)
            occupancy_reach_group(out, index);
    return true;
}

/* Whether an allocated value occupies `phys_reg` anywhere in instructions
 * first..last (a bundle: its reloads, loaded before it, must survive all of
 * it). */
static bool scratch_phys_live_in(const scratch_occupancy_t *occupancy, anvil_mir_reg_class_t reg_class, int phys_reg, size_t first,
                                 size_t last)
{
    if (phys_reg < 0 || phys_reg >= ANVIL_MIR_CLASS_REGISTERS)
        return false;
    size_t key = anvil_mir_register_key(reg_class, phys_reg);
    size_t start = occupancy_group(occupancy, key);
    /* The last item of the register starting by `last`. */
    size_t low = start, high = occupancy->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (occupancy->items[middle].key == key && occupancy->items[middle].first <= last)
            low = middle + 1;
        else
            high = middle;
    }
    return low > start && occupancy->reach[low - 1] != SIZE_MAX && occupancy->reach[low - 1] >= first;
}

static size_t first_matching_use(const anvil_mir_instr_t *instr, size_t index)
{
    for (size_t previous = 0; previous < index; previous++)
    {
        if (instr->uses[previous] == instr->uses[index])
            return previous;
    }

    return index;
}

static bool mir_bundle_continues(const anvil_mir_func_t *func, size_t index);

/* Whether a value of `size_bits` must sit in one of the class's narrow
 * registers (anvil_regalloc_class_config_t.narrow_bits), and whether
 * `phys` is one. */
static bool scratch_value_narrow(const anvil_regalloc_class_config_t *config, const anvil_mir_vreg_info_t *info)
{
    return config && anvil_mir_value_narrow(config->narrow_bits, info);
}

static bool scratch_phys_narrow(const anvil_regalloc_class_config_t *config, int phys)
{
    return config && anvil_mir_register_narrow(config->narrow_bits, config->narrow_regs, phys);
}

/* Reload registers an instruction needs per class, and how many of them
 * must be narrow ones. */
static bool instruction_scratch_needs(const anvil_mir_func_t *func,
                                      const anvil_regalloc_class_config_t *configs,
                                      size_t num_configs,
                                      const anvil_mir_instr_t *instr,
                                      size_t needs[ANVIL_MIR_REG_CLASS_COUNT],
                                      size_t narrow_needs[ANVIL_MIR_REG_CLASS_COUNT])
{
    for (size_t i = 0; i < ANVIL_MIR_REG_CLASS_COUNT; i++) {
        needs[i] = 0;
        narrow_needs[i] = 0;
    }

    for (size_t u = 0; u < instr->num_uses; u++) {
        anvil_mir_vreg_t use = instr->uses[u];
        if (!assignment_is_spilled(func, use)) continue;
        if (first_matching_use(instr, u) != u)
            continue;

        anvil_mir_reg_class_t reg_class = func->vregs[use].reg_class;
        if (!valid_reg_class(reg_class)) return false;
        needs[reg_class]++;
        if (scratch_value_narrow(spill_config_for_class(configs, num_configs, reg_class), &func->vregs[use]))
            narrow_needs[reg_class]++;
    }

    /* A spilled result reuses the register of a reload of its class (a
     * narrow reload for a narrow result). */
    if (assignment_is_spilled(func, instr->def)) {
        anvil_mir_reg_class_t reg_class = func->vregs[instr->def].reg_class;
        if (!valid_reg_class(reg_class)) return false;
        if (scratch_value_narrow(spill_config_for_class(configs, num_configs, reg_class), &func->vregs[instr->def])) {
            if (!narrow_needs[reg_class]) {
                needs[reg_class]++;
                narrow_needs[reg_class]++;
            }
        } else if (!needs[reg_class]) {
            needs[reg_class]++;
        }
    }

    return true;
}

/* The registers reloads and result temporaries of the bundle starting at
 * `index` must avoid: every member's printer scratch (reloads come before
 * the bundle) and, in a bundle of several, every member's allocated result
 * (written together, before the spill stores that follow the bundle). */
static void bundle_scratch(const anvil_mir_func_t *func, size_t index, uint64_t scratch[ANVIL_MIR_REG_CLASS_COUNT])
{
    memset(scratch, 0, ANVIL_MIR_REG_CLASS_COUNT * sizeof(*scratch));
    bool several = mir_bundle_continues(func, index);
    for (;; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
            scratch[c] |= instr->scratch[c];
        /* A registerless result (a compare the select reads the flags of)
         * names a register it never writes. */
        if (several && instr->def != ANVIL_MIR_NO_VREG && !func->assignments[instr->def].spilled && !func->vregs[instr->def].registerless &&
            func->assignments[instr->def].phys_reg >= 0 && func->assignments[instr->def].phys_reg < 64)
            scratch[func->vregs[instr->def].reg_class] |= UINT64_C(1) << func->assignments[instr->def].phys_reg;
        if (!mir_bundle_continues(func, index))
            break;
    }
    anvil_mir_mark_aliases(func, scratch);
}

/* Called for a bundle (instructions start..end) and class whose reloads
 * lack `missing` scratch registers, `narrow_missing` of them narrow. */
typedef void (*scratch_shortage_fn)(void *ctx, size_t start, size_t end, anvil_mir_reg_class_t reg_class, size_t missing,
                                    size_t narrow_missing);

static int mir_result_reload_register(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr);

/* Every bundle's reloads and spill stores must fit in the scratch registers
 * free at it; checked up front so materialization cannot fail halfway.
 * Wide values take narrow registers last (next_scratch_phys), so the counts
 * suffice in any order.  Reports each shortage to `short_of` when given
 * (else stops at the first); true when there is none. */
static bool scratch_configs_cover_spills(
    const anvil_mir_func_t *func,
    const anvil_regalloc_class_config_t *scratch_configs,
    size_t num_scratch_configs,
    const scratch_occupancy_t *occupancy,
    scratch_shortage_fn short_of,
    void *ctx)
{
    size_t needs[ANVIL_MIR_REG_CLASS_COUNT] = { 0 };
    size_t narrow_needs[ANVIL_MIR_REG_CLASS_COUNT] = { 0 };
    uint64_t excluded[ANVIL_MIR_REG_CLASS_COUNT] = { 0 };
    size_t start = 0;
    bool fits = true;
    for (size_t i = 0; i < func->num_instrs; i++) {
        size_t own[ANVIL_MIR_REG_CLASS_COUNT], own_narrow[ANVIL_MIR_REG_CLASS_COUNT];
        if (!instruction_scratch_needs(func, scratch_configs, num_scratch_configs, &func->instrs[i], own, own_narrow)) {
            return false;
        }
        if (i == start)
            bundle_scratch(func, start, excluded);
        /* An instruction alone whose spilled first operand reloads into its
         * result's register (anvil_mir_materialize_spills) needs no
         * scratch register for it. */
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (i == start && !mir_bundle_continues(func, i) && instr->num_uses && assignment_is_spilled(func, instr->uses[0]) &&
            mir_result_reload_register(func, instr) >= 0) {
            const anvil_mir_vreg_info_t *first = &func->vregs[instr->uses[0]];
            own[first->reg_class]--;
            if (own_narrow[first->reg_class] && scratch_value_narrow(spill_config_for_class(scratch_configs, num_scratch_configs, first->reg_class), first))
                own_narrow[first->reg_class]--;
        }
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
            needs[c] += own[c];
            narrow_needs[c] += own_narrow[c];
        }
        if (mir_bundle_continues(func, i))
            continue;

        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
            if (needs[c] == 0) continue;

            const anvil_regalloc_class_config_t *config =
                spill_config_for_class(scratch_configs, num_scratch_configs,
                                       (anvil_mir_reg_class_t)c);
            if (!config || config->num_phys_regs <= 0)
                return false;

            size_t available = 0, narrow_available = 0;
            for (size_t r = 0; r < (size_t)config->num_phys_regs; r++) {
                int candidate = anvil_regalloc_config_register(config, (int)r);
                if (candidate >= 0 && candidate < 64 && !(excluded[c] >> candidate & 1) &&
                    !scratch_phys_live_in(occupancy, (anvil_mir_reg_class_t)c, candidate, start, i)) {
                    available++;
                    narrow_available += scratch_phys_narrow(config, candidate);
                }
            }
            if (needs[c] > available || narrow_needs[c] > narrow_available) {
                fits = false;
                if (!short_of)
                    return false;
                short_of(ctx, start, i, (anvil_mir_reg_class_t)c, needs[c] > available ? needs[c] - available : 0,
                         narrow_needs[c] > narrow_available ? narrow_needs[c] - narrow_available : 0);
            }
        }
        memset(needs, 0, sizeof(needs));
        memset(narrow_needs, 0, sizeof(narrow_needs));
        start = i + 1;
    }

    return fits;
}

/* A new value already allocated to `phys_reg`, fixed there or not (the
 * function's allocation stays valid). */
static anvil_mir_vreg_t add_assigned_vreg(anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class, uint16_t size_bits, bool is_signed, int phys_reg,
                                          bool fixed)
{
    if (!func || !func->assignments || func->num_vregs >= UINT32_MAX) {
        return ANVIL_MIR_NO_VREG;
    }
    if (!valid_reg_class(reg_class) || size_bits == 0 || phys_reg < 0) {
        return ANVIL_MIR_NO_VREG;
    }
    if (!reserve_vregs(func, func->num_vregs + 1)) return ANVIL_MIR_NO_VREG;

    anvil_regalloc_assignment_t *assignments =
        realloc(func->assignments, (func->num_vregs + 1) * sizeof(*assignments));
    if (!assignments) return ANVIL_MIR_NO_VREG;
    func->assignments = assignments;

    anvil_mir_vreg_t vreg = (anvil_mir_vreg_t)func->num_vregs++;
    func->vregs[vreg] = new_vreg_info(reg_class, size_bits, is_signed, fixed ? phys_reg : -1);

    func->assignments[vreg].reg_class = reg_class;
    func->assignments[vreg].spilled = false;
    func->assignments[vreg].phys_reg = phys_reg;
    func->assignments[vreg].spill_slot = -1;
    return vreg;
}

/* A register for a reload or a spilled result, shaped like `value`. */
static anvil_mir_vreg_t add_spill_temp_vreg(anvil_mir_func_t *func, anvil_mir_vreg_info_t value, int phys_reg)
{
    anvil_mir_vreg_t temp = add_assigned_vreg(func, value.reg_class, value.size_bits, value.is_signed, phys_reg, true);
    if (temp != ANVIL_MIR_NO_VREG)
        func->vregs[temp].narrow = value.narrow;
    return temp;
}

static bool reserve_materialized_instrs(anvil_mir_instr_t **instrs,
                                        size_t *cap_instrs,
                                        size_t needed)
{
    if (needed <= *cap_instrs) return true;

    size_t new_cap = *cap_instrs ? *cap_instrs * 2 : 32;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) return false;
        new_cap *= 2;
    }

    anvil_mir_instr_t *grown = realloc(*instrs, new_cap * sizeof(*grown));
    if (!grown) return false;

    *instrs = grown;
    *cap_instrs = new_cap;
    return true;
}

static bool append_owned_materialized_instr(anvil_mir_instr_t **instrs,
                                            size_t *num_instrs,
                                            size_t *cap_instrs,
                                            anvil_mir_instr_t *instr)
{
    if (!reserve_materialized_instrs(instrs, cap_instrs, *num_instrs + 1)) {
        return false;
    }

    (*instrs)[(*num_instrs)++] = *instr;
    memset(instr, 0, sizeof(*instr));
    instr->def = ANVIL_MIR_NO_VREG;
    instr->true_block = ANVIL_MIR_NO_BLOCK;
    instr->false_block = ANVIL_MIR_NO_BLOCK;
    instr->spill_slot = -1;
    instr->frame_slot = -1;
    return true;
}

static bool clone_instr_for_materialization(const anvil_mir_instr_t *src,
                                            anvil_mir_instr_t *dst)
{
    memset(dst, 0, sizeof(*dst));
    *dst = *src;
    dst->uses = NULL;
    dst->symbol = NULL;

    if (src->num_uses > 0) {
        dst->uses = malloc(src->num_uses * sizeof(*dst->uses));
        if (!dst->uses) return false;
        memcpy(dst->uses, src->uses, src->num_uses * sizeof(*dst->uses));
    }

    if (src->symbol) {
        dst->symbol = mir_strdup(src->symbol);
        if (!dst->symbol) {
            free(dst->uses);
            dst->uses = NULL;
            return false;
        }
    }

    return true;
}

static bool append_spill_load(anvil_mir_instr_t **instrs,
                              size_t *num_instrs,
                              size_t *cap_instrs,
                              anvil_mir_block_t block,
                              anvil_mir_vreg_t temp,
                              int spill_slot,
                              const anvil_mir_instr_t *rematerialize)
{
    anvil_mir_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.op = ANVIL_MIR_OP_SPILL_LOAD;
    instr.def = temp;
    instr.block = block;
    instr.true_block = ANVIL_MIR_NO_BLOCK;
    instr.false_block = ANVIL_MIR_NO_BLOCK;
    instr.spill_slot = spill_slot;
    instr.frame_slot = -1;
    if (rematerialize)
    {
        /* Recompute the value: its definition again, into the temp. */
        if (!clone_instr_for_materialization(rematerialize, &instr))
            return false;
        instr.def = temp;
        instr.block = block;
        /* Spill code has no line of its own (the definition's is elsewhere). */
        instr.loc = ANVIL_DEBUG_NO_LOC;
    }

    return append_owned_materialized_instr(instrs, num_instrs, cap_instrs,
                                           &instr);
}

static bool append_spill_store(anvil_mir_instr_t **instrs,
                               size_t *num_instrs,
                               size_t *cap_instrs,
                               anvil_mir_block_t block,
                               anvil_mir_vreg_t temp,
                               int spill_slot)
{
    anvil_mir_instr_t instr;
    memset(&instr, 0, sizeof(instr));
    instr.op = ANVIL_MIR_OP_SPILL_STORE;
    instr.def = ANVIL_MIR_NO_VREG;
    instr.uses = malloc(sizeof(*instr.uses));
    if (!instr.uses) return false;
    instr.uses[0] = temp;
    instr.num_uses = 1;
    instr.block = block;
    instr.true_block = ANVIL_MIR_NO_BLOCK;
    instr.false_block = ANVIL_MIR_NO_BLOCK;
    instr.spill_slot = spill_slot;
    instr.frame_slot = -1;

    if (!append_owned_materialized_instr(instrs, num_instrs, cap_instrs,
                                         &instr)) {
        free_instr_contents(&instr);
        return false;
    }
    return true;
}

/* A free scratch register for a value of `size_bits`: a narrow value
 * takes a narrow register, any other value a narrow register only when no
 * other is left. */
static bool next_scratch_phys(const anvil_regalloc_class_config_t *configs,
                              size_t num_configs,
                              anvil_mir_reg_class_t reg_class,
                              const anvil_mir_vreg_info_t *value,
                              uint64_t taken[ANVIL_MIR_REG_CLASS_COUNT],
                              const scratch_occupancy_t *occupancy,
                              const uint64_t excluded[ANVIL_MIR_REG_CLASS_COUNT],
                              size_t bundle_start,
                              size_t instr_index,
                              int *out_phys)
{
    const anvil_regalloc_class_config_t *config =
        spill_config_for_class(configs, num_configs, reg_class);
    if (!config || config->num_phys_regs <= 0) return false;

    bool narrow = scratch_value_narrow(config, value);
    for (int pass = narrow ? 1 : 0; pass < 2; pass++) {
        for (size_t index = 0; index < (size_t)config->num_phys_regs; index++) {
            int candidate = anvil_regalloc_config_register(config, (int)index);
            if (candidate < 0 || candidate >= 64 || ((taken[reg_class] | excluded[reg_class]) >> candidate & 1) ||
                (config->narrow_bits && scratch_phys_narrow(config, candidate) != (pass == 1)) ||
                scratch_phys_live_in(occupancy, reg_class, candidate, bundle_start, instr_index))
                continue;
            taken[reg_class] |= UINT64_C(1) << candidate;
            *out_phys = candidate;
            return true;
        }
        if (!config->narrow_bits)
            break;
    }
    return false;
}

static void recompute_block_instr_ranges(anvil_mir_func_t *func)
{
    for (size_t b = 0; b < func->num_blocks; b++) {
        func->blocks[b].first_instr = SIZE_MAX;
        func->blocks[b].num_instrs = 0;
    }

    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_block_t block = func->instrs[i].block;
        if (!mir_valid_block(func, block)) continue;

        if (func->blocks[block].num_instrs == 0) {
            func->blocks[block].first_instr = i;
        }
        func->blocks[block].num_instrs++;
    }
}

/* Frees the instructions `marked` names and closes the gaps they leave. */
static void mir_remove_marked(anvil_mir_func_t *func, const bool *marked)
{
    size_t kept = 0;
    for (size_t i = 0; i < func->num_instrs; i++) {
        if (marked[i]) {
            free_instr_contents(&func->instrs[i]);
            continue;
        }
        func->instrs[kept++] = func->instrs[i];
    }
    func->num_instrs = kept;
    recompute_block_instr_ranges(func);
}

/* A definition that reads nothing and changes nothing (a constant, a
 * symbol's or a frame slot's address) can be recomputed wherever the value
 * would be reloaded, unless its printer needs a temporary of its own (the
 * reload's register could be that temporary).  A scalar FP constant is
 * recomputed where the target builds it in one instruction (a literal-pool
 * load, or a register form: expensive_constant, NULL for every one), which
 * costs no more than the reload and spares the spill store. */
static bool rematerializable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    if (instr->def == ANVIL_MIR_NO_VREG || instr->num_uses || instr_has_clobbers(instr))
        return false;
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
        if (instr->scratch[reg_class])
            return false;
    const anvil_mir_vreg_info_t *def = &func->vregs[instr->def];
    switch (instr->op) {
    case ANVIL_MIR_OP_MOV:
        if (!instr->has_imm || instr->symbol)
            return false;
        if (def->reg_class == ANVIL_MIR_REG_GPR)
            return true;
        return def->reg_class == ANVIL_MIR_REG_FPR && def->size_bits <= 64 &&
               (!func->expensive_constant || !func->expensive_constant(func->expensive_user, def->reg_class, def->size_bits, instr->imm));
    case ANVIL_MIR_OP_SYMBOL_ADDR:
    case ANVIL_MIR_OP_FRAME_ADDR:
        return true;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        return func->incoming_args_reloadable && !func->writes_incoming_args;
    default:
        return false;
    }
}

bool anvil_mir_instr_recomputable(const anvil_mir_func_t *func, size_t index)
{
    return func && index < func->num_instrs && rematerializable(func, &func->instrs[index]);
}

bool anvil_mir_instr_cheaply_recomputable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    if (!rematerializable(func, instr))
        return false;
    if (instr->op == ANVIL_MIR_OP_SYMBOL_ADDR)
        return !func->symbol_addresses_expensive;
    /* An FP constant is mostly a literal-pool load, which costs what a
     * reload does: it keeps its register by its weight, and spilled it is
     * recomputed instead of reloaded. */
    if (instr->op == ANVIL_MIR_OP_MOV && func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR)
        return false;
    return instr->op != ANVIL_MIR_OP_MOV || !func->expensive_constant ||
           !func->expensive_constant(func->expensive_user, func->vregs[instr->def].reg_class, func->vregs[instr->def].size_bits, instr->imm);
}

const anvil_mir_instr_t **anvil_mir_recompute_definitions(const anvil_mir_func_t *func)
{
    const anvil_mir_instr_t **values = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*values));
    uint8_t *definitions = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*definitions));
    if (!values || !definitions) {
        free(values);
        free(definitions);
        return NULL;
    }
    for (size_t index = 0; index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->def == ANVIL_MIR_NO_VREG || instr->def >= func->num_vregs)
            continue;
        if (definitions[instr->def] < 2)
            definitions[instr->def]++;
        values[instr->def] = definitions[instr->def] == 1 && !func->vregs[instr->def].is_live_in && rematerializable(func, instr) ? instr : NULL;
    }
    free(definitions);
    return values;
}

typedef struct {
    anvil_mir_block_t block;
    size_t definitions;
    size_t definition;
    size_t first_use;
    size_t definition_epoch;
    size_t last_use_epoch;
    size_t current_epoch;
    anvil_mir_vreg_t current;
    int slot;
    bool crosses_blocks;
} split_value_t;

static void split_note_block(split_value_t *value, anvil_mir_block_t block)
{
    if (value->block == ANVIL_MIR_NO_BLOCK)
        value->block = block;
    else if (value->block != block)
        value->crosses_blocks = true;
}

/* Instructions that must stay adjacent: RET_VALUE_PART... RET,
 * CALL CALL_RESULT..., and a compare in a register with the SELECT reading
 * it right after (printers select on the compare's flags; a spilled result
 * is reloaded for the select, after the compare).  Spill code goes before
 * or after the whole bundle. */
/* Instruction `index` is a compare the SELECT right after it reads. */
static bool mir_compare_feeds_select(const anvil_mir_func_t *func, size_t index)
{
    const anvil_mir_instr_t *current = &func->instrs[index];
    const anvil_mir_instr_t *next = index + 1 < func->num_instrs ? &func->instrs[index + 1] : NULL;
    return next && next->block == current->block && anvil_mir_op_is_any_compare(current->op) && current->def < func->num_vregs &&
           next->op == ANVIL_MIR_OP_SELECT && next->num_uses && next->uses[0] == current->def;
}

static bool mir_bundle_continues(const anvil_mir_func_t *func, size_t index)
{
    const anvil_mir_instr_t *current = &func->instrs[index];
    const anvil_mir_instr_t *next = index + 1 < func->num_instrs ? &func->instrs[index + 1] : NULL;
    return next && next->block == current->block &&
           ((current->op == ANVIL_MIR_OP_RET_VALUE_PART &&
             (next->op == ANVIL_MIR_OP_RET_VALUE_PART || next->op == ANVIL_MIR_OP_RET)) ||
            ((current->op == ANVIL_MIR_OP_CALL || current->op == ANVIL_MIR_OP_CALL_RESULT) &&
             next->op == ANVIL_MIR_OP_CALL_RESULT) ||
            (!func->unbundled_selects && func->assignments && mir_compare_feeds_select(func, index) && !func->assignments[current->def].spilled));
}

void anvil_mir_unbundle_selects(anvil_mir_func_t *func)
{
    func->unbundled_selects = true;
    for (size_t index = 0; index + 1 < func->num_instrs; index++)
        if (mir_compare_feeds_select(func, index))
            func->vregs[func->instrs[index].def].registerless = false;
}

static void split_advance_epochs(const anvil_mir_instr_t *instruction, size_t *epochs)
{
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
    {
        if (instruction->clobbers[reg_class])
            epochs[(size_t)instruction->block * ANVIL_MIR_REG_CLASS_COUNT + reg_class]++;
    }
}

static bool mir_pure_opcode(anvil_mir_opcode_t op);
static bool mir_pure_operation(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr);

/* Whether a compare may move past `instr`: it neither redefines the
 * compare's operands or result nor is a call or an ABI bundle member. */
static bool compare_may_pass(const anvil_mir_instr_t *compare, const anvil_mir_instr_t *instr)
{
    if (instr->op == ANVIL_MIR_OP_CALL || instr->op == ANVIL_MIR_OP_CALL_RESULT || instr->op == ANVIL_MIR_OP_RET_VALUE_PART ||
        instr->op == ANVIL_MIR_OP_VA_START || instr->def == compare->def)
        return false;
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
        if (instr->clobbers[reg_class])
            return false;
    }
    for (size_t use = 0; use < compare->num_uses; use++) {
        if (instr->def == compare->uses[use])
            return false;
    }
    return true;
}

uint8_t *anvil_mir_use_counts(anvil_mir_func_t *func)
{
    uint8_t *uses = anvil_mir_calloc(func, func->num_vregs ? func->num_vregs : 1, 1);
    for (size_t index = 0; uses && index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        for (size_t use = 0; use < instr->num_uses; use++) {
            if (instr->uses[use] < func->num_vregs && uses[instr->uses[use]] < UINT8_MAX)
                uses[instr->uses[use]]++;
        }
    }
    return uses;
}

/* The definition of `value` that reaches instruction `index`: the nearest
 * before it in its block, else its one definition elsewhere (`single`:
 * each value's only definition, SIZE_MAX for none or several). */
static size_t mir_reaching_definition(const anvil_mir_func_t *func, size_t index, anvil_mir_vreg_t value, const size_t *single)
{
    for (size_t at = index; at-- > 0 && func->instrs[at].block == func->instrs[index].block;) {
        if (func->instrs[at].def == value)
            return at;
    }
    return single[value];
}

/* Whether instruction `at` is the subtract of a borrow compared right
 * before it (a u< b or b u> a over one of its operands): a carry chain's
 * (anvil_mir_isel_carry_chain), whose compare must stay right before it. */
static bool mir_follows_its_borrow(const anvil_mir_func_t *func, size_t at)
{
    const anvil_mir_instr_t *sub = &func->instrs[at], *before = at ? &func->instrs[at - 1] : NULL;
    if (sub->op != ANVIL_MIR_OP_SUB || !before || before->block != sub->block || (before->op != ANVIL_MIR_OP_CMP_ULT && before->op != ANVIL_MIR_OP_CMP_UGT))
        return false;
    for (size_t use = 0; use < before->num_uses; use++) {
        for (size_t operand = 0; operand < sub->num_uses; operand++) {
            if (before->uses[use] == sub->uses[operand])
                return true;
        }
    }
    return false;
}

/* The operation computing what compare `index` tests against zero (== or
 * !=): a pure integer operation earlier in its block that `tests_result`
 * says the target prints so that the compare reads its flags, the
 * definition reaching the compare, reading no fixed register and not a
 * carry chain's subtract, which no instruction between them reads and none
 * passes (writing its operands or result, calling, clobbering).  SIZE_MAX
 * when there is none. */
static size_t mir_zero_tested_definition(const anvil_mir_func_t *func, size_t index, const size_t *single, anvil_mir_tests_result_fn tests_result,
                                         const void *user)
{
    const anvil_mir_instr_t *compare = &func->instrs[index];
    if ((compare->op != ANVIL_MIR_OP_CMP_EQ && compare->op != ANVIL_MIR_OP_CMP_NE) || compare->num_uses != 2 || compare->uses[0] >= func->num_vregs ||
        compare->uses[1] >= func->num_vregs)
        return SIZE_MAX;
    anvil_mir_vreg_t tested = compare->uses[0];
    size_t zero = mir_reaching_definition(func, index, compare->uses[1], single);
    const anvil_mir_instr_t *constant = zero != SIZE_MAX ? &func->instrs[zero] : NULL;
    if (!constant || constant->op != ANVIL_MIR_OP_MOV || !constant->has_imm || constant->num_uses || constant->symbol || constant->imm != 0 ||
        func->vregs[tested].reg_class != ANVIL_MIR_REG_GPR || func->vregs[tested].has_fixed_reg)
        return SIZE_MAX;
    for (size_t at = index; at-- > 0 && func->instrs[at].block == compare->block;) {
        const anvil_mir_instr_t *definition = &func->instrs[at];
        if (definition->def != tested)
            continue;
        anvil_mir_instr_info_t info;
        if (definition->op == ANVIL_MIR_OP_MOV || definition->op == ANVIL_MIR_OP_COPY || definition->op == ANVIL_MIR_OP_SELECT ||
            !mir_pure_opcode(definition->op) || !mir_pure_operation(func, definition) || definition->has_result_reg || definition->has_operand_reg ||
            mir_follows_its_borrow(func, at) || !anvil_mir_get_instr_info(func, at, &info) || !tests_result(user, func, at, &info))
            return SIZE_MAX;
        for (size_t use = 0; use < definition->num_uses; use++) {
            if (definition->uses[use] >= func->num_vregs || func->vregs[definition->uses[use]].has_fixed_reg)
                return SIZE_MAX;
        }
        for (size_t between = at + 1; between < index; between++) {
            const anvil_mir_instr_t *passed = &func->instrs[between];
            if (!compare_may_pass(definition, passed))
                return SIZE_MAX;
            for (size_t use = 0; use < passed->num_uses; use++) {
                if (passed->uses[use] == tested)
                    return SIZE_MAX;
            }
        }
        return at;
    }
    return SIZE_MAX;
}

/* A compare whose only use is the condition of a later BR_COND or SELECT in
 * its block moves down to just before it (past what it may pass), so the
 * printer can branch or select on the flags instead of materializing the
 * condition. */
bool anvil_mir_sink_compares(anvil_mir_func_t *func)
{
    if (!func || !func->num_vregs || func->num_instrs < 2)
        return func != NULL;
    uint8_t *uses = anvil_mir_use_counts(func), *defs = anvil_mir_calloc(func, func->num_vregs ? func->num_vregs : 1, 1);
    if (!uses || !defs) {
        free(uses);
        free(defs);
        return false;
    }
    for (size_t index = 0; index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs && defs[instr->def] < UINT8_MAX)
            defs[instr->def]++;
    }
    for (size_t index = 0; index + 1 < func->num_instrs; index++) {
        anvil_mir_instr_t compare = func->instrs[index];
        if (!anvil_mir_op_is_any_compare(compare.op) || compare.def == ANVIL_MIR_NO_VREG || compare.def >= func->num_vregs || defs[compare.def] != 1 ||
            uses[compare.def] != 1)
            continue;
        size_t consumer = index + 1;
        while (consumer < func->num_instrs && func->instrs[consumer].block == compare.block &&
               !(func->instrs[consumer].num_uses && func->instrs[consumer].uses[0] == compare.def &&
                 (func->instrs[consumer].op == ANVIL_MIR_OP_BR_COND || func->instrs[consumer].op == ANVIL_MIR_OP_SELECT)) &&
               compare_may_pass(&compare, &func->instrs[consumer]))
            consumer++;
        if (consumer == index + 1 || consumer >= func->num_instrs || func->instrs[consumer].block != compare.block ||
            !func->instrs[consumer].num_uses || func->instrs[consumer].uses[0] != compare.def ||
            (func->instrs[consumer].op != ANVIL_MIR_OP_BR_COND && func->instrs[consumer].op != ANVIL_MIR_OP_SELECT))
            continue;
        memmove(&func->instrs[index], &func->instrs[index + 1], (consumer - index - 1) * sizeof(*func->instrs));
        func->instrs[consumer - 1] = compare;
        index--;  /* the instruction now at `index` is unexamined */
    }
    free(uses);
    free(defs);
    return true;
}

bool anvil_mir_sink_tested_operations(anvil_mir_func_t *func, anvil_mir_tests_result_fn tests_result, const void *user)
{
    if (!func || !tests_result || func->assignments || !func->num_vregs || func->num_instrs < 2)
        return func != NULL;
    size_t *single = anvil_mir_calloc(func, func->num_vregs, sizeof(*single));
    if (!single)
        return false;
    for (size_t value = 0; value < func->num_vregs; value++)
        single[value] = SIZE_MAX;
    /* SIZE_MAX - 1: defined more than once. */
    for (size_t index = 0; index < func->num_instrs; index++) {
        anvil_mir_vreg_t def = func->instrs[index].def;
        if (def != ANVIL_MIR_NO_VREG && def < func->num_vregs)
            single[def] = single[def] == SIZE_MAX ? index : SIZE_MAX - 1;
    }
    for (size_t value = 0; value < func->num_vregs; value++)
        single[value] = single[value] == SIZE_MAX - 1 ? SIZE_MAX : single[value];
    for (size_t index = 0; index < func->num_instrs; index++) {
        size_t at = mir_zero_tested_definition(func, index, single, tests_result, user);
        if (at == SIZE_MAX || at + 1 == index)
            continue;
        anvil_mir_instr_t definition = func->instrs[at];
        memmove(&func->instrs[at], &func->instrs[at + 1], (index - at - 1) * sizeof(*func->instrs));
        func->instrs[index - 1] = definition;
        /* The instructions between moved up one: their single indexes too. */
        for (size_t moved = at; moved + 1 < index; moved++) {
            anvil_mir_vreg_t def = func->instrs[moved].def;
            if (def != ANVIL_MIR_NO_VREG && def < func->num_vregs && single[def] == moved + 1)
                single[def] = moved;
        }
        if (single[definition.def] == at)
            single[definition.def] = index - 1;
    }
    free(single);
    return true;
}

/* Whether instruction `at` may move past the instructions in [first, end)
 * (all before it or all after it) whose `moving[i - base]` is false: none
 * of them writes what it reads, or reads or writes what it writes. */
static bool mir_may_cross(const anvil_mir_func_t *func, size_t base, size_t first, size_t end, size_t at, const bool *moving)
{
    const anvil_mir_instr_t *moved = &func->instrs[at];
    for (size_t i = first; i < end; i++) {
        const anvil_mir_instr_t *between = &func->instrs[i];
        if (moving[i - base])
            continue;
        if (between->def == moved->def)
            return false;
        for (size_t u = 0; u < moved->num_uses; u++) {
            if (moved->uses[u] == between->def)
                return false;
        }
        for (size_t u = 0; u < between->num_uses; u++) {
            if (between->uses[u] == moved->def)
                return false;
        }
    }
    return true;
}

/* An instruction computing its result from its operands alone, which the
 * gathering may move before allocation (`up`: to before the compare): a
 * pure operation, selects included (its scratch registers move with it),
 * or a compare, clobbering nothing and defining no fixed register; one
 * reading a fixed register rises only (sinking it would stretch that
 * register's live range). */
static bool mir_gather_movable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, bool up)
{
    if (instr->def == ANVIL_MIR_NO_VREG || instr->def >= func->num_vregs || func->vregs[instr->def].has_fixed_reg)
        return false;
    for (size_t u = 0; u < instr->num_uses; u++) {
        if (instr->uses[u] >= func->num_vregs || (!up && func->vregs[instr->uses[u]].has_fixed_reg))
            return false;
    }
    if (!mir_pure_opcode(instr->op) && !anvil_mir_op_is_any_compare(instr->op))
        return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
        if (instr->clobbers[c])
            return false;
    }
    return true;
}

/* The instructions moving with instruction `at` of the window (index,
 * last) of the compare at `index` (`group`, by offset from `index`): up,
 * the values in the window it reads and, for a compare, the readers of its
 * result there; down, the instructions in the window reading its result.
 * False when one of them is a reader of the compare's flags or cannot
 * move. */
static bool mir_gather_group(const anvil_mir_func_t *func, size_t index, size_t last, size_t at, bool up, bool *group)
{
    anvil_mir_vreg_t result = func->instrs[index].def;
    memset(group, 0, (last - index + 1) * sizeof(*group));
    group[at - index] = true;
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t t = index + 1; t < last; t++) {
            const anvil_mir_instr_t *member = &func->instrs[t];
            if (!group[t - index])
                continue;
            if ((member->num_uses && member->uses[0] == result) || !mir_gather_movable(func, member, up))
                return false;
            for (size_t other = index + 1; other <= last; other++) {
                const anvil_mir_instr_t *peer = &func->instrs[other];
                bool joins = false;
                if (up && other < t) {
                    for (size_t u = 0; u < member->num_uses; u++)
                        joins |= peer->def == member->uses[u];
                } else if (other > t && (!up || anvil_mir_op_is_any_compare(member->op))) {
                    for (size_t u = 0; u < peer->num_uses; u++)
                        joins |= peer->uses[u] == member->def;
                }
                if (joins && !group[other - index]) {
                    if (other == last)
                        return false;
                    group[other - index] = true;
                    changed = true;
                }
            }
        }
    }
    return true;
}

/* Windows longer than this are not gathered. */
enum { MIR_GATHER_WINDOW = 64 };

/* The instructions between the compare at `index` and its last flag
 * reader `last` that the target's flags do not survive (`keeps` false):
 * each moves before the compare with the values it reads there (`up`),
 * else after `last` with the instructions there reading it (`down`).
 * False when one of them can do neither. */
static bool mir_plan_flag_gather(const anvil_mir_func_t *func, size_t index, size_t last, anvil_mir_keeps_flags_fn keeps, void *user, bool *up,
                                 bool *down, bool *group)
{
    anvil_mir_vreg_t result = func->instrs[index].def;
    size_t span = last - index + 1;
    if (last - index > MIR_GATHER_WINDOW)
        return false;
    memset(up, 0, span * sizeof(*up));
    memset(down, 0, span * sizeof(*down));
    bool sinks = func->instrs[last].op != ANVIL_MIR_OP_BR_COND;
    for (size_t at = index + 1; at < last; at++) {
        const anvil_mir_instr_t *instr = &func->instrs[at];
        anvil_mir_instr_info_t info;
        if (up[at - index] || down[at - index] || (instr->num_uses && instr->uses[0] == result) ||
            (anvil_mir_get_instr_info(func, at, &info) && keeps(user, func, at, &info)))
            continue;
        bool placed = false;
        for (int direction = 0; direction < 2 && !placed; direction++) {
            bool upward = direction == 0;
            bool *into = upward ? up : down, *against = upward ? down : up;
            if (!upward && !sinks)
                break;
            if (!mir_gather_group(func, index, last, at, upward, group))
                continue;
            placed = true;
            for (size_t i = 0; i < span && placed; i++)
                placed = !(group[i] && against[i]);
            for (size_t i = 0; i < span && placed; i++)
                into[i] |= group[i];
        }
        if (!placed)
            return false;
    }
    for (size_t at = index + 1; at < last; at++) {
        if ((up[at - index] && !mir_may_cross(func, index, index, at, at, up)) || (down[at - index] && !mir_may_cross(func, index, at + 1, last + 1, at, down)))
            return false;
    }
    return true;
}

size_t anvil_mir_flag_readers_last(const anvil_mir_func_t *func, size_t index, size_t uses)
{
    if (!func || index >= func->num_instrs || !uses || func->instrs[index].def == ANVIL_MIR_NO_VREG)
        return SIZE_MAX;
    const anvil_mir_instr_t *compare = &func->instrs[index];
    size_t found = 0, last = SIZE_MAX;
    for (size_t at = index + 1; at < func->num_instrs && found < uses; at++) {
        const anvil_mir_instr_t *reader = &func->instrs[at];
        if (reader->block != compare->block)
            return SIZE_MAX;
        for (size_t u = 0; u < reader->num_uses; u++) {
            if (reader->uses[u] != compare->def)
                continue;
            bool condition = reader->op == ANVIL_MIR_OP_SELECT || reader->op == ANVIL_MIR_OP_BR_COND;
            if (u != 0 || !(condition || (uses > 1 && reader->op == ANVIL_MIR_OP_ZEXT && reader->num_uses == 1)))
                return SIZE_MAX;
            found++;
            last = at;
        }
        if (reader->def == compare->def)
            return SIZE_MAX;
    }
    /* The last reads the flags last: a select or a branch. */
    return found == uses && func->instrs[last].op != ANVIL_MIR_OP_ZEXT ? last : SIZE_MAX;
}

bool anvil_mir_gather_flag_readers(anvil_mir_func_t *func, anvil_mir_keeps_flags_fn keeps, void *user)
{
    if (!func || !keeps || !func->num_vregs)
        return func != NULL;
    uint8_t *uses = anvil_mir_use_counts(func);
    bool *up = anvil_mir_calloc(func, func->num_instrs + 1, sizeof(*up));
    bool *down = anvil_mir_calloc(func, func->num_instrs + 1, sizeof(*down));
    bool *group = anvil_mir_calloc(func, func->num_instrs + 1, sizeof(*group));
    anvil_mir_instr_t *moved = anvil_mir_calloc(func, func->num_instrs + 1, sizeof(*moved));
    if (!uses || !up || !down || !group || !moved) {
        free(uses);
        free(up);
        free(down);
        free(group);
        free(moved);
        return false;
    }
    for (size_t index = 0; index < func->num_instrs; index++) {
        const anvil_mir_instr_t *compare = &func->instrs[index];
        anvil_mir_vreg_t result = compare->def;
        if (!anvil_mir_op_is_any_compare(compare->op) || result == ANVIL_MIR_NO_VREG || result >= func->num_vregs || uses[result] < 2 || uses[result] == UINT8_MAX)
            continue;
        size_t last = anvil_mir_flag_readers_last(func, index, uses[result]);
        if (last == SIZE_MAX || !mir_plan_flag_gather(func, index, last, keeps, user, up, down, group))
            continue;
        /* The instructions moving up, in order, then the compare and those
         * staying, then those moving down. */
        size_t count = 0, raised = 0;
        for (size_t at = index + 1; at < last; at++) {
            if (up[at - index])
                moved[count++] = func->instrs[at];
        }
        raised = count;
        for (size_t at = index; at <= last; at++) {
            if (at == index || (!up[at - index] && !down[at - index]))
                moved[count++] = func->instrs[at];
        }
        for (size_t at = index + 1; at < last; at++) {
            if (down[at - index])
                moved[count++] = func->instrs[at];
        }
        memcpy(&func->instrs[index], moved, count * sizeof(*moved));
        index += raised;
    }
    free(uses);
    free(up);
    free(down);
    free(group);
    free(moved);
    return true;
}

/* `def = use` in `block`, for an instruction stream being rebuilt. */
static bool make_block_copy(anvil_mir_instr_t *instr, anvil_mir_block_t block, anvil_mir_vreg_t def, anvil_mir_vreg_t use)
{
    memset(instr, 0, sizeof(*instr));
    instr->uses = malloc(sizeof(*instr->uses));
    if (!instr->uses)
        return false;
    instr->op = ANVIL_MIR_OP_COPY;
    instr->def = def;
    instr->uses[0] = use;
    instr->num_uses = 1;
    instr->block = block;
    instr->true_block = ANVIL_MIR_NO_BLOCK;
    instr->false_block = ANVIL_MIR_NO_BLOCK;
    instr->spill_slot = -1;
    instr->frame_slot = -1;
    return true;
}

typedef struct {
    anvil_mir_block_t block;
    anvil_mir_vreg_t value;
    anvil_mir_vreg_t copy;
} cold_move_t;

static bool mir_reorder_blocks(anvil_mir_func_t *func);

/* A hot natural loop: its index in the analysis, its depth and header. */
typedef struct {
    size_t index;
    size_t depth;
    anvil_mir_block_t header;
} mir_loop_t;

/* A spilled value held in `copy` (register `phys_reg`) inside `loop`.
 * `dirty`: the copy may hold a newer value than the slot (the loop writes
 * it, or an edge copies into it from a dirty copy). */
typedef struct {
    size_t loop;
    anvil_mir_vreg_t value, copy;
    int phys_reg;
    bool dirty;
} mir_loop_split_t;

/* A branch edge that copies: before an unconditional branch, or in a block
 * of its own (`landing`) on a conditional one, so a path that does not take
 * the edge runs none.  `next_landing` chains the landing edges of a
 * target, in edge order. */
typedef struct {
    size_t branch, next_landing;
    anvil_mir_block_t from, target, landing;
} mir_split_edge_t;

/* The pass's indexes: each block's instructions (CSR, in instruction
 * order) and predecessors, each loop's blocks (CSR, in block order), the
 * loops containing each block (innermost first) and each loop's splits
 * (contiguous). */
typedef struct {
    anvil_mir_func_t *func;
    const anvil_mir_liveness_t *liveness;
    const anvil_mir_cfg_t *cfg;
    const anvil_mir_natural_loops_t *natural;
    size_t *member_start, *members;
    const mir_loop_t *loops;
    size_t *block_start, *block_instrs;
    size_t *loop_of_start, *loops_of;
    size_t *split_begin, *split_end;
    mir_loop_split_t *splits;
    size_t num_splits;
    /* Per value: the edge being examined when last listed (edge values). */
    size_t *listed;
    anvil_mir_vreg_t *edge_values;
} mir_split_ctx_t;

/* Landing block names: the target's name (cut) and the block's number. */
enum { MIR_SPLIT_NAME_BYTES = 96, MIR_SPLIT_NAME_BASE = 60 };

/* Innermost first (deepest), then by header. */
static int compare_loops(const void *left, const void *right)
{
    const mir_loop_t *a = left, *b = right;
    if (a->depth != b->depth)
        return a->depth > b->depth ? -1 : 1;
    return a->header < b->header ? -1 : a->header > b->header;
}

/* A loop's candidate value and how often the loop refers to it. */
typedef struct {
    uint32_t refs;
    anvil_mir_vreg_t value;
} mir_split_candidate_t;

/* Most referred first, then by value number. */
static int compare_split_candidates(const void *left, const void *right)
{
    const mir_split_candidate_t *a = left, *b = right;
    if (a->refs != b->refs)
        return a->refs > b->refs ? -1 : 1;
    return a->value < b->value ? -1 : a->value > b->value;
}

static bool mir_in_loop(const mir_split_ctx_t *ctx, size_t l, anvil_mir_block_t block)
{
    return anvil_loop_contains(&ctx->natural->loops, ctx->loops[l].index, block);
}

static void mir_mark_register(const anvil_mir_func_t *func, anvil_mir_vreg_t value, uint64_t *used)
{
    size_t key = anvil_mir_assigned_register(func, value);
    if (key != SIZE_MAX)
        anvil_mir_mark_storage(func, key, used);
}

static void mir_mark_instr(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, uint64_t *used)
{
    if (instr->def != ANVIL_MIR_NO_VREG)
        mir_mark_register(func, instr->def, used);
    for (size_t use = 0; use < instr->num_uses; use++)
        mir_mark_register(func, instr->uses[use], used);
    uint64_t written[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_instr_destroys(func, instr, written);
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
        used[reg_class] |= written[reg_class];
}

static void mir_mark_live(const anvil_mir_func_t *func, const uint64_t *live, size_t words, uint64_t *used)
{
    for (size_t word = 0; word < words; word++)
        for (size_t bit = 0; bit < 64 && live[word] >> bit; bit++)
            if (live[word] >> bit & 1)
                mir_mark_register(func, (anvil_mir_vreg_t)(word * 64 + bit), used);
}

/* Counts a reference of a loop to `value`, listing it the first time when
 * it may split (spilled, not fixed, not an incoming value). */
static void mir_count_reference(const anvil_mir_func_t *func, anvil_mir_vreg_t value, size_t original_vregs, uint32_t *refs, anvil_mir_vreg_t *candidates,
                                size_t *num_candidates)
{
    if (value >= original_vregs || !func->assignments[value].spilled || func->vregs[value].has_fixed_reg || func->vregs[value].is_live_in)
        return;
    if (!refs[value])
        candidates[(*num_candidates)++] = value;
    if (refs[value] < UINT32_MAX)
        refs[value]++;
}

/* The split holding `value` in `block`: its split in the innermost loop
 * containing the block that has one; SIZE_MAX where the value itself (its
 * slot) is.  A loop has a split per register at most. */
static size_t mir_split_at(const mir_split_ctx_t *ctx, anvil_mir_vreg_t value, anvil_mir_block_t block)
{
    for (size_t at = ctx->loop_of_start[block]; at < ctx->loop_of_start[block + 1]; at++) {
        size_t loop = ctx->loops_of[at];
        for (size_t k = ctx->split_begin[loop]; k < ctx->split_end[loop]; k++)
            if (ctx->splits[k].value == value)
                return k;
    }
    return SIZE_MAX;
}

static anvil_mir_vreg_t mir_split_name(const mir_split_ctx_t *ctx, anvil_mir_vreg_t value, anvil_mir_block_t block)
{
    size_t k = mir_split_at(ctx, value, block);
    return k == SIZE_MAX ? value : ctx->splits[k].copy;
}

/* Whether the edge from `from` to `to` copies `value`: its names differ
 * there and it is live into `to`; into the value itself (a store) only
 * from a dirty copy, the slot holding the value otherwise. */
static bool mir_split_edge_copies(const mir_split_ctx_t *ctx, anvil_mir_vreg_t value, anvil_mir_block_t from, anvil_mir_block_t to)
{
    size_t source = mir_split_at(ctx, value, from), target = mir_split_at(ctx, value, to);
    const anvil_mir_liveness_t *liveness = ctx->liveness;
    if (source == target || !(liveness->live_in[(size_t)to * liveness->words_per_block + value / 64] >> (value % 64) & 1))
        return false;
    return target != SIZE_MAX || ctx->splits[source].dirty;
}

/* The split values an edge may copy (those split in a loop containing
 * either end), each once, in a fixed order; `edge` tells the lists apart. */
static size_t mir_edge_values(mir_split_ctx_t *ctx, size_t edge, anvil_mir_block_t from, anvil_mir_block_t to)
{
    size_t count = 0;
    anvil_mir_block_t ends[2] = {from, to};
    for (size_t end = 0; end < 2; end++) {
        for (size_t at = ctx->loop_of_start[ends[end]]; at < ctx->loop_of_start[ends[end] + 1]; at++) {
            size_t loop = ctx->loops_of[at];
            for (size_t k = ctx->split_begin[loop]; k < ctx->split_end[loop]; k++) {
                anvil_mir_vreg_t value = ctx->splits[k].value;
                if (ctx->listed[value] == edge)
                    continue;
                ctx->listed[value] = edge;
                ctx->edge_values[count++] = value;
            }
        }
    }
    return count;
}

/* Stamps the loops containing `block` as meeting loop `l`, listing each
 * once. */
static void mir_note_meeting(const mir_split_ctx_t *ctx, anvil_mir_block_t block, size_t l, size_t *meet_stamp, size_t *meeting, size_t *num_meeting)
{
    for (size_t at = ctx->loop_of_start[block]; at < ctx->loop_of_start[block + 1]; at++) {
        size_t other = ctx->loops_of[at];
        if (meet_stamp[other] == l)
            continue;
        meet_stamp[other] = l;
        meeting[(*num_meeting)++] = other;
    }
}

/* Registers anything occupies in loop `l` (its blocks' live-in values,
 * instructions, clobbers and scratch registers), where its copies go
 * (before an unconditional branch into it: what lives out of the branching
 * block; a landing block: what lives into its target), and lists the
 * loops that meet it (overlapping it or joined to it by a branch: their
 * splits' copies may share an edge with its own) by stamping them. */
static void mir_split_loop_occupancy(const mir_split_ctx_t *ctx, size_t l, uint64_t *used, unsigned *call_classes, size_t *meet_stamp, size_t *meeting,
                                     size_t *num_meeting)
{
    const anvil_mir_func_t *func = ctx->func;
    size_t words = ctx->liveness->words_per_block;
    *num_meeting = 0;
    for (size_t member = ctx->member_start[l]; member < ctx->member_start[l + 1]; member++) {
        anvil_mir_block_t block = (anvil_mir_block_t)ctx->members[member];
        mir_mark_live(func, &ctx->liveness->live_in[(size_t)block * words], words, used);
        mir_note_meeting(ctx, block, l, meet_stamp, meeting, num_meeting);
        for (size_t at = ctx->block_start[block]; at < ctx->block_start[block + 1]; at++) {
            const anvil_mir_instr_t *instr = &func->instrs[ctx->block_instrs[at]];
            mir_mark_instr(func, instr, used);
            *call_classes |= anvil_mir_clobbered_classes(instr);
            anvil_mir_block_t targets[2];
            size_t count = mir_branch_targets(instr, targets);
            for (size_t t = 0; t < count; t++) {
                if (mir_in_loop(ctx, l, targets[t]))
                    continue;
                mir_mark_live(func, &ctx->liveness->live_in[(size_t)targets[t] * words], words, used);
                mir_note_meeting(ctx, targets[t], l, meet_stamp, meeting, num_meeting);
            }
        }
        for (size_t at = ctx->cfg->predecessor_offsets[block]; at < ctx->cfg->predecessor_offsets[block + 1]; at++) {
            anvil_mir_block_t from = (anvil_mir_block_t)ctx->cfg->predecessors[at];
            if (mir_in_loop(ctx, l, from))
                continue;
            if (func->instrs[ctx->liveness->last_instr[from]].op == ANVIL_MIR_OP_BR)
                mir_mark_live(func, &ctx->liveness->live_out[(size_t)from * words], words, used);
            mir_note_meeting(ctx, from, l, meet_stamp, meeting, num_meeting);
        }
    }
}

/* An edge's copies into `block`, one per value from its name at the branch
 * to its name at the target, those leaving a split loop first (they read
 * registers copies into other loops may then take). */
static bool mir_emit_edge_copies(mir_split_ctx_t *ctx, const mir_split_edge_t *edge, anvil_mir_block_t block, size_t stamp, anvil_mir_instr_t *out,
                                 bool *inserted, size_t *count)
{
    size_t num_values = mir_edge_values(ctx, stamp, edge->from, edge->target);
    for (int pass = 0; pass < 2; pass++) {
        for (size_t v = 0; v < num_values; v++) {
            anvil_mir_vreg_t value = ctx->edge_values[v];
            if (!mir_split_edge_copies(ctx, value, edge->from, edge->target))
                continue;
            size_t source = mir_split_at(ctx, value, edge->from);
            bool leaving = source != SIZE_MAX && !mir_in_loop(ctx, ctx->splits[source].loop, edge->target);
            if (leaving != (pass == 0))
                continue;
            inserted[*count] = true;
            if (!make_block_copy(&out[(*count)++], block, mir_split_name(ctx, value, edge->target), mir_split_name(ctx, value, edge->from)))
                return false;
        }
    }
    return true;
}

bool anvil_mir_split_around_loops(anvil_mir_func_t *func, const anvil_regalloc_class_config_t *configs, size_t num_configs,
                                  const anvil_regalloc_class_config_t *scratch_configs, size_t num_scratch_configs)
{
    if (!func->assignments || !func->num_spills || !func->num_vregs || func->num_blocks < 2 || !func->num_instrs)
        return true;
    bool any_spilled = false;
    for (size_t value = 0; value < func->num_vregs && !any_spilled; value++)
        any_spilled = func->assignments[value].spilled;
    if (!any_spilled)
        return true;

    size_t original_vregs = func->num_vregs, original_blocks = func->num_blocks, num_loops = 0;
    anvil_mir_natural_loops_t analysis;
    if (!anvil_mir_loops_build(func, &analysis))
        return false;
    mir_loop_t *loops = malloc((analysis.loops.count ? analysis.loops.count : 1) * sizeof(*loops));
    if (!loops) {
        anvil_mir_loops_destroy(&analysis);
        return false;
    }
    /* Hot loops; none the function's entry opens (no edge to copy on) nor
     * the frame block (copies there would run before the frame is set
     * up). */
    for (size_t loop = 0; loop < analysis.loops.count; loop++) {
        const anvil_loop_info_t *info = &analysis.loops.loops[loop];
        if (analysis.hot[loop] && info->header != 0 && info->header != func->frame_block)
            loops[num_loops++] = (mir_loop_t){.index = loop, .depth = info->depth, .header = (anvil_mir_block_t)info->header};
    }
    if (!num_loops) {
        anvil_mir_loops_destroy(&analysis);
        free(loops);
        return true;
    }
    qsort(loops, num_loops, sizeof(*loops), compare_loops);

    mir_split_ctx_t ctx = {.func = func, .loops = loops, .natural = &analysis};
    size_t loop_blocks = 0;
    for (size_t l = 0; l < num_loops; l++)
        loop_blocks += analysis.loops.loops[loops[l].index].member_count;
    ctx.block_start = calloc(original_blocks + 1, sizeof(size_t));
    ctx.block_instrs = malloc(func->num_instrs * sizeof(size_t));
    ctx.loop_of_start = calloc(original_blocks + 1, sizeof(size_t));
    ctx.loops_of = malloc(loop_blocks * sizeof(size_t));
    ctx.member_start = calloc(num_loops + 1, sizeof(size_t));
    ctx.members = malloc(loop_blocks * sizeof(size_t));
    ctx.split_begin = calloc(num_loops, sizeof(size_t));
    ctx.split_end = calloc(num_loops, sizeof(size_t));
    ctx.listed = malloc(original_vregs * sizeof(size_t));
    ctx.edge_values = malloc(original_vregs * sizeof(anvil_mir_vreg_t));
    size_t *fill = calloc(original_blocks, sizeof(size_t));
    size_t *meet_stamp = malloc(num_loops * sizeof(size_t)), *meeting = malloc(num_loops * sizeof(size_t));
    uint32_t *refs = calloc(original_vregs, sizeof(*refs));
    uint8_t *written = calloc(original_vregs, 1);
    anvil_mir_vreg_t *candidates = malloc(original_vregs * sizeof(*candidates));
    mir_split_candidate_t *ranked = malloc(original_vregs * sizeof(*ranked));
    int *lend_reg = malloc(original_vregs * sizeof(*lend_reg));
    size_t *lend_count = calloc(original_vregs, sizeof(*lend_count));
    const anvil_mir_instr_t **recompute = anvil_mir_recompute_definitions(func);
    anvil_mir_liveness_t liveness;
    bool live = anvil_mir_compute_liveness(func, &liveness);
    ctx.liveness = &liveness;
    ctx.cfg = &analysis.cfg;
    size_t cap_splits = 0;
    bool ok = live && ctx.block_start && ctx.block_instrs && ctx.loop_of_start && ctx.loops_of && ctx.member_start && ctx.members && ctx.split_begin &&
              ctx.split_end && ctx.listed && ctx.edge_values && fill && meet_stamp && meeting && refs && written && candidates && ranked && lend_reg &&
              lend_count && recompute;
    if (ok) {
        for (size_t value = 0; value < original_vregs; value++) {
            ctx.listed[value] = SIZE_MAX;
            lend_reg[value] = -1;
        }
        for (size_t l = 0; l < num_loops; l++)
            meet_stamp[l] = SIZE_MAX;
        for (size_t index = 0; index < func->num_instrs; index++)
            ctx.block_start[func->instrs[index].block + 1]++;
        for (size_t l = 0; l < num_loops; l++) {
            const uint64_t *bits = &analysis.loops.members[loops[l].index * analysis.loops.words];
            ctx.member_start[l + 1] = ctx.member_start[l];
            for (size_t word = 0; word < analysis.loops.words; word++) {
                for (size_t bit = 0; bit < 64 && bits[word] >> bit; bit++) {
                    if (!(bits[word] >> bit & 1))
                        continue;
                    ctx.members[ctx.member_start[l + 1]++] = word * 64 + bit;
                    ctx.loop_of_start[word * 64 + bit + 1]++;
                }
            }
        }
        for (size_t block = 0; block < original_blocks; block++) {
            ctx.block_start[block + 1] += ctx.block_start[block];
            ctx.loop_of_start[block + 1] += ctx.loop_of_start[block];
        }
        for (size_t index = 0; index < func->num_instrs; index++) {
            anvil_mir_block_t block = func->instrs[index].block;
            ctx.block_instrs[ctx.block_start[block] + fill[block]++] = index;
        }
        memset(fill, 0, original_blocks * sizeof(*fill));
        for (size_t l = 0; l < num_loops; l++)
            for (size_t member = ctx.member_start[l]; member < ctx.member_start[l + 1]; member++)
                ctx.loops_of[ctx.loop_of_start[ctx.members[member]] + fill[ctx.members[member]]++] = l;
    }

    for (size_t l = 0; ok && l < num_loops; l++) {
        uint64_t used[ANVIL_MIR_REG_CLASS_COUNT] = {0};
        unsigned call_classes = 0;
        size_t num_candidates = 0, num_meeting = 0;
        ctx.split_begin[l] = ctx.num_splits;
        mir_split_loop_occupancy(&ctx, l, used, &call_classes, meet_stamp, meeting, &num_meeting);
        for (size_t member = ctx.member_start[l]; member < ctx.member_start[l + 1]; member++) {
            size_t block = ctx.members[member];
            for (size_t at = ctx.block_start[block]; at < ctx.block_start[block + 1]; at++) {
                const anvil_mir_instr_t *instr = &func->instrs[ctx.block_instrs[at]];
                if (instr->def < original_vregs)
                    written[instr->def] = 1;
                mir_count_reference(func, instr->def, original_vregs, refs, candidates, &num_candidates);
                for (size_t use = 0; use < instr->num_uses; use++)
                    mir_count_reference(func, instr->uses[use], original_vregs, refs, candidates, &num_candidates);
            }
        }
        /* How many splits of the loops that meet this one hold each
         * register: those registers are blocked, but a candidate's own
         * splits in loops nested in this one lend theirs (the first such
         * register; the copy into them then moves nothing). */
        size_t holders[ANVIL_MIR_REG_CLASS_COUNT][ANVIL_MIR_CLASS_REGISTERS] = {{0}};
        for (size_t m = 0; m < num_meeting; m++) {
            bool nested = mir_in_loop(&ctx, l, loops[meeting[m]].header);
            for (size_t k = ctx.split_begin[meeting[m]]; k < ctx.split_end[meeting[m]]; k++) {
                const mir_loop_split_t *split = &ctx.splits[k];
                holders[func->vregs[split->value].reg_class][split->phys_reg]++;
                size_t alias = anvil_mir_register_alias(func, anvil_mir_register_key(func->vregs[split->value].reg_class, split->phys_reg));
                if (alias != SIZE_MAX)
                    holders[anvil_mir_register_key_class(alias)][anvil_mir_register_key_reg(alias)]++;
                if (!nested || !refs[split->value])
                    continue;
                if (lend_reg[split->value] < 0)
                    lend_reg[split->value] = split->phys_reg;
                lend_count[split->value] += split->phys_reg == lend_reg[split->value];
            }
        }

        /* Most referred first, each into a register nothing occupies there.
         * A value recomputed in one instruction costs that at most per read
         * (a target may fold it into the access): it stays as it is. */
        for (size_t c = 0; c < num_candidates; c++)
            ranked[c] = (mir_split_candidate_t){.refs = refs[candidates[c]], .value = candidates[c]};
        qsort(ranked, num_candidates, sizeof(*ranked), compare_split_candidates);
        for (size_t c = 0; ok && c < num_candidates; c++) {
            anvil_mir_vreg_t best = ranked[c].value;
            if (recompute[best] && anvil_mir_instr_cheaply_recomputable(func, recompute[best]))
                continue;
            const anvil_mir_vreg_info_t *info = &func->vregs[best];
            const anvil_regalloc_class_config_t *config = spill_config_for_class(configs, num_configs, info->reg_class);
            const anvil_regalloc_class_config_t *scratch = spill_config_for_class(scratch_configs, num_scratch_configs, info->reg_class);
            int preferred = lend_reg[best];
            /* That register first, then the pool, the scratch registers
             * (reloads take them first) last. */
            enum { PICK_LENT, PICK_POOL, PICK_SCRATCH, PICK_PASSES };
            int chosen = -1;
            for (int pass = PICK_LENT; config && chosen < 0 && pass < PICK_PASSES; pass++) {
                for (int r = 0; chosen < 0 && r < config->num_phys_regs; r++) {
                    int reg = anvil_regalloc_config_register(config, r);
                    if (reg < 0 || reg >= ANVIL_MIR_CLASS_REGISTERS || (used[info->reg_class] >> reg & 1) ||
                        holders[info->reg_class][reg] > (reg == preferred ? lend_count[best] : 0) ||
                        (pass == PICK_LENT ? reg != preferred : anvil_regalloc_config_has_register(scratch, reg) != (pass == PICK_SCRATCH)))
                        continue;
                    if (scratch_value_narrow(config, info) && !scratch_phys_narrow(config, reg))
                        continue;
                    if (anvil_mir_call_loses_upper_bits(func, call_classes, info->reg_class, reg, info->size_bits))
                        continue;
                    chosen = reg;
                }
            }
            if (chosen < 0)
                continue;
            anvil_mir_mark_storage(func, anvil_mir_register_key(info->reg_class, chosen), used);
            if (ctx.num_splits == cap_splits) {
                size_t grown_cap = cap_splits ? cap_splits * 2 : 16;
                mir_loop_split_t *grown = realloc(ctx.splits, grown_cap * sizeof(*grown));
                if (!(ok = grown != NULL))
                    break;
                ctx.splits = grown;
                cap_splits = grown_cap;
            }
            ctx.splits[ctx.num_splits++] =
                (mir_loop_split_t){.loop = l, .value = best, .copy = ANVIL_MIR_NO_VREG, .phys_reg = chosen, .dirty = written[best] != 0};
        }
        for (size_t c = 0; c < num_candidates; c++) {
            refs[candidates[c]] = 0;
            written[candidates[c]] = 0;
            lend_reg[candidates[c]] = -1;
            lend_count[candidates[c]] = 0;
        }
        ctx.split_end[l] = ctx.num_splits;
    }

    /* A copy into a split from a dirty copy makes it dirty: to a fixed
     * point over the edges (dirtiness only grows). */
    size_t num_edges_seen = 0;
    for (bool grew = ok && ctx.num_splits; grew;) {
        grew = false;
        for (size_t index = 0; index < func->num_instrs; index++) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            anvil_mir_block_t targets[2];
            size_t count = mir_branch_targets(instr, targets);
            for (size_t t = 0; t < count; t++) {
                size_t num_values = mir_edge_values(&ctx, num_edges_seen++, instr->block, targets[t]);
                for (size_t v = 0; v < num_values; v++) {
                    anvil_mir_vreg_t value = ctx.edge_values[v];
                    size_t source = mir_split_at(&ctx, value, instr->block), target = mir_split_at(&ctx, value, targets[t]);
                    if (source == SIZE_MAX || target == SIZE_MAX || source == target || !ctx.splits[source].dirty || ctx.splits[target].dirty ||
                        !mir_split_edge_copies(&ctx, value, instr->block, targets[t]))
                        continue;
                    ctx.splits[target].dirty = true;
                    grew = true;
                }
            }
        }
    }

    /* The copies' values, then the edges that copy: a landing block on a
     * conditional one, with the branching block's coldness. */
    mir_split_edge_t *edges = NULL;
    size_t num_edges = 0, cap_edges = 0, num_copies = 0;
    size_t *landing_head = ok && ctx.num_splits ? malloc(original_blocks * sizeof(*landing_head)) : NULL;
    size_t *landing_tail = landing_head ? malloc(original_blocks * sizeof(*landing_tail)) : NULL;
    anvil_mir_block_t current = func->current_block;
    ok = ok && (!ctx.num_splits || landing_tail);
    for (size_t block = 0; ok && landing_tail && block < original_blocks; block++)
        landing_head[block] = landing_tail[block] = SIZE_MAX;
    for (size_t k = 0; ok && k < ctx.num_splits; k++) {
        const anvil_mir_vreg_info_t *info = &func->vregs[ctx.splits[k].value];
        ctx.splits[k].copy = add_assigned_vreg(func, info->reg_class, info->size_bits, info->is_signed, ctx.splits[k].phys_reg, false);
        ok = ctx.splits[k].copy != ANVIL_MIR_NO_VREG;
        if (ok)
            func->vregs[ctx.splits[k].copy].narrow = func->vregs[ctx.splits[k].value].narrow;
    }
    for (size_t index = 0; ok && ctx.num_splits && index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        anvil_mir_block_t targets[2];
        size_t count = mir_branch_targets(instr, targets);
        for (size_t t = 0; ok && t < count; t++) {
            if (t == 1 && targets[1] == targets[0])
                continue;
            size_t copies = 0, num_values = mir_edge_values(&ctx, num_edges_seen++, instr->block, targets[t]);
            for (size_t v = 0; v < num_values; v++)
                copies += mir_split_edge_copies(&ctx, ctx.edge_values[v], instr->block, targets[t]);
            if (!copies)
                continue;
            if (num_edges == cap_edges) {
                size_t grown_cap = cap_edges ? cap_edges * 2 : 16;
                mir_split_edge_t *grown = realloc(edges, grown_cap * sizeof(*grown));
                if (!(ok = grown != NULL))
                    break;
                edges = grown;
                cap_edges = grown_cap;
            }
            edges[num_edges] =
                (mir_split_edge_t){.branch = index, .next_landing = SIZE_MAX, .from = instr->block, .target = targets[t], .landing = ANVIL_MIR_NO_BLOCK};
            if (instr->op == ANVIL_MIR_OP_BR_COND) {
                char name[MIR_SPLIT_NAME_BYTES];
                const char *base = func->blocks[targets[t]].name ? func->blocks[targets[t]].name : "loop";
                snprintf(name, sizeof(name), "%.*s.split%zu", MIR_SPLIT_NAME_BASE, base, func->num_blocks);
                edges[num_edges].landing = anvil_mir_add_block(func, name);
                if (!(ok = edges[num_edges].landing != ANVIL_MIR_NO_BLOCK))
                    break;
                func->blocks[edges[num_edges].landing].cold = func->blocks[instr->block].cold;
                if (landing_tail[targets[t]] == SIZE_MAX)
                    landing_head[targets[t]] = num_edges;
                else
                    edges[landing_tail[targets[t]]].next_landing = num_edges;
                landing_tail[targets[t]] = num_edges;
                num_copies++; /* its branch */
            }
            num_edges++;
            num_copies += copies;
        }
    }
    func->current_block = current;

    /* The stream again: an edge's copies (those out of split loops first:
     * they read registers copies into other loops may then take) before its
     * unconditional branch, or in its landing block right before the
     * target's first instruction, which it falls into once the blocks are
     * put in order. */
    anvil_mir_instr_t *rebuilt = ok && num_edges ? calloc(func->num_instrs + num_copies, sizeof(*rebuilt)) : NULL;
    bool *inserted = rebuilt ? calloc(func->num_instrs + num_copies, sizeof(*inserted)) : NULL;
    size_t count = 0, cursor = 0;
    bool committed = false;
    ok = ok && (!num_edges || (rebuilt && inserted));
    for (size_t index = 0; ok && rebuilt && index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        bool first_of_block = ctx.block_instrs[ctx.block_start[instr->block]] == index;
        for (size_t e = first_of_block ? landing_head[instr->block] : SIZE_MAX; ok && e != SIZE_MAX; e = edges[e].next_landing) {
            ok = mir_emit_edge_copies(&ctx, &edges[e], edges[e].landing, num_edges_seen++, rebuilt, inserted, &count);
            if (!ok)
                break;
            anvil_mir_instr_t *branch = &rebuilt[count];
            inserted[count++] = true;
            memset(branch, 0, sizeof(*branch));
            branch->op = ANVIL_MIR_OP_BR;
            branch->def = ANVIL_MIR_NO_VREG;
            branch->block = edges[e].landing;
            branch->true_block = edges[e].target;
            branch->false_block = ANVIL_MIR_NO_BLOCK;
            branch->spill_slot = -1;
            branch->frame_slot = -1;
        }
        for (; ok && cursor < num_edges && edges[cursor].branch == index; cursor++)
            if (edges[cursor].landing == ANVIL_MIR_NO_BLOCK)
                ok = mir_emit_edge_copies(&ctx, &edges[cursor], edges[cursor].from, num_edges_seen++, rebuilt, inserted, &count);
        rebuilt[count++] = *instr;
    }
    if (ok && rebuilt) {
        /* Everything allocated: references inside split loops take their
         * copies, conditional branches their landing blocks (both sides of a
         * branch whose targets are one block). */
        size_t original = 0;
        cursor = 0;
        for (size_t index = 0; index < count; index++) {
            anvil_mir_instr_t *instr = &rebuilt[index];
            if (inserted[index])
                continue;
            if (instr->def < original_vregs)
                instr->def = mir_split_name(&ctx, instr->def, instr->block);
            for (size_t use = 0; use < instr->num_uses; use++)
                if (instr->uses[use] < original_vregs)
                    instr->uses[use] = mir_split_name(&ctx, instr->uses[use], instr->block);
            for (; cursor < num_edges && edges[cursor].branch == original; cursor++) {
                if (edges[cursor].landing == ANVIL_MIR_NO_BLOCK)
                    continue;
                if (instr->true_block == edges[cursor].target)
                    instr->true_block = edges[cursor].landing;
                if (instr->false_block == edges[cursor].target)
                    instr->false_block = edges[cursor].landing;
            }
            original++;
        }
        free(func->instrs);
        func->instrs = rebuilt;
        func->num_instrs = count;
        func->cap_instrs = count;
        rebuilt = NULL;
        recompute_block_instr_ranges(func);
        committed = true;
        ok = mir_reorder_blocks(func);
    }
    if (rebuilt) {
        for (size_t index = 0; index < count; index++)
            if (inserted[index])
                free_instr_contents(&rebuilt[index]);
        free(rebuilt);
    }
    if (!ok && !committed) {
        func->num_vregs = original_vregs;
        for (size_t b = original_blocks; b < func->num_blocks; b++)
            free(func->blocks[b].name);
        func->num_blocks = original_blocks;
        func->current_block = current;
    }
    free(inserted);
    free(edges);
    free(landing_head);
    free(landing_tail);
    free(loops);
    free(ctx.splits);
    free(ctx.block_start);
    free(ctx.block_instrs);
    free(ctx.loop_of_start);
    free(ctx.loops_of);
    free(ctx.member_start);
    free(ctx.members);
    free(ctx.split_begin);
    free(ctx.split_end);
    free(ranked);
    free(lend_reg);
    free(lend_count);
    free(ctx.listed);
    free(ctx.edge_values);
    free(fill);
    free(meet_stamp);
    free(meeting);
    free(refs);
    free(written);
    free(candidates);
    free((void *)recompute);
    if (live)
        anvil_mir_liveness_destroy(&liveness);
    anvil_mir_loops_destroy(&analysis);
    return ok;
}

/* A value live into a cold block, live after its last call and not
 * redefined there before it is copied into a fresh vreg at the block's
 * start and back after that call (and the results it defines).  Only the
 * copy crosses the calls, and it lives in the cold block alone, so where no
 * register survives a call the store and reload stay on the rare path while
 * the value keeps a caller-saved register everywhere else. */
bool anvil_mir_split_around_cold_calls(anvil_mir_func_t *func, const bool *split_class)
{
    bool any = false;
    for (size_t block = 0; block < func->num_blocks; block++)
        any |= func->blocks[block].cold;
    if (!any || !func->num_vregs || !func->num_instrs)
        return true;

    anvil_mir_liveness_t liveness;
    if (!anvil_mir_compute_liveness(func, &liveness))
        return false;
    size_t words = liveness.words_per_block, original_vregs = func->num_vregs;
    size_t *restore_after = malloc(func->num_blocks * sizeof(*restore_after));
    uint64_t *live = malloc(words * sizeof(*live));
    uint64_t *touched = malloc(words * sizeof(*touched));
    cold_move_t *moves = NULL;
    size_t num_moves = 0, cap_moves = 0;
    anvil_mir_instr_t *rebuilt = NULL;
    size_t count = 0;
    bool ok = restore_after && live && touched;
    for (size_t block = 0; ok && block < func->num_blocks; block++) {
        restore_after[block] = SIZE_MAX;
        size_t first = liveness.first_instr[block], last = liveness.last_instr[block], call = SIZE_MAX;
        if (!func->blocks[block].cold || first == SIZE_MAX)
            continue;
        for (size_t index = first; index <= last; index++) {
            if (func->instrs[index].block == block && func->instrs[index].op == ANVIL_MIR_OP_CALL)
                call = index;
        }
        if (call == SIZE_MAX)
            continue;
        size_t end = call;
        while (end + 1 <= last && func->instrs[end + 1].block == block && func->instrs[end + 1].op == ANVIL_MIR_OP_CALL_RESULT)
            end++;
        /* Live after `end`, and defined from the block's start through it
         * (uses there still read the value, which then dies before the
         * calls). */
        memcpy(live, &liveness.live_out[block * words], words * sizeof(*live));
        memset(touched, 0, words * sizeof(*touched));
        for (size_t index = last + 1; index-- > first;) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            if (instr->block != block)
                continue;
            if (index <= end) {
                if (instr->def != ANVIL_MIR_NO_VREG && instr->def < original_vregs)
                    touched[instr->def / 64] |= UINT64_C(1) << (instr->def % 64);
                continue;
            }
            if (instr->def != ANVIL_MIR_NO_VREG && instr->def < original_vregs)
                live[instr->def / 64] &= ~(UINT64_C(1) << (instr->def % 64));
            for (size_t use = 0; use < instr->num_uses; use++) {
                if (instr->uses[use] < original_vregs)
                    live[instr->uses[use] / 64] |= UINT64_C(1) << (instr->uses[use] % 64);
            }
        }
        for (size_t value = 0; ok && value < original_vregs; value++) {
            uint64_t bit = UINT64_C(1) << (value % 64);
            size_t cell = value / 64;
            if (!(liveness.live_in[block * words + cell] & bit) || !(live[cell] & bit) || (touched[cell] & bit) ||
                func->vregs[value].has_fixed_reg || !split_class[func->vregs[value].reg_class])
                continue;
            if (num_moves == cap_moves) {
                size_t grown_cap = cap_moves ? cap_moves * 2 : 8;
                cold_move_t *grown = realloc(moves, grown_cap * sizeof(*grown));
                if (!(ok = grown != NULL))
                    break;
                moves = grown;
                cap_moves = grown_cap;
            }
            const anvil_mir_vreg_info_t *info = &func->vregs[value];
            bool narrow = info->narrow;
            anvil_mir_vreg_t copy = anvil_mir_add_vreg_typed(func, info->reg_class, info->size_bits, info->is_signed);
            if (!(ok = copy != ANVIL_MIR_NO_VREG))
                break;
            func->vregs[copy].narrow = narrow;
            moves[num_moves++] = (cold_move_t){.block = (anvil_mir_block_t)block, .value = (anvil_mir_vreg_t)value, .copy = copy};
            restore_after[block] = end;
        }
    }

    if (ok && num_moves) {
        rebuilt = calloc(func->num_instrs + 2 * num_moves, sizeof(*rebuilt));
        ok = rebuilt != NULL;
        for (size_t index = 0; ok && index < func->num_instrs; index++) {
            anvil_mir_block_t block = func->instrs[index].block;
            bool split = mir_valid_block(func, block) && restore_after[block] != SIZE_MAX;
            for (size_t move = 0; ok && split && index == liveness.first_instr[block] && move < num_moves; move++) {
                if (moves[move].block == block)
                    ok = make_block_copy(&rebuilt[count++], block, moves[move].copy, moves[move].value);
            }
            rebuilt[count++] = func->instrs[index];
            for (size_t move = 0; ok && split && index == restore_after[block] && move < num_moves; move++) {
                if (moves[move].block == block)
                    ok = make_block_copy(&rebuilt[count++], block, moves[move].value, moves[move].copy);
            }
        }
        if (ok) {
            free(func->instrs);
            func->instrs = rebuilt;
            func->num_instrs = count;
            func->cap_instrs = count;
            rebuilt = NULL;
            recompute_block_instr_ranges(func);
            anvil_mir_clear_allocations(func);
        } else if (rebuilt) {
            /* Only the copies are owned here; the originals stay in func. */
            for (size_t index = 0; index < count; index++) {
                if (rebuilt[index].op == ANVIL_MIR_OP_COPY && rebuilt[index].uses && (rebuilt[index].def >= original_vregs ||
                                                                                       rebuilt[index].uses[0] >= original_vregs))
                    free_instr_contents(&rebuilt[index]);
            }
        }
    }
    if (!ok)
        func->num_vregs = original_vregs;
    free(rebuilt);
    free(moves);
    free(live);
    free(touched);
    free(restore_after);
    anvil_mir_liveness_destroy(&liveness);
    return ok;
}

/* Split local, single-definition spilled values at clobbers. Each immutable
 * value is saved once, then reloaded only at the first use in a new segment.
 * Cross-block ranges and PHI copies retain the global allocator's policy.
 * Pinned slots keep these explicit transfers stable when allocation reruns. */
bool anvil_mir_split_spilled_intervals(anvil_mir_func_t *func, bool *changed)
{
    *changed = false;
    if (!func->num_spills || !func->num_vregs)
        return true;

    if (func->num_blocks > SIZE_MAX / (ANVIL_MIR_REG_CLASS_COUNT * sizeof(size_t)))
        return false;

    size_t original_vregs = func->num_vregs;
    split_value_t *values = calloc(original_vregs, sizeof(*values));
    size_t epoch_count = func->num_blocks * ANVIL_MIR_REG_CLASS_COUNT;
    size_t *epochs = calloc(epoch_count, sizeof(*epochs));
    if (!values || !epochs)
    {
        free(values);
        free(epochs);
        return false;
    }

    for (size_t index = 0; index < original_vregs; index++)
    {
        values[index].block = ANVIL_MIR_NO_BLOCK;
        values[index].first_use = SIZE_MAX;
        values[index].slot = -1;
        values[index].current = (anvil_mir_vreg_t)index;
    }

    for (size_t index = 0; index < func->num_instrs; index++)
    {
        const anvil_mir_instr_t *instruction = &func->instrs[index];
        for (size_t operand = 0; operand < instruction->num_uses; operand++)
        {
            anvil_mir_vreg_t use = instruction->uses[operand];
            split_value_t *value = &values[use];
            split_note_block(value, instruction->block);
            if (value->first_use == SIZE_MAX)
                value->first_use = index;

            value->last_use_epoch = epochs[(size_t)instruction->block * ANVIL_MIR_REG_CLASS_COUNT + func->vregs[use].reg_class];
        }

        split_advance_epochs(instruction, epochs);
        if (instruction->def != ANVIL_MIR_NO_VREG)
        {
            split_value_t *value = &values[instruction->def];
            split_note_block(value, instruction->block);
            value->definitions++;
            value->definition = index;
            value->definition_epoch = epochs[(size_t)instruction->block * ANVIL_MIR_REG_CLASS_COUNT + func->vregs[instruction->def].reg_class];
        }
    }

    size_t pinned = func->num_pinned_spills;
    for (size_t index = 0; index < original_vregs; index++)
    {
        split_value_t *value = &values[index];
        if (!assignment_is_spilled(func, (anvil_mir_vreg_t)index) || value->definitions != 1 || value->crosses_blocks ||
            value->first_use == SIZE_MAX || value->first_use <= value->definition || value->last_use_epoch <= value->definition_epoch ||
            func->vregs[index].has_fixed_reg || func->vregs[index].is_live_in)
            continue;

        const anvil_mir_instr_t *definition = &func->instrs[value->definition];
        if ((definition->op == ANVIL_MIR_OP_MOV && definition->has_imm) || definition->op == ANVIL_MIR_OP_CALL ||
            definition->op == ANVIL_MIR_OP_CALL_RESULT || definition->op == ANVIL_MIR_OP_SPILL_LOAD)
            continue;

        if (pinned == INT_MAX)
        {
            free(values);
            free(epochs);
            return false;
        }

        value->slot = (int)pinned++;
    }

    if (pinned == func->num_pinned_spills)
    {
        free(values);
        free(epochs);
        return true;
    }

    /* Bundle members are held so their reloads land before the bundle and
     * their spill stores after it (see mir_bundle_continues). */
    anvil_mir_instr_t *held = NULL;
    size_t num_held = 0, cap_held = 0;
    anvil_mir_instr_t *stores = NULL;
    size_t num_stores = 0, cap_stores = 0;
    anvil_mir_spill_slot_info_t *slots = calloc(pinned, sizeof(*slots));
    anvil_mir_instr_t *instructions = NULL;
    size_t count = 0;
    size_t capacity = 0;
    bool success = false;
    if (!slots)
        goto done;

    if (func->num_pinned_spills)
        memcpy(slots, func->spill_slots, func->num_pinned_spills * sizeof(*slots));

    for (size_t index = 0; index < original_vregs; index++)
    {
        if (values[index].slot >= 0)
        {
            slots[values[index].slot].reg_class = func->vregs[index].reg_class;
            slots[values[index].slot].size_bits = func->vregs[index].size_bits;
        }
    }

    memset(epochs, 0, epoch_count * sizeof(*epochs));
    for (size_t index = 0; index < func->num_instrs; index++)
    {
        const anvil_mir_instr_t *original = &func->instrs[index];
        anvil_mir_instr_t copy;
        if (!clone_instr_for_materialization(original, &copy))
            goto done;

        bool copied = true;
        for (size_t operand = 0; operand < copy.num_uses; operand++)
        {
            anvil_mir_vreg_t use = original->uses[operand];
            split_value_t *value = &values[use];
            if (value->slot < 0)
                continue;

            anvil_mir_vreg_info_t info = func->vregs[use];
            size_t epoch = epochs[(size_t)original->block * ANVIL_MIR_REG_CLASS_COUNT + info.reg_class];
            if (value->current_epoch != epoch)
            {
                if (func->num_vregs >= UINT32_MAX || !reserve_vregs(func, func->num_vregs + 1))
                {
                    copied = false;
                    break;
                }

                anvil_mir_vreg_t segment = (anvil_mir_vreg_t)func->num_vregs++;
                func->vregs[segment] = info;
                if (!append_spill_load(&instructions, &count, &capacity, original->block, segment, value->slot, NULL))
                {
                    copied = false;
                    break;
                }

                value->current = segment;
                value->current_epoch = epoch;
            }

            copy.uses[operand] = value->current;
        }

        if (!copied || !append_owned_materialized_instr(&held, &num_held, &cap_held, &copy))
        {
            free_instr_contents(&copy);
            goto done;
        }

        split_advance_epochs(original, epochs);
        if (original->def != ANVIL_MIR_NO_VREG && values[original->def].slot >= 0)
        {
            split_value_t *value = &values[original->def];
            value->current_epoch = epochs[(size_t)original->block * ANVIL_MIR_REG_CLASS_COUNT + func->vregs[original->def].reg_class];
            if (!append_spill_store(&stores, &num_stores, &cap_stores, original->block, original->def, value->slot))
                goto done;
        }

        if (mir_bundle_continues(func, index))
            continue;

        bool flushed = true;
        for (size_t member = 0; flushed && member < num_held; member++)
            flushed = append_owned_materialized_instr(&instructions, &count, &capacity, &held[member]);
        for (size_t member = 0; flushed && member < num_stores; member++)
            flushed = append_owned_materialized_instr(&instructions, &count, &capacity, &stores[member]);
        if (!flushed)
            goto done;
        num_held = 0;
        num_stores = 0;
    }

    free_instr_array(func->instrs, func->num_instrs);
    func->instrs = instructions;
    func->num_instrs = count;
    func->cap_instrs = capacity;
    instructions = NULL;
    free(func->assignments);
    func->assignments = NULL;
    free(func->register_aliases);
    func->register_aliases = NULL;
    free(func->spill_slots);
    func->spill_slots = slots;
    slots = NULL;
    func->num_spills = pinned;
    func->num_pinned_spills = pinned;
    func->cap_spills = pinned;
    recompute_block_instr_ranges(func);
    success = true;
    *changed = true;

done:
    if (!success)
        func->num_vregs = original_vregs;

    free(slots);
    free_instr_array(instructions, instructions ? count : 0);
    free_instr_array(held, num_held);
    free_instr_array(stores, num_stores);
    free(values);
    free(epochs);
    return success;
}

/* Within a block, the spilled value (and the temporary naming it) each
 * scratch register still holds after a reload or a spill store, for
 * classes whose printers declare every write to those registers. */
typedef struct {
    bool enabled[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_vreg_t value[ANVIL_MIR_REG_CLASS_COUNT][64];
    anvil_mir_vreg_t temp[ANVIL_MIR_REG_CLASS_COUNT][64];
} reload_cache_t;

static void reload_cache_clear(reload_cache_t *cache)
{
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        for (size_t r = 0; r < 64; r++)
            cache->value[c][r] = ANVIL_MIR_NO_VREG;
}

static void reload_cache_forget_registers(reload_cache_t *cache, size_t reg_class, uint64_t registers)
{
    for (size_t r = 0; r < 64; r++)
        if (registers >> r & 1)
            cache->value[reg_class][r] = ANVIL_MIR_NO_VREG;
}

/* `value` now lives in `temp`'s register (or, temp NONE, changed), which
 * no longer holds what its alias held. */
static void reload_cache_note(reload_cache_t *cache, const anvil_mir_func_t *func, anvil_mir_vreg_t value, anvil_mir_vreg_t temp)
{
    size_t reg_class = func->vregs[value].reg_class;
    for (size_t r = 0; r < 64; r++)
        if (cache->value[reg_class][r] == value)
            cache->value[reg_class][r] = ANVIL_MIR_NO_VREG;
    int phys = temp != ANVIL_MIR_NO_VREG ? func->assignments[temp].phys_reg : -1;
    anvil_mir_reg_class_t other_class;
    int other_reg;
    if (anvil_mir_get_register_alias(func, (anvil_mir_reg_class_t)reg_class, phys, &other_class, &other_reg))
        cache->value[other_class][other_reg] = ANVIL_MIR_NO_VREG;
    if (cache->enabled[reg_class] && phys >= 0 && phys < 64) {
        cache->value[reg_class][phys] = value;
        cache->temp[reg_class][phys] = temp;
    }
}

/* What an instruction writes: its result's register (a registerless
 * result's nominal register too, as before aliases: forgetting a register
 * is always safe), its clobbers and its printer scratch, and their
 * aliases; and, at a call, the registers it preserves only in bits narrower
 * than the value cached there. */
static void reload_cache_forget_writes(reload_cache_t *cache, const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    unsigned call_classes = anvil_mir_clobbered_classes(instr);
    for (size_t c = 0; call_classes && c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
        for (int r = 0; r < ANVIL_MIR_CLASS_REGISTERS; r++) {
            anvil_mir_vreg_t value = cache->value[c][r];
            if (value != ANVIL_MIR_NO_VREG && anvil_mir_call_loses_upper_bits(func, call_classes, (anvil_mir_reg_class_t)c, r, func->vregs[value].size_bits))
                cache->value[c][r] = ANVIL_MIR_NO_VREG;
        }
    }
    uint64_t written[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_instr_destroys(func, instr, written);
    const anvil_regalloc_assignment_t *result = instr->def != ANVIL_MIR_NO_VREG ? &func->assignments[instr->def] : NULL;
    if (result && !result->spilled && result->phys_reg >= 0 && result->phys_reg < ANVIL_MIR_CLASS_REGISTERS)
        anvil_mir_mark_storage(func, anvil_mir_register_key(func->vregs[instr->def].reg_class, result->phys_reg), written);
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        reload_cache_forget_registers(cache, c, written[c]);
}

/* The register `instr`'s first operand may reload into: its result's,
 * where it computes into its first operand and the result has a register
 * of that operand's class and width that no other operand holds (nor its
 * alias), with no clobber or printer scratch in the class (nor of the
 * alias); -1. */
static int mir_result_reload_register(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    if (!anvil_mir_op_overwrites_first(instr->op) || instr->def == ANVIL_MIR_NO_VREG || !instr->num_uses || assignment_is_spilled(func, instr->def))
        return -1;
    const anvil_mir_vreg_info_t *result = &func->vregs[instr->def], *first = &func->vregs[instr->uses[0]];
    int reg = func->assignments[instr->def].phys_reg;
    if (reg < 0 || reg >= 64 || result->reg_class != first->reg_class || result->size_bits != first->size_bits || result->has_fixed_reg ||
        instr->clobbers[result->reg_class] || instr->scratch[result->reg_class])
        return -1;
    uint64_t written[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_instr_destroys(func, instr, written);
    if (written[result->reg_class] >> reg & 1)
        return -1;
    for (size_t u = 1; u < instr->num_uses; u++) {
        anvil_mir_vreg_t use = instr->uses[u];
        if (use == instr->uses[0] || (!assignment_is_spilled(func, use) &&
                                      anvil_mir_same_storage(func, func->vregs[use].reg_class, func->assignments[use].phys_reg, result->reg_class, reg)))
            return -1;
    }
    return reg;
}

bool anvil_mir_materialize_spills(
    anvil_mir_func_t *func,
    const anvil_regalloc_class_config_t *scratch_configs,
    size_t num_scratch_configs)
{
    if (!func) return false;
    if (func->num_spills == 0) return true;
    if (!func->assignments) return false;
    if (!scratch_configs || num_scratch_configs == 0) return false;

    size_t original_vregs = func->num_vregs;
    scratch_occupancy_t occupancy;
    if (!build_scratch_occupancy(func, scratch_configs, num_scratch_configs, &occupancy))
        return false;
    if (!scratch_configs_cover_spills(func, scratch_configs,
                                      num_scratch_configs, &occupancy, NULL, NULL)) {
        scratch_occupancy_destroy(&occupancy);
        return false;
    }
    anvil_mir_instr_t *new_instrs = NULL;
    size_t new_num_instrs = 0;
    size_t new_cap_instrs = 0;
    const anvil_mir_instr_t **rematerialize = anvil_mir_recompute_definitions(func);
    if (!rematerialize) {
        scratch_occupancy_destroy(&occupancy);
        return false;
    }

    /* Instructions that must stay adjacent (RET_VALUE_PART... RET, and
     * CALL CALL_RESULT...) form a bundle: its reloads all go before it, its
     * spill stores after it, and its members share scratch registers. */
    anvil_mir_instr_t *held = NULL;
    size_t num_held = 0, cap_held = 0;
    anvil_mir_instr_t *stores = NULL;
    size_t num_stores = 0, cap_stores = 0;
    uint64_t scratch_taken[ANVIL_MIR_REG_CLASS_COUNT] = { 0 };
    uint64_t excluded[ANVIL_MIR_REG_CLASS_COUNT] = { 0 };
    bool ok = true;
    reload_cache_t cache;
    reload_cache_clear(&cache);
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
        const anvil_regalloc_class_config_t *config = spill_config_for_class(scratch_configs, num_scratch_configs, (anvil_mir_reg_class_t)c);
        cache.enabled[c] = config && config->printer_declares_writes;
    }
    anvil_mir_block_t cache_block = ANVIL_MIR_NO_BLOCK;
    size_t bundle_start = 0;

    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *old = &func->instrs[i];
        if (old->block != cache_block) {
            reload_cache_clear(&cache);
            cache_block = old->block;
        }
        if (old->def != ANVIL_MIR_NO_VREG && assignment_is_spilled(func, old->def) && rematerialize[old->def])
            continue;

        /* A copy between a register and a spill slot is the store or the
         * load itself (a copy between two spilled values still needs its
         * register in between). */
        if (num_held == 0 && old->op == ANVIL_MIR_OP_COPY && old->num_uses == 1 &&
            func->vregs[old->def].reg_class == func->vregs[old->uses[0]].reg_class &&
            func->vregs[old->def].size_bits == func->vregs[old->uses[0]].size_bits &&
            assignment_is_spilled(func, old->def) != assignment_is_spilled(func, old->uses[0])) {
            anvil_mir_vreg_t source = old->uses[0];
            if (assignment_is_spilled(func, old->def)) {
                ok = append_spill_store(&new_instrs, &new_num_instrs, &new_cap_instrs, old->block, source, func->assignments[old->def].spill_slot);
                reload_cache_note(&cache, func, old->def, ANVIL_MIR_NO_VREG);
            } else {
                ok = append_spill_load(&new_instrs, &new_num_instrs, &new_cap_instrs, old->block, old->def, func->assignments[source].spill_slot,
                                       rematerialize[source]);
                reload_cache_forget_writes(&cache, func, old);
            }
            continue;
        }

        if (num_held == 0) {
            memset(scratch_taken, 0, sizeof(scratch_taken));
            bundle_scratch(func, i, excluded);
            bundle_start = i;
        }
        /* This instruction's first reload register of each class, and its
         * first narrow one. */
        int first_reload[ANVIL_MIR_REG_CLASS_COUNT], first_narrow_reload[ANVIL_MIR_REG_CLASS_COUNT];
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
            first_reload[c] = first_narrow_reload[c] = -1;

        anvil_mir_instr_t patched;
        if (!clone_instr_for_materialization(old, &patched)) {
            ok = false;
            break;
        }

        for (size_t u = 0; ok && u < patched.num_uses; u++) {
            anvil_mir_vreg_t use = patched.uses[u];
            if (!assignment_is_spilled(func, use)) continue;

            size_t previous = first_matching_use(old, u);
            if (previous != u)
            {
                patched.uses[u] = patched.uses[previous];
                continue;
            }

            const anvil_mir_vreg_info_t *info = &func->vregs[use];
            int phys_reg = -1;
            anvil_mir_vreg_t temp = ANVIL_MIR_NO_VREG;

            /* A register still holding the value since an earlier reload or
             * store in this block (outside bundles, whose reloads all come
             * first). */
            for (int r = 0; num_held == 0 && !mir_bundle_continues(func, i) && r < 64; r++) {
                if (cache.value[info->reg_class][r] == use && !((scratch_taken[info->reg_class] | excluded[info->reg_class]) >> r & 1)) {
                    phys_reg = r;
                    temp = cache.temp[info->reg_class][r];
                }
            }
            if (temp != ANVIL_MIR_NO_VREG) {
                scratch_taken[info->reg_class] |= UINT64_C(1) << phys_reg;
                patched.uses[u] = temp;
                if (first_reload[info->reg_class] < 0)
                    first_reload[info->reg_class] = phys_reg;
                if (first_narrow_reload[info->reg_class] < 0 &&
                    scratch_phys_narrow(spill_config_for_class(scratch_configs, num_scratch_configs, info->reg_class), phys_reg))
                    first_narrow_reload[info->reg_class] = phys_reg;
                continue;
            }

            /* The first operand of an operation computed into it reloads
             * into the result's register when no other operand holds that
             * register (the allocator would share it so): no copy before
             * a two-address form.  A narrow value only into a narrow one. */
            int into = u == 0 && num_held == 0 && !mir_bundle_continues(func, i) ? mir_result_reload_register(func, old) : -1;
            const anvil_regalloc_class_config_t *into_config = spill_config_for_class(scratch_configs, num_scratch_configs, info->reg_class);
            if (into >= 0 && scratch_value_narrow(into_config, info) && !scratch_phys_narrow(into_config, into))
                into = -1;
            if (into >= 0 && !((scratch_taken[info->reg_class] | excluded[info->reg_class]) >> into & 1))
                phys_reg = into;
            ok = (phys_reg >= 0 || next_scratch_phys(scratch_configs, num_scratch_configs,
                                                     info->reg_class, info, scratch_taken, &occupancy,
                                                     excluded, bundle_start, i, &phys_reg)) &&
                 (temp = add_spill_temp_vreg(func, *info, phys_reg)) != ANVIL_MIR_NO_VREG &&
                 append_spill_load(&new_instrs, &new_num_instrs,
                                   &new_cap_instrs, old->block, temp,
                                   func->assignments[use].spill_slot,
                                   rematerialize[use]);
            patched.uses[u] = temp;
            if (ok)
                reload_cache_note(&cache, func, use, temp);
            anvil_mir_reg_class_t reg_class = func->vregs[use].reg_class;
            if (ok && first_reload[reg_class] < 0)
                first_reload[reg_class] = phys_reg;
            if (ok && first_narrow_reload[reg_class] < 0 &&
                scratch_phys_narrow(spill_config_for_class(scratch_configs, num_scratch_configs, reg_class), phys_reg))
                first_narrow_reload[reg_class] = phys_reg;
        }

        if (ok && assignment_is_spilled(func, patched.def)) {
            anvil_mir_vreg_t original_def = patched.def;
            const anvil_mir_vreg_info_t *info = &func->vregs[original_def];
            bool narrow = scratch_value_narrow(spill_config_for_class(scratch_configs, num_scratch_configs, info->reg_class), info);
            int phys_reg = narrow ? first_narrow_reload[info->reg_class] : first_reload[info->reg_class];
            anvil_mir_vreg_t def_temp = ANVIL_MIR_NO_VREG;
            ok = (phys_reg >= 0 || next_scratch_phys(scratch_configs, num_scratch_configs,
                                                     info->reg_class, info, scratch_taken, &occupancy,
                                                     excluded, bundle_start, i, &phys_reg)) &&
                 (def_temp = add_spill_temp_vreg(func, *info, phys_reg)) != ANVIL_MIR_NO_VREG &&
                 append_spill_store(&stores, &num_stores, &cap_stores,
                                    old->block, def_temp,
                                    func->assignments[original_def].spill_slot);
            patched.def = def_temp;
            if (ok) {
                reload_cache_forget_writes(&cache, func, &patched);
                reload_cache_note(&cache, func, original_def, def_temp);
            }
        } else if (ok) {
            reload_cache_forget_writes(&cache, func, &patched);
        }

        if (!ok || !append_owned_materialized_instr(&held, &num_held, &cap_held, &patched)) {
            free_instr_contents(&patched);
            ok = false;
            break;
        }

        if (mir_bundle_continues(func, i))
            continue;

        for (size_t h = 0; ok && h < num_held; h++)
            ok = append_owned_materialized_instr(&new_instrs, &new_num_instrs, &new_cap_instrs, &held[h]);
        for (size_t h = 0; ok && h < num_stores; h++)
            ok = append_owned_materialized_instr(&new_instrs, &new_num_instrs, &new_cap_instrs, &stores[h]);
        if (ok) {
            num_held = 0;
            num_stores = 0;
        }
    }

    free_instr_array(held, num_held);
    free_instr_array(stores, num_stores);
    scratch_occupancy_destroy(&occupancy);
    if (!ok) {
        /* Leave the function as it was: drop the scratch temporaries. */
        func->num_vregs = original_vregs;
        free((void *)rematerialize);
        free_instr_array(new_instrs, new_num_instrs);
        return false;
    }

    free((void *)rematerialize);
    free_instr_array(func->instrs, func->num_instrs);
    func->instrs = new_instrs;
    func->num_instrs = new_num_instrs;
    func->cap_instrs = new_cap_instrs;
    recompute_block_instr_ranges(func);
    return true;
}


enum { SPILL_DEPTH_LIMIT = 3, SPILL_DEPTH_FACTOR = 8 };

uint64_t *anvil_mir_use_weights(const anvil_mir_func_t *func)
{
    uint64_t *weights = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*weights));
    unsigned *depth = calloc(func->num_blocks ? func->num_blocks : 1, sizeof(*depth));
    if (!weights || !depth) {
        free(weights);
        free(depth);
        return NULL;
    }
    anvil_mir_natural_loops_t loops;
    if (!anvil_mir_loops_build(func, &loops)) {
        free(weights);
        free(depth);
        return NULL;
    }
    for (size_t block = 0; block < func->num_blocks; block++)
        for (size_t loop = loops.loops.innermost[block]; loop != SIZE_MAX; loop = loops.loops.loops[loop].parent)
            depth[block] += loops.hot[loop];
    anvil_mir_loops_destroy(&loops);
    for (size_t index = 0; index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        unsigned level = instr->block < func->num_blocks ? depth[instr->block] : 0;
        uint64_t count = 1;
        for (unsigned l = 0; l < level && l < SPILL_DEPTH_LIMIT; l++)
            count *= SPILL_DEPTH_FACTOR;
        if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs)
            weights[instr->def] += count;
        for (size_t u = 0; u < instr->num_uses; u++)
            if (instr->uses[u] < func->num_vregs)
                weights[instr->uses[u]] += count;
    }
    free(depth);
    return weights;
}

typedef struct {
    anvil_mir_func_t *func;
    const anvil_regalloc_class_config_t *configs;
    size_t num_configs;
    scratch_occupancy_t *occupancy;
    const anvil_mir_instr_t *const *rematerialize;
    const uint64_t *weights;  /* anvil_mir_use_weights, or NULL */
    const bool *viewed;       /* values_with_views */
    bool spilled;
    bool failed;
} scratch_relief_t;

/* Values two or more copies, truncations or extension views read from the
 * register they share with them (the allocator's share_view_registers):
 * those views hold the source's bits only while the source keeps that
 * register; spilling the source alone would leave values of different
 * definitions, live together, in one register (a truncation reloaded
 * into it after a copy was would change the copy's high bits), and would
 * not free the register anyway.  A single view keeps the register as an
 * ordinary value.  NULL without memory. */
static bool *values_with_views(const anvil_mir_func_t *func)
{
    size_t count = func->num_vregs ? func->num_vregs : 1;
    bool *viewed = calloc(count, sizeof(*viewed));
    anvil_mir_vreg_t *first_view = malloc(count * sizeof(*first_view));
    const anvil_mir_instr_t **defs = anvil_mir_single_definitions(func);
    for (size_t value = 0; first_view && value < func->num_vregs; value++)
        first_view[value] = ANVIL_MIR_NO_VREG;
    for (size_t index = 0; viewed && first_view && defs && index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (!anvil_mir_register_view(func, defs, instr) || instr->uses[0] == instr->def)
            continue;
        anvil_mir_vreg_t source = instr->uses[0];
        const anvil_regalloc_assignment_t *view = &func->assignments[instr->def], *held = &func->assignments[source];
        if (view->spilled || held->spilled || view->phys_reg < 0 || held->phys_reg < 0 ||
            !anvil_mir_same_storage(func, view->reg_class, view->phys_reg, held->reg_class, held->phys_reg))
            continue;
        if (first_view[source] == ANVIL_MIR_NO_VREG)
            first_view[source] = instr->def;
        else if (first_view[source] != instr->def)
            viewed[source] = true;
    }
    if (!first_view || !defs) {
        free(viewed);
        viewed = NULL;
    }
    free(first_view);
    free(defs);
    return viewed;
}

static bool bundle_references(const anvil_mir_func_t *func, size_t start, size_t end, anvil_mir_vreg_t vreg)
{
    for (size_t index = start; index <= end; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->def == vreg)
            return true;
        for (size_t u = 0; u < instr->num_uses; u++)
            if (instr->uses[u] == vreg)
                return true;
    }
    return false;
}

/* Spills values that sit in the bundle's free-able scratch registers, live
 * across it: recomputable ones first, then the lightest (spill weight). */
static void relieve_scratch_shortage(void *ctx, size_t start, size_t end, anvil_mir_reg_class_t reg_class, size_t missing,
                                     size_t narrow_missing)
{
    scratch_relief_t *relief = ctx;
    anvil_mir_func_t *func = relief->func;
    const anvil_regalloc_class_config_t *config = spill_config_for_class(relief->configs, relief->num_configs, reg_class);
    uint64_t excluded[ANVIL_MIR_REG_CLASS_COUNT];
    bundle_scratch(func, start, excluded);
    while (!relief->failed && (missing || narrow_missing)) {
        scratch_occupant_t *best = NULL;
        for (size_t index = 0; index < relief->occupancy->count; index++) {
            scratch_occupant_t *item = &relief->occupancy->items[index];
            if (item->reg_class != reg_class || item->phys_reg < 0 || item->phys_reg >= 64 || (excluded[reg_class] >> item->phys_reg & 1) ||
                item->first > end || item->last < start || func->vregs[item->vreg].has_fixed_reg || func->vregs[item->vreg].is_live_in ||
                (narrow_missing && !scratch_phys_narrow(config, item->phys_reg)) || bundle_references(func, start, end, item->vreg) ||
                relief->viewed[item->vreg])
                continue;
            const anvil_mir_instr_t *recompute = relief->rematerialize[item->vreg];
            const anvil_mir_instr_t *best_recompute = best ? relief->rematerialize[best->vreg] : NULL;
            bool cheap = recompute && anvil_mir_instr_cheaply_recomputable(func, recompute);
            bool best_cheap = best_recompute && anvil_mir_instr_cheaply_recomputable(func, best_recompute);
            /* The fewest (loop-weighted) uses per instruction spanned; the
             * longest-lived without weights or on ties. */
            bool longer = best && item->last - item->first > best->last - best->first;
            int order = relief->weights && best ? anvil_mir_density_compare(anvil_mir_density(relief->weights[item->vreg], item->last - item->first),
                                                                            anvil_mir_density(relief->weights[best->vreg], best->last - best->first))
                                                : 0;
            bool lighter = relief->weights ? order < 0 || (order == 0 && longer) : longer;
            if (!best || (cheap && !best_cheap) || (cheap == best_cheap && lighter))
                best = item;
        }
        if (!best)
            return;
        int slot = anvil_mir_allocate_spill_slot(func, reg_class, func->vregs[best->vreg].size_bits);
        if (slot < 0) {
            relief->failed = true;
            return;
        }
        anvil_regalloc_assignment_t *assignment = &func->assignments[best->vreg];
        assignment->spilled = true;
        assignment->phys_reg = -1;
        assignment->spill_slot = slot;
        if (narrow_missing && scratch_phys_narrow(config, best->phys_reg))
            narrow_missing--;
        if (missing)
            missing--;
        occupancy_vacate(relief->occupancy, best);
        relief->spilled = true;
    }
}

bool anvil_mir_spill_for_scratch(anvil_mir_func_t *func, const anvil_regalloc_class_config_t *scratch_configs,
                                 size_t num_scratch_configs, bool *changed)
{
    *changed = false;
    if (!func || !func->assignments || !scratch_configs)
        return false;
    scratch_occupancy_t occupancy;
    if (!build_scratch_occupancy(func, scratch_configs, num_scratch_configs, &occupancy))
        return false;
    const anvil_mir_instr_t **rematerialize = anvil_mir_recompute_definitions(func);
    uint64_t *weights = anvil_mir_use_weights(func);
    bool *viewed = values_with_views(func);
    scratch_relief_t relief = {func, scratch_configs, num_scratch_configs, &occupancy, rematerialize, weights, viewed, false, !rematerialize || !viewed};
    if (!relief.failed)
        scratch_configs_cover_spills(func, scratch_configs, num_scratch_configs, &occupancy, relieve_scratch_shortage, &relief);
    free((void *)rematerialize);
    free(weights);
    free(viewed);
    scratch_occupancy_destroy(&occupancy);
    *changed = relief.spilled;
    return !relief.failed;
}

void anvil_mir_clear_allocations(anvil_mir_func_t *func)
{
    if (!func) return;
    free(func->assignments);
    func->assignments = NULL;
    free(func->register_aliases);
    func->register_aliases = NULL;
    if (func->num_pinned_spills)
    {
        func->num_spills = func->num_pinned_spills;
        return;
    }

    free(func->spill_slots);
    func->spill_slots = NULL;
    func->num_spills = 0;
    func->cap_spills = 0;
}

bool anvil_mir_prepare_assignments(anvil_mir_func_t *func)
{
    if (!func) return false;

    anvil_mir_clear_allocations(func);
    if (func->num_vregs == 0) return true;

    func->assignments = calloc(func->num_vregs, sizeof(*func->assignments));
    if (!func->assignments) return false;

    for (size_t i = 0; i < func->num_vregs; i++) {
        func->assignments[i].reg_class = func->vregs[i].reg_class;
        func->assignments[i].phys_reg = -1;
        func->assignments[i].spill_slot = -1;
    }

    return true;
}

bool anvil_mir_get_register_alias(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class, int reg, anvil_mir_reg_class_t *other_class,
                                  int *other_reg)
{
    if (!func || (size_t)reg_class >= ANVIL_MIR_REG_CLASS_COUNT || reg < 0 || reg >= ANVIL_MIR_CLASS_REGISTERS)
        return false;
    size_t alias = anvil_mir_register_alias(func, anvil_mir_register_key(reg_class, reg));
    if (alias == SIZE_MAX)
        return false;
    *other_class = anvil_mir_register_key_class(alias);
    *other_reg = anvil_mir_register_key_reg(alias);
    return true;
}

bool anvil_mir_registers_overlap(const anvil_mir_func_t *func, anvil_mir_reg_class_t class_a, int a, anvil_mir_reg_class_t class_b, int b)
{
    return func && (size_t)class_a < ANVIL_MIR_REG_CLASS_COUNT && (size_t)class_b < ANVIL_MIR_REG_CLASS_COUNT &&
           anvil_mir_same_storage(func, class_a, a, class_b, b);
}

void anvil_mir_mark_aliases(const anvil_mir_func_t *func, uint64_t masks[ANVIL_MIR_REG_CLASS_COUNT])
{
    if (!func->register_aliases)
        return;
    /* Aliases are symmetric and single, so one pass over the original
     * masks is the closure. */
    uint64_t original[ANVIL_MIR_REG_CLASS_COUNT];
    memcpy(original, masks, sizeof(original));
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
        for (int reg = 0; reg < ANVIL_MIR_CLASS_REGISTERS; reg++)
            if (original[reg_class] >> reg & 1)
                anvil_mir_mark_storage(func, anvil_mir_register_key((anvil_mir_reg_class_t)reg_class, reg), masks);
}

const anvil_regalloc_assignment_t *
anvil_mir_get_assignment(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    if (!anvil_mir_valid_vreg(func, vreg) || !func->assignments) return NULL;
    return &func->assignments[vreg];
}

/* After allocation: a COPY between vregs in one physical register (neither
 * spilled) that changes no other register prints nothing. */
static bool mir_copy_is_silent(const anvil_mir_func_t *func, size_t index)
{
    const anvil_mir_instr_t *instr = &func->instrs[index];
    if (instr->op != ANVIL_MIR_OP_COPY || instr->num_uses != 1 || instr->def == ANVIL_MIR_NO_VREG)
        return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        if (instr->clobbers[c] || instr->scratch[c])
            return false;
    const anvil_regalloc_assignment_t *d = anvil_mir_get_assignment(func, instr->def);
    const anvil_regalloc_assignment_t *u = anvil_mir_get_assignment(func, instr->uses[0]);
    return d && u && !d->spilled && !u->spilled && d->phys_reg >= 0 && d->phys_reg == u->phys_reg && d->reg_class == u->reg_class;
}

bool anvil_mir_block_forwards(const anvil_mir_func_t *func, anvil_mir_block_t *forward)
{
    if (!func || !forward)
        return false;
    size_t blocks = func->num_blocks;
    bool *skip = malloc((blocks ? blocks : 1) * sizeof(*skip));
    bool *ended = calloc(blocks ? blocks : 1, sizeof(*ended));
    if (!skip || !ended) {
        free(skip);
        free(ended);
        return false;
    }
    /* Neither the entry nor the frame block (it holds the prologue). */
    for (size_t b = 0; b < blocks; b++) {
        skip[b] = b != 0 && b != func->frame_block;
        forward[b] = (anvil_mir_block_t)b;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        size_t b = instr->block;
        if (!mir_valid_block(func, instr->block) || !skip[b])
            continue;
        if (ended[b]) {
            skip[b] = false;
        } else if (instr->op == ANVIL_MIR_OP_BR) {
            ended[b] = true;
            forward[b] = instr->true_block;
        } else if (!mir_copy_is_silent(func, i)) {
            skip[b] = false;
        }
    }
    for (size_t b = 0; b < blocks; b++) {
        skip[b] = skip[b] && ended[b] && forward[b] != (anvil_mir_block_t)b && forward[b] < blocks;
        if (!skip[b])
            forward[b] = (anvil_mir_block_t)b;
    }
    /* Chains of them end at a printed block; a cycle of them keeps its
     * blocks printed. */
    for (size_t b = 0; b < blocks; b++) {
        if (!skip[b])
            continue;
        anvil_mir_block_t at = forward[b];
        for (size_t steps = 0; skip[at] && steps < blocks; steps++)
            at = forward[at];
        skip[b] = !skip[at];
        forward[b] = skip[at] ? (anvil_mir_block_t)b : at;
    }
    free(skip);
    free(ended);
    return true;
}

size_t anvil_mir_num_spills(const anvil_mir_func_t *func)
{
    return func ? func->num_spills : 0;
}

/* ------------------------------------------------------------------
 * Address arithmetic folding.
 * ------------------------------------------------------------------ */

typedef struct {
    anvil_mir_vreg_t base;
    anvil_mir_vreg_t index;
    unsigned scale;
} mir_address_option_t;

typedef struct {
    size_t *def_at;     /* defining instruction of single-definition values */
    uint32_t *defs;
    size_t *uses;
} mir_address_facts_t;

static void mir_address_facts_free(mir_address_facts_t *facts)
{
    free(facts->def_at);
    free(facts->defs);
    free(facts->uses);
}

/* The address of a load or store that reads it with no index, else
 * ANVIL_MIR_NO_VREG. */
static anvil_mir_vreg_t mir_plain_access_address(const anvil_mir_instr_t *access)
{
    size_t pointer = anvil_mir_op_address_operand(access->op);
    if ((access->op != ANVIL_MIR_OP_LOAD && access->op != ANVIL_MIR_OP_STORE) || access->index_scale || access->num_uses != pointer + 1)
        return ANVIL_MIR_NO_VREG;
    return access->uses[pointer];
}

/* Counts each value's definitions and readers; false (nothing held) when
 * an allocation fails. */
static bool mir_address_facts_build(const anvil_mir_func_t *func, mir_address_facts_t *facts)
{
    facts->def_at = malloc(func->num_vregs * sizeof(size_t));
    facts->defs = calloc(func->num_vregs, sizeof(uint32_t));
    facts->uses = calloc(func->num_vregs, sizeof(size_t));
    if (!facts->def_at || !facts->defs || !facts->uses) {
        mir_address_facts_free(facts);
        return false;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def < func->num_vregs) {
            facts->defs[instr->def]++;
            facts->def_at[instr->def] = i;
        }
        for (size_t u = 0; u < instr->num_uses; u++)
            if (instr->uses[u] < func->num_vregs)
                facts->uses[instr->uses[u]]++;
    }
    return true;
}

static bool mir_address_single(const anvil_mir_func_t *func, const mir_address_facts_t *facts, anvil_mir_vreg_t value)
{
    return value < func->num_vregs && facts->defs[value] == 1 && !func->vregs[value].has_fixed_reg && !func->vregs[value].is_live_in;
}

static bool mir_address_constant(const anvil_mir_func_t *func, const mir_address_facts_t *facts, anvil_mir_vreg_t value, int64_t *out)
{
    if (!mir_address_single(func, facts, value))
        return false;
    const anvil_mir_instr_t *def = &func->instrs[facts->def_at[value]];
    if (def->op != ANVIL_MIR_OP_MOV || !def->has_imm || def->num_uses != 0)
        return false;
    *out = def->imm;
    return true;
}

/* index * scale when `value` is a single-use MUL or SHL by 1, 2, 4 or 8. */
static bool mir_address_scaled(const anvil_mir_func_t *func, const mir_address_facts_t *facts, anvil_mir_vreg_t value,
                               anvil_mir_block_t block, anvil_mir_vreg_t *index, unsigned *scale)
{
    /* The scaled value may have other readers (the same index scaled for
     * several accesses, merged by CSE, possibly through a copy): each
     * access reads the index scaled itself, and the scaling stays only
     * while something else needs it. */
    if (!mir_address_single(func, facts, value))
        return false;
    const anvil_mir_instr_t *def = &func->instrs[facts->def_at[value]];
    if (def->op == ANVIL_MIR_OP_COPY && def->num_uses == 1 && def->block == block && mir_address_single(func, facts, def->uses[0])) {
        size_t copy_at = facts->def_at[value], source_at = facts->def_at[def->uses[0]];
        const anvil_mir_instr_t *source = &func->instrs[source_at];
        /* The access reads the source's operands later than the copy did:
         * none may change in between. */
        bool redefined = source_at > copy_at;
        for (size_t j = source_at + 1; j < copy_at && !redefined; j++)
            for (size_t u = 0; u < source->num_uses && !redefined; u++)
                redefined = func->instrs[j].block == block && func->instrs[j].def == source->uses[u];
        if (redefined)
            return false;
        def = source;
    }
    if (def->num_uses != 2 || def->has_imm || def->block != block)
        return false;
    /* x + x: x scaled by 2 (how the IR spells 2 * x). */
    if (def->op == ANVIL_MIR_OP_ADD && def->uses[0] == def->uses[1]) {
        *index = def->uses[0];
        *scale = 2;
        return true;
    }
    int64_t amount;
    if (def->op == ANVIL_MIR_OP_SHL && mir_address_constant(func, facts, def->uses[1], &amount) && amount >= 0 && amount <= 3) {
        *index = def->uses[0];
        *scale = 1u << amount;
        return true;
    }
    for (int side = 0; def->op == ANVIL_MIR_OP_MUL && side < 2; side++) {
        if (mir_address_constant(func, facts, def->uses[1 - side], &amount) &&
            (amount == 1 || amount == 2 || amount == 4 || amount == 8)) {
            *index = def->uses[side];
            *scale = (unsigned)amount;
            return true;
        }
    }
    return false;
}

/* `value` = inner + a constant, an ADD in `block` before `at` read only
 * once (it goes once the access reads inner) whose inner operand nothing
 * redefines before `at`: the constant can join an access's displacement. */
static bool mir_address_offset(const anvil_mir_func_t *func, const mir_address_facts_t *facts, anvil_mir_vreg_t value, anvil_mir_block_t block,
                               size_t at, anvil_mir_vreg_t *inner, int64_t *addend)
{
    if (!mir_address_single(func, facts, value) || facts->def_at[value] >= at || facts->uses[value] != 1)
        return false;
    size_t add_at = facts->def_at[value];
    const anvil_mir_instr_t *add = &func->instrs[add_at];
    if (add->op != ANVIL_MIR_OP_ADD || add->block != block)
        return false;
    if (add->num_uses == 1 && add->has_imm) {
        *inner = add->uses[0];
        *addend = add->imm;
    } else if (add->num_uses == 2 && !add->has_imm && mir_address_constant(func, facts, add->uses[1], addend)) {
        *inner = add->uses[0];
    } else if (add->num_uses == 2 && !add->has_imm && mir_address_constant(func, facts, add->uses[0], addend)) {
        *inner = add->uses[1];
    } else {
        return false;
    }
    if (*inner >= func->num_vregs || func->vregs[*inner].size_bits != func->vregs[value].size_bits || func->vregs[*inner].reg_class != ANVIL_MIR_REG_GPR)
        return false;
    for (size_t j = add_at + 1; j < at; j++)
        if (func->instrs[j].block == block && func->instrs[j].def == *inner)
            return false;
    return true;
}

/* The address a copy in `block` repeats: the copy's single-definition
 * source when defined earlier in that block (the source otherwise
 * `value` itself). */
static anvil_mir_vreg_t mir_address_copied(const anvil_mir_func_t *func, const mir_address_facts_t *facts, anvil_mir_vreg_t value,
                                           anvil_mir_block_t block)
{
    if (!mir_address_single(func, facts, value))
        return value;
    size_t copy_at = facts->def_at[value];
    const anvil_mir_instr_t *copy = &func->instrs[copy_at];
    if (copy->op != ANVIL_MIR_OP_COPY || copy->num_uses != 1 || copy->block != block)
        return value;
    anvil_mir_vreg_t source = copy->uses[0];
    if (!mir_address_single(func, facts, source) || facts->def_at[source] >= copy_at || func->instrs[facts->def_at[source]].block != block ||
        func->vregs[source].size_bits != func->vregs[value].size_bits || func->vregs[source].reg_class != func->vregs[value].reg_class)
        return value;
    return source;
}

/* What the accesses through `value` in `block` read: through copies, the
 * address they copy while every reader of that address is an access or
 * such a copy. */
static anvil_mir_vreg_t mir_address_root(const anvil_mir_func_t *func, const mir_address_facts_t *facts, const size_t *accesses, anvil_mir_vreg_t value,
                                         anvil_mir_block_t block)
{
    for (anvil_mir_vreg_t copied = mir_address_copied(func, facts, value, block); copied != value && facts->uses[copied] == accesses[copied];
         copied = mir_address_copied(func, facts, value, block))
        value = copied;
    return value;
}

/* Whether every access of `address` (directly or through copies) takes
 * base + index * scale at its own displacement, base and index read at
 * `from` and not redefined before the access (a value defined once never
 * is). */
static bool mir_address_all_take(const anvil_mir_func_t *func, const mir_address_facts_t *facts, const size_t *accesses, anvil_mir_address_mode_fn legal,
                                 void *user, anvil_mir_vreg_t address, anvil_mir_vreg_t base, anvil_mir_vreg_t index, unsigned scale,
                                 anvil_mir_index_extend_t extend, size_t from)
{
    anvil_mir_block_t block = func->instrs[facts->def_at[address]].block;
    size_t end = func->blocks[block].first_instr + func->blocks[block].num_instrs;
    bool redefined = false;
    for (size_t j = from + 1; j < end && j < func->num_instrs; j++) {
        const anvil_mir_instr_t *access = &func->instrs[j];
        anvil_mir_vreg_t through = mir_plain_access_address(access);
        if (through != ANVIL_MIR_NO_VREG && mir_address_single(func, facts, through) && mir_address_root(func, facts, accesses, through, block) == address) {
            anvil_mir_vreg_t accessed = access->op == ANVIL_MIR_OP_LOAD ? access->def : access->uses[0];
            if (redefined || !legal(user, scale, access->has_imm ? access->imm : 0, func->vregs[accessed].size_bits, extend))
                return false;
        }
        redefined = redefined || (access->def != ANVIL_MIR_NO_VREG && ((access->def == base && !mir_address_single(func, facts, base)) ||
                                                                      (access->def == index && !mir_address_single(func, facts, index))));
    }
    return true;
}

static bool mir_address_removable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, const mir_address_facts_t *facts)
{
    if (instr->def == ANVIL_MIR_NO_VREG || facts->uses[instr->def] != 0 || func->vregs[instr->def].has_fixed_reg)
        return false;
    return instr->op == ANVIL_MIR_OP_ADD || instr->op == ANVIL_MIR_OP_MUL || instr->op == ANVIL_MIR_OP_SHL ||
           instr->op == ANVIL_MIR_OP_SEXT || instr->op == ANVIL_MIR_OP_ZEXT || (instr->op == ANVIL_MIR_OP_COPY && instr->num_uses == 1) ||
           (instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && instr->num_uses == 0);
}

/* An address (inner + c) + x read only by loads and stores in its block,
 * whose indexed forms (`legal`) do not take c as their displacement but
 * whose plain forms (`legal` with scale 0) do: the address becomes inner +
 * x and each access adds c to its displacement.  Neighbouring accesses
 * (a[i], a[i + 1], a[i + 2]) then compute one address, which local value
 * numbering shares, and differ in their displacements; one access alone
 * costs what it did (an add, then the access). */
static bool mir_distribute_address_constants(anvil_mir_func_t *func, anvil_mir_address_mode_fn legal, void *user)
{
    if (!func->num_instrs || !func->num_vregs)
        return true;
    mir_address_facts_t facts;
    if (!mir_address_facts_build(func, &facts))
        return false;
    size_t *accesses = calloc(func->num_vregs, sizeof(size_t));
    if (!accesses) {
        mir_address_facts_free(&facts);
        return false;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        anvil_mir_vreg_t through = mir_plain_access_address(instr);
        if (through < func->num_vregs && (instr->op == ANVIL_MIR_OP_LOAD || instr->uses[0] != through))
            accesses[through]++;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *address = &func->instrs[i];
        if (address->op != ANVIL_MIR_OP_ADD || address->num_uses != 2 || address->has_imm || !mir_address_single(func, &facts, address->def) ||
            func->vregs[address->def].reg_class != ANVIL_MIR_REG_GPR || !facts.uses[address->def] || accesses[address->def] != facts.uses[address->def])
            continue;
        for (size_t side = 0; side < 2; side++) {
            anvil_mir_vreg_t offset = address->uses[side], other = address->uses[1 - side], inner, index;
            int64_t constant, ignored;
            unsigned scale = 1;
            if (mir_address_constant(func, &facts, other, &ignored) || !mir_address_offset(func, &facts, offset, address->block, i, &inner, &constant) ||
                !anvil_mir_isel_fits_int32(constant))
                continue;
            if (!mir_address_scaled(func, &facts, other, address->block, &index, &scale)) {
                scale = 1;
                index = other;
            }
            const anvil_mir_instr_t *widen = mir_address_single(func, &facts, index) ? &func->instrs[facts.def_at[index]] : NULL;
            anvil_mir_index_extend_t widened = ANVIL_MIR_INDEX_PLAIN;
            if (widen && (widen->op == ANVIL_MIR_OP_SEXT || widen->op == ANVIL_MIR_OP_ZEXT) && widen->num_uses == 1 &&
                func->vregs[widen->uses[0]].size_bits == 32)
                widened = widen->op == ANVIL_MIR_OP_SEXT ? ANVIL_MIR_INDEX_SEXT32 : ANVIL_MIR_INDEX_ZEXT32;
            /* Every access in the block, each taking the indexed form with c
             * or not (all of them already do: the address fold takes c), and
             * each taking c as its own displacement without an index.  A
             * 32-bit index an access extends in its indexed form keeps that
             * form: without it the extension is one more instruction. */
            size_t end = func->blocks[address->block].first_instr + func->blocks[address->block].num_instrs, found = 0;
            bool all_take = true, fits = true, plain = true, extends = false;
            for (size_t j = i + 1; j < end && j < func->num_instrs; j++) {
                const anvil_mir_instr_t *access = &func->instrs[j];
                if (mir_plain_access_address(access) != address->def)
                    continue;
                found++;
                int64_t displacement = (access->has_imm ? access->imm : 0) + constant;
                anvil_mir_vreg_t accessed = access->op == ANVIL_MIR_OP_LOAD ? access->def : access->uses[0];
                fits = fits && anvil_mir_isel_fits_int32(displacement);
                all_take = all_take && legal(user, scale, displacement, func->vregs[accessed].size_bits, ANVIL_MIR_INDEX_PLAIN);
                plain = plain && legal(user, 0, displacement, func->vregs[accessed].size_bits, ANVIL_MIR_INDEX_PLAIN);
                extends = extends || (widened != ANVIL_MIR_INDEX_PLAIN && legal(user, scale, 0, func->vregs[accessed].size_bits, widened));
            }
            if (found != facts.uses[address->def] || all_take || !fits || !plain || extends)
                continue;
            for (size_t j = i + 1; j < end && j < func->num_instrs; j++) {
                anvil_mir_instr_t *access = &func->instrs[j];
                if (mir_plain_access_address(access) != address->def)
                    continue;
                access->imm = (access->has_imm ? access->imm : 0) + constant;
                access->has_imm = true;
            }
            address->uses[side] = inner;
            facts.uses[offset]--;
            facts.uses[inner]++;
            break;
        }
    }
    mir_address_facts_free(&facts);
    free(accesses);
    return true;
}

bool anvil_mir_fold_address_arithmetic(anvil_mir_func_t *func, anvil_mir_address_mode_fn legal, void *user)
{
    if (!func)
        return false;
    if (!legal || !func->num_instrs || !func->num_vregs)
        return true;

    mir_address_facts_t facts;
    if (!mir_address_facts_build(func, &facts))
        return false;
    bool *dead = calloc(func->num_instrs, sizeof(bool));
    bool ok = dead != NULL;

    /* An address folds when every user is a load or store through it in
     * the address's own block (a load and a store of one element, say). */
    size_t *accesses = ok ? calloc(func->num_vregs, sizeof(size_t)) : NULL;
    /* Per address: 1 when every access takes the folded form, 2 when one
     * does not (the address then stays: folding the others saves nothing). */
    uint8_t *decided = ok ? calloc(func->num_vregs, 1) : NULL;
    /* Per address: some access reaches it through a copy. */
    bool *copied = ok ? calloc(func->num_vregs, sizeof(bool)) : NULL;
    ok = ok && accesses && decided && copied;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *access = &func->instrs[i];
        anvil_mir_vreg_t address = mir_plain_access_address(access);
        if (address == ANVIL_MIR_NO_VREG)
            continue;
        if (mir_address_single(func, &facts, address) && func->instrs[facts.def_at[address]].block == access->block &&
            (access->op == ANVIL_MIR_OP_LOAD || access->uses[0] != address))
            accesses[address]++;
    }
    /* A copy of an address read only by accesses counts as one more access
     * of what it copies (CSE merging two accesses' address arithmetic): the
     * accesses through it read the arithmetic itself, and the copy goes.
     * Later copies first, for a copy of a copy. */
    for (size_t i = func->num_instrs; ok && i-- > 0;) {
        const anvil_mir_instr_t *copy = &func->instrs[i];
        if (copy->op != ANVIL_MIR_OP_COPY || copy->def == ANVIL_MIR_NO_VREG || copy->def >= func->num_vregs || !accesses[copy->def] ||
            facts.uses[copy->def] != accesses[copy->def])
            continue;
        anvil_mir_vreg_t source = mir_address_copied(func, &facts, copy->def, copy->block);
        if (source != copy->def) {
            accesses[source]++;
            copied[source] = true;
        }
    }

    bool changed = false;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        anvil_mir_instr_t *access = &func->instrs[i];
        anvil_mir_vreg_t through = mir_plain_access_address(access);
        if (through == ANVIL_MIR_NO_VREG)
            continue;
        size_t pointer = anvil_mir_op_address_operand(access->op);
        if (!mir_address_single(func, &facts, through) || facts.uses[through] == 0 || facts.uses[through] != accesses[through])
            continue;
        anvil_mir_vreg_t address = mir_address_root(func, &facts, accesses, through, access->block);
        const anvil_mir_instr_t *add = &func->instrs[facts.def_at[address]];
        if (add->op != ANVIL_MIR_OP_ADD || add->num_uses != 2 || add->has_imm || add->block != access->block)
            continue;

        /* Candidates: a scaled operand (either side), then base + index. */
        mir_address_option_t options[3];
        size_t num_options = 0;
        anvil_mir_vreg_t scaled_index;
        unsigned scaled_by;
        if (mir_address_scaled(func, &facts, add->uses[1], access->block, &scaled_index, &scaled_by))
            options[num_options++] = (mir_address_option_t){add->uses[0], scaled_index, scaled_by};
        if (mir_address_scaled(func, &facts, add->uses[0], access->block, &scaled_index, &scaled_by))
            options[num_options++] = (mir_address_option_t){add->uses[1], scaled_index, scaled_by};
        /* An address that several accesses share (directly or through
         * copies) and that adds a constant (the operand that would be the
         * index) the access takes as its own displacement keeps it: the
         * accesses take its register with their displacements, not an index
         * register holding the constant. */
        int64_t constant;
        anvil_mir_vreg_t accessed = access->op == ANVIL_MIR_OP_LOAD ? access->def : access->uses[0];
        bool shared = copied[address] || accesses[address] > 1;
        bool adds_constant = mir_address_constant(func, &facts, add->uses[1], &constant);
        int64_t own = access->has_imm ? access->imm : 0;
        bool displaced = adds_constant && anvil_mir_isel_fits_int32(constant) && anvil_mir_isel_fits_int32(own + constant) &&
                         legal(user, 0, own + constant, func->vregs[accessed].size_bits, ANVIL_MIR_INDEX_PLAIN);
        if (!shared || !displaced)
            options[num_options++] = (mir_address_option_t){add->uses[0], add->uses[1], 1};
        if (!num_options)
            continue;

        uint16_t width = func->vregs[address].size_bits;
        anvil_mir_vreg_t base = ANVIL_MIR_NO_VREG, index = ANVIL_MIR_NO_VREG;
        unsigned scale = 0;
        anvil_mir_index_extend_t extend = ANVIL_MIR_INDEX_PLAIN;
        size_t read_at = 0;
        /* Each option twice: with the extension of a 32-bit index folded
         * too (where the target has that form), then as it is. */
        for (size_t attempt = 0; attempt < 2 * num_options && !scale; attempt++) {
            const mir_address_option_t *option = &options[attempt / 2];
            anvil_mir_vreg_t b_reg = option->base, i_reg = option->index;
            anvil_mir_index_extend_t kind = ANVIL_MIR_INDEX_PLAIN;
            /* Where the index is read: the arithmetic that consumed it. */
            size_t from = facts.def_at[address];
            if (i_reg != add->uses[0] && i_reg != add->uses[1])
                from = facts.def_at[add->uses[b_reg == add->uses[0] ? 1 : 0]];
            if (attempt % 2 == 0) {
                const anvil_mir_instr_t *ext = mir_address_single(func, &facts, i_reg) && facts.uses[i_reg] == 1 ? &func->instrs[facts.def_at[i_reg]] : NULL;
                if (!ext || (ext->op != ANVIL_MIR_OP_SEXT && ext->op != ANVIL_MIR_OP_ZEXT) || ext->num_uses != 1 || ext->block != access->block ||
                    func->vregs[ext->uses[0]].size_bits != 32 || func->vregs[ext->uses[0]].reg_class != ANVIL_MIR_REG_GPR || width != 64)
                    continue;
                kind = ext->op == ANVIL_MIR_OP_SEXT ? ANVIL_MIR_INDEX_SEXT32 : ANVIL_MIR_INDEX_ZEXT32;
                from = facts.def_at[i_reg];
                i_reg = ext->uses[0];
            }
            if (func->vregs[b_reg].size_bits != width || (kind == ANVIL_MIR_INDEX_PLAIN && func->vregs[i_reg].size_bits != width) ||
                func->vregs[b_reg].reg_class != ANVIL_MIR_REG_GPR || func->vregs[i_reg].reg_class != ANVIL_MIR_REG_GPR ||
                !legal(user, option->scale, access->has_imm ? access->imm : 0, func->vregs[accessed].size_bits, kind))
                continue;
            /* base and index are read at the access now: neither may be
             * redefined after the arithmetic that read them (a value
             * defined once has its value wherever it is read). */
            bool redefined = from > i, base_once = mir_address_single(func, &facts, b_reg), index_once = mir_address_single(func, &facts, i_reg);
            for (size_t j = from + 1; j < i && !redefined; j++)
                redefined = func->instrs[j].block == access->block &&
                            ((func->instrs[j].def == b_reg && !base_once) || (func->instrs[j].def == i_reg && !index_once));
            if (redefined)
                continue;
            base = b_reg;
            index = i_reg;
            scale = option->scale;
            extend = kind;
            read_at = from;
        }
        if (!scale)
            continue;
        if (!decided[address])
            decided[address] = mir_address_all_take(func, &facts, accesses, legal, user, address, base, index, scale, extend, read_at) ? 1 : 2;
        if (decided[address] != 1)
            continue;
        /* A base that is another value plus a constant: the constant joins
         * the displacement where the target's form takes it. */
        anvil_mir_vreg_t inner;
        int64_t addend, displacement = access->has_imm ? access->imm : 0;
        bool offset = mir_address_offset(func, &facts, base, access->block, i, &inner, &addend) && anvil_mir_isel_fits_int32(addend) &&
                      legal(user, scale, displacement + addend, func->vregs[accessed].size_bits, extend);

        anvil_mir_vreg_t *uses = realloc(access->uses, (access->num_uses + 1) * sizeof(*uses));
        if (!uses) {
            ok = false;
            break;
        }
        if (offset) {
            base = inner;
            access->has_imm = true;
            access->imm = displacement + addend;
        }
        access->uses = uses;
        access->uses[pointer] = base;
        access->uses[pointer + 1] = index;
        access->num_uses++;
        access->index_scale = (uint8_t)scale;
        access->index_extend = (uint8_t)extend;
        facts.uses[through]--;
        accesses[through]--;
        facts.uses[base]++;
        facts.uses[index]++;
        changed = true;
    }
    free(accesses);
    free(decided);
    free(copied);

    /* Address arithmetic left without users. */
    for (bool removed = changed; ok && removed;) {
        removed = false;
        for (size_t i = func->num_instrs; i-- > 0;) {
            anvil_mir_instr_t *instr = &func->instrs[i];
            if (dead[i] || !mir_address_removable(func, instr, &facts))
                continue;
            dead[i] = true;
            removed = true;
            for (size_t u = 0; u < instr->num_uses; u++)
                facts.uses[instr->uses[u]]--;
        }
    }

    if (ok && changed) {
        mir_remove_marked(func, dead);
        anvil_mir_clear_allocations(func);
    }

    mir_address_facts_free(&facts);
    free(dead);
    return ok;
}

/* Whether `load` reads the memory `store` writes: the same base (and index,
 * scale and extension), displacement and symbol. */
static bool mir_same_address(const anvil_mir_instr_t *load, const anvil_mir_instr_t *store)
{
    if (load->num_uses + 1 != store->num_uses || load->index_scale != store->index_scale || load->index_extend != store->index_extend ||
        load->has_imm != store->has_imm || (load->has_imm && load->imm != store->imm) || load->symbol_got != store->symbol_got ||
        (load->symbol != NULL) != (store->symbol != NULL) || (load->symbol && strcmp(load->symbol, store->symbol) != 0))
        return false;
    for (size_t u = 0; u < load->num_uses; u++)
        if (load->uses[u] != store->uses[u + 1])
            return false;
    return true;
}

/* Whether the store at `store_at` may read `other` and the address of the
 * load at `load_at` there: nothing between them writes memory, nothing
 * after the operation at `op_at` redefines `other`, and nothing after the
 * load redefines the address's registers. */
static bool mir_update_window_clear(const anvil_mir_func_t *func, size_t load_at, size_t op_at, size_t store_at, anvil_mir_vreg_t other)
{
    const anvil_mir_instr_t *load = &func->instrs[load_at];
    for (size_t at = load_at + 1; at < store_at; at++) {
        const anvil_mir_instr_t *between = &func->instrs[at];
        if (anvil_mir_op_writes_memory(between->op, between->ir_op) || (at > op_at && between->def == other))
            return false;
        for (size_t u = 0; u < load->num_uses; u++)
            if (between->def == load->uses[u])
                return false;
    }
    return true;
}

/* A general-register value of `func` with one definition and one reader. */
static bool mir_update_single(const anvil_mir_func_t *func, const size_t *defs, const size_t *uses, anvil_mir_vreg_t vreg)
{
    return vreg < func->num_vregs && defs[vreg] == 1 && uses[vreg] == 1 && func->vregs[vreg].reg_class == ANVIL_MIR_REG_GPR &&
           !func->vregs[vreg].has_fixed_reg;
}

bool anvil_mir_fold_memory_updates(anvil_mir_func_t *func, anvil_mir_memory_update_fn has_form, void *user)
{
    if (!func)
        return false;
    if (!has_form || !func->num_instrs || !func->num_vregs)
        return true;
    size_t *defs = calloc(func->num_vregs, sizeof(size_t));
    size_t *def_at = calloc(func->num_vregs, sizeof(size_t));
    size_t *uses = calloc(func->num_vregs, sizeof(size_t));
    bool *dead = calloc(func->num_instrs, sizeof(bool));
    bool ok = defs && def_at && uses && dead;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def < func->num_vregs) {
            defs[instr->def]++;
            def_at[instr->def] = i;
        }
        for (size_t u = 0; u < instr->num_uses; u++)
            if (instr->uses[u] < func->num_vregs)
                uses[instr->uses[u]]++;
    }

    bool changed = false;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        anvil_mir_instr_t *store = &func->instrs[i];
        if (store->op != ANVIL_MIR_OP_STORE || store->memory_update != ANVIL_MIR_OP_INVALID || store->byte_reversed || store->memory_access.is_volatile ||
            !store->num_uses || !mir_update_single(func, defs, uses, store->uses[0]))
            continue;
        anvil_mir_vreg_t value = store->uses[0];
        unsigned bits = func->vregs[value].size_bits;
        /* A narrow update computed wide (C's promotions): the store keeps
         * the low bits of a wider operation on the extended load, which
         * are the narrow operation's on the operands' low bits. */
        size_t op_at = def_at[value], trunc_at = SIZE_MAX;
        if (op_at < i && func->instrs[op_at].op == ANVIL_MIR_OP_TRUNC && func->instrs[op_at].block == store->block &&
            func->instrs[op_at].num_uses == 1 && mir_update_single(func, defs, uses, func->instrs[op_at].uses[0])) {
            trunc_at = op_at;
            op_at = def_at[func->instrs[trunc_at].uses[0]];
            if (op_at >= trunc_at)
                continue;
        }
        const anvil_mir_instr_t *operation = &func->instrs[op_at];
        if (op_at >= i || operation->block != store->block || !mir_updates_memory_by(operation->op) || operation->num_uses != 2 || operation->has_imm)
            continue;
        /* The load on either side of a commutative operation, on the left
         * of a subtract. */
        for (size_t side = 0; side < (anvil_mir_op_commutes(operation->op) ? 2u : 1u); side++) {
            anvil_mir_vreg_t loaded = operation->uses[side], other = operation->uses[1 - side];
            /* `other` lives on to the store: a fixed register might be
             * clobbered in between. */
            if (loaded == other || other >= func->num_vregs || func->vregs[other].has_fixed_reg || !mir_update_single(func, defs, uses, loaded))
                continue;
            size_t load_at = def_at[loaded], extend_at = SIZE_MAX;
            if (trunc_at != SIZE_MAX) {
                const anvil_mir_instr_t *extend = &func->instrs[load_at];
                if ((extend->op != ANVIL_MIR_OP_ZEXT && extend->op != ANVIL_MIR_OP_SEXT) || extend->num_uses != 1 || extend->block != store->block ||
                    load_at >= op_at || func->vregs[other].size_bits <= bits || !mir_update_single(func, defs, uses, extend->uses[0]))
                    continue;
                extend_at = load_at;
                load_at = def_at[extend->uses[0]];
                if (load_at >= extend_at)
                    continue;
            }
            const anvil_mir_instr_t *load = &func->instrs[load_at];
            if (load->op != ANVIL_MIR_OP_LOAD || load_at >= op_at || load->block != store->block || load->memory_access.is_volatile || load->byte_reversed ||
                func->vregs[load->def].size_bits != bits || !mir_same_address(load, store) || !mir_update_window_clear(func, load_at, op_at, i, other))
                continue;
            const anvil_mir_instr_t *source = defs[other] == 1 ? &func->instrs[def_at[other]] : NULL;
            bool constant = source && source->op == ANVIL_MIR_OP_MOV && source->has_imm && source->num_uses == 0;
            int64_t immediate = constant ? anvil_opt_sign_extend((uint64_t)source->imm, bits) : 0;
            anvil_mir_memory_update_t update = {operation->op, (uint16_t)bits, constant, immediate, store->index_scale != 0, store->has_imm ? store->imm : 0};
            if (!has_form(user, &update))
                continue;
            store->memory_update = operation->op;
            if (trunc_at == SIZE_MAX) {
                store->uses[0] = other;
            } else if (constant) {
                /* The truncation becomes the narrow constant; the wide one
                 * goes when the operation was its only reader. */
                anvil_mir_instr_t *narrow = &func->instrs[trunc_at];
                narrow->op = ANVIL_MIR_OP_MOV;
                narrow->num_uses = 0;
                narrow->has_imm = true;
                narrow->imm = immediate;
                if (--uses[other] == 0)
                    dead[def_at[other]] = true;
            } else {
                /* An operand that only extends a value at least as wide
                 * as the update: the truncation reads that value (a copy at
                 * its width) and the extension goes.  The value then lives
                 * on to the truncation: not in a fixed register, as `other`. */
                anvil_mir_instr_t *narrow = &func->instrs[trunc_at];
                const anvil_mir_instr_t *widen = &func->instrs[def_at[other]];
                anvil_mir_vreg_t inner = defs[other] == 1 && uses[other] == 1 && (widen->op == ANVIL_MIR_OP_SEXT || widen->op == ANVIL_MIR_OP_ZEXT) &&
                                                 widen->num_uses == 1
                                             ? widen->uses[0]
                                             : ANVIL_MIR_NO_VREG;
                if (inner < func->num_vregs && defs[inner] == 1 && func->vregs[inner].reg_class == ANVIL_MIR_REG_GPR && !func->vregs[inner].has_fixed_reg &&
                    func->vregs[inner].size_bits >= bits) {
                    dead[def_at[other]] = true;
                    narrow->uses[0] = inner;
                    if (func->vregs[inner].size_bits == bits)
                        narrow->op = ANVIL_MIR_OP_COPY;
                } else {
                    narrow->uses[0] = other;
                }
            }
            dead[load_at] = true;
            dead[op_at] = true;
            if (extend_at != SIZE_MAX)
                dead[extend_at] = true;
            uses[load->def] = 0;
            uses[loaded] = 0;
            uses[operation->def] = 0;
            changed = true;
            break;
        }
    }

    if (ok && changed) {
        size_t kept = 0;
        for (size_t i = 0; i < func->num_instrs; i++) {
            if (dead[i]) {
                free_instr_contents(&func->instrs[i]);
                continue;
            }
            func->instrs[kept++] = func->instrs[i];
        }
        func->num_instrs = kept;
        recompute_block_instr_ranges(func);
        anvil_mir_clear_allocations(func);
    }
    free(defs);
    free(def_at);
    free(uses);
    free(dead);
    return ok;
}

/* ------------------------------------------------------------------
 * Local value numbering over pure MachineIR operations.
 * ------------------------------------------------------------------ */

static bool mir_cse_candidate(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        break;
    default:
        return false;
    }
    if (instr->def == ANVIL_MIR_NO_VREG || instr->num_uses == 0 || instr->num_uses > 2 || func->vregs[instr->def].has_fixed_reg ||
        func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR)
        return false;
    for (size_t u = 0; u < instr->num_uses; u++)
        if (func->vregs[instr->uses[u]].has_fixed_reg)
            return false;
    return true;
}

/* Operands `x` and `y` hold the same value: one vreg, or constants of one
 * value defined earlier in the block (`known`: block + 1 where so). */
static bool mir_cse_same_operand(const anvil_mir_func_t *func, anvil_mir_vreg_t x, anvil_mir_vreg_t y, const size_t *known,
                                 const int64_t *constant, size_t block)
{
    return x == y || (known[x] == block + 1 && known[y] == block + 1 && constant[x] == constant[y] &&
                      func->vregs[x].size_bits == func->vregs[y].size_bits);
}

bool anvil_mir_op_overwrites_first(anvil_mir_opcode_t op)
{
    switch (op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_FDIV:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_FABS:
        return true;
    default:
        return false;
    }
}

size_t anvil_mir_op_address_operand(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_LOAD ? 0 : op == ANVIL_MIR_OP_STORE ? 1 : SIZE_MAX;
}

bool anvil_mir_op_writes_memory(anvil_mir_opcode_t op, anvil_op_t ir_op)
{
    switch (op) {
    case ANVIL_MIR_OP_VECTOR:
        return ir_op == ANVIL_OP_MASKED_STORE;
    case ANVIL_MIR_OP_STORE:
    case ANVIL_MIR_OP_SPILL_STORE:
    case ANVIL_MIR_OP_ATOMIC:
    case ANVIL_MIR_OP_DECIMAL:
    case ANVIL_MIR_OP_VA_START:
    case ANVIL_MIR_OP_CALL:
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        return true;
    default:
        return false;
    }
}

bool anvil_mir_op_commutes(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_MUL || op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR;
}

bool anvil_mir_op_is_compare(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_CMP || (op >= ANVIL_MIR_OP_CMP_EQ && op <= ANVIL_MIR_OP_CMP_UGE);
}

bool anvil_mir_op_is_any_compare(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_FCMP || anvil_mir_op_is_compare(op);
}

bool anvil_mir_op_is_unsigned_compare(anvil_mir_opcode_t op)
{
    return op >= ANVIL_MIR_OP_CMP_ULT && op <= ANVIL_MIR_OP_CMP_UGE;
}

static bool mir_cse_same(const anvil_mir_func_t *func, const anvil_mir_instr_t *a, const anvil_mir_instr_t *b, const size_t *known,
                         const int64_t *constant, size_t block)
{
    if (a->op != b->op || a->num_uses != b->num_uses || a->has_imm != b->has_imm || (a->has_imm && a->imm != b->imm))
        return false;
    const anvil_mir_vreg_info_t *da = &func->vregs[a->def], *db = &func->vregs[b->def];
    if (da->size_bits != db->size_bits || da->is_signed != db->is_signed)
        return false;
    bool same = true;
    for (size_t u = 0; u < a->num_uses && same; u++)
        same = mir_cse_same_operand(func, a->uses[u], b->uses[u], known, constant, block);
    if (!same && a->num_uses == 2 && anvil_mir_op_commutes(a->op))
        same = mir_cse_same_operand(func, a->uses[0], b->uses[1], known, constant, block) &&
               mir_cse_same_operand(func, a->uses[1], b->uses[0], known, constant, block);
    return same;
}

/* A repeated pure computation in a block becomes a copy of the first
 * (coalescing removes it) while neither its operands nor its result have
 * been redefined in between. */
/* `value` (a constant of `from` bits) as the result of a ZEXT, SEXT or
 * TRUNC to `to` bits. */
static int64_t mir_convert_constant(anvil_mir_opcode_t op, int64_t value, uint16_t from, uint16_t to)
{
    uint16_t bits = op == ANVIL_MIR_OP_TRUNC ? to : from;
    return anvil_opt_extend((uint64_t)value, bits, op == ANVIL_MIR_OP_SEXT);
}

bool anvil_mir_local_cse(anvil_mir_func_t *func)
{
    if (!func)
        return false;
    size_t *available = malloc((func->num_instrs ? func->num_instrs : 1) * sizeof(size_t));
    /* Integer constants defined earlier in the block being scanned. */
    size_t *constant_block = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(size_t));
    int64_t *constant = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(int64_t));
    /* A value this scan made a copy of an earlier one, both defined once:
     * later readers in the block read the earlier one, and match what it
     * matches (a[i + 1] and a[i + 2] adding one shared scaled index). */
    size_t *alias_block = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(size_t));
    anvil_mir_vreg_t *alias = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(anvil_mir_vreg_t));
    uint32_t *defs = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(uint32_t));
    if (!available || !constant_block || !constant || !alias_block || !alias || !defs) {
        free(available);
        free(constant_block);
        free(constant);
        free(alias_block);
        free(alias);
        free(defs);
        return false;
    }
    for (size_t i = 0; i < func->num_instrs; i++)
        if (func->instrs[i].def < func->num_vregs && defs[func->instrs[i].def] < 2)
            defs[func->instrs[i].def]++;

    bool changed = false;
    for (size_t block = 0; block < func->num_blocks; block++) {
        size_t count = 0;
        for (size_t i = 0; i < func->num_instrs; i++) {
            anvil_mir_instr_t *instr = &func->instrs[i];
            if (instr->block != (anvil_mir_block_t)block)
                continue;
            for (size_t u = 0; u < instr->num_uses; u++)
                if (instr->uses[u] < func->num_vregs && alias_block[instr->uses[u]] == block + 1) {
                    instr->uses[u] = alias[instr->uses[u]];
                    changed = true;
                }

            /* An extension or truncation of a known constant is that
             * constant, converted (an immediate again for its users). */
            if ((instr->op == ANVIL_MIR_OP_ZEXT || instr->op == ANVIL_MIR_OP_SEXT || instr->op == ANVIL_MIR_OP_TRUNC) && instr->num_uses == 1 &&
                instr->def != ANVIL_MIR_NO_VREG && constant_block[instr->uses[0]] == block + 1 &&
                func->vregs[instr->def].reg_class == ANVIL_MIR_REG_GPR && !func->vregs[instr->def].has_fixed_reg) {
                instr->imm = mir_convert_constant(instr->op, constant[instr->uses[0]], func->vregs[instr->uses[0]].size_bits,
                                                  func->vregs[instr->def].size_bits);
                instr->op = ANVIL_MIR_OP_MOV;
                instr->has_imm = true;
                instr->num_uses = 0;
                changed = true;
            }
            if (instr->def != ANVIL_MIR_NO_VREG) {
                bool known = instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && instr->num_uses == 0 && !instr->symbol &&
                             func->vregs[instr->def].reg_class == ANVIL_MIR_REG_GPR;
                constant_block[instr->def] = known ? block + 1 : 0;
                constant[instr->def] = instr->imm;
            }

            size_t found = SIZE_MAX;
            if (mir_cse_candidate(func, instr))
                for (size_t k = 0; k < count && found == SIZE_MAX; k++)
                    if (mir_cse_same(func, &func->instrs[available[k]], instr, constant_block, constant, block))
                        found = available[k];

            if (found != SIZE_MAX && func->instrs[found].def != instr->def) {
                anvil_mir_vreg_t earlier = func->instrs[found].def;
                instr->op = ANVIL_MIR_OP_COPY;
                instr->uses[0] = earlier;
                instr->num_uses = 1;
                instr->has_imm = false;
                instr->imm = 0;
                changed = true;
                const anvil_mir_vreg_info_t *to = &func->vregs[instr->def], *from = &func->vregs[earlier];
                if (defs[instr->def] == 1 && defs[earlier] == 1 && !to->has_fixed_reg && !to->is_live_in && !from->has_fixed_reg && !from->is_live_in &&
                    to->reg_class == from->reg_class && to->size_bits == from->size_bits) {
                    alias_block[instr->def] = block + 1;
                    alias[instr->def] = earlier;
                }
            }

            /* This definition invalidates what read or produced it. */
            if (instr->def != ANVIL_MIR_NO_VREG) {
                size_t kept = 0;
                for (size_t k = 0; k < count; k++) {
                    const anvil_mir_instr_t *entry = &func->instrs[available[k]];
                    bool stale = entry->def == instr->def;
                    for (size_t u = 0; u < entry->num_uses && !stale; u++)
                        stale = entry->uses[u] == instr->def;
                    if (!stale)
                        available[kept++] = available[k];
                }
                count = kept;
            }
            if (found == SIZE_MAX && instr->op != ANVIL_MIR_OP_COPY && mir_cse_candidate(func, instr)) {
                bool self_reading = false;
                for (size_t u = 0; u < instr->num_uses; u++)
                    self_reading |= instr->uses[u] == instr->def;
                if (!self_reading)
                    available[count++] = i;
            }
        }
    }

    free(constant_block);
    free(constant);
    free(available);
    free(alias_block);
    free(alias);
    free(defs);
    if (changed)
        anvil_mir_clear_allocations(func);
    return true;
}

/* ------------------------------------------------------------------
 * Branch-target duplication (rotates top-tested loops).
 * ------------------------------------------------------------------ */

/* Instructions a test block may contain to be copied into its latches.  A
 * copy replaces the jump to the original, so every path still executes the
 * test exactly once: memory accesses (a `while (*p)` or `do *d = *s;
 * while (...)` test) qualify like any computation. */
static bool mir_duplicable(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_MIR_OP_STORE:
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_MOV:
    case ANVIL_MIR_OP_COPY:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_CMP:
    case ANVIL_MIR_OP_CMP_EQ:
    case ANVIL_MIR_OP_CMP_NE:
    case ANVIL_MIR_OP_CMP_LT:
    case ANVIL_MIR_OP_CMP_LE:
    case ANVIL_MIR_OP_CMP_GT:
    case ANVIL_MIR_OP_CMP_GE:
    case ANVIL_MIR_OP_CMP_ULT:
    case ANVIL_MIR_OP_CMP_ULE:
    case ANVIL_MIR_OP_CMP_UGT:
    case ANVIL_MIR_OP_CMP_UGE:
        break;
    default:
        return false;
    }
    if ((instr->op == ANVIL_MIR_OP_STORE) != (instr->def == ANVIL_MIR_NO_VREG) ||
        (instr->def != ANVIL_MIR_NO_VREG && func->vregs[instr->def].has_fixed_reg) || instr->symbol)
        return false;
    for (size_t u = 0; u < instr->num_uses; u++)
        if (func->vregs[instr->uses[u]].has_fixed_reg)
            return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        if (instr->clobbers[c])
            return false;
    return true;
}

/* Gives block b the number renumber[b] (a permutation), then sorts the
 * instructions by block, keeping the allocation.  On allocation failure the
 * function is as it was. */
static bool mir_renumber_blocks(anvil_mir_func_t *func, const anvil_mir_block_t *renumber)
{
    size_t count = func->num_blocks;
    anvil_mir_block_data_t *blocks = anvil_mir_calloc(func, count, sizeof(*blocks));
    size_t *start = anvil_mir_calloc(func, count + 1, sizeof(*start));
    anvil_mir_instr_t *ordered = anvil_mir_calloc(func, func->num_instrs ? func->num_instrs : 1, sizeof(*ordered));
    if (!blocks || !start || !ordered) {
        free(blocks);
        free(start);
        free(ordered);
        return false;
    }
    bool identity = true;
    for (size_t b = 0; b < count; b++)
        identity &= renumber[b] == b;

    if (!identity) {
        for (size_t b = 0; b < count; b++)
            blocks[renumber[b]] = func->blocks[b];
        memcpy(func->blocks, blocks, count * sizeof(*blocks));
        for (size_t i = 0; i < func->num_instrs; i++) {
            anvil_mir_instr_t *instr = &func->instrs[i];
            if (mir_valid_block(func, instr->block))
                instr->block = renumber[instr->block];
            if (instr->true_block != ANVIL_MIR_NO_BLOCK)
                instr->true_block = renumber[instr->true_block];
            if (instr->false_block != ANVIL_MIR_NO_BLOCK)
                instr->false_block = renumber[instr->false_block];
        }
        if (mir_valid_block(func, func->current_block))
            func->current_block = renumber[func->current_block];
        if (mir_valid_block(func, func->frame_block))
            func->frame_block = renumber[func->frame_block];
    }
    free(blocks);

    /* Instructions in block order too (a stable sort: each block keeps its
     * own order), so array positions follow the layout: passes that add
     * instructions to a block append them at the end of the array. */
    bool sorted = true;
    for (size_t i = 1; i < func->num_instrs && sorted; i++)
        sorted = func->instrs[i - 1].block <= func->instrs[i].block;
    if (sorted) {
        free(start);
        free(ordered);
        return true;
    }
    for (size_t i = 0; i < func->num_instrs; i++)
        start[(mir_valid_block(func, func->instrs[i].block) ? func->instrs[i].block : count - 1) + 1]++;
    for (size_t b = 0; b < count; b++)
        start[b + 1] += start[b];
    for (size_t i = 0; i < func->num_instrs; i++) {
        size_t b = mir_valid_block(func, func->instrs[i].block) ? func->instrs[i].block : count - 1;
        ordered[start[b]++] = func->instrs[i];
    }
    memcpy(func->instrs, ordered, func->num_instrs * sizeof(*ordered));
    free(ordered);
    free(start);
    recompute_block_instr_ranges(func);
    return true;
}

/* anvil_mir_order_blocks keeping the allocation: only the block numbers
 * change. */
static bool mir_reorder_blocks(anvil_mir_func_t *func)
{
    if (!func || func->num_blocks < 2)
        return func != NULL;
    size_t count = func->num_blocks;
    anvil_mir_block_t *renumber = anvil_mir_calloc(func, count, sizeof(*renumber));
    if (!renumber)
        return false;

    /* Blocks with instructions in order of their first one, then empty
     * blocks in their old order; the entry stays first. */
    for (size_t b = 0; b < count; b++)
        renumber[b] = ANVIL_MIR_NO_BLOCK;
    size_t next = 0;
    renumber[0] = (anvil_mir_block_t)next++;
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_block_t block = func->instrs[i].block;
        if (mir_valid_block(func, block) && renumber[block] == ANVIL_MIR_NO_BLOCK)
            renumber[block] = (anvil_mir_block_t)next++;
    }
    for (size_t b = 0; b < count; b++)
        if (renumber[b] == ANVIL_MIR_NO_BLOCK)
            renumber[b] = (anvil_mir_block_t)next++;
    bool ok = mir_renumber_blocks(func, renumber);
    free(renumber);
    return ok;
}

/* Block placement (doc/BACKENDS.md, "Block placement"): chains of blocks
 * joined along their most frequent edges, a branch's likely successor
 * after it, the rarely run chains last. */
typedef struct {
    size_t from, to;
    uint64_t weight;
    size_t entries; /* the branches naming where `to` arrives (anvil_mir_block_forwards) */
    bool next;      /* `to` follows `from` in the incoming order */
    size_t leaves;  /* the outermost loop the edge leaves (SIZE_MAX: none) */
    bool skipped;   /* `from` is a block the printers skip */
} mir_place_edge_t;

/* Heaviest first.  Among equally heavy edges, one falling through in the
 * incoming order first, so that order stays where nothing says better.
 * Then one to a block with fewer entries: of a triangle A -> B -> C,
 * A -> C, the edge to B joins before the one to C, and B then falls into
 * C.  Then one from a printed block: a skipped block between A and C makes
 * no fall-through of its own, so B's edge to C joins first. */
static int mir_place_edge_order(const void *a, const void *b)
{
    const mir_place_edge_t *x = a, *y = b;
    if (x->weight != y->weight)
        return x->weight > y->weight ? -1 : 1;
    if (x->next != y->next)
        return x->next ? -1 : 1;
    if (x->entries != y->entries)
        return x->entries < y->entries ? -1 : 1;
    if (x->skipped != y->skipped)
        return x->skipped ? 1 : -1;
    if (x->from != y->from)
        return x->from < y->from ? -1 : 1;
    return x->to < y->to ? -1 : x->to > y->to;
}

/* Chains as sets: a joined chain keeps the label of the larger one, so a
 * block is relabelled O(log n) times. */
typedef struct {
    size_t *chain; /* per block: its chain's label */
    size_t *next;  /* per block: the block after it in its chain (SIZE_MAX: the tail) */
    size_t *head;  /* per label */
    size_t *tail;  /* per label */
    size_t *size;  /* per label */
} mir_chains_t;

static bool mir_chain_is_head(const mir_chains_t *chains, size_t block)
{
    return chains->head[chains->chain[block]] == block;
}

static void mir_chain_join(mir_chains_t *chains, size_t from, size_t to)
{
    size_t first = chains->chain[from], second = chains->chain[to];
    size_t head = chains->head[first], tail = chains->tail[second];
    chains->next[chains->tail[first]] = chains->head[second];
    size_t kept = chains->size[first] >= chains->size[second] ? first : second;
    size_t moved = kept == first ? second : first;
    size_t at = chains->head[moved];
    for (size_t steps = chains->size[moved]; steps--; at = chains->next[at])
        chains->chain[at] = kept;
    chains->head[kept] = head;
    chains->tail[kept] = tail;
    chains->size[kept] += chains->size[moved];
}

/* Whether the BR_COND at `index` goes either way as often: no probability
 * known, or a coin flip. */
static bool mir_branch_even(const anvil_mir_func_t *func, size_t index)
{
    return func->instrs[index].op == ANVIL_MIR_OP_BR_COND && anvil_mir_branch_probability(func, index) == ANVIL_PROB_ONE / 2;
}

/* Placement's block weights: the frequencies, except that an even branch
 * sends its block's whole weight down both edges and a block weighs its
 * heaviest entry rather than their sum (a loop's header, and the entry,
 * their frequency).  Blocks then weigh differently only where some
 * probability says so: those only coin flips tell apart tie, and keep
 * their order.  NULL without memory. */
static uint64_t *mir_layout_weights(const anvil_mir_func_t *func, const anvil_mir_natural_loops_t *loops, const size_t *lasts, const uint64_t *frequency)
{
    uint64_t *weight = anvil_mir_calloc(func, func->num_blocks, sizeof(*weight));
    for (size_t rank = 0; weight && rank < loops->dom.reachable; rank++) {
        size_t b = loops->dom.rpo[rank];
        if (b == 0 || loops->loops.loop_of_header[b] != SIZE_MAX)
            weight[b] = frequency[b];
        const anvil_mir_instr_t *last = lasts[b] != SIZE_MAX ? &func->instrs[lasts[b]] : NULL;
        if (!last || last->op == ANVIL_MIR_OP_RET)
            continue;
        const anvil_mir_block_t targets[] = {last->true_block, last->false_block};
        for (size_t side = 0; side < 2; side++) {
            size_t to = targets[side];
            if (!mir_valid_block(func, targets[side]))
                continue;
            size_t headed = loops->loops.loop_of_header[to];
            if (headed != SIZE_MAX && anvil_loop_contains(&loops->loops, headed, b))
                continue;
            uint64_t share = mir_branch_even(func, lasts[b]) ? weight[b]
                                                              : anvil_frequency_scale(weight[b], anvil_mir_successor_probability(func, lasts[b], side), ANVIL_PROB_BITS);
            if (share > weight[to])
                weight[to] = share;
        }
    }
    return weight;
}

bool anvil_mir_place_blocks(anvil_mir_func_t *func)
{
    if (!func)
        return false;
    size_t blocks = func->num_blocks, fixed = func->frame_block;
    if (blocks < 3 || fixed + 2 > blocks)
        return true;
    size_t *lasts = anvil_mir_calloc(func, blocks, sizeof(*lasts));
    size_t *references = anvil_mir_calloc(func, blocks, sizeof(*references));
    if (!lasts || !references) {
        free(lasts);
        free(references);
        return false;
    }
    mir_block_lasts(func, lasts);
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (mir_valid_block(func, instr->true_block))
            references[instr->true_block]++;
        if (mir_valid_block(func, instr->false_block))
            references[instr->false_block]++;
    }
    /* A block falling into the next one (no branch or return at its end),
     * or an empty one something branches to, keeps the order as it is. */
    bool movable = true;
    for (size_t b = fixed; b < blocks && movable; b++)
        movable = lasts[b] != SIZE_MAX ? mir_op_is_terminator(func->instrs[lasts[b]].op) : !references[b];
    if (!movable) {
        free(lasts);
        free(references);
        return true;
    }

    anvil_mir_natural_loops_t loops;
    if (!anvil_mir_loops_build(func, &loops)) {
        free(lasts);
        free(references);
        return false;
    }
    uint64_t *frequency = anvil_mir_block_frequencies(func, &loops);
    uint64_t *layout = frequency ? mir_layout_weights(func, &loops, lasts, frequency) : NULL;
    size_t num_edges = 0;
    for (size_t b = fixed; b < blocks; b++)
        num_edges += lasts[b] != SIZE_MAX && func->instrs[lasts[b]].op == ANVIL_MIR_OP_BR_COND ? 2 : 1;
    mir_place_edge_t *edges = anvil_mir_calloc(func, num_edges, sizeof(*edges));
    bool *cold = anvil_mir_calloc(func, blocks, sizeof(*cold));
    mir_chains_t chains = {anvil_mir_calloc(func, blocks, sizeof(size_t)), anvil_mir_calloc(func, blocks, sizeof(size_t)),
                           anvil_mir_calloc(func, blocks, sizeof(size_t)), anvil_mir_calloc(func, blocks, sizeof(size_t)),
                           anvil_mir_calloc(func, blocks, sizeof(size_t))};
    anvil_mir_block_t *renumber = anvil_mir_calloc(func, blocks, sizeof(*renumber));
    anvil_mir_block_t *forward = anvil_mir_calloc(func, blocks, sizeof(*forward));
    bool *placed = anvil_mir_calloc(func, blocks, sizeof(*placed));
    bool ok = layout && edges && cold && chains.chain && chains.next && chains.head && chains.tail && chains.size && renumber && forward && placed &&
              anvil_mir_block_forwards(func, forward);
    if (ok) {
        uint64_t entry = frequency[0] ? frequency[0] : 1;
        for (size_t b = 0; b < blocks; b++) {
            cold[b] = func->blocks[b].cold || lasts[b] == SIZE_MAX || frequency[b] <= entry / ANVIL_FREQ_COLD_RATIO;
            chains.chain[b] = b;
            chains.next[b] = SIZE_MAX;
            chains.head[b] = b;
            chains.tail[b] = b;
            chains.size[b] = 1;
        }
        num_edges = 0;
        size_t deepest = 0;
        for (size_t b = fixed; b < blocks; b++) {
            const anvil_mir_instr_t *last = lasts[b] != SIZE_MAX ? &func->instrs[lasts[b]] : NULL;
            if (!last || last->op == ANVIL_MIR_OP_RET)
                continue;
            const anvil_mir_block_t targets[] = {last->true_block, last->false_block};
            for (size_t side = 0; side < 2; side++) {
                size_t to = targets[side];
                /* The frame block heads the placed blocks, the ones before it stay. */
                if (to == ANVIL_MIR_NO_BLOCK || to <= fixed || to == b)
                    continue;
                /* A loop's header tops its chain, unless a latch only jumps
                 * back to it: a conditional latch stays at the bottom. */
                size_t headed = loops.loops.loop_of_header[to];
                if (last->op == ANVIL_MIR_OP_BR_COND && headed != SIZE_MAX && anvil_loop_contains(&loops.loops, headed, b))
                    continue;
                /* A branch going either way as often (nothing known, or a
                 * coin flip) keeps the order it has: only its edge to the
                 * next block joins. */
                bool even = mir_branch_even(func, lasts[b]);
                if (even && to != b + 1)
                    continue;
                size_t leaves = SIZE_MAX;
                for (size_t loop = loops.loops.innermost[b]; loop != SIZE_MAX && !anvil_loop_contains(&loops.loops, loop, to);
                     loop = loops.loops.loops[loop].parent)
                    leaves = loop;
                if (leaves != SIZE_MAX && loops.loops.loops[leaves].depth > deepest)
                    deepest = loops.loops.loops[leaves].depth;
                uint64_t weight = even ? layout[b] : anvil_frequency_scale(layout[b], anvil_mir_successor_probability(func, lasts[b], side), ANVIL_PROB_BITS);
                edges[num_edges++] = (mir_place_edge_t){b, to, weight, references[forward[to]], to == b + 1, leaves, forward[b] != b};
            }
        }
        qsort(edges, num_edges, sizeof(*edges), mir_place_edge_order);
        /* Edges within loops (and outside every loop) first.  Then the
         * edges leaving loops, the innermost loops' first, each once its
         * loop's chains are final (no edge within it is left): from the
         * tail of the chain holding the loop's header, so an exit never
         * splits a loop.  A rarely run block and one that is not never
         * join: either would carry the other to its chain's place. */
        for (size_t round = 0; round <= deepest; round++) {
            size_t depth = round ? deepest + 1 - round : 0;
            for (size_t e = 0; e < num_edges; e++) {
                const mir_place_edge_t *edge = &edges[e];
                size_t label = chains.chain[edge->from];
                if ((edge->leaves == SIZE_MAX ? 0 : loops.loops.loops[edge->leaves].depth) != depth || chains.tail[label] != edge->from ||
                    !mir_chain_is_head(&chains, edge->to) || label == chains.chain[edge->to] || cold[edge->to] != cold[edge->from])
                    continue;
                if (edge->leaves != SIZE_MAX && chains.chain[loops.loops.loops[edge->leaves].header] != label)
                    continue;
                mir_chain_join(&chains, edge->from, edge->to);
            }
        }
        /* The fixed blocks, the frame block's chain, then the other chains
         * in their heads' order, the rarely run ones after the rest. */
        size_t next = 0;
        for (size_t b = 0; b < fixed; b++) {
            renumber[b] = (anvil_mir_block_t)next++;
            placed[b] = true;
        }
        for (int rare = 0; rare < 2; rare++) {
            for (size_t head = fixed; head < blocks; head++) {
                if (placed[head] || !mir_chain_is_head(&chains, head) || (head != fixed && cold[head] != (rare == 1)))
                    continue;
                for (size_t at = head; at != SIZE_MAX; at = chains.next[at]) {
                    renumber[at] = (anvil_mir_block_t)next++;
                    placed[at] = true;
                }
            }
        }
        ok = next == blocks && mir_renumber_blocks(func, renumber);
    }
    free(lasts);
    free(references);
    free(frequency);
    free(layout);
    free(edges);
    free(cold);
    free(chains.chain);
    free(chains.next);
    free(chains.head);
    free(chains.tail);
    free(chains.size);
    free(renumber);
    free(forward);
    free(placed);
    anvil_mir_loops_destroy(&loops);
    return ok;
}

bool anvil_mir_order_blocks(anvil_mir_func_t *func)
{
    if (!mir_reorder_blocks(func))
        return false;
    anvil_mir_clear_allocations(func);
    return true;
}

/* A block ending in an unconditional branch to a small test block (a few
 * pure instructions and a conditional branch) gets a copy of that block
 * instead of the jump, as long as the test block keeps another incoming
 * branch: the latch of a top-tested loop then branches back by itself. Values the test block defines and uses only internally get
 * fresh registers in the copy, so each compare keeps a single use. */
bool anvil_mir_duplicate_branch_targets(anvil_mir_func_t *func, size_t max_instrs)
{
    if (!func)
        return false;
    if (func->num_blocks < 2 || !func->num_instrs || max_instrs == 0)
        return true;

    /* Per block: its instructions (array order), when it qualifies.  The
     * size limit counts what a copy costs: immediate MOVs (constants the
     * printers mostly fold into their users) count nothing, up to as many
     * again as the limit. */
    size_t capacity = 2 * max_instrs + 1;
    size_t *members = malloc(func->num_blocks * capacity * sizeof(size_t));
    size_t *member_count = calloc(func->num_blocks, sizeof(size_t));
    size_t *member_cost = calloc(func->num_blocks, sizeof(size_t));
    bool *candidate = calloc(func->num_blocks, sizeof(bool));
    size_t *uses = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(size_t));
    size_t *latches = malloc(func->num_blocks * sizeof(size_t));
    bool ok = members && member_count && member_cost && candidate && uses && latches;
    for (size_t b = 0; ok && b < func->num_blocks; b++)
        candidate[b] = true;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        size_t b = instr->block;
        for (size_t u = 0; u < instr->num_uses; u++)
            uses[instr->uses[u]]++;
        if (!candidate[b])
            continue;
        member_cost[b] += !(instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && instr->num_uses == 0);
        if (member_cost[b] > max_instrs + 1 || member_count[b] == capacity) {
            candidate[b] = false;
            continue;
        }
        members[b * capacity + member_count[b]++] = i;
    }

    size_t num_latches = 0;
    for (size_t b = 1; ok && b < func->num_blocks; b++) {
        size_t n = member_count[b];
        if (!candidate[b] || n == 0) {
            candidate[b] = false;
            continue;
        }
        const anvil_mir_instr_t *last = &func->instrs[members[b * capacity + n - 1]];
        bool shape = last->op == ANVIL_MIR_OP_BR_COND && last->true_block != (anvil_mir_block_t)b && last->false_block != (anvil_mir_block_t)b;
        for (size_t k = 0; shape && k + 1 < n; k++)
            shape = mir_duplicable(func, &func->instrs[members[b * capacity + k]]);
        candidate[b] = shape;
    }
    candidate[0] = false;   /* the entry block keeps its single copy */
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op == ANVIL_MIR_OP_BR && instr->true_block < func->num_blocks && candidate[instr->true_block] &&
            instr->true_block != instr->block)
            latches[num_latches++] = i;
    }

    /* A test block keeps at least one incoming branch (else it would
     * become unreachable). */
    size_t *edges = ok && num_latches ? calloc(func->num_blocks, sizeof(size_t)) : NULL;
    size_t *replaced = ok && num_latches ? calloc(func->num_blocks, sizeof(size_t)) : NULL;
    ok = ok && (!num_latches || (edges && replaced));
    for (size_t i = 0; ok && num_latches && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if ((instr->op == ANVIL_MIR_OP_BR || instr->op == ANVIL_MIR_OP_BR_COND) && instr->true_block < func->num_blocks)
            edges[instr->true_block]++;
        if (instr->op == ANVIL_MIR_OP_BR_COND && instr->false_block < func->num_blocks)
            edges[instr->false_block]++;
    }
    for (size_t l = 0; ok && l < num_latches; l++)
        replaced[func->instrs[latches[l]].true_block]++;
    /* When every edge would be replaced, the earliest jump (the loop
     * entry, laid out first) keeps branching to the test. */
    size_t kept_latches = 0;
    for (size_t l = 0; ok && l < num_latches; l++) {
        size_t target = func->instrs[latches[l]].true_block;
        if (replaced[target] == edges[target]) {
            edges[target]++;   /* this edge now stays */
            continue;
        }
        latches[kept_latches++] = latches[l];
    }
    num_latches = ok ? kept_latches : 0;
    free(edges);
    free(replaced);

    size_t added = 0;
    for (size_t l = 0; ok && l < num_latches; l++)
        added += member_count[func->instrs[latches[l]].true_block] - 1;
    anvil_mir_instr_t *rebuilt = ok && num_latches ? calloc(func->num_instrs + added, sizeof(*rebuilt)) : NULL;
    bool *is_copy = ok && num_latches ? calloc(func->num_instrs + added, sizeof(bool)) : NULL;
    ok = ok && (!num_latches || (rebuilt && is_copy));

    size_t count = 0;
    bool changed = false;
    if (ok && num_latches) {
        /* Instructions keep their order; each latch's jump becomes the copy. */
        size_t next_latch = 0;
        for (size_t i = 0; ok && i < func->num_instrs; i++) {
            if (next_latch < num_latches && latches[next_latch] == i) {
                next_latch++;
                const anvil_mir_instr_t *jump = &func->instrs[i];
                size_t target = jump->true_block, n = member_count[target];
                anvil_mir_vreg_t renamed_from[16], renamed_to[16];
                size_t num_renamed = 0;
                for (size_t k = 0; ok && k < n; k++) {
                    const anvil_mir_instr_t *src = &func->instrs[members[target * capacity + k]];
                    anvil_mir_instr_t copy;
                    if (!clone_instr_for_materialization(src, &copy)) {
                        ok = false;
                        break;
                    }
                    copy.block = jump->block;
                    /* A location names an address within one run of the
                     * IR block; the copy runs where the loop has moved on. */
                    copy.memory_location = NULL;
                    copy.memory_bytes = 0;
                    for (size_t u = 0; u < copy.num_uses; u++)
                        for (size_t r = 0; r < num_renamed; r++)
                            if (copy.uses[u] == renamed_from[r])
                                copy.uses[u] = renamed_to[r];
                    /* A temporary whose every use is inside the test block. */
                    if (copy.def != ANVIL_MIR_NO_VREG && num_renamed < 16) {
                        size_t inside = 0;
                        for (size_t q = k + 1; q < n; q++) {
                            const anvil_mir_instr_t *later = &func->instrs[members[target * capacity + q]];
                            for (size_t u = 0; u < later->num_uses; u++)
                                inside += later->uses[u] == src->def;
                        }
                        if (inside && inside == uses[src->def]) {
                            anvil_mir_vreg_info_t info = func->vregs[src->def];
                            anvil_mir_vreg_t fresh = anvil_mir_add_vreg_typed(func, info.reg_class, info.size_bits, info.is_signed);
                            if (fresh == ANVIL_MIR_NO_VREG) {
                                free_instr_contents(&copy);
                                ok = false;
                                break;
                            }
                            func->vregs[fresh].narrow = info.narrow;
                            renamed_from[num_renamed] = src->def;
                            renamed_to[num_renamed++] = fresh;
                            copy.def = fresh;
                        }
                    }
                    is_copy[count] = true;
                    rebuilt[count++] = copy;
                }
                changed = true;
                continue;
            }
            rebuilt[count++] = func->instrs[i];
        }
    }

    if (ok && changed) {
        /* The replaced jumps are the only originals not carried over. */
        for (size_t l = 0; l < num_latches; l++)
            free_instr_contents(&func->instrs[latches[l]]);
        free(func->instrs);
        func->instrs = rebuilt;
        func->num_instrs = count;
        func->cap_instrs = func->num_instrs + added;
        recompute_block_instr_ranges(func);
        anvil_mir_clear_allocations(func);
    } else {
        for (size_t k = 0; rebuilt && k < count; k++)
            if (is_copy[k])
                free_instr_contents(&rebuilt[k]);
        free(rebuilt);
    }
    free(is_copy);
    free(members);
    free(member_count);
    free(member_cost);
    free(candidate);
    free(uses);
    free(latches);
    return ok;
}

bool anvil_mir_set_instr_fcmp_pred(anvil_mir_func_t *func, size_t index, anvil_fcmp_pred_t predicate)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_VECTOR || func->instrs[index].ir_op != ANVIL_OP_FCMP ||
        (unsigned)predicate > (unsigned)ANVIL_FCMP_TRUE)
        return false;
    func->instrs[index].fcmp_pred = predicate;
    return true;
}

bool anvil_mir_set_instr_widening(anvil_mir_func_t *func, size_t index, unsigned ratio)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_VECTOR || (ratio != 2 && ratio != 4 && ratio != 8))
        return false;
    func->instrs[index].widening = (uint8_t)ratio;
    return true;
}

bool anvil_mir_set_instr_no_zero_case(anvil_mir_func_t *func, size_t index, bool no_zero_case)
{
    if (!func || index >= func->num_instrs || !mir_leaves_zero_count(&func->instrs[index]))
        return false;
    func->instrs[index].no_zero_case = no_zero_case;
    return true;
}

bool anvil_mir_set_instr_byte_reversed(anvil_mir_func_t *func, size_t index, bool reversed)
{
    if (!func || index >= func->num_instrs || (func->instrs[index].op != ANVIL_MIR_OP_LOAD && func->instrs[index].op != ANVIL_MIR_OP_STORE))
        return false;
    func->instrs[index].byte_reversed = reversed;
    return true;
}

bool anvil_mir_set_instr_tail(anvil_mir_func_t *func, size_t index)
{
    if (!func || index >= func->num_instrs)
        return false;
    anvil_mir_instr_t *instr = &func->instrs[index];
    if ((instr->op != ANVIL_MIR_OP_CALL || instr->def != ANVIL_MIR_NO_VREG) && instr->op != ANVIL_MIR_OP_CALL_STACK_ARG)
        return false;
    instr->tail = true;
    func->writes_incoming_args |= instr->op == ANVIL_MIR_OP_CALL_STACK_ARG;
    return true;
}

bool anvil_mir_set_instr_vector_shape(anvil_mir_func_t *func, size_t index, anvil_vector_shape_t shape)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_VECTOR ||
        (shape != ANVIL_VECTOR_SHAPE_WIDEN_LOW && shape != ANVIL_VECTOR_SHAPE_WIDEN_HIGH && shape != ANVIL_VECTOR_SHAPE_NARROW))
        return false;
    func->instrs[index].vector_shape = (uint8_t)shape;
    return true;
}

bool anvil_mir_set_instr_symbol_got(anvil_mir_func_t *func, size_t index, bool got)
{
    if (!func || index >= func->num_instrs || !func->instrs[index].symbol)
        return false;
    func->instrs[index].symbol_got = got;
    return true;
}

bool anvil_mir_set_instr_symbol_align(anvil_mir_func_t *func, size_t index, uint32_t align)
{
    if (!func || index >= func->num_instrs || func->instrs[index].op != ANVIL_MIR_OP_SYMBOL_ADDR || (align & (align - 1)))
        return false;
    func->instrs[index].symbol_align = align;
    return true;
}

/* ------------------------------------------------------------------
 * Loop-invariant constants out of loops.
 * ------------------------------------------------------------------ */

/* A pure integer operation a loop may compute once before it. */
static bool mir_hoistable_operation(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
        break;
    default:
        return false;
    }
    if (instr->def == ANVIL_MIR_NO_VREG || !instr->num_uses || instr->symbol || instr->index_scale ||
        func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR)
        return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        if (instr->clobbers[c] || instr->scratch[c])
            return false;
    return true;
}

/* hoist_to: a constant merged into an earlier one hoisted alike. */
#define MIR_HOIST_MERGED (SIZE_MAX - 1)

/* Whether every operand of `instr` is defined only outside natural loop
 * `loop` headed by `h` (wherever its blocks are laid out), and not by the
 * compare a hoisted copy goes ahead of (`insert_at`), or by an instruction
 * before it that leaves for the same loop's predecessors (`hoist_to`,
 * `inner`: an invariant of hoisted constants follows them in one round). */
static bool mir_operands_outside(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, const size_t *def_offsets, const size_t *def_at,
                                 const size_t *hoist_to, const size_t *inner, const size_t *insert_at, const anvil_mir_natural_loops_t *loops,
                                 size_t loop, size_t h)
{
    for (size_t u = 0; u < instr->num_uses; u++) {
        anvil_mir_vreg_t use = instr->uses[u];
        if (use >= func->num_vregs || func->vregs[use].has_fixed_reg)
            return false;
        for (size_t k = def_offsets[use]; k < def_offsets[use + 1]; k++) {
            size_t at = def_at[k], block = func->instrs[at].block;
            bool leaves = at < (size_t)(instr - func->instrs) && (hoist_to[at] == h || (hoist_to[at] == MIR_HOIST_MERGED && inner[block] == h));
            if ((anvil_loop_contains(&loops->loops, loop, block) || insert_at[block] == at) && !leaves)
                return false;
        }
    }
    return true;
}

/* Whether two constants, symbol or frame slot addresses put the same value
 * in registers of one kind. */
static bool mir_same_materialized(const anvil_mir_func_t *func, const anvil_mir_instr_t *a, const anvil_mir_instr_t *b)
{
    const anvil_mir_vreg_info_t *x = &func->vregs[a->def], *y = &func->vregs[b->def];
    bool same_symbol = a->symbol ? b->symbol && strcmp(a->symbol, b->symbol) == 0 && a->symbol_got == b->symbol_got : !b->symbol;
    return a->op == b->op && same_symbol && (a->has_imm ? a->imm : 0) == (b->has_imm ? b->imm : 0) && a->frame_slot == b->frame_slot &&
           x->reg_class == y->reg_class && x->size_bits == y->size_bits && x->is_signed == y->is_signed;
}

/* Whether `instr` is a call to the passes keeping frame addresses out of
 * registers across calls (anvil_mir_materialize_frame_addresses and the
 * hoisting below): it changes general registers it does not define, as the
 * printer's annotations leave them (anvil_mir_set_instr_clobbers). */
static bool mir_changes_general_registers(const anvil_mir_instr_t *instr)
{
    return instr->clobbers[ANVIL_MIR_REG_GPR] != 0;
}

/* One round: each MOV of an `expensive` constant (NULL: of any constant
 * printed into a register, one not registerless, and a frame slot's
 * address in a loop without calls (mir_changes_general_registers), where
 * it is not recomputed: see anvil_mir_materialize_frame_addresses) whose
 * value has no other definition, inside the innermost hot natural loop
 * around it, moves to the end of the loop's outside predecessors (ahead of
 * a compare feeding their branch), which run before every block of the
 * loop.  Constants hoisted to one loop alike are one: the later ones'
 * readers read the first. */
static bool mir_hoist_constants_once(anvil_mir_func_t *func, anvil_mir_expensive_constant_fn expensive, void *user, bool *changed)
{
    size_t blocks = func->num_blocks;
    anvil_mir_natural_loops_t loops;
    bool built = anvil_mir_loops_build(func, &loops);
    /* Per block, the header of its innermost hot loop. */
    size_t *inner = malloc(blocks * sizeof(size_t));
    size_t *insert_at = malloc(blocks * sizeof(size_t));
    size_t *defs = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(size_t));
    size_t *hoist_to = malloc((func->num_instrs ? func->num_instrs : 1) * sizeof(size_t));
    anvil_mir_vreg_t *renamed = malloc((func->num_vregs ? func->num_vregs : 1) * sizeof(anvil_mir_vreg_t));
    const anvil_mir_instr_t *same = NULL;
    /* Each value's definitions (instruction indexes), for invariants. */
    size_t *def_offsets = expensive ? NULL : calloc(func->num_vregs + 1, sizeof(size_t));
    size_t *def_at = expensive ? NULL : malloc((func->num_instrs ? func->num_instrs : 1) * sizeof(size_t));
    bool ok = built && inner && insert_at && defs && hoist_to && renamed && (expensive || (def_offsets && def_at));
    for (size_t i = 0; ok && !expensive && i < func->num_instrs; i++)
        if (func->instrs[i].def != ANVIL_MIR_NO_VREG && func->instrs[i].def < func->num_vregs)
            def_offsets[func->instrs[i].def + 1]++;
    for (size_t v = 0; ok && !expensive && v < func->num_vregs; v++)
        def_offsets[v + 1] += def_offsets[v];
    size_t *fill = ok && !expensive ? calloc(func->num_vregs ? func->num_vregs : 1, sizeof(size_t)) : NULL;
    if (ok && !expensive && !fill)
        ok = false;
    for (size_t i = 0; fill && i < func->num_instrs; i++) {
        anvil_mir_vreg_t d = func->instrs[i].def;
        if (d != ANVIL_MIR_NO_VREG && d < func->num_vregs)
            def_at[def_offsets[d] + fill[d]++] = i;
    }
    free(fill);
    for (size_t v = 0; ok && v < func->num_vregs; v++)
        renamed[v] = ANVIL_MIR_NO_VREG;
    for (size_t b = 0; ok && b < blocks; b++)
        insert_at[b] = SIZE_MAX;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        hoist_to[i] = SIZE_MAX;
        if (func->instrs[i].def != ANVIL_MIR_NO_VREG)
            defs[func->instrs[i].def]++;
    }
    for (size_t b = 0; ok && b < blocks; b++) {
        size_t loop = anvil_mir_hot_loop_of(&loops, b);
        inner[b] = loop == SIZE_MAX ? SIZE_MAX : loops.loops.loops[loop].header;
    }
    /* The loops with a call. */
    bool *calls = ok && !expensive ? calloc(loops.loops.count ? loops.loops.count : 1, sizeof(*calls)) : NULL;
    ok = ok && (expensive || calls);
    for (size_t i = 0; calls && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        size_t loop = mir_changes_general_registers(instr) && mir_valid_block(func, instr->block) ? loops.loops.innermost[instr->block] : SIZE_MAX;
        for (; loop != SIZE_MAX && !calls[loop]; loop = loops.loops.loops[loop].parent)
            calls[loop] = true;
    }
    /* Where a block's hoisted constants go: before its terminator, or
     * before the compare that feeds it.  A block's instructions need not
     * be contiguous: its last two are found by their block. */
    size_t *last_of = ok ? malloc(blocks * sizeof(size_t)) : NULL;
    size_t *before_last = ok ? malloc(blocks * sizeof(size_t)) : NULL;
    ok = ok && last_of && before_last;
    for (size_t b = 0; ok && b < blocks; b++)
        last_of[b] = before_last[b] = SIZE_MAX;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        anvil_mir_block_t b = func->instrs[i].block;
        if (mir_valid_block(func, b)) {
            before_last[b] = last_of[b];
            last_of[b] = i;
        }
    }
    for (size_t b = 0; ok && b < blocks; b++) {
        if (last_of[b] == SIZE_MAX)
            continue;
        insert_at[b] = last_of[b];
        const anvil_mir_instr_t *term = &func->instrs[last_of[b]];
        size_t feed = before_last[b];
        if (term->op == ANVIL_MIR_OP_BR_COND && feed != SIZE_MAX && func->instrs[feed].def != ANVIL_MIR_NO_VREG && term->num_uses &&
            func->instrs[feed].def == term->uses[0])
            insert_at[b] = feed;
    }

    size_t moved = 0;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        size_t h = mir_valid_block(func, instr->block) ? inner[instr->block] : SIZE_MAX;
        /* Without `expensive`, also a symbol's address and a pure integer
         * operation of values defined only outside the loop. */
        bool constant = (instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && !instr->num_uses && !instr->symbol) ||
                        (!expensive && instr->op == ANVIL_MIR_OP_SYMBOL_ADDR && instr->symbol && !instr->num_uses) ||
                        (!expensive && instr->op == ANVIL_MIR_OP_FRAME_ADDR && h != SIZE_MAX && !calls[loops.loops.loop_of_header[h]]);
        bool invariant = !expensive && !constant && h != SIZE_MAX && mir_hoistable_operation(func, instr) &&
                         mir_operands_outside(func, instr, def_offsets, def_at, hoist_to, inner, insert_at, &loops, loops.loops.loop_of_header[h], h);
        if (h == SIZE_MAX || !(constant || invariant) || instr->def == ANVIL_MIR_NO_VREG || defs[instr->def] != 1 ||
            func->vregs[instr->def].has_fixed_reg || func->vregs[instr->def].registerless || func->vregs[instr->def].is_live_in ||
            (constant && expensive && !expensive(user, func->vregs[instr->def].reg_class, func->vregs[instr->def].size_bits, instr->imm)))
            continue;
        /* It needs a reachable outside predecessor to land in (a loop the
         * entry heads has none that runs first). */
        bool landing = false;
        for (size_t edge = loops.cfg.predecessor_offsets[h]; h != 0 && edge < loops.cfg.predecessor_offsets[h + 1] && !landing; edge++) {
            size_t from = loops.cfg.predecessors[edge];
            landing = loops.dom.rank[from] != SIZE_MAX && !anvil_loop_contains(&loops.loops, loops.loops.loop_of_header[h], from);
        }
        if (!landing)
            continue;
        /* The same constant already hoisted to this loop serves. */
        for (size_t k = 0; constant && k < i && same == NULL; k++) {
            const anvil_mir_instr_t *earlier = &func->instrs[k];
            if (hoist_to[k] == h && !earlier->num_uses && mir_same_materialized(func, earlier, instr))
                same = earlier;
        }
        if (same) {
            renamed[instr->def] = same->def;
            hoist_to[i] = MIR_HOIST_MERGED;
            same = NULL;
            moved++;
            continue;
        }
        hoist_to[i] = h;
        moved++;
    }

    anvil_mir_instr_t *rebuilt = NULL;
    size_t count = 0, capacity = func->num_instrs + moved * 4 + 1;
    if (ok && moved) {
        rebuilt = calloc(capacity, sizeof(*rebuilt));
        ok = rebuilt != NULL;
    }
    for (size_t i = 0; ok && moved && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        size_t b = instr->block;
        if (mir_valid_block(func, b) && insert_at[b] == i) {
            /* The constants hoisted to loops this block enters. */
            const anvil_mir_instr_t *term = &func->instrs[last_of[b]];
            for (size_t k = 0; ok && k < func->num_instrs; k++) {
                size_t h = hoist_to[k];
                if (h == SIZE_MAX || h == MIR_HOIST_MERGED || anvil_loop_contains(&loops.loops, loops.loops.loop_of_header[h], b) ||
                    !((term->op == ANVIL_MIR_OP_BR || term->op == ANVIL_MIR_OP_BR_COND) &&
                      (term->true_block == h || (term->op == ANVIL_MIR_OP_BR_COND && term->false_block == h))))
                    continue;
                if (count == capacity) {
                    anvil_mir_instr_t *grown = realloc(rebuilt, 2 * capacity * sizeof(*rebuilt));
                    ok = grown != NULL;
                    if (!ok)
                        break;
                    rebuilt = grown;
                    capacity *= 2;
                }
                ok = clone_instr_for_materialization(&func->instrs[k], &rebuilt[count]);
                if (ok) {
                    /* Before the loop, it runs on no line of the body. */
                    rebuilt[count].loc = ANVIL_DEBUG_NO_LOC;
                    rebuilt[count++].block = (anvil_mir_block_t)b;
                }
            }
        }
        if (!ok || hoist_to[i] != SIZE_MAX)
            continue;
        if (count == capacity) {
            anvil_mir_instr_t *grown = realloc(rebuilt, 2 * capacity * sizeof(*rebuilt));
            ok = grown != NULL;
            if (!ok)
                break;
            rebuilt = grown;
            capacity *= 2;
        }
        ok = clone_instr_for_materialization(instr, &rebuilt[count++]);
    }
    for (size_t at = 0; ok && moved && at < count; at++)
        for (size_t u = 0; u < rebuilt[at].num_uses; u++)
            if (rebuilt[at].uses[u] < func->num_vregs && renamed[rebuilt[at].uses[u]] != ANVIL_MIR_NO_VREG)
                rebuilt[at].uses[u] = renamed[rebuilt[at].uses[u]];
    if (ok && moved) {
        free_instr_array(func->instrs, func->num_instrs);
        func->instrs = rebuilt;
        func->num_instrs = count;
        func->cap_instrs = capacity;
        recompute_block_instr_ranges(func);
        anvil_mir_clear_allocations(func);
        *changed = true;
    } else if (rebuilt) {
        free_instr_array(rebuilt, count);
    }
    if (built)
        anvil_mir_loops_destroy(&loops);
    free(inner);
    free(calls);
    free(insert_at);
    free(last_of);
    free(before_last);
    free(defs);
    free(hoist_to);
    free(renamed);
    free(def_offsets);
    free(def_at);
    return ok;
}

bool anvil_mir_hoist_loop_constants(anvil_mir_func_t *func, anvil_mir_expensive_constant_fn expensive, void *user)
{
    if (!func)
        return false;
    /* Each round moves constants out of one more loop level. */
    for (int round = 0; expensive && round < 4; round++) {
        bool changed = false;
        if (!mir_hoist_constants_once(func, expensive, user, &changed))
            return false;
        if (!changed)
            break;
    }
    return true;
}

bool anvil_mir_hoist_materialized_constants(anvil_mir_func_t *func)
{
    bool changed = false;
    return func && mir_hoist_constants_once(func, NULL, NULL, &changed);
}

/* A constant, a symbol's or a frame slot's address put in a register that a
 * block may share: defined once, not fixed, live-in or registerless, and
 * not copied (a copy of a shared register costs what materializing it
 * again does). */
static bool mir_shareable_constant(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, const size_t *defs, const bool *copied)
{
    bool constant = instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && !instr->symbol;
    bool address = (instr->op == ANVIL_MIR_OP_SYMBOL_ADDR && instr->symbol) || (instr->op == ANVIL_MIR_OP_FRAME_ADDR && !instr->symbol);
    if (!(constant || address) || instr->num_uses || instr->def >= func->num_vregs || defs[instr->def] != 1 || copied[instr->def])
        return false;
    const anvil_mir_vreg_info_t *info = &func->vregs[instr->def];
    return !info->has_fixed_reg && !info->registerless && !info->is_live_in;
}

/* A frame slot's address to recompute at its readers: defined once, by
 * itself, in a general register the allocator picks. */
static bool mir_frame_address(const anvil_mir_func_t *func, anvil_mir_vreg_t value, const size_t *defs, const size_t *def_index)
{
    if (defs[value] != 1)
        return false;
    const anvil_mir_instr_t *instr = &func->instrs[def_index[value]];
    const anvil_mir_vreg_info_t *info = &func->vregs[value];
    return instr->op == ANVIL_MIR_OP_FRAME_ADDR && !instr->num_uses && !instr->symbol && info->reg_class == ANVIL_MIR_REG_GPR && !info->has_fixed_reg &&
           !info->is_live_in && !info->registerless;
}

/* Whether uses[use] is the first operand of `instr` reading its value. */
static bool mir_first_use_of(const anvil_mir_instr_t *instr, size_t use)
{
    for (size_t earlier = 0; earlier < use; earlier++)
        if (instr->uses[earlier] == instr->uses[use])
            return false;
    return true;
}

bool anvil_mir_materialize_frame_addresses(anvil_mir_func_t *func)
{
    if (!func)
        return false;
    if (!func->num_instrs || !func->num_vregs)
        return true;
    size_t original_vregs = func->num_vregs;
    size_t *defs = calloc(original_vregs, sizeof(*defs));
    size_t *def_index = malloc(original_vregs * sizeof(*def_index));
    bool *crosses = calloc(original_vregs, sizeof(*crosses));
    bool ok = defs && def_index && crosses;
    bool clobbering = false;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        clobbering |= mir_changes_general_registers(instr);
        if (instr->def < original_vregs) {
            defs[instr->def]++;
            def_index[instr->def] = i;
        }
    }
    anvil_mir_liveness_t liveness = { 0 };
    bool live = ok && clobbering && anvil_mir_compute_liveness(func, &liveness);
    ok = ok && (!clobbering || live);
    size_t words = live ? liveness.words_per_block : 0;
    uint64_t *after = live ? malloc((words ? words : 1) * sizeof(*after)) : NULL;
    uint64_t *candidates = live ? calloc(words ? words : 1, sizeof(*candidates)) : NULL;
    ok = ok && (!live || (after && candidates));
    for (size_t v = 0; ok && live && v < original_vregs; v++)
        if (mir_frame_address(func, (anvil_mir_vreg_t)v, defs, def_index))
            candidates[v / 64] |= UINT64_C(1) << (v % 64);
    /* Which of them are live across an instruction that changes general
     * registers: in a register they would take one the calls preserve. */
    for (size_t b = 0; ok && live && b < func->num_blocks; b++) {
        size_t first = liveness.first_instr[b], last = liveness.last_instr[b];
        if (first == SIZE_MAX)
            continue;
        memcpy(after, &liveness.live_out[b * words], words * sizeof(*after));
        for (size_t index = last + 1; index-- > first;) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            if (instr->block != b)
                continue;
            if (instr->def < original_vregs)
                after[instr->def / 64] &= ~(UINT64_C(1) << (instr->def % 64));
            for (size_t w = 0; mir_changes_general_registers(instr) && w < words; w++) {
                uint64_t bits = after[w] & candidates[w];
                for (size_t bit = 0; bits; bit++, bits >>= 1)
                    if (bits & 1)
                        crosses[w * 64 + bit] = true;
            }
            for (size_t u = 0; u < instr->num_uses; u++)
                if (instr->uses[u] < original_vregs)
                    after[instr->uses[u] / 64] |= UINT64_C(1) << (instr->uses[u] % 64);
        }
    }
    size_t inserted = 0;
    for (size_t i = 0; ok && live && i < func->num_instrs; i++)
        for (size_t u = 0; u < func->instrs[i].num_uses; u++)
            if (func->instrs[i].uses[u] < original_vregs && crosses[func->instrs[i].uses[u]] && mir_first_use_of(&func->instrs[i], u))
                inserted++;
    /* Everything is allocated first: the values, then the instructions. */
    anvil_mir_vreg_t *fresh = inserted ? malloc(inserted * sizeof(*fresh)) : NULL;
    anvil_mir_instr_t *rebuilt = inserted ? malloc((func->num_instrs + inserted) * sizeof(*rebuilt)) : NULL;
    ok = ok && (!inserted || (fresh && rebuilt));
    size_t made = 0;
    for (size_t i = 0; ok && inserted && i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        for (size_t u = 0; ok && u < instr->num_uses; u++) {
            anvil_mir_vreg_t value = instr->uses[u];
            if (value >= original_vregs || !crosses[value] || !mir_first_use_of(instr, u))
                continue;
            const anvil_mir_vreg_info_t info = func->vregs[value];
            fresh[made] = anvil_mir_add_vreg_typed(func, info.reg_class, info.size_bits, info.is_signed);
            ok = fresh[made] != ANVIL_MIR_NO_VREG;
            if (ok)
                func->vregs[fresh[made]].narrow = info.narrow;
            made++;
        }
    }
    if (ok && inserted) {
        /* Each reader of such an address gets its own, just before it; the
         * definition goes. */
        size_t count = 0, next = 0;
        for (size_t i = 0; i < func->num_instrs; i++) {
            anvil_mir_instr_t *instr = &func->instrs[i];
            if (instr->def < original_vregs && crosses[instr->def]) {
                free_instr_contents(instr);
                continue;
            }
            for (size_t u = 0; u < instr->num_uses; u++) {
                anvil_mir_vreg_t value = instr->uses[u];
                if (value >= original_vregs || !crosses[value])
                    continue;
                /* Without operands or a symbol: the copy owns nothing. */
                anvil_mir_instr_t address = func->instrs[def_index[value]];
                address.uses = NULL;
                address.symbol = NULL;
                address.def = fresh[next];
                address.block = instr->block;
                address.loc = instr->loc;
                rebuilt[count++] = address;
                for (size_t same = u; same < instr->num_uses; same++)
                    if (instr->uses[same] == value)
                        instr->uses[same] = fresh[next];
                next++;
            }
            rebuilt[count++] = *instr;
        }
        free(func->instrs);
        func->instrs = rebuilt;
        func->num_instrs = count;
        func->cap_instrs = count;
        rebuilt = NULL;
        recompute_block_instr_ranges(func);
        anvil_mir_clear_allocations(func);
    } else if (!ok) {
        func->num_vregs = original_vregs;
    }
    free(rebuilt);
    free(fresh);
    free(after);
    free(candidates);
    if (live)
        anvil_mir_liveness_destroy(&liveness);
    free(defs);
    free(def_index);
    free(crosses);
    return ok;
}

bool anvil_mir_merge_block_constants(anvil_mir_func_t *func)
{
    if (!func)
        return false;
    if (!func->num_instrs || !func->num_vregs)
        return true;
    size_t *defs = calloc(func->num_vregs, sizeof(size_t));
    bool *copied = calloc(func->num_vregs, sizeof(bool));
    anvil_mir_vreg_t *renamed = malloc(func->num_vregs * sizeof(anvil_mir_vreg_t));
    bool *removed = calloc(func->num_instrs, sizeof(bool));
    size_t *seen = malloc(func->num_instrs * sizeof(size_t));
    if (!defs || !copied || !renamed || !removed || !seen) {
        free(defs);
        free(copied);
        free(renamed);
        free(removed);
        free(seen);
        return false;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def != ANVIL_MIR_NO_VREG && instr->def < func->num_vregs)
            defs[instr->def]++;
        for (size_t u = 0; instr->op == ANVIL_MIR_OP_COPY && u < instr->num_uses; u++)
            if (instr->uses[u] < func->num_vregs)
                copied[instr->uses[u]] = true;
    }
    for (size_t v = 0; v < func->num_vregs; v++)
        renamed[v] = v;
    /* The block's constants so far, forgotten at a call or a clobber (a
     * value kept across it would cost a callee-saved register or a spill). */
    size_t count = 0, merged = 0;
    anvil_mir_block_t block = ANVIL_MIR_NO_BLOCK;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        bool clobbers = instr->op == ANVIL_MIR_OP_CALL;
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
            clobbers |= instr->clobbers[c] != 0;
        if (instr->block != block || clobbers) {
            block = instr->block;
            count = 0;
        }
        if (!mir_shareable_constant(func, instr, defs, copied))
            continue;
        size_t k = 0;
        while (k < count && !mir_same_materialized(func, &func->instrs[seen[k]], instr))
            k++;
        if (k < count) {
            renamed[instr->def] = func->instrs[seen[k]].def;
            removed[i] = true;
            merged++;
        } else {
            seen[count++] = i;
        }
    }
    if (merged) {
        for (size_t i = 0; i < func->num_instrs; i++) {
            anvil_mir_instr_t *instr = &func->instrs[i];
            for (size_t u = 0; !removed[i] && u < instr->num_uses; u++)
                if (instr->uses[u] < func->num_vregs)
                    instr->uses[u] = renamed[instr->uses[u]];
        }
        mir_remove_marked(func, removed);
    }
    free(defs);
    free(copied);
    free(renamed);
    free(removed);
    free(seen);
    return true;
}


/* ------------------------------------------------------------------
 * Exit copies.  A copy, truncation or extension that ends every
 * predecessor of a block alike (the same definition from the same source,
 * only the branch after it), its result live into no other successor of
 * them, moves to that block's start: a loop exit's view of its counter
 * (the narrow value of a widened index, a PHI move a rotated test copied
 * into the latch) then costs nothing per iteration.
 * ------------------------------------------------------------------ */

static bool mir_movable_copy(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    if ((instr->op != ANVIL_MIR_OP_COPY && instr->op != ANVIL_MIR_OP_TRUNC && instr->op != ANVIL_MIR_OP_SEXT && instr->op != ANVIL_MIR_OP_ZEXT) ||
        instr->num_uses != 1 || instr->def == ANVIL_MIR_NO_VREG || instr->symbol || instr->has_imm)
        return false;
    if (func->vregs[instr->def].has_fixed_reg || func->vregs[instr->uses[0]].has_fixed_reg || instr->def == instr->uses[0])
        return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        if (instr->clobbers[c] || instr->scratch[c])
            return false;
    return true;
}

/* In block `block` (instructions first..last), the last copy like
 * `model` before the branch, with nothing after it reading or writing its
 * result, writing its source or clobbering registers (SIZE_MAX: none). */
static size_t mir_trailing_copy(const anvil_mir_func_t *func, size_t first, size_t last, const anvil_mir_instr_t *model)
{
    const anvil_mir_instr_t *branch = &func->instrs[last];
    if (branch->op != ANVIL_MIR_OP_BR && branch->op != ANVIL_MIR_OP_BR_COND)
        return SIZE_MAX;
    for (size_t u = 0; u < branch->num_uses; u++)
        if (branch->uses[u] == model->def)
            return SIZE_MAX;
    for (size_t at = last; at-- > first;) {
        const anvil_mir_instr_t *instr = &func->instrs[at];
        if (instr->def == model->def)
            return mir_movable_copy(func, instr) && instr->op == model->op && instr->uses[0] == model->uses[0] ? at : SIZE_MAX;
        /* A later instruction leaves the value and its source alone. */
        if (instr->def == model->uses[0] || instr->op == ANVIL_MIR_OP_CALL)
            return SIZE_MAX;
        for (size_t u = 0; u < instr->num_uses; u++)
            if (instr->uses[u] == model->def)
                return SIZE_MAX;
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
            if (instr->clobbers[c])
                return SIZE_MAX;
    }
    return SIZE_MAX;
}

static bool mir_sink_exit_copies(anvil_mir_func_t *func)
{
    if (!func || func->num_blocks < 2 || !func->num_instrs)
        return true;
    anvil_mir_liveness_t liveness;
    if (!anvil_mir_compute_liveness(func, &liveness))
        return false;
    size_t blocks = func->num_blocks;
    /* Each block's first and last instruction (array order). */
    size_t *first = malloc(blocks * sizeof(size_t)), *last = malloc(blocks * sizeof(size_t));
    bool *drop = calloc(func->num_instrs, sizeof(bool));
    size_t *moved = malloc(func->num_instrs * sizeof(size_t));   /* the copies sunk, by origin */
    size_t *moved_to = malloc(func->num_instrs * sizeof(size_t));
    size_t num_moved = 0;
    bool ok = first && last && drop && moved && moved_to;
    for (size_t b = 0; ok && b < blocks; b++)
        first[b] = last[b] = SIZE_MAX;
    for (size_t i = 0; ok && i < func->num_instrs; i++) {
        size_t b = func->instrs[i].block;
        if (b >= blocks) {
            ok = false;
            break;
        }
        if (first[b] == SIZE_MAX)
            first[b] = i;
        last[b] = i;
    }
    /* Blocks must be contiguous in the array for "trailing" to mean the end. */
    for (size_t i = 0; ok && i < func->num_instrs; i++)
        ok = i >= first[func->instrs[i].block] && i <= last[func->instrs[i].block];
    size_t words = liveness.words_per_block;
    for (size_t target = 1; ok && words && target < blocks; target++) {
        /* Its predecessors (each branch naming it). */
        size_t preds[8], num_preds = 0;
        bool too_many = false;
        for (size_t b = 0; b < blocks && !too_many; b++) {
            if (last[b] == SIZE_MAX)
                continue;
            const anvil_mir_instr_t *branch = &func->instrs[last[b]];
            bool names = (branch->op == ANVIL_MIR_OP_BR || branch->op == ANVIL_MIR_OP_BR_COND) &&
                         (branch->true_block == target || (branch->op == ANVIL_MIR_OP_BR_COND && branch->false_block == target));
            /* Branches elsewhere in the block (none expected) end the search. */
            for (size_t i = first[b]; i < last[b] && !too_many; i++)
                too_many = func->instrs[i].op == ANVIL_MIR_OP_BR || func->instrs[i].op == ANVIL_MIR_OP_BR_COND ||
                           func->instrs[i].true_block == target;
            if (!names)
                continue;
            if (num_preds == 8 || b == target)
                too_many = true;
            else
                preds[num_preds++] = b;
        }
        if (too_many || num_preds == 0)
            continue;
        /* Candidates: the trailing copies of the first predecessor. */
        size_t p0 = preds[0];
        for (size_t at = last[p0]; at-- > first[p0];) {
            const anvil_mir_instr_t *model = &func->instrs[at];
            if (!mir_movable_copy(func, model) || drop[at])
                continue;
            size_t found[8];
            bool all = true;
            for (size_t p = 0; p < num_preds && all; p++) {
                found[p] = mir_trailing_copy(func, first[preds[p]], last[preds[p]], model);
                all = found[p] != SIZE_MAX && !drop[found[p]];
                /* Dead into the predecessor's other successor. */
                const anvil_mir_instr_t *branch = &func->instrs[last[preds[p]]];
                anvil_mir_block_t others[] = {branch->true_block, branch->op == ANVIL_MIR_OP_BR_COND ? branch->false_block : ANVIL_MIR_NO_BLOCK};
                for (size_t o = 0; o < 2 && all; o++) {
                    if (others[o] == ANVIL_MIR_NO_BLOCK || others[o] == target || others[o] >= blocks)
                        continue;
                    all = !((liveness.live_in[others[o] * words + model->def / 64] >> (model->def % 64)) & 1);
                }
            }
            if (!all)
                continue;
            for (size_t p = 0; p < num_preds; p++)
                drop[found[p]] = true;
            moved[num_moved] = found[0];
            moved_to[num_moved++] = target;
        }
    }

    bool changed = false;
    if (ok && num_moved) {
        anvil_mir_instr_t *rebuilt = calloc(func->num_instrs, sizeof(*rebuilt));
        ok = rebuilt != NULL;
        size_t count = 0;
        for (size_t i = 0; ok && i < func->num_instrs; i++) {
            /* The block's sunk copies go before its first instruction. */
            if (i == first[func->instrs[i].block]) {
                for (size_t m = 0; m < num_moved; m++) {
                    if (moved_to[m] != func->instrs[i].block)
                        continue;
                    rebuilt[count] = func->instrs[moved[m]];
                    rebuilt[count++].block = (anvil_mir_block_t)moved_to[m];
                }
            }
            if (!drop[i])
                rebuilt[count++] = func->instrs[i];
        }
        if (ok) {
            /* Copies dropped from the other predecessors are not carried. */
            for (size_t i = 0; i < func->num_instrs; i++) {
                bool kept = false;
                for (size_t m = 0; m < num_moved && !kept; m++)
                    kept = moved[m] == i;
                if (drop[i] && !kept)
                    free_instr_contents(&func->instrs[i]);
            }
            free(func->instrs);
            func->instrs = rebuilt;
            func->num_instrs = count;
            func->cap_instrs = count;
            recompute_block_instr_ranges(func);
            anvil_mir_clear_allocations(func);
            changed = true;
        }
    }
    (void)changed;
    anvil_mir_liveness_destroy(&liveness);
    free(first);
    free(last);
    free(drop);
    free(moved);
    free(moved_to);
    return ok;
}

/* ------------------------------------------------------------------
 * Early returns before the frame.  An entry block made only of copies of
 * incoming registers (and constants) ending in a compare and a branch to a
 * block that only returns becomes: the compare on the incoming registers
 * and the branch; a block that returns; and the frame block, holding the
 * copies, then jumping on.  Printers that can place the prologue at the
 * frame block (anvil_mir_frame_block) return from the early block without
 * one: the guard of a recursive function costs no frame.  Others print the
 * prologue first and return through their epilogue, as before.
 * ------------------------------------------------------------------ */

static bool mir_returns_only(const anvil_mir_func_t *func, anvil_mir_block_t block)
{
    size_t first = mir_block_first(func, block), last = mir_block_last(func, block);
    return first != SIZE_MAX && first == last && func->instrs[first].op == ANVIL_MIR_OP_RET && func->instrs[first].num_uses == 0 &&
           !instr_has_clobbers(&func->instrs[first]);
}

bool anvil_mir_split_early_return(anvil_mir_func_t *func)
{
    if (!func || func->num_blocks < 2 || func->frame_block != 0 || func->num_instrs < 2)
        return func != NULL;
    /* The compare next to its branch. */
    if (!anvil_mir_sink_compares(func))
        return false;
    size_t first = mir_block_first(func, 0), last = mir_block_last(func, 0);
    if (first != 0 || last == SIZE_MAX || last < 1)
        return true;
    for (size_t i = first; i <= last; i++)
        if (func->instrs[i].block != 0)
            return true;
    const anvil_mir_instr_t *branch = &func->instrs[last], *compare = &func->instrs[last - 1];
    if (branch->op != ANVIL_MIR_OP_BR_COND || branch->num_uses != 1 || !anvil_mir_op_is_compare(compare->op) ||
        compare->def != branch->uses[0] || instr_has_clobbers(compare) || branch->true_block == branch->false_block)
        return true;
    bool early_true = mir_returns_only(func, branch->true_block), early_false = mir_returns_only(func, branch->false_block);
    if (early_true == early_false)
        return true;
    anvil_mir_block_t early = early_true ? branch->true_block : branch->false_block;
    anvil_mir_block_t onward = early_true ? branch->false_block : branch->true_block;
    /* The rest: copies of incoming registers and constants. */
    for (size_t i = first; i + 1 < last; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        bool copy = instr->op == ANVIL_MIR_OP_COPY && instr->num_uses == 1 && anvil_mir_valid_vreg(func, instr->uses[0]) &&
                    (func->vregs[instr->uses[0]].has_fixed_reg || func->vregs[instr->uses[0]].is_live_in);
        bool constant = instr->op == ANVIL_MIR_OP_MOV && instr->has_imm && instr->num_uses == 0 && !instr->symbol;
        if ((!copy && !constant) || instr->def == ANVIL_MIR_NO_VREG || instr_has_clobbers(instr))
            return true;
    }
    /* The compare reads the incoming registers (or constants, which stay in
     * the entry, copied into the frame block too when read there). */
    anvil_mir_vreg_t uses[2] = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG};
    size_t kept[2] = {SIZE_MAX, SIZE_MAX};
    if (compare->num_uses > 2)
        return true;
    for (size_t u = 0; u < compare->num_uses; u++) {
        anvil_mir_vreg_t use = compare->uses[u];
        uses[u] = use;
        for (size_t i = first; i + 1 < last; i++) {
            const anvil_mir_instr_t *instr = &func->instrs[i];
            if (instr->def != use)
                continue;
            if (instr->op == ANVIL_MIR_OP_COPY)
                uses[u] = instr->uses[0];
            else
                kept[u] = i;
        }
        if (anvil_mir_valid_vreg(func, uses[u]) && uses[u] == use && kept[u] == SIZE_MAX && !func->vregs[use].has_fixed_reg &&
            !func->vregs[use].is_live_in)
            return true;
    }

    /* A returning block reached only from here moves up as the early one;
     * otherwise its return is copied. */
    size_t entries = 0;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op == ANVIL_MIR_OP_BR || instr->op == ANVIL_MIR_OP_BR_COND)
            entries += (instr->true_block == early) + (instr->op == ANVIL_MIR_OP_BR_COND && instr->false_block == early);
    }
    size_t moved = entries == 1 ? mir_block_first(func, early) : SIZE_MAX;
    anvil_mir_block_t early_block = moved != SIZE_MAX ? early : anvil_mir_add_block(func, "early.return");
    anvil_mir_block_t frame_block = early_block != ANVIL_MIR_NO_BLOCK ? anvil_mir_add_block(func, "frame") : ANVIL_MIR_NO_BLOCK;
    if (early_block == ANVIL_MIR_NO_BLOCK || frame_block == ANVIL_MIR_NO_BLOCK)
        return false;
    size_t entry_count = last + 1, extra = 2;
    anvil_mir_instr_t *rebuilt = calloc(func->num_instrs + extra + 2, sizeof(*rebuilt));
    if (!rebuilt)
        return false;
    size_t count = 0;
    bool ok = true;
    /* Entry: constants the compare reads, the compare, the branch. */
    for (size_t i = first; ok && i + 1 < last; i++)
        if (i == kept[0] || i == kept[1])
            ok = clone_instr_for_materialization(&func->instrs[i], &rebuilt[count++]);
    ok = ok && clone_instr_for_materialization(compare, &rebuilt[count]);
    if (ok) {
        for (size_t u = 0; u < rebuilt[count].num_uses; u++)
            rebuilt[count].uses[u] = uses[u];
        count++;
        ok = clone_instr_for_materialization(branch, &rebuilt[count]);
    }
    if (ok) {
        rebuilt[count].true_block = early_true ? early_block : frame_block;
        rebuilt[count].false_block = early_true ? frame_block : early_block;
        count++;
        ok = clone_instr_for_materialization(&func->instrs[mir_block_first(func, early)], &rebuilt[count]);
    }
    if (ok) {
        rebuilt[count++].block = early_block;
        /* The frame block: every copy and constant, then on. */
        for (size_t i = first; ok && i + 1 < last; i++) {
            ok = clone_instr_for_materialization(&func->instrs[i], &rebuilt[count]);
            if (ok)
                rebuilt[count++].block = frame_block;
        }
    }
    if (ok) {
        anvil_mir_instr_t *jump = &rebuilt[count++];
        memset(jump, 0, sizeof(*jump));
        jump->op = ANVIL_MIR_OP_BR;
        jump->def = ANVIL_MIR_NO_VREG;
        jump->block = frame_block;
        jump->true_block = onward;
        jump->false_block = ANVIL_MIR_NO_BLOCK;
        jump->spill_slot = -1;
        jump->frame_slot = -1;
        for (size_t i = entry_count; ok && i < func->num_instrs; i++)
            if (i != moved)
                ok = clone_instr_for_materialization(&func->instrs[i], &rebuilt[count++]);
    }
    if (!ok) {
        free_instr_array(rebuilt, count);
        return false;
    }
    free_instr_array(func->instrs, func->num_instrs);
    func->instrs = rebuilt;
    func->num_instrs = count;
    func->cap_instrs = func->num_instrs + extra + 2;
    func->frame_block = frame_block;
    recompute_block_instr_ranges(func);
    anvil_mir_clear_allocations(func);
    return anvil_mir_order_blocks(func);
}

anvil_mir_block_t anvil_mir_frame_block(const anvil_mir_func_t *func)
{
    return func ? func->frame_block : 0;
}

/* A BITCAST within one register class and width (a pointer read as an
 * integer, a vector of other lanes) moves the register unchanged: a COPY,
 * which coalescing and the allocator's copy hints know. */
static void mir_bitcasts_to_copies(anvil_mir_func_t *func)
{
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op != ANVIL_MIR_OP_BITCAST || instr->num_uses != 1 || instr->def == ANVIL_MIR_NO_VREG || instr->has_imm || instr->symbol ||
            instr->def >= func->num_vregs || instr->uses[0] >= func->num_vregs)
            continue;
        const anvil_mir_vreg_info_t *d = &func->vregs[instr->def], *u = &func->vregs[instr->uses[0]];
        if (d->reg_class == u->reg_class && d->size_bits == u->size_bits)
            instr->op = ANVIL_MIR_OP_COPY;
    }
}

/* A sibling call's stack argument whose value is the function's own
 * incoming argument from the slot it goes to (the value's only definition
 * an INCOMING_STACK_ARG of that offset) is there already, unchanged: only
 * sibling calls' stack arguments write the incoming area, each to a slot
 * of its own.  It goes, and the area is written only by those left. */
static bool mir_drop_in_place_stack_args(anvil_mir_func_t *func)
{
    if (!func->writes_incoming_args)
        return true;
    /* An INCOMING_STACK_ARG stands for its value only as its one
     * definition (anvil_mir_single_definitions merges loads and compares
     * alone). */
    const anvil_mir_instr_t **defs = anvil_mir_single_definitions(func);
    bool *drop = anvil_mir_calloc(func, func->num_instrs ? func->num_instrs : 1, sizeof(*drop));
    if (!defs || !drop) {
        free(defs);
        free(drop);
        return false;
    }
    size_t dropped = 0;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *arg = &func->instrs[i];
        if (arg->op != ANVIL_MIR_OP_CALL_STACK_ARG || !arg->tail || arg->num_uses != 1 || !arg->has_imm || arg->uses[0] >= func->num_vregs)
            continue;
        const anvil_mir_instr_t *incoming = defs[arg->uses[0]];
        if (incoming && incoming->op == ANVIL_MIR_OP_INCOMING_STACK_ARG && incoming->has_imm && incoming->imm == arg->imm) {
            drop[i] = true;
            dropped++;
        }
    }
    if (dropped) {
        mir_remove_marked(func, drop);
        func->writes_incoming_args = false;
        for (size_t i = 0; i < func->num_instrs; i++)
            func->writes_incoming_args |= func->instrs[i].op == ANVIL_MIR_OP_CALL_STACK_ARG && func->instrs[i].tail;
    }
    free(defs);
    free(drop);
    return true;
}

/* Whether `value` is the constant `bits` (at its width) and nothing else
 * defines it (`definitions` counts each value's definitions up to 2). */
static bool mir_only_constant(const anvil_mir_func_t *func, const size_t *defined_at, const uint8_t *definitions, anvil_mir_vreg_t value,
                              uint64_t bits)
{
    if (value >= func->num_vregs || definitions[value] != 1)
        return false;
    const anvil_mir_instr_t *def = &func->instrs[defined_at[value]];
    uint64_t mask = anvil_opt_width_mask(func->vregs[value].size_bits);
    return def->op == ANVIL_MIR_OP_MOV && def->has_imm && !def->symbol && def->num_uses == 0 && (((uint64_t)def->imm ^ bits) & mask) == 0;
}

/* x | 0, x ^ 0, x + 0, x - 0, shifts by 0 and x & ~0 of general registers
 * (either operand of the commutative ones) are copies of x, x & 0,
 * x | ~0 and shifts of 0 the constant: word-pair lowerings make them, from
 * the constant word of an extension, a mask or a shift by a word.  One
 * pass in instruction order also folds what an earlier fold made
 * constant. */
static bool mir_identities_to_copies(anvil_mir_func_t *func)
{
    if (!func->num_instrs || !func->num_vregs)
        return true;
    size_t *defined_at = anvil_mir_calloc(func, func->num_vregs, sizeof(size_t));
    uint8_t *definitions = anvil_mir_calloc(func, func->num_vregs, sizeof(uint8_t));
    if (!defined_at || !definitions) {
        free(defined_at);
        free(definitions);
        return false;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_vreg_t def = func->instrs[i].def;
        if (def < func->num_vregs && definitions[def] < 2) {
            definitions[def]++;
            defined_at[def] = i;
        }
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        anvil_mir_opcode_t op = instr->op;
        bool shift = op == ANVIL_MIR_OP_SHL || op == ANVIL_MIR_OP_SHR || op == ANVIL_MIR_OP_SAR;
        bool commutes = op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR || op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_AND;
        if ((!commutes && !shift && op != ANVIL_MIR_OP_SUB) || instr->num_uses != 2 || instr->has_imm || instr->def >= func->num_vregs || instr->symbol ||
            func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR)
            continue;
        uint64_t identity = op == ANVIL_MIR_OP_AND ? UINT64_MAX : 0;
        uint64_t absorbing = op == ANVIL_MIR_OP_OR ? UINT64_MAX : 0;
        bool absorbs = shift || op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR;
        for (size_t side = commutes ? 2 : 1; absorbs && side-- > 0;) {
            if (!mir_only_constant(func, defined_at, definitions, instr->uses[side], absorbing))
                continue;
            instr->op = ANVIL_MIR_OP_MOV;
            instr->has_imm = true;
            instr->imm = (int64_t)absorbing;
            instr->num_uses = 0;
            break;
        }
        for (size_t side = 2; instr->num_uses == 2 && side-- > 0;) {
            anvil_mir_vreg_t kept = instr->uses[1 - side];
            if ((side == 0 && !commutes) || kept >= func->num_vregs || func->vregs[kept].reg_class != ANVIL_MIR_REG_GPR ||
                func->vregs[kept].size_bits != func->vregs[instr->def].size_bits || !mir_only_constant(func, defined_at, definitions, instr->uses[side], identity))
                continue;
            instr->op = ANVIL_MIR_OP_COPY;
            instr->uses[0] = kept;
            instr->num_uses = 1;
            break;
        }
    }
    free(defined_at);
    free(definitions);
    return true;
}

/* An operation with no effect but its result, which cannot trap. */
static bool mir_pure_opcode(anvil_mir_opcode_t op)
{
    switch (op) {
    case ANVIL_MIR_OP_MOV:
    case ANVIL_MIR_OP_COPY:
    case ANVIL_MIR_OP_SYMBOL_ADDR:
    case ANVIL_MIR_OP_FRAME_ADDR:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_BITCAST:
    case ANVIL_MIR_OP_SELECT:
        return true;
    default:
        return false;
    }
}

/* A pure operation needing no register of its own besides its result: a
 * pure opcode, or an incoming argument's load (its slot is always there to
 * read; only sibling calls' stores, which end their path, write it, so it
 * goes unread but is not moved); FP arithmetic only where the function
 * lets its flags go (anvil_mir_func_set_fp_environment_kept). */
static bool mir_pure_operation(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr)
{
    if (!mir_pure_opcode(instr->op) && instr->op != ANVIL_MIR_OP_INCOMING_STACK_ARG)
        return false;
    bool arithmetic = instr->op == ANVIL_MIR_OP_ADD || instr->op == ANVIL_MIR_OP_SUB || instr->op == ANVIL_MIR_OP_MUL;
    if (arithmetic && func->fp_environment_kept && instr->def < func->num_vregs && func->vregs[instr->def].reg_class == ANVIL_MIR_REG_FPR)
        return false;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        if (instr->clobbers[c] || instr->scratch[c])
            return false;
    return true;
}

/* A read that cannot fault: an incoming stack argument, or a plain load
 * within a frame slot through its address (`slot_of`, as
 * mir_frame_addresses gives it). */
static bool mir_read_cannot_fault(const anvil_mir_func_t *func, const anvil_mir_instr_t *instr, const int *slot_of)
{
    if (instr->op == ANVIL_MIR_OP_INCOMING_STACK_ARG)
        return true;
    if (instr->op != ANVIL_MIR_OP_LOAD || instr->num_uses != 1 || instr->uses[0] >= func->num_vregs || slot_of[instr->uses[0]] < 0 ||
        instr->memory_access.is_volatile || instr->index_scale || instr->symbol)
        return false;
    int64_t offset = instr->has_imm ? instr->imm : 0;
    size_t size = anvil_mir_size_bytes(func->vregs[instr->def].size_bits);
    size_t slot = func->frame_slots[slot_of[instr->uses[0]]].size_bytes;
    return offset >= 0 && (uint64_t)offset <= slot && size <= slot - (size_t)offset;
}

/* The frame slot each value holds the address of when FRAME_ADDR of that
 * slot alone defines it (-1: none). */
static void mir_frame_addresses(const anvil_mir_func_t *func, int *slot_of)
{
    for (size_t v = 0; v < func->num_vregs; v++)
        slot_of[v] = -1;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def >= func->num_vregs)
            continue;
        bool frame = instr->op == ANVIL_MIR_OP_FRAME_ADDR && !instr->symbol && !instr->num_uses && !instr->has_imm && instr->frame_slot >= 0 &&
                     (size_t)instr->frame_slot < func->num_frame_slots;
        int *slot = &slot_of[instr->def];
        if (frame && *slot == -1)
            *slot = instr->frame_slot;
        else if (!frame || *slot != instr->frame_slot)
            *slot = -2;
    }
    for (size_t v = 0; v < func->num_vregs; v++)
        if (slot_of[v] < 0 || func->vregs[v].has_fixed_reg || func->vregs[v].is_live_in)
            slot_of[v] = -1;
}

/* Pure operations whose results nothing reads (the copy out of a call's
 * result register when the result goes unused, say) go, and reads that
 * cannot fault, and then what only they read. */
static bool mir_remove_dead_values(anvil_mir_func_t *func)
{
    if (!func->num_instrs || !func->num_vregs)
        return true;
    size_t *uses = calloc(func->num_vregs, sizeof(size_t));
    bool *dead = calloc(func->num_instrs, sizeof(bool));
    int *slot_of = calloc(func->num_vregs, sizeof(int));
    if (!uses || !dead || !slot_of) {
        free(uses);
        free(dead);
        free(slot_of);
        return false;
    }
    mir_frame_addresses(func, slot_of);
    for (size_t i = 0; i < func->num_instrs; i++)
        for (size_t u = 0; u < func->instrs[i].num_uses; u++)
            if (func->instrs[i].uses[u] < func->num_vregs)
                uses[func->instrs[i].uses[u]]++;
    size_t removed = 0;
    for (bool again = true; again;) {
        again = false;
        for (size_t i = func->num_instrs; i-- > 0;) {
            const anvil_mir_instr_t *instr = &func->instrs[i];
            anvil_mir_vreg_t def = instr->def;
            if (dead[i] || def >= func->num_vregs || uses[def] || func->vregs[def].has_fixed_reg || func->vregs[def].is_live_in ||
                (!mir_pure_operation(func, instr) && !mir_read_cannot_fault(func, instr, slot_of)))
                continue;
            dead[i] = true;
            again = true;
            removed++;
            for (size_t u = 0; u < instr->num_uses; u++)
                if (instr->uses[u] < func->num_vregs)
                    uses[instr->uses[u]]--;
        }
    }
    if (removed)
        mir_remove_marked(func, dead);
    free(uses);
    free(dead);
    free(slot_of);
    return true;
}

/* y = x + c or x - c with x a frame slot's address (plus a): y is that
 * address plus a + c, a FRAME_ADDR itself, which every printer computes
 * as it computes x or spells inside the accesses reading it; x goes once
 * nothing else reads it.  An x other values also read is shared only in a
 * frame within half the target's reach (anvil_mir_func_set_frame_reach):
 * past it each FRAME_ADDR would build its offset again, where x plus c
 * takes one add.  The sum stays within 32 bits, as frame offsets do, with
 * the slots and the sum within half of that: the printers add it to the
 * slot's offset, which spills and saves still move. */
static bool mir_fold_frame_offsets(anvil_mir_func_t *func)
{
    if (!func->num_instrs || !func->num_vregs)
        return true;
    mir_address_facts_t facts;
    if (!mir_address_facts_build(func, &facts))
        return false;
    int64_t frame_bytes = 0;
    for (size_t s = 0; s < func->num_frame_slots && frame_bytes <= INT32_MAX; s++)
        frame_bytes += (int64_t)func->frame_slots[s].size_bytes + (int64_t)func->frame_slots[s].align_bytes;
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        if ((instr->op != ANVIL_MIR_OP_ADD && instr->op != ANVIL_MIR_OP_SUB) || instr->index_scale || instr->symbol || !mir_address_single(func, &facts, instr->def) ||
            func->vregs[instr->def].reg_class != ANVIL_MIR_REG_GPR || func->vregs[instr->def].registerless)
            continue;
        anvil_mir_vreg_t frame = ANVIL_MIR_NO_VREG;
        int64_t constant = 0;
        if (instr->num_uses == 1 && instr->has_imm) {
            frame = instr->uses[0];
            constant = instr->imm;
        } else if (instr->num_uses == 2 && !instr->has_imm) {
            if (mir_address_constant(func, &facts, instr->uses[1], &constant))
                frame = instr->uses[0];
            else if (instr->op == ANVIL_MIR_OP_ADD && mir_address_constant(func, &facts, instr->uses[0], &constant))
                frame = instr->uses[1];
        }
        if (!mir_address_single(func, &facts, frame) || func->vregs[frame].size_bits != func->vregs[instr->def].size_bits)
            continue;
        const anvil_mir_instr_t *slot = &func->instrs[facts.def_at[frame]];
        unsigned width = func->vregs[instr->def].size_bits;
        if (slot->op != ANVIL_MIR_OP_FRAME_ADDR || slot->num_uses || slot->symbol || slot->frame_slot < 0 || width == 0 || width > 64)
            continue;
        /* The constant as the operation reads it: its low `width` bits, signed. */
        int64_t addend = anvil_opt_sign_extend((uint64_t)constant, width);
        int64_t base = slot->has_imm ? slot->imm : 0;
        if (!anvil_mir_isel_fits_int32(addend))
            continue;
        int64_t sum = instr->op == ANVIL_MIR_OP_ADD ? base + addend : base - addend;
        int64_t extent = 2 * (frame_bytes + (sum < 0 ? -sum : sum));
        if (extent > INT32_MAX || (facts.uses[frame] > 1 && extent > func->frame_reach))
            continue;
        int frame_slot = slot->frame_slot;
        anvil_mir_vreg_t def = instr->def;
        anvil_mir_block_t block = instr->block;
        anvil_debug_loc_t loc = instr->loc;
        free_instr_contents(instr);
        memset(instr, 0, sizeof(*instr));
        instr->op = ANVIL_MIR_OP_FRAME_ADDR;
        instr->def = def;
        instr->block = block;
        instr->true_block = ANVIL_MIR_NO_BLOCK;
        instr->false_block = ANVIL_MIR_NO_BLOCK;
        instr->has_imm = sum != 0;
        instr->imm = sum;
        instr->call_cc = ANVIL_CC_DEFAULT;
        instr->spill_slot = -1;
        instr->frame_slot = frame_slot;
        instr->loc = loc;
        facts.uses[frame]--;
    }
    mir_address_facts_free(&facts);
    return true;
}

/* Frame slots no address of which escapes: every FRAME_ADDR of the slot
 * defines a value only that instruction defines, read only as the base of
 * plain loads and stores (not indexed, volatile, byte-reversed or
 * widening), and no other instruction names the slot.  `slot_of` maps each
 * frame address to its slot (-1: none); `escapes` marks the other slots. */
static void mir_private_frame_slots(const anvil_mir_func_t *func, int *slot_of, bool *escapes)
{
    for (size_t v = 0; v < func->num_vregs; v++)
        slot_of[v] = -1;
    for (size_t s = 0; s < func->num_frame_slots; s++)
        if (func->frame_slots[s].incoming)
            escapes[s] = true;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        bool names_slot = instr->frame_slot >= 0 && (size_t)instr->frame_slot < func->num_frame_slots;
        if (instr->op != ANVIL_MIR_OP_FRAME_ADDR || instr->symbol || instr->def >= func->num_vregs || func->vregs[instr->def].has_fixed_reg) {
            if (names_slot)
                escapes[instr->frame_slot] = true;
            continue;
        }
        if (!names_slot)
            continue;
        if (slot_of[instr->def] >= 0 && slot_of[instr->def] != instr->frame_slot) {
            escapes[slot_of[instr->def]] = true;
            escapes[instr->frame_slot] = true;
        }
        slot_of[instr->def] = instr->frame_slot;
    }
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->def < func->num_vregs && slot_of[instr->def] >= 0 && instr->op != ANVIL_MIR_OP_FRAME_ADDR)
            escapes[slot_of[instr->def]] = true;
        bool plain = !instr->memory_access.is_volatile && !instr->byte_reversed && !instr->index_scale && !instr->widening && !instr->has_operand_reg &&
                     !instr->has_result_reg && !instr->symbol;
        for (size_t u = 0; u < instr->num_uses; u++) {
            anvil_mir_vreg_t use = instr->uses[u];
            if (use >= func->num_vregs || slot_of[use] < 0)
                continue;
            bool base = plain && ((instr->op == ANVIL_MIR_OP_LOAD && u == 0 && instr->num_uses == 1) || (instr->op == ANVIL_MIR_OP_STORE && u == 1 && instr->num_uses == 2));
            if (!base)
                escapes[slot_of[use]] = true;
        }
    }
}

/* A store into a private frame slot whose bytes a later load in the block
 * may read from the stored value. */
typedef struct {
    int slot;
    int64_t offset;
    int64_t bytes;
    anvil_mir_vreg_t value;
} mir_frame_store_t;

enum { MIR_FRAME_STORES = 32 };

static int64_t mir_access_offset(const anvil_mir_instr_t *instr)
{
    return instr->has_imm ? instr->imm : 0;
}

/* A load from a private frame slot after a store of the same bytes in its
 * block, of the same width, with nothing between them writing those bytes
 * or redefining the stored value, is a copy of that value (a BITCAST from
 * the other of the general and floating classes); a private slot no load
 * reads then loses its stores and its bytes.
 * The aggregate temporaries of calls, parameters and returns go this way
 * once the IR moves their parts in registers; none goes while the function
 * keeps its frame memory (anvil_mir_func_set_keep_frame_memory). */
static bool mir_forward_frame_stores(anvil_mir_func_t *func)
{
    if (!func)
        return false;
    if (!func->num_frame_slots || !func->num_vregs || func->keep_frame_memory)
        return true;
    int *slot_of = malloc(func->num_vregs * sizeof(*slot_of));
    bool *escapes = calloc(func->num_frame_slots, sizeof(*escapes));
    bool *read = calloc(func->num_frame_slots, sizeof(*read));
    bool *addressed = calloc(func->num_frame_slots, sizeof(*addressed));
    bool *dead = calloc(func->num_instrs ? func->num_instrs : 1, sizeof(*dead));
    if (!slot_of || !escapes || !read || !addressed || !dead) {
        free(slot_of);
        free(escapes);
        free(read);
        free(addressed);
        free(dead);
        return false;
    }
    mir_private_frame_slots(func, slot_of, escapes);

    bool changed = false;
    mir_frame_store_t stores[MIR_FRAME_STORES];
    size_t count = 0;
    /* A run of one block's instructions executes in order: the stores
     * known are those since the run began. */
    for (size_t i = 0; i < func->num_instrs; i++) {
        anvil_mir_instr_t *instr = &func->instrs[i];
        if (i == 0 || instr->block != func->instrs[i - 1].block)
            count = 0;
        bool access = (instr->op == ANVIL_MIR_OP_LOAD && instr->num_uses == 1) || (instr->op == ANVIL_MIR_OP_STORE && instr->num_uses == 2);
        anvil_mir_vreg_t base = access ? instr->uses[instr->op == ANVIL_MIR_OP_LOAD ? 0 : 1] : ANVIL_MIR_NO_VREG;
        int slot = base < func->num_vregs ? slot_of[base] : -1;
        anvil_mir_vreg_t value = instr->op == ANVIL_MIR_OP_LOAD ? instr->def : access ? instr->uses[0] : ANVIL_MIR_NO_VREG;
        if (slot >= 0 && !escapes[slot] && value < func->num_vregs) {
            const anvil_mir_vreg_info_t *info = &func->vregs[value];
            int64_t offset = mir_access_offset(instr), bytes = (int64_t)anvil_mir_size_bytes(info->size_bits);
            if (instr->op == ANVIL_MIR_OP_LOAD) {
                size_t found = count;
                bool same_class = false;
                for (size_t k = 0; k < count && found == count; k++) {
                    const anvil_mir_vreg_info_t *stored = &func->vregs[stores[k].value];
                    bool scalar_classes = (stored->reg_class == ANVIL_MIR_REG_GPR || stored->reg_class == ANVIL_MIR_REG_FPR) &&
                                          (info->reg_class == ANVIL_MIR_REG_GPR || info->reg_class == ANVIL_MIR_REG_FPR);
                    if (stores[k].slot == slot && stores[k].offset == offset && stores[k].bytes == bytes && stored->size_bits == info->size_bits &&
                        (stored->reg_class == info->reg_class || scalar_classes)) {
                        found = k;
                        same_class = stored->reg_class == info->reg_class;
                    }
                }
                if (found < count) {
                    instr->op = same_class ? ANVIL_MIR_OP_COPY : ANVIL_MIR_OP_BITCAST;
                    instr->uses[0] = stores[found].value;
                    instr->has_imm = false;
                    instr->imm = 0;
                    instr->memory_access = (anvil_memory_access_t){0};
                    changed = true;
                }
            } else {
                size_t kept = 0;
                for (size_t k = 0; k < count; k++)
                    if (stores[k].slot != slot || stores[k].offset + stores[k].bytes <= offset || offset + bytes <= stores[k].offset)
                        stores[kept++] = stores[k];
                count = kept;
                const anvil_mir_vreg_info_t *stored = &func->vregs[value];
                if (!stored->has_fixed_reg && !stored->is_live_in && value != base) {
                    if (count == MIR_FRAME_STORES) {
                        memmove(stores, stores + 1, (count - 1) * sizeof(*stores));
                        count--;
                    }
                    stores[count++] = (mir_frame_store_t){slot, offset, bytes, value};
                }
            }
        }
        /* A value redefined no longer is what its store wrote. */
        if (instr->def != ANVIL_MIR_NO_VREG) {
            size_t kept = 0;
            for (size_t k = 0; k < count; k++)
                if (stores[k].value != instr->def)
                    stores[kept++] = stores[k];
            count = kept;
        }
    }

    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        if (instr->op == ANVIL_MIR_OP_LOAD && instr->num_uses == 1 && instr->uses[0] < func->num_vregs && slot_of[instr->uses[0]] >= 0)
            read[slot_of[instr->uses[0]]] = true;
    }
    size_t removed = 0;
    for (size_t i = 0; i < func->num_instrs; i++) {
        const anvil_mir_instr_t *instr = &func->instrs[i];
        int slot = instr->op == ANVIL_MIR_OP_STORE && instr->num_uses == 2 && instr->uses[1] < func->num_vregs ? slot_of[instr->uses[1]] : -1;
        if (slot >= 0 && !escapes[slot] && !read[slot]) {
            dead[i] = true;
            removed++;
        }
    }
    for (size_t v = 0; v < func->num_vregs; v++)
        if (slot_of[v] >= 0)
            addressed[slot_of[v]] = true;
    for (size_t s = 0; s < func->num_frame_slots; s++)
        if (!escapes[s] && !read[s] && addressed[s]) {
            func->frame_slots[s].size_bytes = 0;
            func->frame_slots[s].align_bytes = 1;
            changed = true;
        }
    if (removed) {
        size_t kept = 0;
        for (size_t i = 0; i < func->num_instrs; i++) {
            if (dead[i]) {
                free_instr_contents(&func->instrs[i]);
                continue;
            }
            func->instrs[kept++] = func->instrs[i];
        }
        func->num_instrs = kept;
        recompute_block_instr_ranges(func);
        changed = true;
    }
    free(slot_of);
    free(escapes);
    free(read);
    free(addressed);
    free(dead);
    if (changed)
        anvil_mir_clear_allocations(func);
    return true;
}

bool anvil_mir_optimize_before_allocation(anvil_mir_func_t *func, anvil_mir_address_mode_fn legal, anvil_mir_expensive_constant_fn expensive,
                                          void *user)
{
    if (!func || !mir_drop_in_place_stack_args(func))
        return false;
    mir_bitcasts_to_copies(func);
    if (!mir_identities_to_copies(func))
        return false;
    /* Blocks numbered in layout order; test blocks shrink before they are
     * measured for duplication. */
    /* PHI moves fold into their sources before a test block's copy gives
     * those sources a second definition.  The copies value numbering
     * leaves unread go before the address folds count readers. */
    return mir_forward_frame_stores(func) && anvil_mir_order_blocks(func) && (!legal || mir_distribute_address_constants(func, legal, user)) &&
           anvil_mir_local_cse(func) && mir_remove_dead_values(func) && mir_fold_frame_offsets(func) &&
           (!legal || anvil_mir_fold_address_arithmetic(func, legal, user)) &&
           anvil_mir_hoist_loop_constants(func, expensive, user) && mir_coalesce(func, true) && anvil_mir_duplicate_branch_targets(func, 4) &&
           mir_sink_exit_copies(func) && mir_remove_dead_values(func);
}
