/*
 * ANVIL - MachineIR text dump (debugging).
 */

#include "machine_internal.h"

#include <inttypes.h>

static const char *const mir_op_names[] = {
    [ANVIL_MIR_OP_INVALID] = "INVALID",
    [ANVIL_MIR_OP_MOV] = "MOV",
    [ANVIL_MIR_OP_COPY] = "COPY",
    [ANVIL_MIR_OP_ADD] = "ADD",
    [ANVIL_MIR_OP_SUB] = "SUB",
    [ANVIL_MIR_OP_MUL] = "MUL",
    [ANVIL_MIR_OP_DIV] = "DIV",
    [ANVIL_MIR_OP_SDIV] = "SDIV",
    [ANVIL_MIR_OP_UDIV] = "UDIV",
    [ANVIL_MIR_OP_FDIV] = "FDIV",
    [ANVIL_MIR_OP_SMOD] = "SMOD",
    [ANVIL_MIR_OP_UMOD] = "UMOD",
    [ANVIL_MIR_OP_AND] = "AND",
    [ANVIL_MIR_OP_OR] = "OR",
    [ANVIL_MIR_OP_XOR] = "XOR",
    [ANVIL_MIR_OP_SHL] = "SHL",
    [ANVIL_MIR_OP_SHR] = "SHR",
    [ANVIL_MIR_OP_SAR] = "SAR",
    [ANVIL_MIR_OP_NEG] = "NEG",
    [ANVIL_MIR_OP_NOT] = "NOT",
    [ANVIL_MIR_OP_FABS] = "FABS",
    [ANVIL_MIR_OP_ZEXT] = "ZEXT",
    [ANVIL_MIR_OP_SEXT] = "SEXT",
    [ANVIL_MIR_OP_TRUNC] = "TRUNC",
    [ANVIL_MIR_OP_BITCAST] = "BITCAST",
    [ANVIL_MIR_OP_SITOFP] = "SITOFP",
    [ANVIL_MIR_OP_UITOFP] = "UITOFP",
    [ANVIL_MIR_OP_FPTOSI] = "FPTOSI",
    [ANVIL_MIR_OP_FPTOUI] = "FPTOUI",
    [ANVIL_MIR_OP_FPEXT] = "FPEXT",
    [ANVIL_MIR_OP_FPTRUNC] = "FPTRUNC",
    [ANVIL_MIR_OP_SELECT] = "SELECT",
    [ANVIL_MIR_OP_CMP] = "CMP",
    [ANVIL_MIR_OP_CMP_EQ] = "CMP_EQ",
    [ANVIL_MIR_OP_CMP_NE] = "CMP_NE",
    [ANVIL_MIR_OP_CMP_LT] = "CMP_LT",
    [ANVIL_MIR_OP_CMP_LE] = "CMP_LE",
    [ANVIL_MIR_OP_CMP_GT] = "CMP_GT",
    [ANVIL_MIR_OP_CMP_GE] = "CMP_GE",
    [ANVIL_MIR_OP_CMP_ULT] = "CMP_ULT",
    [ANVIL_MIR_OP_CMP_ULE] = "CMP_ULE",
    [ANVIL_MIR_OP_CMP_UGT] = "CMP_UGT",
    [ANVIL_MIR_OP_CMP_UGE] = "CMP_UGE",
    [ANVIL_MIR_OP_FCMP] = "FCMP",
    [ANVIL_MIR_OP_SYMBOL_ADDR] = "SYMBOL_ADDR",
    [ANVIL_MIR_OP_LOAD] = "LOAD",
    [ANVIL_MIR_OP_STORE] = "STORE",
    [ANVIL_MIR_OP_FRAME_ADDR] = "FRAME_ADDR",
    [ANVIL_MIR_OP_DYN_ALLOCA] = "DYN_ALLOCA",
    [ANVIL_MIR_OP_INCOMING_STACK_ARG] = "INCOMING_STACK_ARG",
    [ANVIL_MIR_OP_CALL] = "CALL",
    [ANVIL_MIR_OP_CALL_STACK_ARG] = "CALL_STACK_ARG",
    [ANVIL_MIR_OP_RET] = "RET",
    [ANVIL_MIR_OP_BR] = "BR",
    [ANVIL_MIR_OP_BR_COND] = "BR_COND",
    [ANVIL_MIR_OP_SPILL_LOAD] = "SPILL_LOAD",
    [ANVIL_MIR_OP_SPILL_STORE] = "SPILL_STORE",
    [ANVIL_MIR_OP_KEEPALIVE] = "KEEPALIVE",
    [ANVIL_MIR_OP_CALL_RESULT] = "CALL_RESULT",
    [ANVIL_MIR_OP_RET_VALUE_PART] = "RET_VALUE_PART",
    [ANVIL_MIR_OP_VA_START] = "VA_START",
    [ANVIL_MIR_OP_ATOMIC] = "ATOMIC",
    [ANVIL_MIR_OP_VECTOR] = "VECTOR",
    [ANVIL_MIR_OP_SCALAR] = "SCALAR",
    [ANVIL_MIR_OP_DECIMAL] = "DECIMAL",
    [ANVIL_MIR_OP_STACK_SAVE] = "STACK_SAVE",
    [ANVIL_MIR_OP_STACK_RESTORE] = "STACK_RESTORE",
};

