#include "machine_internal.h"
#include "anvil/anvil_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether `masks` (an instruction's clobbers or scratch, per class) name
 * the register of `value`'s assignment's alias. */
static bool alias_named(const anvil_mir_func_t *func, const uint64_t *masks, anvil_mir_vreg_t value)
{
    size_t alias = anvil_mir_register_alias(func, anvil_mir_assigned_register(func, value));
    return alias != SIZE_MAX && (masks[anvil_mir_register_key_class(alias)] >> anvil_mir_register_key_reg(alias) & 1);
}

bool anvil_mir_verify_clobbers(const anvil_mir_func_t *func, char *error, size_t error_len)
{
    if (!func->assignments || !func->num_vregs)
        return true;

    anvil_mir_liveness_t liveness;
    if (!anvil_mir_compute_liveness(func, &liveness))
    {
        if (error && error_len)
            snprintf(error, error_len, "out of memory verifying physical clobbers");

        return false;
    }

    uint64_t *live = calloc(liveness.words_per_block, sizeof(*live));
    size_t *previous = calloc(func->num_instrs, sizeof(*previous));
    size_t *last = calloc(func->num_blocks, sizeof(*last));
    bool valid = live && previous && last;
    if (!valid)
    {
        if (error && error_len)
            snprintf(error, error_len, "out of memory verifying physical clobbers");

        goto done;
    }

    for (size_t block = 0; block < func->num_blocks; block++)
        last[block] = SIZE_MAX;

    for (size_t index = 0; index < func->num_instrs; index++)
    {
        size_t block = func->instrs[index].block;
        previous[index] = last[block];
        last[block] = index;
    }

    for (size_t block = 0; block < func->num_blocks; block++)
    {
        memcpy(live, &liveness.live_out[block * liveness.words_per_block], liveness.words_per_block * sizeof(*live));
        for (size_t index = last[block]; index != SIZE_MAX; index = previous[index])
        {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            /* Printer scratch holds no value live across the instruction,
             * nor its operands or result (but in the register the printer
             * forms the result in, or reads an operand from: that operand
             * alone). */
            bool has_scratch = false;
            for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
                has_scratch |= instr->scratch[reg_class] != 0;
            for (size_t value = 0; has_scratch && value < func->num_vregs; value++)
            {
                bool touched = (live[value / 64] >> (value % 64) & 1) || instr->def == value;
                for (size_t operand = 0; operand < instr->num_uses && !touched; operand++)
                    touched = instr->uses[operand] == value;
                const anvil_regalloc_assignment_t *assignment = &func->assignments[value];
                /* A registerless value names a register it never holds. */
                if (!touched || assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= 64 || func->vregs[value].registerless)
                    continue;
                bool result = instr->def == value && instr->has_result_reg && instr->result_reg == assignment->phys_reg;
                for (size_t operand = 0; operand < instr->num_uses && result; operand++)
                    result = instr->uses[operand] != value;
                bool in_place = instr->has_operand_reg && instr->operand_reg == assignment->phys_reg && instr->uses[instr->operand_reg_index] == value &&
                                instr->def != value;
                for (size_t operand = 0; operand < instr->num_uses && in_place; operand++)
                    in_place = operand == instr->operand_reg_index || instr->uses[operand] != value;
                bool own = !result && !in_place && (instr->scratch[func->vregs[value].reg_class] >> assignment->phys_reg & 1);
                if (own || alias_named(func, instr->scratch, (anvil_mir_vreg_t)value))
                {
                    if (error && error_len)
                        snprintf(error, error_len, "instruction %zu uses register %d holding vreg %zu as scratch", index, assignment->phys_reg, value);

                    valid = false;
                    goto done;
                }
            }

            if (instr->def != ANVIL_MIR_NO_VREG)
                live[instr->def / 64] &= ~(UINT64_C(1) << (instr->def % 64));

            bool has_clobbers = false;
            for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++)
                has_clobbers |= instr->clobbers[reg_class] != 0;

            if (has_clobbers)
            {
                for (size_t value = 0; value < func->num_vregs; value++)
                {
                    const anvil_regalloc_assignment_t *assignment = &func->assignments[value];
                    if (!(live[value / 64] & (UINT64_C(1) << (value % 64))) || assignment->spilled || func->vregs[value].registerless ||
                        assignment->phys_reg < 0 || assignment->phys_reg >= 64)
                        continue;

                    anvil_mir_reg_class_t reg_class = func->vregs[value].reg_class;
                    if ((instr->clobbers[reg_class] & (UINT64_C(1) << assignment->phys_reg)) || alias_named(func, instr->clobbers, (anvil_mir_vreg_t)value))
                    {
                        if (error && error_len)
                            snprintf(error, error_len, "instruction %zu clobbers register %d holding live vreg %zu", index, assignment->phys_reg, value);

                        valid = false;
                        goto done;
                    }
                }
            }

            /* Inputs are consumed before implicit writes; results are defined
             * afterwards. Only values live across the instruction must survive. */
            for (size_t operand = 0; operand < instr->num_uses; operand++)
            {
                size_t value = instr->uses[operand];
                live[value / 64] |= UINT64_C(1) << (value % 64);
            }
        }
    }

