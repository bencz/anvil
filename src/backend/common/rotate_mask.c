#include "rotate_mask.h"
#include "anvil/anvil_internal.h"

static uint64_t rotate_left(uint64_t value, unsigned amount, unsigned width)
{
    value &= anvil_opt_width_mask(width);
    amount %= width;
    return amount ? ((value << amount) | (value >> (width - amount))) & anvil_opt_width_mask(width) : value;
}

bool anvil_rotate_mask_of(anvil_mir_opcode_t op, int64_t imm, unsigned bits, unsigned width, anvil_rotate_mask_t *out)
{
    if ((bits != 32 && bits != 64) || (width != 32 && width != 64) || bits > width)
        return false;
    uint64_t operand = anvil_opt_width_mask(bits);
    out->width = width;
    switch (op) {
    case ANVIL_MIR_OP_MUL: {
        uint64_t value = (uint64_t)imm & operand;
        if (!value || (value & (value - 1)))
            return false;
        unsigned shift = 0;
        while ((UINT64_C(1) << shift) != value)
            shift++;
        imm = shift;
    }
        /* fall through */
    case ANVIL_MIR_OP_SHL:
        if (imm < 0 || (uint64_t)imm >= bits)
            return false;
        /* The bits rotated in at the bottom are masked off; with bits <
         * width the register's upper bits rotate in there too. */
        out->rotate = (unsigned)imm;
        out->mask = operand & ~anvil_opt_width_mask((unsigned)imm);
        return true;
    case ANVIL_MIR_OP_SHR:
        if (imm < 0 || (uint64_t)imm >= bits)
            return false;
        out->rotate = (width - (unsigned)imm) % width;
        out->mask = anvil_opt_width_mask(bits - (unsigned)imm);
        return true;
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_ZEXT:
        out->rotate = 0;
        out->mask = (uint64_t)imm & operand;
        return out->mask != 0;
    default:
        return false;
    }
}

anvil_rotate_mask_t anvil_rotate_mask_then(const anvil_rotate_mask_t *first, const anvil_rotate_mask_t *second)
{
    /* rotl(rotl(x, r1) & m1, r2) & m2 = rotl(x, r1 + r2) & rotl(m1, r2) & m2 */
    anvil_rotate_mask_t out;
    out.width = first->width;
    out.rotate = (first->rotate + second->rotate) % first->width;
    out.mask = rotate_left(first->mask, second->rotate, first->width) & second->mask;
    return out;
}

/* The lowest and highest set bits of a nonzero `mask` (LSB numbering) and
 * whether every bit between them is set. */
static bool one_run(uint64_t mask, unsigned width, unsigned *low, unsigned *high)
{
    *low = 0;
    *high = width - 1;
    while (!((mask >> *low) & 1))
        (*low)++;
    while (!((mask >> *high) & 1))
        (*high)--;
    return mask == (anvil_opt_width_mask(*high + 1) & ~anvil_opt_width_mask(*low));
}

bool anvil_rotate_mask_bit_range(uint64_t mask, unsigned width, unsigned *begin, unsigned *end)
{
    if (width < 2 || width > 64)
        return false;
    mask &= anvil_opt_width_mask(width);
    if (!mask)
        return false;
    unsigned low, high;
    if (one_run(mask, width, &low, &high)) {
        *begin = width - 1 - high;
        *end = width - 1 - low;
        return true;
    }
    /* Wrapping: the zeros are one run inside the register, the ones the
     * bits above it and below it. */
    uint64_t zeros = ~mask & anvil_opt_width_mask(width);
    if (!one_run(zeros, width, &low, &high))
        return false;
    *begin = width - low;
    *end = width - 2 - high;
    return true;
}

bool anvil_rotate_mask_range(const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end)
{
    return anvil_rotate_mask_bit_range(rm->mask, rm->width, begin, end);
}

bool anvil_rotate_mask_run(const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end)
{
    return anvil_rotate_mask_range(rm, begin, end) && *begin <= *end;
}

/* The operand width (32 or 64; 0: neither) of GPR vreg `vreg`. */
static unsigned gpr_bits(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, vreg);
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR)
        return 0;
    return info->size_bits == 32 || info->size_bits == 64 ? info->size_bits : 0;
}

/* The instruction at `index` on `bits`-bit operands: its constant and
 * the operand it applies to (the first; either for an AND).  A zero
 * extension of a byte, halfword or word to 32 or 64 bits is an AND of its
 * operand's register with the source's bits. */
