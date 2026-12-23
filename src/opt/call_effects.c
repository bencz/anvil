/*
 * ANVIL - Call effects of defined functions
 *
 * What a function's body can do, read from its instructions once its own
 * optimization is over: the effects its calls may have (anvil_effect_t).
 * The pass manager's module run optimizes callees first
 * (anvil_opt_call_order), so a call reads the final facts of every callee
 * not on a cycle with its caller; a callee not done yet has none, so a
 * cycle of calls ends up with every effect it may have.
 */

#include "opt_utils.h"

/* Where an access lands, as the function's callers see it. */
typedef enum {
    MEMORY_OWN,       /* the function's own stack and variable arguments: gone when it returns */
    MEMORY_ARGUMENT,  /* based on a pointer parameter */
    MEMORY_READ_ONLY, /* memory nothing writes */
    MEMORY_OTHER,
} memory_kind_t;

static memory_kind_t memory_kind(const anvil_value_t *pointer)
{
    const anvil_value_t *root = anvil_memory_root(pointer);
    /* The variable arguments and their cursor are the call's copies, which
     * no caller's IR addresses. */
    if (root->kind == ANVIL_VAL_INSTR && (root->data.instr->op == ANVIL_OP_ALLOCA || root->data.instr->op == ANVIL_OP_VA_START))
        return MEMORY_OWN;
    if (root->kind == ANVIL_VAL_PARAM)
        return MEMORY_ARGUMENT;
    return anvil_memory_read_only(pointer) ? MEMORY_READ_ONLY : MEMORY_OTHER;
}

/* The memory effects of reading (`effect` READ_MEMORY) or writing memory
 * of `kind`: none on the function's own stack, nor for reading memory
 * nothing writes. */
static unsigned memory_effects(memory_kind_t kind, unsigned effect)
{
    if (kind == MEMORY_OWN || (kind == MEMORY_READ_ONLY && effect == ANVIL_EFFECT_READ_MEMORY))
        return 0;
    return kind == MEMORY_ARGUMENT ? effect : effect | ANVIL_EFFECT_OTHER_MEMORY;
}

static unsigned access_effects(const anvil_instr_t *access)
{
    bool load = access->op == ANVIL_OP_LOAD;
    const anvil_value_t *pointer = access->operands[load ? 0 : 1];
    size_t size = load ? access->result->type->size : access->operands[0]->type->size;
    unsigned effects = memory_effects(memory_kind(pointer), load ? ANVIL_EFFECT_READ_MEMORY : ANVIL_EFFECT_WRITE_MEMORY);
    if (!anvil_memory_cannot_fault(pointer, size))
        effects |= ANVIL_EFFECT_MAY_TRAP;
    if (access->memory_access.is_volatile)
        effects |= ANVIL_EFFECT_OBSERVABLE;
    return effects;
}

/* A call's effects as its caller's: its memory effects through each
 * pointer argument when the callee touches nothing else. */
static unsigned call_effects(const anvil_instr_t *call)
{
    unsigned effects = anvil_instr_call_effects(call);
    unsigned memory = effects & (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY);
    unsigned others = effects & ~(memory | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_CAPTURE_POINTERS);
    if (!memory || (effects & ANVIL_EFFECT_OTHER_MEMORY))
        return others | (memory ? memory | ANVIL_EFFECT_OTHER_MEMORY : 0);
    for (size_t operand = 1; operand < call->num_operands; operand++) {
        const anvil_value_t *argument = call->operands[operand];
        if (!argument->type || argument->type->kind != ANVIL_TYPE_PTR)
            continue;
        memory_kind_t kind = memory_kind(argument);
        if (memory & ANVIL_EFFECT_READ_MEMORY)
            others |= memory_effects(kind, ANVIL_EFFECT_READ_MEMORY);
        if (memory & ANVIL_EFFECT_WRITE_MEMORY)
            others |= memory_effects(kind, ANVIL_EFFECT_WRITE_MEMORY);
    }
    return others;
}

/* A division traps for a zero divisor, a signed one also for -1 (the
 * quotient of the minimum overflows). */