done:
    free(live);
    free(previous);
    free(last);
    anvil_mir_liveness_destroy(&liveness);
    return valid;
}

size_t anvil_mir_assigned_register(const anvil_mir_func_t *func, anvil_mir_vreg_t value)
{
    if (value >= func->num_vregs || func->vregs[value].registerless)
        return SIZE_MAX;
    const anvil_regalloc_assignment_t *assignment = &func->assignments[value];
    if (assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= ANVIL_MIR_CLASS_REGISTERS)
        return SIZE_MAX;
    return anvil_mir_register_key(func->vregs[value].reg_class, assignment->phys_reg);
}

bool anvil_mir_register_walk_init(anvil_mir_register_walk_t *walk, const anvil_mir_func_t *func)
{
    memset(walk, 0, sizeof(*walk));
    walk->func = func;
    walk->next = 1;
    if (!anvil_mir_compute_liveness(func, &walk->liveness))
        return false;
    walk->holds = calloc(ANVIL_MIR_REGISTER_KEYS, sizeof(*walk->holds));
    walk->owner = malloc(ANVIL_MIR_REGISTER_KEYS * sizeof(*walk->owner));
    walk->contents = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*walk->contents));
    walk->equal = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*walk->equal));
    walk->stamp = calloc(func->num_vregs ? func->num_vregs : 1, sizeof(*walk->stamp));
    walk->defs = anvil_mir_single_definitions(func);
    if (walk->holds && walk->owner && walk->contents && walk->equal && walk->stamp && walk->defs)
        return true;
    anvil_mir_register_walk_destroy(walk);
    return false;
}

void anvil_mir_register_walk_destroy(anvil_mir_register_walk_t *walk)
{
    free(walk->holds);
    free(walk->owner);
    free(walk->contents);
    free(walk->equal);
    free(walk->stamp);
    free(walk->defs);
    anvil_mir_liveness_destroy(&walk->liveness);
    memset(walk, 0, sizeof(*walk));
}

size_t anvil_mir_register_walk_contents(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value)
{
    return value < walk->func->num_vregs && walk->stamp[value] == walk->block + 1 ? walk->contents[value] : 0;
}

size_t anvil_mir_register_walk_equal(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value)
{
    return value < walk->func->num_vregs && walk->stamp[value] == walk->block + 1 ? walk->equal[value] : 0;
}

bool anvil_mir_register_walk_lost(const anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value)
{
    size_t key = anvil_mir_assigned_register(walk->func, value), held = anvil_mir_register_walk_contents(walk, value);
    return key != SIZE_MAX && held && walk->holds[key] != held;
}

static void walk_give(anvil_mir_register_walk_t *walk, anvil_mir_vreg_t value, size_t key, size_t equal)
{
    walk->owner[key] = value;
    walk->contents[value] = walk->holds[key];
    walk->equal[value] = equal ? equal : walk->holds[key];
    walk->stamp[value] = walk->block + 1;
}

void anvil_mir_register_walk_enter(anvil_mir_register_walk_t *walk, size_t block)
{
    walk->block = block;
    memset(walk->holds, 0, ANVIL_MIR_REGISTER_KEYS * sizeof(*walk->holds));
    for (size_t key = 0; key < ANVIL_MIR_REGISTER_KEYS; key++)
        walk->owner[key] = ANVIL_MIR_NO_VREG;
    size_t words = walk->liveness.words_per_block;
    const uint64_t *live_in = &walk->liveness.live_in[block * words];
    for (size_t word = 0; word < words; word++) {
        for (size_t bit = 0; bit < 64 && live_in[word] >> bit; bit++) {
            size_t value = word * 64 + bit;
            size_t key = live_in[word] >> bit & 1 ? anvil_mir_assigned_register(walk->func, (anvil_mir_vreg_t)value) : SIZE_MAX;
            if (key == SIZE_MAX)
                continue;
            if (!walk->holds[key])
                walk->holds[key] = walk->next++;
            walk_give(walk, (anvil_mir_vreg_t)value, key, 0);
        }
    }
}

/* A write to register `key` changes what its alias holds too. */
static void walk_overwrite(anvil_mir_register_walk_t *walk, size_t key)
{
    walk->holds[key] = walk->next++;
    walk->owner[key] = ANVIL_MIR_NO_VREG;
    size_t alias = anvil_mir_register_alias(walk->func, key);
    if (alias != SIZE_MAX) {
        walk->holds[alias] = walk->next++;
        walk->owner[alias] = ANVIL_MIR_NO_VREG;
    }
}