static bool instr_operand(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                          int64_t *imm, anvil_mir_vreg_t *operand, unsigned *bits)
{
    if (info->op == ANVIL_MIR_OP_ZEXT && info->num_uses == 1 && info->def != ANVIL_MIR_NO_VREG) {
        *operand = anvil_mir_get_instr_use(mir, index, 0);
        const anvil_mir_vreg_info_t *from = *operand == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, *operand);
        *bits = gpr_bits(mir, info->def);
        if (!from || from->reg_class != ANVIL_MIR_REG_GPR || (from->size_bits != 8 && from->size_bits != 16 && from->size_bits != 32) ||
            from->size_bits >= *bits)
            return false;
        *imm = (int64_t)anvil_opt_width_mask(from->size_bits);
        return true;
    }
    if (info->num_uses != 2 || info->def == ANVIL_MIR_NO_VREG ||
        (info->op != ANVIL_MIR_OP_SHL && info->op != ANVIL_MIR_OP_SHR && info->op != ANVIL_MIR_OP_AND && info->op != ANVIL_MIR_OP_MUL))
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, index, 0), rhs = anvil_mir_get_instr_use(mir, index, 1);
    if (anvil_mir_isel_constant(facts, rhs, imm))
        *operand = lhs;
    else if (info->op == ANVIL_MIR_OP_AND && anvil_mir_isel_constant(facts, lhs, imm))
        *operand = rhs;
    else
        return false;
    *bits = gpr_bits(mir, info->def);
    return *bits && gpr_bits(mir, *operand) == *bits;
}

bool anvil_mir_rotate_mask_pair(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned min_width,
                                anvil_rotate_mask_t *out, size_t *reader, size_t *between, anvil_mir_vreg_t *source)
{
    anvil_mir_instr_info_t info, next;
    int64_t first_imm, second_imm;
    unsigned first_bits, second_bits;
    anvil_mir_vreg_t operand;
    if (!anvil_mir_get_instr_info(mir, index, &info) || !instr_operand(mir, facts, index, &info, &first_imm, source, &first_bits))
        return false;
    size_t at = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(mir, at, &next))
        return false;
    *between = SIZE_MAX;
    anvil_mir_vreg_t read = info.def;
    if (next.op == ANVIL_MIR_OP_ZEXT && first_bits == 32 && gpr_bits(mir, next.def) == 64) {
        /* The zero extension's reader, the first operand's register
         * still holding it there. */
        size_t extension = at;
        read = next.def;
        at = anvil_mir_isel_only_reader(mir, facts, extension, ANVIL_MIR_ISEL_FOLD_WINDOW);
        if (at == SIZE_MAX || !anvil_mir_isel_keeps(mir, facts, extension, at, *source) || !anvil_mir_get_instr_info(mir, at, &next))
            return false;
        *between = extension;
    }
    if (!instr_operand(mir, facts, at, &next, &second_imm, &operand, &second_bits) || operand != read ||
        (*between == SIZE_MAX ? second_bits != first_bits : second_bits != 64))
        return false;
    unsigned width = second_bits > min_width ? second_bits : min_width;
    anvil_rotate_mask_t first, second;
    if (!anvil_rotate_mask_of(info.op, first_imm, first_bits, width, &first) || !anvil_rotate_mask_of(next.op, second_imm, second_bits, width, &second))
        return false;
    *out = anvil_rotate_mask_then(&first, &second);
    *reader = at;
    return true;
}

/* The field of the insert at `insert`: `value` as the rotate-and-mask of
 * one instruction or of a pair (through a zero extension between), at
 * least `min_width` bits wide.  Fills the field, its rotate-and-mask and
 * the members after the first (F's instructions, in order). */
static bool insert_field(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t insert, anvil_mir_vreg_t value, unsigned min_width,
                         anvil_bitfield_insert_t *out)
{
    size_t last = anvil_mir_isel_definition_before(mir, insert, value, ANVIL_MIR_ISEL_FOLD_WINDOW);
    anvil_mir_instr_info_t info;
    int64_t imm;
    anvil_mir_vreg_t operand;
    unsigned bits;
    if (last == SIZE_MAX || !anvil_mir_get_instr_info(mir, last, &info) || !instr_operand(mir, facts, last, &info, &imm, &operand, &bits))
        return false;
    /* A pair ending at `last`: its first instruction defines `last`'s
     * operand, or the operand of the zero extension defining it. */
    size_t first = anvil_mir_isel_definition_before(mir, last, operand, ANVIL_MIR_ISEL_FOLD_WINDOW);
    for (int depth = 0; depth < 2 && first != SIZE_MAX; depth++) {
        size_t reader, between;
        anvil_mir_vreg_t source;
        anvil_rotate_mask_t rm;
        if (anvil_mir_rotate_mask_pair(mir, facts, first, min_width, &rm, &reader, &between, &source) && reader == last) {
            out->rm = rm;
            out->field = source;
            out->count = 1;
            out->members[out->count++] = first;
            if (between != SIZE_MAX)
                out->members[out->count++] = between;
            out->members[out->count++] = last;
            return true;
        }
        anvil_mir_instr_info_t extension;
        if (depth > 0 || !anvil_mir_get_instr_info(mir, first, &extension) || extension.op != ANVIL_MIR_OP_ZEXT || extension.num_uses != 1)
            break;
        first = anvil_mir_isel_definition_before(mir, first, anvil_mir_get_instr_use(mir, first, 0), ANVIL_MIR_ISEL_FOLD_WINDOW);
    }
    unsigned width = bits > min_width ? bits : min_width;
    if (!anvil_rotate_mask_of(info.op, imm, bits, width, &out->rm))
        return false;
    out->field = operand;
    out->members[1] = last;
    out->count = 2;
    return true;
}

