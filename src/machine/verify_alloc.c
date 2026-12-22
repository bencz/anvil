#include "machine_internal.h"
#include "anvil/anvil_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
                if (result || in_place)
                    continue;
                if (instr->scratch[func->vregs[value].reg_class] >> assignment->phys_reg & 1)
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
                    if (instr->clobbers[reg_class] & (UINT64_C(1) << assignment->phys_reg))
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

/* The register a value is allocated to (anvil_mir_register_key), or SIZE_MAX for a value in no register: spilled, unassigned or
 * registerless. */
static size_t register_key(const anvil_mir_func_t *func, anvil_mir_vreg_t value)
{
    if (value >= func->num_vregs || func->vregs[value].registerless)
        return SIZE_MAX;
    const anvil_regalloc_assignment_t *assignment = &func->assignments[value];
    if (assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= ANVIL_MIR_CLASS_REGISTERS)
        return SIZE_MAX;
    return anvil_mir_register_key(func->vregs[value].reg_class, assignment->phys_reg);
}

/* Each register holds some contents (a number; 0: unknown) and each value
 * the contents it was given.  Within a block, a definition gives its
 * register new contents, except a copy, truncation or extension view in
 * the register of its operand, which keeps them (both values hold the same
 * bits); clobbers and printer scratch give their registers new contents.
 * Values live into a block start with the contents of their register,
 * those sharing one alike: each predecessor's end checks they hold them. */
bool anvil_mir_verify_registers(const anvil_mir_func_t *func, char *error, size_t error_len)
{
    if (!func->assignments || !func->num_vregs || !func->num_instrs)
        return true;

    anvil_mir_liveness_t liveness;
    if (!anvil_mir_compute_liveness(func, &liveness))
        return anvil_format_failure(error, error_len, "out of memory verifying registers");
    size_t *holds = calloc(ANVIL_MIR_REGISTER_KEYS, sizeof(*holds));
    /* contents[v] counts in block b only when stamp[v] is b + 1. */
    size_t *contents = calloc(func->num_vregs, sizeof(*contents));
    size_t *stamp = calloc(func->num_vregs, sizeof(*stamp));
    const anvil_mir_instr_t **defs = anvil_mir_single_definitions(func);
    bool valid = holds && contents && stamp && defs;
    if (!valid)
        anvil_format_failure(error, error_len, "out of memory verifying registers");
    size_t next = 1, words = liveness.words_per_block;
#define HELD(v) (stamp[(v)] == block + 1 ? contents[(v)] : 0)
    for (size_t block = 0; valid && block < func->num_blocks; block++) {
        size_t first = liveness.first_instr[block], last = liveness.last_instr[block];
        if (first == SIZE_MAX)
            continue;
        const uint64_t *live_in = &liveness.live_in[block * words];
        const uint64_t *live_out = &liveness.live_out[block * words];
        memset(holds, 0, ANVIL_MIR_REGISTER_KEYS * sizeof(*holds));
        for (size_t word = 0; word < words; word++) {
            for (size_t bit = 0; bit < 64 && live_in[word] >> bit; bit++) {
                size_t value = word * 64 + bit;
                size_t key = live_in[word] >> bit & 1 ? register_key(func, (anvil_mir_vreg_t)value) : SIZE_MAX;
                if (key == SIZE_MAX)
                    continue;
                if (!holds[key])
                    holds[key] = next++;
                contents[value] = holds[key];
                stamp[value] = block + 1;
            }
        }
        for (size_t index = first; valid && index <= last; index++) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            if (instr->block != block)
                continue;
            for (size_t use = 0; valid && use < instr->num_uses; use++) {
                anvil_mir_vreg_t value = instr->uses[use];
                size_t key = register_key(func, value);
                if (key != SIZE_MAX && HELD(value) && holds[key] != HELD(value))
                    valid = anvil_format_failure(error, error_len, "instruction %zu reads vreg %u from register %d, which holds another value", index,
                                                 (unsigned)value, func->assignments[value].phys_reg);
            }
            for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
                uint64_t written = anvil_mir_instr_overwrites(func, instr, (anvil_mir_reg_class_t)reg_class);
                for (size_t reg = 0; written; reg++, written >>= 1)
                    if (written & 1)
                        holds[anvil_mir_register_key((anvil_mir_reg_class_t)reg_class, (int)reg)] = next++;
            }
            size_t key = instr->def == ANVIL_MIR_NO_VREG ? SIZE_MAX : register_key(func, instr->def);
            if (key == SIZE_MAX)
                continue;
            anvil_mir_vreg_t source = instr->num_uses == 1 ? instr->uses[0] : ANVIL_MIR_NO_VREG;
            bool view = (instr->op == ANVIL_MIR_OP_COPY || instr->op == ANVIL_MIR_OP_TRUNC || anvil_mir_extension_view(func, defs, instr)) &&
                        source != ANVIL_MIR_NO_VREG && register_key(func, source) == key && HELD(source) && holds[key] == HELD(source);
            if (!view)
                holds[key] = next++;
            contents[instr->def] = holds[key];
            stamp[instr->def] = block + 1;
        }
        for (size_t word = 0; valid && word < words; word++) {
            for (size_t bit = 0; valid && bit < 64 && live_out[word] >> bit; bit++) {
                size_t value = word * 64 + bit;
                size_t key = live_out[word] >> bit & 1 ? register_key(func, (anvil_mir_vreg_t)value) : SIZE_MAX;
                if (key != SIZE_MAX && HELD(value) && holds[key] != HELD(value))
                    valid = anvil_format_failure(error, error_len, "vreg %zu, live out of block %zu, no longer holds register %d", value, block,
                                                 func->assignments[value].phys_reg);
            }
        }
    }
#undef HELD
    free(holds);
    free(contents);
    free(stamp);
    free(defs);
    anvil_mir_liveness_destroy(&liveness);
    return valid;
}