_Static_assert(sizeof(mir_op_names) / sizeof(mir_op_names[0]) == ANVIL_MIR_OP_STACK_RESTORE + 1, "every MIR opcode has a dump name");

/* A lane conversion's shape, by the IR operation's name; NULL for the
 * other shapes. */
static const char *mir_shape_name(uint8_t shape)
{
    switch (shape) {
    case ANVIL_VECTOR_SHAPE_WIDEN_LOW: return anvil_op_info(ANVIL_OP_WIDEN_LOW)->name;
    case ANVIL_VECTOR_SHAPE_WIDEN_HIGH: return anvil_op_info(ANVIL_OP_WIDEN_HIGH)->name;
    case ANVIL_VECTOR_SHAPE_NARROW: return anvil_op_info(ANVIL_OP_NARROW)->name;
    default: return NULL;
    }
}

static const char *const mir_class_names[ANVIL_MIR_REG_CLASS_COUNT] = {
    [ANVIL_MIR_REG_GPR] = "gpr",
    [ANVIL_MIR_REG_FPR] = "fpr",
    [ANVIL_MIR_REG_FLAGS] = "flags",
    [ANVIL_MIR_REG_SPECIAL] = "special",
    [ANVIL_MIR_REG_VECTOR] = "vector",
};

/* `%v`, then where allocation put it: `:r<register>`, `:s<spill slot>`. */
static void dump_vreg(FILE *out, const anvil_mir_func_t *func, anvil_mir_vreg_t vreg)
{
    if (vreg == ANVIL_MIR_NO_VREG || vreg >= func->num_vregs) {
        fprintf(out, "%%?");
        return;
    }
    fprintf(out, "%%%u", (unsigned)vreg);
    if (!func->assignments)
        return;
    const anvil_regalloc_assignment_t *assignment = &func->assignments[vreg];
    if (assignment->spilled)
        fprintf(out, ":s%d", assignment->spill_slot);
    else if (assignment->phys_reg >= 0)
        fprintf(out, ":r%d", assignment->phys_reg);
}

static void dump_masks(FILE *out, const char *label, const uint64_t *masks)
{
    for (size_t reg_class = 0; reg_class < ANVIL_MIR_REG_CLASS_COUNT; reg_class++) {
        if (masks[reg_class])
            fprintf(out, " %s.%s=%#" PRIx64, label, mir_class_names[reg_class] ? mir_class_names[reg_class] : "?", masks[reg_class]);
    }
}