static bool division_may_trap(const anvil_instr_t *instr)
{
    const anvil_value_t *divisor = instr->operands[1];
    bool is_signed = instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_SMOD;
    return !anvil_opt_is_const_int(divisor) || anvil_opt_is_zero(divisor) || (is_signed && anvil_opt_is_all_ones(divisor));
}

/* A block memory operation's: its ranges' reads and writes, a trap unless both ranges are known objects. */
static unsigned block_effects(const anvil_instr_t *instr)
{
    unsigned effects = instr->memory_access.is_volatile ? ANVIL_EFFECT_OBSERVABLE : 0;
    for (size_t operand = ANVIL_MEM_OPERAND_DST; operand <= ANVIL_MEM_OPERAND_SRC; operand++) {
        const anvil_value_t *pointer;
        size_t size;
        if (!anvil_memory_block_range(instr, operand, &pointer, &size))
            continue;
        bool write = operand == ANVIL_MEM_OPERAND_DST && anvil_mem_op_writes(instr->op);
        effects |= memory_effects(memory_kind(pointer), write ? ANVIL_EFFECT_WRITE_MEMORY : ANVIL_EFFECT_READ_MEMORY);
        if (size == ANVIL_MEMORY_SIZE_UNKNOWN || (size && !anvil_memory_cannot_fault(pointer, size)))
            effects |= ANVIL_EFFECT_MAY_TRAP;
    }
    return effects;
}

static unsigned instruction_effects(const anvil_instr_t *instr)
{
    if (instr->op == ANVIL_OP_CALL)
        return call_effects(instr);
    if (anvil_op_is_mem(instr->op))
        return block_effects(instr);
    if (anvil_op_is_atomic(instr->op))
        return ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OTHER_MEMORY | ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_OBSERVABLE;
    if ((instr->op == ANVIL_OP_LOAD && instr->num_operands == 1 && instr->result) || (instr->op == ANVIL_OP_STORE && instr->num_operands == 2))
        return access_effects(instr);
    if (anvil_op_has(instr->op, ANVIL_OPF_TRAPS))
        return instr->num_operands == 2 && !division_may_trap(instr) ? 0 : ANVIL_EFFECT_MAY_TRAP;
    /* Undefined for some operands (a shift by the width or more): a call
     * must not run where the body would not, as for a trap. */
    return anvil_opt_pure(instr) && !anvil_opt_speculatable(instr) ? ANVIL_EFFECT_MAY_TRAP : 0;
}

bool anvil_opt_infer_call_effects(anvil_func_t *func)
{
    func->effects_ruled_out = 0;
    if (!anvil_opt_definition_final(func) || !func->blocks)
        return true;

    anvil_opt_cfg_t cfg;
    if (!anvil_opt_cfg_build(func, &cfg))
        return false;
    /* Every cycle of blocks has an edge back to a block no later in
     * reverse postorder; without proof that a loop ends, it may not. */
    unsigned effects = 0;
    for (size_t rank = 0; rank < cfg.reachable_count && !effects; rank++) {
        size_t block = cfg.rpo[rank];
        for (size_t edge = cfg.successor_offsets[block]; edge < cfg.successor_offsets[block + 1]; edge++)
            if (cfg.rpo_rank[cfg.successors[edge]] <= rank)
                effects |= ANVIL_EFFECT_MAY_NOT_RETURN;
    }
    for (size_t rank = 0; rank < cfg.reachable_count; rank++)
        for (const anvil_instr_t *instr = cfg.blocks[cfg.rpo[rank]]->first; instr; instr = instr->next)
            effects |= instruction_effects(instr);
    anvil_opt_cfg_destroy(&cfg);

    /* Without pointer parameters there is no argument to capture. */
    bool pointers = func->type->data.func.variadic;
    for (size_t param = 0; param < func->num_params; param++)
        pointers |= func->params[param]->type->kind == ANVIL_TYPE_PTR;
    if (pointers)
        effects |= ANVIL_EFFECT_CAPTURE_POINTERS;
    func->effects_ruled_out = ANVIL_CALL_EFFECTS_ALL & ~effects;
    return true;
}