void anvil_mir_register_walk_step(anvil_mir_register_walk_t *walk, const anvil_mir_instr_t *instr)
{
    const anvil_mir_func_t *func = walk->func;
    /* A call keeps only the low bits of a partially preserved register. */
    unsigned call_classes = anvil_mir_clobbered_classes(instr);
    for (size_t key = 0; call_classes && key < ANVIL_MIR_REGISTER_KEYS; key++) {
        anvil_mir_vreg_t owner = walk->owner[key];
        if (owner != ANVIL_MIR_NO_VREG && owner < func->num_vregs &&
            anvil_mir_call_loses_upper_bits(func, call_classes, anvil_mir_register_key_class(key), anvil_mir_register_key_reg(key), func->vregs[owner].size_bits))
            walk_overwrite(walk, key);
    }
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
        uint64_t written = anvil_mir_instr_overwrites(func, instr, (anvil_mir_reg_class_t)reg_class);
        for (size_t reg = 0; written; reg++, written >>= 1) {
            if (written & 1)
                walk_overwrite(walk, anvil_mir_register_key((anvil_mir_reg_class_t)reg_class, (int)reg));
        }
    }
    size_t key = instr->def == ANVIL_MIR_NO_VREG ? SIZE_MAX : anvil_mir_assigned_register(func, instr->def);
    if (key == SIZE_MAX)
        return;
    anvil_mir_vreg_t source = instr->num_uses == 1 ? instr->uses[0] : ANVIL_MIR_NO_VREG;
    size_t held = anvil_mir_register_walk_contents(walk, source);
    bool view = (instr->op == ANVIL_MIR_OP_COPY || instr->op == ANVIL_MIR_OP_TRUNC || anvil_mir_extension_view(func, walk->defs, instr)) && held &&
                anvil_mir_assigned_register(func, source) == key && walk->holds[key] == held;
    bool same_width = instr->op == ANVIL_MIR_OP_COPY && held && func->vregs[source].reg_class == func->vregs[instr->def].reg_class &&
                      func->vregs[source].size_bits == func->vregs[instr->def].size_bits;
    if (!view)
        walk_overwrite(walk, key);
    walk_give(walk, instr->def, key, same_width ? walk->equal[source] : 0);
}

bool anvil_mir_verify_registers(const anvil_mir_func_t *func, char *error, size_t error_len)
{
    if (!func->assignments || !func->num_vregs || !func->num_instrs)
        return true;

    anvil_mir_register_walk_t walk;
    if (!anvil_mir_register_walk_init(&walk, func))
        return anvil_format_failure(error, error_len, "out of memory verifying registers");
    bool valid = true;
    size_t words = walk.liveness.words_per_block;
    for (size_t block = 0; valid && block < func->num_blocks; block++) {
        size_t first = walk.liveness.first_instr[block], last = walk.liveness.last_instr[block];
        if (first == SIZE_MAX)
            continue;
        anvil_mir_register_walk_enter(&walk, block);
        /* Values live in at once in one storage (a register and its
         * alias): no instruction of the walk wrote one over the other. */
        for (size_t key = 0; valid && key < ANVIL_MIR_REGISTER_KEYS; key++) {
            size_t alias = anvil_mir_register_alias(func, key);
            if (alias != SIZE_MAX && walk.owner[key] != ANVIL_MIR_NO_VREG && walk.owner[alias] != ANVIL_MIR_NO_VREG)
                valid = anvil_format_failure(error, error_len, "vregs %u and %u, live into block %zu, share one register's storage", (unsigned)walk.owner[key],
                                             (unsigned)walk.owner[alias], block);
        }
        for (size_t index = first; valid && index <= last; index++) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            if (instr->block != block)
                continue;
            for (size_t use = 0; valid && use < instr->num_uses; use++) {
                anvil_mir_vreg_t value = instr->uses[use];
                if (anvil_mir_register_walk_lost(&walk, value))
                    valid = anvil_format_failure(error, error_len, "instruction %zu reads vreg %u from register %d, which holds another value", index,
                                                 (unsigned)value, func->assignments[value].phys_reg);
            }
            anvil_mir_register_walk_step(&walk, instr);
        }
        const uint64_t *live_out = &walk.liveness.live_out[block * words];
        for (size_t word = 0; valid && word < words; word++) {
            for (size_t bit = 0; valid && bit < 64 && live_out[word] >> bit; bit++) {
                size_t value = word * 64 + bit;
                if (live_out[word] >> bit & 1 && anvil_mir_register_walk_lost(&walk, (anvil_mir_vreg_t)value))
                    valid = anvil_format_failure(error, error_len, "vreg %zu, live out of block %zu, no longer holds register %d", value, block,
                                                 func->assignments[value].phys_reg);
            }
        }
    }
    anvil_mir_register_walk_destroy(&walk);
    return valid;
}