void anvil_mir_dump_func(FILE *out, const anvil_mir_func_t *func)
{
    if (!out || !func)
        return;
    fprintf(out, "mir %s\n", func->name);
    for (size_t vreg = 0; vreg < func->num_vregs; vreg++) {
        const anvil_mir_vreg_info_t *info = &func->vregs[vreg];
        if (!info->is_live_in && !info->has_fixed_reg && !info->registerless)
            continue;
        fprintf(out, "  ");
        dump_vreg(out, func, (anvil_mir_vreg_t)vreg);
        fprintf(out, " %s%u%s%s", mir_class_names[info->reg_class] ? mir_class_names[info->reg_class] : "?", (unsigned)info->size_bits,
                info->is_live_in ? " live-in" : "", info->registerless ? " registerless" : "");
        if (info->has_fixed_reg)
            fprintf(out, " fixed r%d", info->fixed_phys_reg);
        fprintf(out, "\n");
    }
    for (size_t block = 0; block < func->num_blocks; block++) {
        fprintf(out, "b%zu %s%s:\n", block, func->blocks[block].name ? func->blocks[block].name : "", func->blocks[block].cold ? " cold" : "");
        for (size_t index = 0; index < func->num_instrs; index++) {
            const anvil_mir_instr_t *instr = &func->instrs[index];
            if (instr->block != block)
                continue;
            fprintf(out, "  %4zu  ", index);
            if (instr->def != ANVIL_MIR_NO_VREG) {
                dump_vreg(out, func, instr->def);
                fprintf(out, " = ");
            }
            const char *name = (size_t)instr->op < sizeof(mir_op_names) / sizeof(mir_op_names[0]) ? mir_op_names[instr->op] : NULL;
            fprintf(out, "%s", name ? name : "?");
            if (instr->op == ANVIL_MIR_OP_VECTOR || instr->op == ANVIL_MIR_OP_SCALAR) {
                const char *operation = anvil_op_info(instr->ir_op)->name, *shape = mir_shape_name(instr->vector_shape);
                fprintf(out, " %s%s%s", operation ? operation : "?", shape ? " " : "", shape ? shape : "");
            }
            for (size_t use = 0; use < instr->num_uses; use++) {
                fprintf(out, use ? ", " : " ");
                dump_vreg(out, func, instr->uses[use]);
            }
            if (instr->has_imm)
                fprintf(out, " #%" PRId64, instr->imm);
            if (instr->index_scale)
                fprintf(out, " scale %u", (unsigned)instr->index_scale);
            if (instr->byte_reversed)
                fprintf(out, " reversed");
            if (instr->memory_update != ANVIL_MIR_OP_INVALID) {
                const char *update = (size_t)instr->memory_update < sizeof(mir_op_names) / sizeof(mir_op_names[0]) ? mir_op_names[instr->memory_update] : NULL;
                fprintf(out, " update %s", update ? update : "?");
            }
            if (instr->no_zero_case)
                fprintf(out, " no_zero_case");
            if (instr->symbol)
                fprintf(out, " @%s", instr->symbol);
            if (instr->tail)
                fprintf(out, " tail");
            if (instr->spill_slot >= 0)
                fprintf(out, " slot %d", instr->spill_slot);
            if (instr->frame_slot >= 0)
                fprintf(out, " frame %d", instr->frame_slot);
            if (instr->true_block != ANVIL_MIR_NO_BLOCK)
                fprintf(out, " -> b%u", (unsigned)instr->true_block);
            if (instr->false_block != ANVIL_MIR_NO_BLOCK)
                fprintf(out, " else b%u", (unsigned)instr->false_block);
            if (instr->op == ANVIL_MIR_OP_BR_COND && instr->true_probability)
                fprintf(out, " probability %.4f", (double)instr->true_probability / ANVIL_PROB_ONE);
            dump_masks(out, "clobbers", instr->clobbers);
            dump_masks(out, "scratch", instr->scratch);
            fprintf(out, "\n");
        }
    }
}