/* Whether `vreg`'s register is a register the printer may name. */
static bool in_register(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int *phys)
{
    const anvil_regalloc_assignment_t *at = anvil_mir_get_assignment(mir, vreg);
    if (!at || anvil_mir_isel_in_place(facts, vreg) || at->spilled || at->phys_reg < 0)
        return false;
    *phys = at->phys_reg;
    return true;
}

bool anvil_mir_bitfield_insert(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned min_width,
                               anvil_bitfield_spells_fn spells, void *ctx, anvil_bitfield_insert_t *out)
{
    /* A field starts with its mask, its shift or multiply into place, or
     * its zero extension. */
    anvil_mir_instr_info_t first;
    if (!anvil_mir_get_instr_info(mir, index, &first) || (first.op != ANVIL_MIR_OP_AND && first.op != ANVIL_MIR_OP_SHL && first.op != ANVIL_MIR_OP_SHR &&
                                                           first.op != ANVIL_MIR_OP_MUL && first.op != ANVIL_MIR_OP_ZEXT))
        return false;
    /* The OR: the only reader of `index`'s result, directly or through the
     * rest of the field's instructions. */
    size_t insert = index;
    anvil_mir_instr_info_t info = {0};
    for (int step = 0; step < 3 && info.op != ANVIL_MIR_OP_OR; step++) {
        insert = anvil_mir_isel_only_reader(mir, facts, insert, ANVIL_MIR_ISEL_FOLD_WINDOW);
        if (insert == SIZE_MAX || !anvil_mir_get_instr_info(mir, insert, &info))
            return false;
    }
    if (info.op != ANVIL_MIR_OP_OR || info.num_uses != 2 || info.def == ANVIL_MIR_NO_VREG)
        return false;
    unsigned bits = gpr_bits(mir, info.def);
    anvil_mir_vreg_t operands[2] = {anvil_mir_get_instr_use(mir, insert, 0), anvil_mir_get_instr_use(mir, insert, 1)};
    if (!bits || operands[0] == operands[1] || operands[0] >= facts->num_vregs || operands[1] >= facts->num_vregs)
        return false;
    uint64_t low = anvil_opt_width_mask(bits);
    for (int side = 0; side < 2; side++) {
        /* base & C, C clearing the field's bits, or base zero-extended
         * where the field is every bit above base's width: the insert
         * replaces those bits of base's register whatever they hold. */
        size_t clear = anvil_mir_isel_definition_before(mir, insert, operands[side], ANVIL_MIR_ISEL_FOLD_WINDOW);
        anvil_mir_instr_info_t clear_info;
        int64_t keep;
        anvil_mir_vreg_t base;
        unsigned base_bits;
        anvil_bitfield_insert_t found;
        if (clear == SIZE_MAX || facts->use_count[operands[0]] != 1 || facts->use_count[operands[1]] != 1 ||
            !anvil_mir_get_instr_info(mir, clear, &clear_info) || (clear_info.op != ANVIL_MIR_OP_AND && clear_info.op != ANVIL_MIR_OP_ZEXT) ||
            !instr_operand(mir, facts, clear, &clear_info, &keep, &base, &base_bits) || base_bits != bits)
            continue;
        if (!insert_field(mir, facts, insert, operands[1 - side], min_width, &found) || found.rm.mask != (~(uint64_t)keep & low) || !spells(ctx, &found.rm))
            continue;
        found.members[0] = clear;
        found.base = base;
        found.insert = insert;
        /* `index` is the first member: the printer meets the group there. */
        bool member = false, first = true;
        for (size_t m = 0; m < found.count; m++) {
            member = member || found.members[m] == index;
            first = first && found.members[m] >= index;
        }
        /* Base and field still in their registers at the OR, and the
         * result in base's register or else not in the field's (the insert
         * copies base there first). */
        int result, kept, inserted;
        if (!member || !first || !in_register(mir, facts, info.def, &result) || !in_register(mir, facts, base, &kept) ||
            !in_register(mir, facts, found.field, &inserted) ||
            (result != kept && result == inserted) || !anvil_mir_isel_keeps_past(mir, facts, clear, insert, base, found.members, found.count) ||
            !anvil_mir_isel_keeps_past(mir, facts, found.members[1], insert, found.field, found.members, found.count))
            continue;
        *out = found;
        return true;
    }
    return false;
}

bool anvil_bitfield_insert_member(const anvil_bitfield_insert_t *insert, size_t index)
{
    for (size_t m = 0; insert->insert != SIZE_MAX && m < insert->count; m++)
        if (insert->members[m] == index)
            return true;
    return false;
}
