#include "mir_isel.h"
#include "mir_cond.h"
#include "obj_format.h"
#include "anvil/anvil_internal.h"

#include <stdlib.h>
#include <string.h>

static void count(uint8_t *counter, anvil_mir_vreg_t vreg)
{
    if (counter[vreg] < UINT8_MAX)
        counter[vreg]++;
}

void anvil_mir_isel_facts_destroy(anvil_mir_isel_facts_t *facts)
{
    if (!facts)
        return;
    free(facts->def_count);
    free(facts->use_count);
    free(facts->constant);
    free(facts->symbol);
    free(facts->symbol_align);
    free(facts->low_part);
    free(facts->low_offset);
    free(facts->frame_slot);
    free(facts->materialize);
    free(facts->def_op);
    free(facts->width);
    free(facts->low_bits);
    free(facts->zero_tested);
    free(facts->extended_as);
    memset(facts, 0, sizeof(*facts));
}

/* The bits a known value occupies, at least one. */
static unsigned bit_length(uint64_t value)
{
    unsigned bits = anvil_bit_length(value);
    return bits ? bits : 1;
}

/* The bits an operand may occupy: a non-negative immediate or constant,
 * or the width of a value defined once (one defined again in a loop may
 * have grown since); false when unknown. */
static bool operand_width(const anvil_mir_isel_facts_t *facts, const uint8_t *definitions, anvil_mir_vreg_t vreg, bool has_imm, int64_t imm,
                          unsigned *width)
{
    int64_t value;
    if (vreg == ANVIL_MIR_NO_VREG && has_imm) {
        *width = imm >= 0 ? bit_length((uint64_t)imm) : 0;
        return imm >= 0;
    }
    if (vreg == ANVIL_MIR_NO_VREG || vreg >= facts->num_vregs)
        return false;
    if (anvil_mir_isel_constant(facts, vreg, &value)) {
        *width = value >= 0 ? bit_length((uint64_t)value) : 0;
        return value >= 0;
    }
    *width = definitions[vreg] == 1 ? facts->width[vreg] : 0;
    return *width != 0;
}

/* The narrowest operation the width facts trust to write its whole
 * register: narrower forms may keep the register's upper bits. */
enum { WHOLE_WRITE_BITS = 32 };

/* Low bits of a GPR vreg's register that can be nonzero, from what its
 * single definition at `index` is (0: unknown). */
static uint8_t value_width(const anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info,
                           const anvil_mir_vreg_t *copy_of, const uint8_t *definitions, anvil_mir_isel_load_zero_extends_fn zero_extends, void *ctx)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info->def);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR)
        return 0;
    anvil_mir_vreg_t a = info->num_uses > 0 ? anvil_mir_get_instr_use(mir, index, 0) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t b = info->num_uses > 1 ? anvil_mir_get_instr_use(mir, index, 1) : ANVIL_MIR_NO_VREG;
    const anvil_mir_vreg_info_t *source = a != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, a) : NULL;
    int64_t value;
    switch (info->op) {
    case ANVIL_MIR_OP_MOV:
        return info->has_imm && info->imm >= 0 ? (uint8_t)bit_length((uint64_t)info->imm) : 0;
    case ANVIL_MIR_OP_AND: {
        unsigned width = 0;
        if (anvil_mir_isel_constant(facts, a, &value) && value >= 0)
            width = bit_length((uint64_t)value);
        if (anvil_mir_isel_constant(facts, b, &value) && value >= 0 && (!width || bit_length((uint64_t)value) < width))
            width = bit_length((uint64_t)value);
        return (uint8_t)width;
    }
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR: {
        /* Operands zero above their widths, at least a word wide (narrower
         * forms may keep a register's upper bits): so is the result, when it
         * fits the register. */
        unsigned left, right, width = 0;
        int64_t count = info->imm;
        bool counted = b == ANVIL_MIR_NO_VREG ? info->has_imm : anvil_mir_isel_constant(facts, b, &count);
        if (def->size_bits < WHOLE_WRITE_BITS || !operand_width(facts, definitions, a, false, 0, &left))
            return 0;
        if (info->op == ANVIL_MIR_OP_SHL)
            width = counted && count >= 0 && count < def->size_bits ? left + (unsigned)count : 0;
        else if (operand_width(facts, definitions, b, info->has_imm, info->imm, &right))
            width = (left > right ? left : right) + (info->op == ANVIL_MIR_OP_ADD);
        return width <= def->size_bits ? (uint8_t)width : 0;
    }
    case ANVIL_MIR_OP_ZEXT:
        return source ? (uint8_t)source->size_bits : 0;
    case ANVIL_MIR_OP_TRUNC: {
        /* The register as it was: zero above the source's bound when that
         * fits the narrower value. */
        unsigned width;
        return operand_width(facts, definitions, a, false, 0, &width) && width <= def->size_bits ? (uint8_t)width : 0;
    }
    case ANVIL_MIR_OP_SCALAR: {
        /* A bit count is at most the operation's width, given an operand
         * zero above that width (a form counting each word of the register,
         * or the whole register, would count the rest too). */
        unsigned width;
        bool count = info->ir_op == ANVIL_OP_CTPOP || info->ir_op == ANVIL_OP_CTLZ || info->ir_op == ANVIL_OP_CTTZ;
        return count && info->has_imm && info->imm > 0 && info->imm <= def->size_bits && operand_width(facts, definitions, a, false, 0, &width) &&
                       width <= (unsigned)info->imm
                   ? (uint8_t)bit_length((uint64_t)info->imm)
                   : 0;
    }
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_SPILL_LOAD:
        return zero_extends && zero_extends(ctx, info, def) ? (uint8_t)def->size_bits : 0;
    case ANVIL_MIR_OP_SHR: {
        /* A narrower form may keep the register's bits above the value:
         * they are zero when the operand's are. */
        unsigned width = source ? source->size_bits : 0;
        if (source && def->size_bits < WHOLE_WRITE_BITS && !(operand_width(facts, definitions, a, false, 0, &width) && width <= source->size_bits))
            return 0;
        return source && anvil_mir_isel_constant(facts, b, &value) && value > 0 && value < width ? (uint8_t)(width - value) : 0;
    }
    case ANVIL_MIR_OP_COPY:
        /* copy_of: the copied value, each side defined once (a bitcast's
         * signedness change); its width when it came earlier. */
        return copy_of[info->def] != ANVIL_MIR_NO_VREG && copy_of[info->def] != info->def && copy_of[info->def] < facts->num_vregs
                   ? facts->width[copy_of[info->def]]
                   : 0;
    default:
        return anvil_mir_op_is_any_compare(info->op) ? 1 : 0;
    }
}

/* Readers that need only a value's own bits: stores of it, truncations,
 * == / != compares with zero, and extensions whose result is only compared
 * with zero that way (an extension keeps zero-ness, whether or not it
 * extends), and those whose every reader is such a zero test (zero_tested).
 * From the constants: before the widths, whose load hook may ask. */
static bool build_low_bits(anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, size_t instrs)
{
    size_t n = facts->num_vregs ? facts->num_vregs : 1;
    facts->low_bits = malloc(n * sizeof(*facts->low_bits));
    facts->zero_tested = malloc(n * sizeof(*facts->zero_tested));
    bool *zero_only = facts->zero_tested;
    uint8_t *defined = calloc(n, sizeof(*defined));
    if (!facts->low_bits || !zero_only || !defined) {
        free(defined);
        return false;
    }
    for (size_t v = 0; v < n; v++)
        facts->low_bits[v] = zero_only[v] = true;
    for (bool narrowed = true; narrowed;) {
        narrowed = false;
        for (size_t i = 0; i < instrs; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info))
                continue;
            if (info.def != ANVIL_MIR_NO_VREG && info.def < facts->num_vregs && defined[info.def] < 2)
                defined[info.def] = 1;
            for (size_t u = 0; u < info.num_uses; u++) {
                anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, i, u);
                if (use >= facts->num_vregs)
                    continue;
                int64_t other = 1;
                bool zero_test = (info.op == ANVIL_MIR_OP_CMP_EQ || info.op == ANVIL_MIR_OP_CMP_NE) && info.num_uses == 2 &&
                                 anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, i, 1 - u), &other) && other == 0;
                bool extension = (info.op == ANVIL_MIR_OP_SEXT || info.op == ANVIL_MIR_OP_ZEXT) && info.def != ANVIL_MIR_NO_VREG &&
                                 info.def < facts->num_vregs && zero_only[info.def];
                bool zero = zero_test || extension;
                bool low = zero || (info.op == ANVIL_MIR_OP_STORE && u == 0) || info.op == ANVIL_MIR_OP_TRUNC;
                if (!zero && zero_only[use]) {
                    zero_only[use] = false;
                    narrowed = true;
                }
                facts->low_bits[use] = facts->low_bits[use] && low;
            }
        }
    }
    /* About readers only: every definition may leave the upper bits as
     * they come. */
    for (size_t v = 0; v < facts->num_vregs; v++)
        facts->low_bits[v] = facts->low_bits[v] && defined[v] > 0;
    for (size_t v = 0; v < facts->num_vregs; v++)
        zero_only[v] = zero_only[v] && defined[v] > 0;
    free(defined);
    return true;
}

bool anvil_mir_isel_facts_build(anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, anvil_mir_isel_takes_imm_fn takes_imm,
                                anvil_mir_isel_takes_symbol_fn takes_symbol, anvil_mir_isel_load_zero_extends_fn zero_extends, void *ctx)
{
    memset(facts, 0, sizeof(*facts));
    facts->mir = mir;
    facts->num_vregs = anvil_mir_num_vregs(mir);
    size_t n = facts->num_vregs ? facts->num_vregs : 1;
    facts->def_count = calloc(n, sizeof(*facts->def_count));
    facts->use_count = calloc(n, sizeof(*facts->use_count));
    facts->constant = calloc(n, sizeof(*facts->constant));
    facts->symbol = calloc(n, sizeof(*facts->symbol));
    facts->symbol_align = calloc(n, sizeof(*facts->symbol_align));
    facts->frame_slot = calloc(n, sizeof(*facts->frame_slot));
    facts->materialize = calloc(n, sizeof(*facts->materialize));
    facts->def_op = calloc(n, sizeof(*facts->def_op));
    facts->width = calloc(n, sizeof(*facts->width));
    anvil_mir_vreg_t *copy_of = malloc(n * sizeof(*copy_of));
    uint8_t *definitions = calloc(n, sizeof(*definitions));
    if (!facts->def_count || !facts->use_count || !facts->constant || !facts->symbol || !facts->symbol_align || !facts->frame_slot || !facts->materialize ||
        !facts->def_op || !facts->width || !copy_of || !definitions) {
        free(copy_of);
        free(definitions);
        anvil_mir_isel_facts_destroy(facts);
        return false;
    }
    for (size_t v = 0; v < n; v++)
        copy_of[v] = ANVIL_MIR_NO_VREG;

    size_t instrs = anvil_mir_num_instrs(mir);
    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info)) {
            free(copy_of);
            free(definitions);
            anvil_mir_isel_facts_destroy(facts);
            return false;
        }
        /* A byte-reversed access extends a loaded value as no plain load
         * does: nothing about it holds but its width. */
        if (info.byte_reversed)
            info.op = ANVIL_MIR_OP_SCALAR;
        if (info.def != ANVIL_MIR_NO_VREG && info.def < facts->num_vregs) {
            /* The same constant again (a test block copied into a loop
             * latch defines its constants twice alike): still one value. */
            bool again = definitions[info.def] == 1 && facts->def_count[info.def] == 1 && facts->def_op[info.def] == info.op &&
                         ((info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.num_uses == 0 && !facts->symbol[info.def] &&
                           facts->constant[info.def] == info.imm) ||
                          (info.op == ANVIL_MIR_OP_SYMBOL_ADDR && info.symbol && !info.symbol_got && info.num_uses == 0 && facts->symbol[info.def] &&
                           strcmp(facts->symbol[info.def], info.symbol) == 0 && facts->constant[info.def] == (info.has_imm ? info.imm : 0)) ||
                          (info.op == ANVIL_MIR_OP_FRAME_ADDR && info.frame_slot >= 0 && facts->frame_slot[info.def] == info.frame_slot + 1 &&
                           facts->constant[info.def] == (info.has_imm ? info.imm : 0)));
            if (again)
                continue;
            count(facts->def_count, info.def);
            if (info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.num_uses == 0)
                facts->constant[info.def] = info.imm;
            else if (info.op == ANVIL_MIR_OP_SYMBOL_ADDR && info.symbol && !info.symbol_got && info.num_uses == 0) {
                facts->symbol[info.def] = info.symbol;
                facts->symbol_align[info.def] = info.symbol_align;
                facts->constant[info.def] = info.has_imm ? info.imm : 0;
            } else if (info.op == ANVIL_MIR_OP_FRAME_ADDR && info.frame_slot >= 0 && info.num_uses == 0) {
                facts->frame_slot[info.def] = info.frame_slot + 1;
                facts->constant[info.def] = info.has_imm ? info.imm : 0;
            } else if (info.op == ANVIL_MIR_OP_COPY && info.num_uses == 1)
                copy_of[info.def] = anvil_mir_get_instr_use(mir, i, 0);
            else
                facts->def_count[info.def] = UINT8_MAX;
            /* A second definition of any kind clears it. */
            if (definitions[info.def] < 2)
                definitions[info.def]++;
            /* The opcode every definition shares (a test block copied
             * into a loop latch defines its values twice alike). */
            facts->def_op[info.def] = definitions[info.def] == 1 || facts->def_op[info.def] == info.op ? info.op : ANVIL_MIR_OP_INVALID;
        }
        for (size_t u = 0; u < info.num_uses; u++) {
            anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, i, u);
            if (use < facts->num_vregs)
                count(facts->use_count, use);
        }
    }

    /* A single-definition copy of a constant (a split or a phi move) holds
     * the constant too. */
    for (size_t v = 0; v < facts->num_vregs; v++) {
        if (copy_of[v] == ANVIL_MIR_NO_VREG || facts->def_count[v] != 1)
            continue;
        anvil_mir_vreg_t source = copy_of[v];
        for (unsigned depth = 0; source < facts->num_vregs && facts->def_count[source] == 1 && copy_of[source] != ANVIL_MIR_NO_VREG && depth < 8; depth++)
            source = copy_of[source];
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(mir, source), *to = anvil_mir_get_vreg_info(mir, (anvil_mir_vreg_t)v);
        if (source < facts->num_vregs && copy_of[source] == ANVIL_MIR_NO_VREG && facts->def_count[source] == 1 && from && to &&
            from->reg_class == to->reg_class && from->size_bits == to->size_bits) {
            facts->constant[v] = facts->constant[source];
            facts->symbol[v] = facts->symbol[source];
            facts->symbol_align[v] = facts->symbol_align[source];
            facts->frame_slot[v] = facts->frame_slot[source];
        } else
            copy_of[v] = v;
    }
    for (size_t v = 0; v < facts->num_vregs; v++)
        if (copy_of[v] == v)
            facts->def_count[v] = UINT8_MAX;
    if (!build_low_bits(facts, mir, instrs)) {
        free(copy_of);
        free(definitions);
        anvil_mir_isel_facts_destroy(facts);
        return false;
    }
    /* For widths: a copy defined once of a value defined once, alike in
     * class and size. */
    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info) || info.op != ANVIL_MIR_OP_COPY || info.num_uses != 1 || info.def >= facts->num_vregs)
            continue;
        anvil_mir_vreg_t source = anvil_mir_get_instr_use(mir, i, 0);
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(mir, source), *to = anvil_mir_get_vreg_info(mir, info.def);
        if (copy_of[info.def] == info.def && source < facts->num_vregs && definitions[info.def] == 1 && definitions[source] == 1 && from && to &&
            from->reg_class == to->reg_class && from->size_bits == to->size_bits)
            copy_of[info.def] = source;
    }

    /* ABI extensions: an incoming argument never defined in the body, a
     * call's result defined only by its call, and copies of them defined
     * once, alike in class and size. */
    facts->extended_as = malloc(n * sizeof(*facts->extended_as));
    if (!facts->extended_as) {
        free(copy_of);
        free(definitions);
        anvil_mir_isel_facts_destroy(facts);
        return false;
    }
    for (size_t v = 0; v < n; v++) {
        const anvil_mir_vreg_info_t *info = v < facts->num_vregs ? anvil_mir_get_vreg_info(mir, (anvil_mir_vreg_t)v) : NULL;
        bool handed = info && info->extended_bits &&
                      ((info->is_live_in && !definitions[v]) ||
                       (definitions[v] == 1 && (facts->def_op[v] == ANVIL_MIR_OP_CALL || facts->def_op[v] == ANVIL_MIR_OP_CALL_RESULT)));
        facts->extended_as[v] = handed ? (anvil_mir_vreg_t)v : ANVIL_MIR_NO_VREG;
    }
    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info) || info.op != ANVIL_MIR_OP_COPY || info.num_uses != 1 || info.def >= facts->num_vregs ||
            definitions[info.def] != 1)
            continue;
        anvil_mir_vreg_t source = anvil_mir_get_instr_use(mir, i, 0);
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(mir, source), *to = anvil_mir_get_vreg_info(mir, info.def);
        if (source < facts->num_vregs && facts->extended_as[source] != ANVIL_MIR_NO_VREG && from && to && from->reg_class == to->reg_class &&
            from->size_bits == to->size_bits)
            facts->extended_as[info.def] = facts->extended_as[source];
    }

    /* Known-zero upper bits: the widest over every definition, unknown if
     * any is (in instruction order: an operand defined later is still
     * unknown, which is safe). */
    uint8_t *seen = calloc(n, sizeof(*seen));
    for (size_t i = 0; seen && i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info) || info.def == ANVIL_MIR_NO_VREG || info.def >= facts->num_vregs)
            continue;
        if (info.byte_reversed)
            info.op = ANVIL_MIR_OP_SCALAR;
        uint8_t width = facts->def_op[info.def] == ANVIL_MIR_OP_INVALID ? 0 : value_width(facts, mir, i, &info, copy_of, definitions, zero_extends, ctx);
        facts->width[info.def] = !seen[info.def] ? width : (width && facts->width[info.def] ? (width > facts->width[info.def] ? width : facts->width[info.def]) : 0);
        seen[info.def] = 1;
    }
    free(seen);
    free(copy_of);
    free(definitions);

    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info)) {
            anvil_mir_isel_facts_destroy(facts);
            return false;
        }
        for (size_t u = 0; u < info.num_uses; u++) {
            anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, i, u);
            int64_t value;
            const char *symbol;
            int slot;
            if (use >= facts->num_vregs)
                continue;
            int64_t disp = (info.op == ANVIL_MIR_OP_LOAD || info.op == ANVIL_MIR_OP_STORE) && info.has_imm ? info.imm : 0;
            bool in_place = anvil_mir_isel_constant(facts, use, &value) ? takes_imm && takes_imm(ctx, i, &info, u, value)
                          : anvil_mir_isel_symbol(facts, use, &symbol, &value)
                              ? takes_symbol && takes_symbol(ctx, i, &info, u, symbol, value, anvil_mir_isel_address_align(facts->symbol_align[use], value + disp))
                          : anvil_mir_isel_frame_address(facts, use, &slot, &value) ? takes_symbol && takes_symbol(ctx, i, &info, u, NULL, value, 1)
                                                                                     : false;
            if (!in_place)
                facts->materialize[use] = true;
        }
    }
    for (size_t v = 0; v < facts->num_vregs; v++) {
        int64_t value;
        const char *symbol;
        int slot;
        if (!anvil_mir_isel_constant(facts, (anvil_mir_vreg_t)v, &value) && !anvil_mir_isel_symbol(facts, (anvil_mir_vreg_t)v, &symbol, &value) &&
            !anvil_mir_isel_frame_address(facts, (anvil_mir_vreg_t)v, &slot, &value))
            facts->materialize[v] = true;
    }

    return true;
}

bool anvil_mir_isel_unsigned_loads_zero_extend(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    if (info->op == ANVIL_MIR_OP_LOAD)
        return !def->is_signed;
    anvil_mir_spill_slot_info_t slot;
    return info->spill_slot >= 0 && anvil_mir_get_spill_slot_info(mir, info->spill_slot, &slot) && slot.size_bits <= def->size_bits;
}

uint32_t anvil_mir_isel_address_align(uint32_t symbol_align, int64_t offset)
{
    uint64_t align = symbol_align && !(symbol_align & (symbol_align - 1)) ? symbol_align : 1;
    while (align > 1 && ((uint64_t)offset & (align - 1)))
        align >>= 1;
    return (uint32_t)align;
}

uint64_t anvil_mir_isel_fp_bits(uint16_t size_bits, int64_t value)
{
    return (uint64_t)value & anvil_opt_width_mask(size_bits <= 32 ? 32 : 64);
}

bool anvil_mir_isel_low_parts_build(anvil_mir_isel_facts_t *facts, anvil_mir_isel_takes_symbol_fn takes_low_part, void *ctx)
{
    size_t n = facts->num_vregs ? facts->num_vregs : 1;
    bool *seen = calloc(n, sizeof(*seen));
    facts->low_part = calloc(n, sizeof(*facts->low_part));
    facts->low_offset = calloc(n, sizeof(*facts->low_offset));
    if (!seen || !facts->low_part || !facts->low_offset) {
        free(seen);
        free(facts->low_part);
        free(facts->low_offset);
        facts->low_part = NULL;
        facts->low_offset = NULL;
        return false;
    }
    for (size_t v = 0; v < facts->num_vregs; v++) {
        const char *symbol;
        int64_t offset;
        facts->low_part[v] = facts->def_op[v] == ANVIL_MIR_OP_SYMBOL_ADDR && anvil_mir_isel_symbol(facts, (anvil_mir_vreg_t)v, &symbol, &offset);
    }
    size_t instrs = anvil_mir_num_instrs(facts->mir);
    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(facts->mir, i, &info)) {
            free(seen);
            return false;
        }
        for (size_t u = 0; u < info.num_uses; u++) {
            anvil_mir_vreg_t use = anvil_mir_get_instr_use(facts->mir, i, u);
            if (use >= facts->num_vregs || !facts->low_part[use])
                continue;
            const char *symbol = facts->symbol[use];
            int64_t disp = info.has_imm ? info.imm : 0;
            int64_t offset = facts->constant[use] + disp;
            bool base = u == anvil_mir_op_address_operand(info.op) && !info.index_scale;
            /* Every access at one displacement: the high part is that of
             * the one address they all read. */
            bool same = !seen[use] || facts->low_offset[use] == offset;
            facts->low_part[use] = base && same && takes_low_part &&
                                   takes_low_part(ctx, i, &info, u, symbol, offset, anvil_mir_isel_address_align(facts->symbol_align[use], offset));
            facts->low_offset[use] = offset;
            seen[use] = true;
        }
    }
    for (size_t v = 0; v < facts->num_vregs; v++)
        facts->low_part[v] = facts->low_part[v] && seen[v];
    free(seen);
    return true;
}

anvil_mir_vreg_t anvil_mir_isel_accessed_value(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, size_t use)
{
    if (use != anvil_mir_op_address_operand(info->op))
        return ANVIL_MIR_NO_VREG;
    return info->op == ANVIL_MIR_OP_LOAD ? info->def : anvil_mir_get_instr_use(mir, index, 0);
}

bool anvil_mir_isel_low_part(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, const char **symbol, int64_t *offset)
{
    if (!facts || !facts->low_part || vreg >= facts->num_vregs || !facts->low_part[vreg])
        return false;
    *symbol = facts->symbol[vreg];
    *offset = facts->low_offset[vreg];
    return true;
}

bool anvil_mir_isel_low_bits_only(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    return facts && facts->low_bits && vreg < facts->num_vregs && facts->low_bits[vreg];
}

bool anvil_mir_isel_zero_tested_only(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    return facts && facts->zero_tested && vreg < facts->num_vregs && facts->zero_tested[vreg];
}

/* A single-definition value of `reg_class` whose definition the facts recorded. */
static bool known_value_of(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, anvil_mir_reg_class_t reg_class)
{
    if (!facts || !facts->def_count || vreg >= facts->num_vregs || facts->def_count[vreg] != 1)
        return false;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(facts->mir, vreg);
    return info && info->reg_class == reg_class;
}

static bool known_value(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    return known_value_of(facts, vreg, ANVIL_MIR_REG_GPR);
}

bool anvil_mir_isel_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int64_t *out)
{
    if (!known_value(facts, vreg) || facts->symbol[vreg] || facts->frame_slot[vreg])
        return false;
    *out = facts->constant[vreg];
    return true;
}

bool anvil_mir_isel_fp_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, uint64_t *bits)
{
    if (!known_value_of(facts, vreg, ANVIL_MIR_REG_FPR))
        return false;
    *bits = (uint64_t)facts->constant[vreg];
    return true;
}

bool anvil_mir_isel_fp_known(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, bool *zero)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(facts->mir, vreg);
    uint64_t bits;
    if (!info || !anvil_mir_isel_fp_constant(facts, vreg, &bits))
        return false;
    /* Shifted left once, the sign leaves the value's width. */
    *zero = !anvil_mir_isel_fp_bits(info->size_bits, (int64_t)(bits << 1));
    return true;
}

bool anvil_mir_isel_unheld_constant(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int64_t *out)
{
    return anvil_mir_isel_in_place(facts, vreg) && anvil_mir_isel_constant(facts, vreg, out);
}

bool anvil_mir_isel_takes_frame_base(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                                     uint32_t address_align)
{
    (void)ctx;
    (void)index;
    (void)offset;
    (void)address_align;
    return !symbol && !info->index_scale && use == anvil_mir_op_address_operand(info->op);
}

bool anvil_mir_isel_frame_address(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, int *slot, int64_t *offset)
{
    if (!known_value(facts, vreg) || !facts->frame_slot[vreg])
        return false;
    *slot = facts->frame_slot[vreg] - 1;
    *offset = facts->constant[vreg];
    return true;
}

bool anvil_mir_isel_symbol(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg, const char **symbol, int64_t *offset)
{
    if (!known_value(facts, vreg) || !facts->symbol[vreg])
        return false;
    *symbol = facts->symbol[vreg];
    *offset = facts->constant[vreg];
    return true;
}

bool anvil_mir_isel_zero_extended(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    if (!facts || !facts->width || vreg >= facts->num_vregs || !facts->width[vreg])
        return false;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(facts->mir, vreg);
    return info && facts->width[vreg] <= info->size_bits;
}

anvil_mir_opcode_t anvil_mir_isel_def_op(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    return facts && facts->def_op && vreg < facts->num_vregs ? facts->def_op[vreg] : ANVIL_MIR_OP_INVALID;
}

bool anvil_mir_isel_materialize(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    return !facts || !facts->materialize || vreg >= facts->num_vregs || facts->materialize[vreg];
}

bool anvil_mir_isel_whole_address(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    const char *symbol;
    int64_t offset;
    return anvil_mir_isel_materialize(facts, vreg) && !anvil_mir_isel_low_part(facts, vreg, &symbol, &offset);
}

static bool feeds_next(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_opcode_t consumer)
{
    anvil_mir_instr_info_t next;
    return facts && facts->use_count && info->def != ANVIL_MIR_NO_VREG && info->def < facts->num_vregs &&
           facts->use_count[info->def] == 1 && anvil_mir_get_instr_info(facts->mir, index + 1, &next) &&
           next.op == consumer && next.block == info->block && anvil_mir_get_instr_use(facts->mir, index + 1, 0) == info->def;
}

bool anvil_mir_isel_feeds_next_branch(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info)
{
    return feeds_next(facts, index, info, ANVIL_MIR_OP_BR_COND);
}

bool anvil_mir_isel_feeds_next_select(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info)
{
    return feeds_next(facts, index, info, ANVIL_MIR_OP_SELECT);
}

static bool power_of_two_shift(uint64_t value, unsigned width, unsigned *shift)
{
    if (!value || (value & (value - 1)))
        return false;
    unsigned k = 0;
    while ((UINT64_C(1) << k) != value)
        k++;
    *shift = k;
    return k < width;
}

anvil_mir_mul_form_t anvil_mir_isel_mul_form(int64_t value, unsigned width, unsigned *shift)
{
    if (value > 0 && power_of_two_shift((uint64_t)value, width, shift))
        return ANVIL_MIR_MUL_SHIFT;
    if (value > 2 && power_of_two_shift((uint64_t)value - 1, width, shift))
        return ANVIL_MIR_MUL_SHIFT_ADD;
    return ANVIL_MIR_MUL_MULTIPLY;
}

/* Whether instruction `index` reads `vreg` as a == / != test with zero. */
static bool zero_test_of(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                         anvil_mir_vreg_t vreg)
{
    int64_t value = 1;
    return (info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE) && info->num_uses == 2 &&
           anvil_mir_get_instr_use(mir, index, 0) == vreg && anvil_mir_get_instr_use(mir, index, 1) != vreg &&
           anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, index, 1), &value) && value == 0;
}

/* An instruction that leaves a counter alone: it neither reads nor writes
 * it, calls nothing and does not branch. */
static bool passes_counter(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t counter)
{
    if (info->def == counter || anvil_mir_isel_calls(info) || info->op == ANVIL_MIR_OP_BR || info->op == ANVIL_MIR_OP_BR_COND)
        return false;
    for (size_t u = 0; u < info->num_uses; u++)
        if (anvil_mir_get_instr_use(mir, index, u) == counter)
            return false;
    return true;
}

bool anvil_mir_isel_calls(const anvil_mir_instr_info_t *info)
{
    bool clobbers = info->op == ANVIL_MIR_OP_CALL;
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        clobbers |= info->clobbers[c] != 0;
    return clobbers;
}

bool anvil_mir_isel_sibling_return(const anvil_mir_func_t *mir, size_t index)
{
    anvil_mir_instr_info_t ret, call;
    return index > 0 && anvil_mir_get_instr_info(mir, index, &ret) && ret.op == ANVIL_MIR_OP_RET && anvil_mir_get_instr_info(mir, index - 1, &call) &&
           call.op == ANVIL_MIR_OP_CALL && call.tail && call.block == ret.block;
}

bool anvil_mir_isel_place_call(anvil_strbuf_t *code, anvil_strbuf_t *text, bool tail, void (*epilogue)(void *printer, const char *exit), void *printer)
{
    bool placed = !text->failed && text->len;
    if (placed && tail)
        epilogue(printer, text->data);
    else if (placed)
        anvil_strbuf_append(code, text->data);
    anvil_strbuf_destroy(text);
    return placed;
}

static bool block_cold(const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    anvil_mir_block_info_t info;
    return anvil_mir_get_block_info(mir, block, &info) && info.cold;
}

/* Marks with `bit` every block a walk reaches from the blocks already
 * marked with it, forward over successors or backward over predecessors,
 * entering neither `avoid` nor a block of `loop`.  `queue` holds a block
 * each. */
static void counter_walk(const anvil_mir_natural_loops_t *loops, size_t loop, size_t blocks, uint8_t *mark, size_t *queue, size_t avoid, bool forward,
                         uint8_t bit)
{
    size_t head = 0, tail = 0;
    for (size_t block = 0; block < blocks; block++)
        if (mark[block] & bit)
            queue[tail++] = block;
    while (head < tail) {
        size_t block = queue[head++], count = 0;
        const size_t *next = forward ? anvil_mir_natural_loops_successors(loops, (anvil_mir_block_t)block, &count)
                                     : anvil_mir_natural_loops_predecessors(loops, (anvil_mir_block_t)block, &count);
        for (size_t edge = 0; edge < count; edge++) {
            size_t to = next[edge];
            if (to == avoid || (mark[to] & bit) || anvil_mir_natural_loop_contains(loops, loop, (anvil_mir_block_t)to))
                continue;
            mark[to] |= bit;
            queue[tail++] = to;
        }
    }
}

anvil_mir_block_t anvil_mir_counter_targets(anvil_mir_opcode_t test, const anvil_mir_instr_info_t *branch, anvil_mir_block_t *at_zero)
{
    bool left_when_true = test == ANVIL_MIR_OP_CMP_NE;
    *at_zero = left_when_true ? branch->false_block : branch->true_block;
    return left_when_true ? branch->true_block : branch->false_block;
}

bool anvil_mir_counter_loops(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, bool calls_clobber_counter, bool counts_in_place,
                             unsigned counter_bits, unsigned narrowest_counter, uint8_t *roles)
{
    size_t count = anvil_mir_num_instrs(mir), blocks = anvil_mir_num_blocks(mir);
    anvil_mir_natural_loops_t *loops = NULL;
    uint8_t *mark = NULL;
    size_t *queue = NULL;
    for (size_t i = 0; i < count; i++)
        roles[i] = ANVIL_MIR_COUNTER_NONE;
    for (size_t step = 0; step + 2 < count; step++) {
        anvil_mir_instr_info_t add, test, branch;
        int64_t one = 0;
        if (!anvil_mir_get_instr_info(mir, step, &add) || (add.op != ANVIL_MIR_OP_ADD && add.op != ANVIL_MIR_OP_SUB) || add.num_uses != 2 ||
            add.def == ANVIL_MIR_NO_VREG || anvil_mir_get_instr_use(mir, step, 0) != add.def ||
            !anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, step, 1), &one) || (one != 1 && one != -1))
            continue;
        bool down = (add.op == ANVIL_MIR_OP_ADD) != (one == 1);
        anvil_mir_vreg_t counter = add.def;
        const anvil_mir_vreg_info_t *counter_info = anvil_mir_get_vreg_info(mir, counter);
        if (!counter_info || counter_info->size_bits < narrowest_counter)
            continue;
        /* The test: the next reader of j in the latch, then the branch;
         * what runs between neither reads nor writes j. */
        size_t at = step + 1;
        while (at < count && anvil_mir_get_instr_info(mir, at, &test) && test.block == add.block && passes_counter(mir, at, &test, counter))
            at++;
        if (at + 1 >= count || !anvil_mir_get_instr_info(mir, at, &test) || test.block != add.block || !zero_test_of(mir, facts, at, &test, counter) ||
            !anvil_mir_isel_feeds_next_branch(facts, at, &test) || !anvil_mir_get_instr_info(mir, at + 1, &branch) || branch.op != ANVIL_MIR_OP_BR_COND)
            continue;
        anvil_mir_block_t latch = add.block;
        if (!loops && !(loops = anvil_mir_natural_loops_create(mir)))
            return false;
        /* The step's innermost loop, which holds no other loop. */
        size_t loop = anvil_mir_natural_loop_innermost(loops, latch);
        anvil_mir_block_t header = anvil_mir_natural_loop_header(loops, loop);
        bool fits = loop != SIZE_MAX && header != ANVIL_MIR_NO_BLOCK;
        /* A counter register of its own wraps apart from a narrower j once
         * both pass zero (to all ones, j to 2^bits - 1): the test leaves the
         * loop on one side, so the loop never runs on to j's next zero. */
        fits = fits && (counts_in_place || counter_info->size_bits >= counter_bits ||
                        !anvil_mir_natural_loop_contains(loops, loop, branch.true_block) || !anvil_mir_natural_loop_contains(loops, loop, branch.false_block));
        for (size_t block = 0; fits && block < blocks; block++)
            fits = !anvil_mir_natural_loop_contains(loops, loop, (anvil_mir_block_t)block) ||
                   anvil_mir_natural_loop_innermost(loops, (anvil_mir_block_t)block) == loop;
        /* The counter's one definition outside the loop: its block. */
        size_t init = SIZE_MAX;
        for (size_t k = 0; k < count && fits; k++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, k, &info) || info.def != counter || k == step)
                continue;
            fits = init == SIZE_MAX && !anvil_mir_natural_loop_contains(loops, loop, info.block);
            init = k;
        }
        if (!fits || init == SIZE_MAX)
            continue;
        if (!mark && (!(mark = malloc(blocks)) || !(queue = malloc(blocks * sizeof(*queue))))) {
            free(mark);
            anvil_mir_natural_loops_destroy(loops);
            return false;
        }
        anvil_mir_instr_info_t init_info;
        anvil_mir_get_instr_info(mir, init, &init_info);
        size_t defining = init_info.block;
        const size_t entry = 0;
        enum { FROM_ENTRY = 1, FROM_EXITS = 2, FROM_INIT = 4, TO_LOOP = 8 };
        memset(mark, 0, blocks);
        /* The definition runs before every entry into the loop: its block
         * is reached, and the walks from the function's entry and from the
         * loop's exits, around it, reach no predecessor of the header. */
        if (header == entry)
            continue;
        if (defining != entry) {
            mark[entry] |= FROM_ENTRY;
            counter_walk(loops, loop, blocks, mark, queue, defining, true, FROM_ENTRY);
        }
        size_t edges = 0;
        const size_t *into = anvil_mir_natural_loops_predecessors(loops, (anvil_mir_block_t)defining, &edges);
        bool reached = defining == entry;
        for (size_t edge = 0; edge < edges; edge++)
            reached |= (mark[into[edge]] & FROM_ENTRY) != 0;
        for (size_t block = 0; block < blocks; block++) {
            if (!anvil_mir_natural_loop_contains(loops, loop, (anvil_mir_block_t)block))
                continue;
            const size_t *out = anvil_mir_natural_loops_successors(loops, (anvil_mir_block_t)block, &edges);
            for (size_t edge = 0; edge < edges; edge++)
                if (!anvil_mir_natural_loop_contains(loops, loop, (anvil_mir_block_t)out[edge]) && out[edge] != defining)
                    mark[out[edge]] |= FROM_EXITS;
        }
        counter_walk(loops, loop, blocks, mark, queue, defining, true, FROM_EXITS);
        const size_t *from = anvil_mir_natural_loops_predecessors(loops, header, &edges);
        for (size_t edge = 0; edge < edges && reached; edge++)
            reached = anvil_mir_natural_loop_contains(loops, loop, (anvil_mir_block_t)from[edge]) || from[edge] == defining ||
                      !(mark[from[edge]] & (FROM_ENTRY | FROM_EXITS));
        if (!reached)
            continue;
        /* What runs between the definition and the loop: blocks reached
         * from it that reach the header, neither through it nor through the
         * loop. */
        mark[defining] |= FROM_INIT;
        counter_walk(loops, loop, blocks, mark, queue, header, true, FROM_INIT);
        mark[header] |= TO_LOOP;
        counter_walk(loops, loop, blocks, mark, queue, defining, false, TO_LOOP);
        /* Whether every reader of j sees it in the counter's register. */
        bool stepped_by_counter = true;
        for (size_t k = 0; k < count && fits; k++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, k, &info)) {
                fits = false;
                break;
            }
            bool inside = anvil_mir_natural_loop_contains(loops, loop, info.block);
            bool after_init = (info.block == defining && k > init) ||
                              (info.block != defining && (mark[info.block] & (FROM_INIT | TO_LOOP)) == (FROM_INIT | TO_LOOP));
            if (k == init)
                continue;
            bool reads = false;
            for (size_t u = 0; u < info.num_uses; u++)
                reads |= anvil_mir_get_instr_use(mir, k, u) == counter;
            if (reads && k != step && k != at && (inside || (counts_in_place && !down && !zero_test_of(mir, facts, k, &info, counter))))
                stepped_by_counter = false;
            /* Outside, only between the definition and the loop: the
             * counter's register need not hold j once it runs. */
            if (reads && !inside && !after_init)
                stepped_by_counter = false;
            if (inside && roles[k] != ANVIL_MIR_COUNTER_NONE)
                fits = false;
            /* With a counter register calls clobber, no call between the
             * definition and the loop, and in the loop (a cold path laid out
             * after it and jumping back into it included) only on a cold
             * path, which saves the counter around it: a call, or an
             * instruction whose printed form calls a helper (it declares
             * the call's clobbers). */
            if (calls_clobber_counter && anvil_mir_isel_calls(&info) && (after_init || (inside && !block_cold(mir, info.block))))
                fits = false;
            /* Nor another loop between them (one not around this loop): as
             * a counter loop it would set the register again. */
            size_t around = anvil_mir_natural_loop_innermost(loops, info.block);
            if (calls_clobber_counter && after_init && around != SIZE_MAX && !anvil_mir_natural_loop_contains(loops, around, header))
                fits = false;
        }
        /* Counting j down in its own register, the register is j.  A
         * counter beside a j that keeps its own step would cost its setup
         * on every entry and save at most the test each iteration, which
         * pays only over trips MachineIR does not know. */
        stepped_by_counter |= counts_in_place && down;
        if (!fits || !stepped_by_counter)
            continue;
        for (size_t k = 0; calls_clobber_counter && k < count; k++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(mir, k, &info) && anvil_mir_isel_calls(&info) && anvil_mir_natural_loop_contains(loops, loop, info.block))
                roles[k] = ANVIL_MIR_COUNTER_SAVE;
        }
        roles[init] = down ? ANVIL_MIR_COUNTER_INIT_DOWN : ANVIL_MIR_COUNTER_INIT;
        roles[step] = ANVIL_MIR_COUNTER_STEP;
        roles[at] = ANVIL_MIR_COUNTER_TEST;
        roles[at + 1] = ANVIL_MIR_COUNTER_BRANCH;
    }
    anvil_mir_natural_loops_destroy(loops);
    free(mark);
    free(queue);
    return true;
}

/* The integer operations lane_order_free passes lanes through, each lane
 * of the result from the same lane of every operand. */
static bool lane_wise(anvil_op_t op)
{
    switch (op) {
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
    case ANVIL_OP_MUL:
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR:
    case ANVIL_OP_SHL:
    case ANVIL_OP_SHR:
    case ANVIL_OP_SAR:
    case ANVIL_OP_NEG:
    case ANVIL_OP_NOT:
    case ANVIL_OP_SMIN:
    case ANVIL_OP_SMAX:
    case ANVIL_OP_UMIN:
    case ANVIL_OP_UMAX:
    case ANVIL_OP_SELECT:
        return true;
    default:
        return anvil_op_is_compare(op);
    }
}

static size_t order_root(size_t *parent, size_t vreg)
{
    while (parent[vreg] != vreg) {
        parent[vreg] = parent[parent[vreg]];
        vreg = parent[vreg];
    }
    return vreg;
}

enum { ORDER_WIDENED = 1, ORDER_KEPT = 2 };

bool anvil_mir_lane_order_free(const anvil_mir_func_t *mir, unsigned unit_bits, bool *order_free)
{
    size_t count = anvil_mir_num_instrs(mir), vregs = anvil_mir_num_vregs(mir);
    size_t *parent = malloc((vregs ? vregs : 1) * sizeof(*parent));
    uint8_t *marks = calloc(vregs ? vregs : 1, sizeof(*marks));
    if (!parent || !marks) {
        free(parent);
        free(marks);
        return false;
    }
    for (size_t v = 0; v < vregs; v++)
        parent[v] = v;
    for (size_t i = 0; i < count; i++)
        order_free[i] = false;
    /* The vregs each instruction joins (one web), or marks. */
    for (size_t i = 0; i < count; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info))
            continue;
        const anvil_mir_vreg_info_t *def = info.def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info.def) : NULL;
        bool vector_def = def && def->reg_class == ANVIL_MIR_REG_VECTOR;
        bool lanes_fit = info.op == ANVIL_MIR_OP_VECTOR && info.imm > 0 && info.imm <= (int64_t)unit_bits && unit_bits % (uint64_t)info.imm == 0;
        bool joins = false, widens = false, reads_freely = false, uniform = false;
        if (info.op == ANVIL_MIR_OP_COPY) {
            joins = vector_def;
        } else if (info.op == ANVIL_MIR_OP_VECTOR) {
            bool integer_extension = info.ir_op == ANVIL_OP_SEXT || info.ir_op == ANVIL_OP_ZEXT;
            bool widening = info.vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_LOW || info.vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH;
            uniform = info.ir_op == ANVIL_OP_SPLAT;
            widens = widening && integer_extension && lanes_fit;
            reads_freely = anvil_op_is_reduction(info.ir_op) && info.ir_op != ANVIL_OP_REDUCE_FADD && info.widening == 0;
            /* A dot product sums the products of each group of `widening`
             * lanes into one lane of the accumulator's width (`imm`). */
            joins = vector_def && info.vector_shape == ANVIL_VECTOR_SHAPE_LANES &&
                    ((anvil_op_is_dot(info.ir_op) && lanes_fit) || (lane_wise(info.ir_op) && info.widening == 0));
        }
        if (uniform || reads_freely)
            continue;
        if (widens) {
            marks[info.def] |= ORDER_WIDENED;
            anvil_mir_vreg_t source = anvil_mir_get_instr_use(mir, i, 0);
            if (source != ANVIL_MIR_NO_VREG)
                marks[source] |= ORDER_KEPT;
            continue;
        }
        for (size_t u = 0; u < info.num_uses; u++) {
            anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, i, u);
            const anvil_mir_vreg_info_t *used = use != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, use) : NULL;
            if (!used || used->reg_class != ANVIL_MIR_REG_VECTOR)
                continue;
            if (joins)
                parent[order_root(parent, use)] = order_root(parent, info.def);
            else
                marks[use] |= ORDER_KEPT;
        }
        if (vector_def && !joins)
            marks[info.def] |= ORDER_KEPT;
    }
    /* A vector with no definition here (a parameter, any live-in) enters
     * in the register order, as does one a definition above keeps. */
    bool *defined = calloc(vregs ? vregs : 1, sizeof(*defined));
    if (!defined) {
        free(parent);
        free(marks);
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(mir, i, &info) && info.def != ANVIL_MIR_NO_VREG && info.def < vregs)
            defined[info.def] = true;
    }
    for (size_t v = 0; v < vregs; v++) {
        const anvil_mir_vreg_info_t *vreg = anvil_mir_get_vreg_info(mir, (anvil_mir_vreg_t)v);
        if (vreg && vreg->reg_class == ANVIL_MIR_REG_VECTOR && (vreg->is_live_in || !defined[v]))
            marks[v] |= ORDER_KEPT;
    }
    free(defined);
    for (size_t v = 0; v < vregs; v++)
        marks[order_root(parent, v)] |= marks[v];
    for (size_t i = 0; i < count; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info) || info.op != ANVIL_MIR_OP_VECTOR || info.def == ANVIL_MIR_NO_VREG ||
            (info.vector_shape != ANVIL_VECTOR_SHAPE_WIDEN_LOW && info.vector_shape != ANVIL_VECTOR_SHAPE_WIDEN_HIGH))
            continue;
        order_free[i] = (marks[order_root(parent, info.def)] & (ORDER_WIDENED | ORDER_KEPT)) == ORDER_WIDENED;
    }
    free(parent);
    free(marks);
    return true;
}

anvil_mir_vreg_t anvil_mir_counter_negated(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    if (info->op != ANVIL_MIR_OP_NEG || info->num_uses != 1 || info->def == ANVIL_MIR_NO_VREG)
        return ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t source = anvil_mir_get_instr_use(mir, index, 0);
    const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(mir, source), *to = anvil_mir_get_vreg_info(mir, info->def);
    return from && to && from->size_bits == to->size_bits && from->reg_class == to->reg_class ? source : ANVIL_MIR_NO_VREG;
}

/* A constant the printers never materialize: it writes no register. */
static bool silent(const anvil_mir_isel_facts_t *facts, const anvil_mir_instr_info_t *info)
{
    return (info->op == ANVIL_MIR_OP_MOV || info->op == ANVIL_MIR_OP_SYMBOL_ADDR || info->op == ANVIL_MIR_OP_FRAME_ADDR) && info->def != ANVIL_MIR_NO_VREG &&
           !anvil_mir_isel_materialize(facts, info->def);
}

bool anvil_mir_isel_read_later(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg)
{
    anvil_mir_instr_info_t info, next;
    if (vreg == ANVIL_MIR_NO_VREG || !anvil_mir_get_instr_info(mir, index, &info))
        return false;
    for (size_t at = index + 1; at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return false;
        for (size_t u = 0; u < next.num_uses; u++) {
            if (anvil_mir_get_instr_use(mir, at, u) == vreg)
                return true;
        }
        if (next.def == vreg)
            return false;
    }
    return false;
}

size_t anvil_mir_isel_next_printed(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, next;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return SIZE_MAX;
    for (size_t at = index + 1; at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return SIZE_MAX;
        if (!silent(facts, &next))
            return at;
    }
    return SIZE_MAX;
}

bool anvil_mir_isel_moves_data(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_COPY || op == ANVIL_MIR_OP_SPILL_LOAD || op == ANVIL_MIR_OP_SPILL_STORE;
}

/* The printed instruction before `index` in its block (SIZE_MAX: none). */
static size_t previous_printed(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, previous;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return SIZE_MAX;
    for (size_t at = index; at-- > 0;) {
        if (!anvil_mir_get_instr_info(mir, at, &previous) || previous.block != info.block)
            return SIZE_MAX;
        if (!silent(facts, &previous))
            return at;
    }
    return SIZE_MAX;
}

int anvil_mir_isel_register(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *at = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_assignment(mir, vreg);
    return at && !at->spilled ? at->phys_reg : -1;
}

bool anvil_mir_isel_register_listed(const int *regs, size_t count, int reg)
{
    for (size_t i = 0; regs && i < count; i++) {
        if (regs[i] == reg)
            return true;
    }
    return false;
}

/* The register `vreg` is in (-1: none, spilled or unassigned). */
static int fold_phys(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, vreg);
    /* A registerless value holds no register: -2, read or written by none. */
    if (info && info->registerless)
        return -2;
    return anvil_mir_isel_register(mir, vreg);
}

/* Whether `mask` (registers of `reg_class`) names `phys` or the alias of
 * register `phys` of `held_class`. */
static bool names_storage(const anvil_mir_func_t *mir, const uint64_t mask[ANVIL_MIR_REG_CLASS_COUNT], anvil_mir_reg_class_t held_class, int phys)
{
    anvil_mir_reg_class_t other_class;
    int other_reg;
    if (phys >= 64 ? mask[held_class] != 0 : (mask[held_class] >> phys) & 1)
        return true;
    return anvil_mir_get_register_alias(mir, held_class, phys, &other_class, &other_reg) && (mask[other_class] >> other_reg & 1);
}

/* Whether the printed instruction `next` destroys register `phys` of
 * `reg_class`: a clobber, printer scratch or result in it or its alias. */
static bool overwrites_register(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *next, anvil_mir_reg_class_t reg_class, int phys)
{
    uint64_t lost[ANVIL_MIR_REG_CLASS_COUNT];
    for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
        lost[c] = next->clobbers[c] | next->scratch[c];
    const anvil_mir_vreg_info_t *def = next->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, next->def);
    int written = fold_phys(mir, next->def);
    return names_storage(mir, lost, reg_class, phys) || (def && written >= 0 && anvil_mir_registers_overlap(mir, def->reg_class, written, reg_class, phys));
}

size_t anvil_mir_isel_fold_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window, bool memory)
{
    anvil_mir_instr_info_t info, next;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.def == ANVIL_MIR_NO_VREG || facts->use_count[info.def] != 1 || info.num_uses > 4)
        return SIZE_MAX;
    /* The registers it reads, by class. */
    int read_phys[4];
    anvil_mir_reg_class_t read_class[4];
    for (size_t u = 0; u < info.num_uses; u++) {
        anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, index, u);
        const anvil_mir_vreg_info_t *use_info = use == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, use);
        read_phys[u] = fold_phys(mir, use);
        if (!use_info || read_phys[u] == -1)
            return SIZE_MAX;
        read_class[u] = use_info->reg_class;
    }
    size_t count = anvil_mir_num_instrs(mir);
    for (size_t at = index + 1; at < count && at <= index + window; at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return SIZE_MAX;
        for (size_t u = 0; u < next.num_uses; u++) {
            if (anvil_mir_get_instr_use(mir, at, u) == info.def)
                return at;
        }
        if (next.op == ANVIL_MIR_OP_CALL || anvil_mir_op_moves_stack_pointer(next.op) || next.op == ANVIL_MIR_OP_CALL_STACK_ARG)
            return SIZE_MAX;
        if (memory && anvil_mir_op_writes_memory(next.op, next.ir_op))
            return SIZE_MAX;
        if (silent(facts, &next))
            continue;
        /* A registerless operand (-2) holds nothing to keep. */
        for (size_t u = 0; u < info.num_uses; u++) {
            if (read_phys[u] >= 0 && overwrites_register(mir, &next, read_class[u], read_phys[u]))
                return SIZE_MAX;
        }
    }
    return SIZE_MAX;
}

bool anvil_mir_isel_leaves_explicit_flags(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_moves_data(info->op))
        return true;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    switch (info->op) {
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_FDIV:
    case ANVIL_MIR_OP_FABS:
        return def && def->reg_class == ANVIL_MIR_REG_FPR;
    case ANVIL_MIR_OP_STORE:
        /* A memory update is an operation on memory: it sets them. */
        return info->memory_update == ANVIL_MIR_OP_INVALID;
    case ANVIL_MIR_OP_MOV:
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
    case ANVIL_MIR_OP_FRAME_ADDR:
    case ANVIL_MIR_OP_SYMBOL_ADDR:
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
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
        return true;
    default:
        return false;
    }
}

bool anvil_mir_isel_flags_kept(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t skip,
                               anvil_mir_keeps_flags_fn keeps, void *ctx)
{
    anvil_mir_instr_info_t info, next;
    if (!anvil_mir_get_instr_info(mir, from, &info))
        return false;
    for (size_t at = from + 1; at < to; at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return false;
        bool reader = skip != ANVIL_MIR_NO_VREG && (next.op == ANVIL_MIR_OP_BR_COND || next.op == ANVIL_MIR_OP_SELECT) &&
                      anvil_mir_get_instr_use(mir, at, 0) == skip;
        if (!reader && !silent(facts, &next) && !keeps(ctx, mir, at, &next))
            return false;
    }
    return true;
}

size_t anvil_mir_isel_flag_readers(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_keeps_flags_fn keeps,
                                   void *ctx)
{
    anvil_mir_instr_info_t compare;
    if (!anvil_mir_get_instr_info(mir, index, &compare) || !anvil_mir_op_is_any_compare(compare.op) || compare.def == ANVIL_MIR_NO_VREG ||
        compare.def >= facts->num_vregs || !facts->use_count[compare.def] || facts->use_count[compare.def] == UINT8_MAX)
        return SIZE_MAX;
    /* Single readers right after need no hook. */
    if (anvil_mir_isel_feeds_next_branch(facts, index, &compare) || anvil_mir_isel_feeds_next_select(facts, index, &compare))
        return index + 1;
    size_t last = anvil_mir_flag_readers_last(mir, index, facts->use_count[compare.def]);
    if (last == SIZE_MAX || !anvil_mir_isel_flags_kept(mir, facts, index, last, compare.def, keeps, ctx))
        return SIZE_MAX;
    return last;
}

size_t anvil_mir_isel_flag_extensions(const anvil_mir_func_t *mir, size_t index, size_t last, size_t *extension)
{
    size_t count = 0;
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.def == ANVIL_MIR_NO_VREG)
        return 0;
    anvil_mir_vreg_t result = info.def;
    for (size_t at = index + 1; at < last; at++) {
        if (anvil_mir_get_instr_info(mir, at, &info) && info.op == ANVIL_MIR_OP_ZEXT && anvil_mir_get_instr_use(mir, at, 0) == result && !count++)
            *extension = at;
    }
    return count;
}

size_t anvil_mir_isel_and_test(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_keeps_flags_fn keeps,
                               void *ctx, int64_t *mask)
{
    anvil_mir_instr_info_t info, test;
    int64_t zero = 1;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.op != ANVIL_MIR_OP_AND || info.num_uses != 2 ||
        !anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, index, 1), mask))
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info.def);
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &test) ||
        (test.op != ANVIL_MIR_OP_CMP_EQ && test.op != ANVIL_MIR_OP_CMP_NE) || test.num_uses != 2 || anvil_mir_get_instr_use(mir, reader, 0) != info.def ||
        !anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, reader, 1), &zero) || zero != 0 ||
        anvil_mir_isel_flag_readers(mir, facts, reader, keeps, ctx) == SIZE_MAX ||
        !anvil_mir_isel_flags_kept(mir, facts, index, reader, ANVIL_MIR_NO_VREG, keeps, ctx))
        return SIZE_MAX;
    return reader;
}

bool anvil_mir_isel_keeps(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t vreg)
{
    return anvil_mir_isel_keeps_past(mir, facts, from, to, vreg, NULL, 0);
}

bool anvil_mir_isel_keeps_past(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t from, size_t to, anvil_mir_vreg_t vreg,
                               const size_t *unprinted, size_t count)
{
    const anvil_mir_vreg_info_t *held = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, vreg);
    int phys = fold_phys(mir, vreg);
    if (held && phys == -2)
        return true;  /* registerless: nothing to keep */
    if (!held || phys < 0)
        return false;
    anvil_mir_instr_info_t next;
    for (size_t at = from + 1; at < to; at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.op == ANVIL_MIR_OP_CALL || anvil_mir_op_moves_stack_pointer(next.op) ||
            next.op == ANVIL_MIR_OP_CALL_STACK_ARG)
            return false;
        bool skipped = silent(facts, &next);
        for (size_t u = 0; u < count && !skipped; u++)
            skipped = unprinted[u] == at;
        if (skipped)
            continue;
        if (overwrites_register(mir, &next, held->reg_class, phys))
            return false;
    }
    return true;
}

bool anvil_mir_isel_holds_gpr(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg, int phys)
{
    const anvil_mir_vreg_info_t *held = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, vreg);
    int read = fold_phys(mir, vreg);
    return held && phys >= 0 && read >= 0 && anvil_mir_registers_overlap(mir, held->reg_class, read, ANVIL_MIR_REG_GPR, phys);
}

size_t anvil_mir_isel_next_gpr_access(const anvil_mir_func_t *mir, size_t index, int phys, bool *writes)
{
    anvil_mir_instr_info_t info, next;
    if (phys < 0 || !anvil_mir_get_instr_info(mir, index, &info))
        return SIZE_MAX;
    for (size_t at = index + 1; at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block || next.op == ANVIL_MIR_OP_CALL ||
            next.clobbers[ANVIL_MIR_REG_GPR] || next.scratch[ANVIL_MIR_REG_GPR])
            return SIZE_MAX;
        bool reads = false;
        for (size_t use = 0; use < next.num_uses && !reads; use++) {
            reads = anvil_mir_isel_holds_gpr(mir, anvil_mir_get_instr_use(mir, at, use), phys);
        }
        bool written = overwrites_register(mir, &next, ANVIL_MIR_REG_GPR, phys);
        if (reads || written) {
            *writes = written;
            return at;
        }
    }
    return SIZE_MAX;
}

size_t anvil_mir_isel_extending_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_instr_info_t *extension)
{
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.def == ANVIL_MIR_NO_VREG || info.byte_reversed)
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *narrow = anvil_mir_get_vreg_info(mir, info.def);
    size_t reader = narrow && narrow->reg_class == ANVIL_MIR_REG_GPR ? anvil_mir_isel_only_reader(mir, facts, index, 1) : SIZE_MAX;
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, extension) ||
        (extension->op != ANVIL_MIR_OP_SEXT && extension->op != ANVIL_MIR_OP_ZEXT))
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *wide = anvil_mir_get_vreg_info(mir, extension->def);
    return wide && wide->reg_class == ANVIL_MIR_REG_GPR && wide->size_bits > narrow->size_bits ? reader : SIZE_MAX;
}

/* A load, or an incoming stack argument read from its slot. */
static bool reads_from_storage(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_LOAD || op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
}

size_t anvil_mir_isel_load_operand(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t load, next;
    if (!anvil_mir_get_instr_info(mir, index, &load) || !reads_from_storage(load.op) ||
        load.def >= facts->num_vregs || load.memory_access.is_volatile || load.byte_reversed || facts->use_count[load.def] != 1)
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *loaded = anvil_mir_get_vreg_info(mir, load.def);
    if (!loaded || (loaded->reg_class != ANVIL_MIR_REG_GPR && loaded->reg_class != ANVIL_MIR_REG_FPR))
        return SIZE_MAX;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, true);
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &next) || next.num_uses != 2 || next.def == ANVIL_MIR_NO_VREG)
        return SIZE_MAX;
    bool fpr = loaded->reg_class == ANVIL_MIR_REG_FPR;
    bool gpr_op = next.op == ANVIL_MIR_OP_ADD || next.op == ANVIL_MIR_OP_SUB || next.op == ANVIL_MIR_OP_AND || next.op == ANVIL_MIR_OP_OR ||
                  next.op == ANVIL_MIR_OP_XOR || next.op == ANVIL_MIR_OP_MUL;
    bool fpr_op = next.op == ANVIL_MIR_OP_ADD || next.op == ANVIL_MIR_OP_SUB || next.op == ANVIL_MIR_OP_MUL || next.op == ANVIL_MIR_OP_DIV ||
                  next.op == ANVIL_MIR_OP_FDIV;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(mir, next.def);
    if (!result || result->reg_class != loaded->reg_class || result->size_bits != loaded->size_bits || !(fpr ? fpr_op : gpr_op))
        return SIZE_MAX;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, reader, 0), rhs = anvil_mir_get_instr_use(mir, reader, 1);
    bool commutes = anvil_mir_op_commutes(next.op);
    if (lhs == rhs || (rhs != load.def && !(commutes && lhs == load.def)))
        return SIZE_MAX;
    if (anvil_mir_isel_reads_carry(mir, facts, reader))
        return SIZE_MAX;
    *other = rhs == load.def ? lhs : rhs;
    int dst = fold_phys(mir, next.def), keep = fold_phys(mir, *other);
    /* Loaded into the result's register, a commutative operation reads it
     * there with no copy: folding would copy the other operand instead. */
    if (keep < 0 || dst < 0 || (dst != keep && commutes && fold_phys(mir, load.def) == dst))
        return SIZE_MAX;
    /* Address registers are general ones: an FP result shares none. */
    for (size_t u = 0; !fpr && dst != keep && u < (load.index_scale ? 2u : 1u) && u < load.num_uses; u++)
        if (fold_phys(mir, anvil_mir_get_instr_use(mir, index, u)) == dst)
            return SIZE_MAX;
    return reader;
}

bool anvil_mir_isel_reads_folded_load(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, def;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return false;
    for (size_t u = 0; u < info.num_uses; u++) {
        anvil_mir_vreg_t operand = anvil_mir_get_instr_use(mir, index, u), other;
        if (!reads_from_storage(anvil_mir_isel_def_op(facts, operand)))
            continue;
        for (size_t back = 1; back <= ANVIL_MIR_ISEL_FOLD_WINDOW && back <= index; back++) {
            if (!anvil_mir_get_instr_info(mir, index - back, &def) || def.def != operand)
                continue;
            if (anvil_mir_isel_load_operand(mir, facts, index - back, &other) == index)
                return true;
            break;
        }
    }
    return false;
}

bool anvil_mir_isel_compare_reads(const anvil_mir_func_t *mir, size_t reader, anvil_mir_vreg_t load, unsigned bits, bool *load_is_lhs,
                                  anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, reader, &info) || info.op == ANVIL_MIR_OP_CMP || !anvil_mir_op_is_compare(info.op) || info.num_uses != 2)
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, reader, 0), rhs = anvil_mir_get_instr_use(mir, reader, 1);
    const anvil_mir_vreg_info_t *lhs_info = anvil_mir_get_vreg_info(mir, lhs);
    if (lhs == rhs || (lhs != load && rhs != load) || !lhs_info || lhs_info->reg_class != ANVIL_MIR_REG_GPR || lhs_info->size_bits != bits)
        return false;
    *load_is_lhs = lhs == load;
    *other = lhs == load ? rhs : lhs;
    return true;
}

anvil_mir_opcode_t anvil_mir_isel_compare_in_order(anvil_mir_opcode_t op, bool is_unsigned)
{
    anvil_mir_cond_t cond;
    if (op == ANVIL_MIR_OP_FCMP || !anvil_mir_cond_of(op, 0, &cond) || cond.outcomes == MIR_EQ || cond.outcomes == (MIR_LT | MIR_GT))
        return op;
    cond.order = is_unsigned ? ANVIL_MIR_ORDER_UNSIGNED : ANVIL_MIR_ORDER_SIGNED;
    anvil_mir_opcode_t ordered = anvil_mir_cond_compare(cond);
    return ordered == ANVIL_MIR_OP_INVALID ? op : ordered;
}

bool anvil_mir_isel_storage_compare(unsigned bits, anvil_mir_opcode_t extension, anvil_mir_opcode_t op, unsigned compare_bits, int64_t value,
                                    int64_t *storage, anvil_mir_opcode_t *storage_op)
{
    anvil_op_t widening = extension == ANVIL_MIR_OP_SEXT ? ANVIL_OP_SEXT : extension == ANVIL_MIR_OP_ZEXT ? ANVIL_OP_ZEXT : ANVIL_OP_NOP;
    bool equality = op == ANVIL_MIR_OP_CMP_EQ || op == ANVIL_MIR_OP_CMP_NE, narrow_unsigned;
    if (!anvil_mir_op_is_compare(op) || op == ANVIL_MIR_OP_CMP || (widening == ANVIL_OP_NOP && extension != ANVIL_MIR_OP_INVALID) ||
        !anvil_narrow_compare_constant(bits, widening, equality, anvil_mir_op_is_unsigned_compare(op), compare_bits, value, storage, &narrow_unsigned))
        return false;
    *storage_op = equality ? op : anvil_mir_isel_compare_in_order(op, narrow_unsigned);
    return true;
}

size_t anvil_mir_isel_storage_compare_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index,
                                             size_t *extension, anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t load, next;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, true), compare = reader;
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, index, &load) || !reads_from_storage(load.op) ||
        load.memory_access.is_volatile || load.byte_reversed || !anvil_mir_get_instr_info(mir, reader, &next))
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *loaded = anvil_mir_get_vreg_info(mir, load.def), *compared = loaded;
    anvil_mir_vreg_t value = load.def;
    *extension = SIZE_MAX;
    if (next.op == ANVIL_MIR_OP_SEXT || next.op == ANVIL_MIR_OP_ZEXT) {
        compared = anvil_mir_get_vreg_info(mir, next.def);
        compare = compared && loaded && compared->size_bits > loaded->size_bits ? anvil_mir_isel_fold_reader(mir, facts, reader, ANVIL_MIR_ISEL_FOLD_WINDOW, true) : SIZE_MAX;
        if (compare == SIZE_MAX)
            return SIZE_MAX;
        for (size_t use = 0; use < load.num_uses; use++) {
            if (!anvil_mir_isel_keeps(mir, facts, reader, compare, anvil_mir_get_instr_use(mir, index, use)))
                return SIZE_MAX;
        }
        *extension = reader;
        value = next.def;
    }
    bool load_is_lhs;
    if (!loaded || loaded->reg_class != ANVIL_MIR_REG_GPR || !compared ||
        !anvil_mir_isel_compare_reads(mir, compare, value, compared->size_bits, &load_is_lhs, other) || !load_is_lhs)
        return SIZE_MAX;
    return compare;
}

anvil_mir_opcode_t anvil_mir_isel_swapped_compare(anvil_mir_opcode_t op)
{
    switch (op) {
    case ANVIL_MIR_OP_CMP_LT:
        return ANVIL_MIR_OP_CMP_GT;
    case ANVIL_MIR_OP_CMP_LE:
        return ANVIL_MIR_OP_CMP_GE;
    case ANVIL_MIR_OP_CMP_GT:
        return ANVIL_MIR_OP_CMP_LT;
    case ANVIL_MIR_OP_CMP_GE:
        return ANVIL_MIR_OP_CMP_LE;
    case ANVIL_MIR_OP_CMP_ULT:
        return ANVIL_MIR_OP_CMP_UGT;
    case ANVIL_MIR_OP_CMP_ULE:
        return ANVIL_MIR_OP_CMP_UGE;
    case ANVIL_MIR_OP_CMP_UGT:
        return ANVIL_MIR_OP_CMP_ULT;
    case ANVIL_MIR_OP_CMP_UGE:
        return ANVIL_MIR_OP_CMP_ULE;
    default:
        return op;
    }
}

size_t anvil_mir_isel_multiply_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, bool *subtract,
                                   anvil_mir_vreg_t *addend)
{
    anvil_mir_instr_info_t mul, next;
    if (!anvil_mir_get_instr_info(mir, index, &mul) || mul.op != ANVIL_MIR_OP_MUL || mul.num_uses != 2 || mul.has_imm || mul.def == ANVIL_MIR_NO_VREG)
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *product = anvil_mir_get_vreg_info(mir, mul.def);
    for (size_t u = 0; u < 2; u++)
        if (anvil_mir_isel_in_place(facts, anvil_mir_get_instr_use(mir, index, u)))
            return SIZE_MAX;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (!product || product->reg_class != ANVIL_MIR_REG_GPR || reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &next) ||
        (next.op != ANVIL_MIR_OP_ADD && next.op != ANVIL_MIR_OP_SUB) || next.num_uses != 2 || next.has_imm || next.def == ANVIL_MIR_NO_VREG)
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(mir, next.def);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, reader, 0), rhs = anvil_mir_get_instr_use(mir, reader, 1);
    if (!result || result->reg_class != ANVIL_MIR_REG_GPR || result->size_bits != product->size_bits || lhs == rhs ||
        (rhs != mul.def && !(next.op == ANVIL_MIR_OP_ADD && lhs == mul.def)))
        return SIZE_MAX;
    *subtract = next.op == ANVIL_MIR_OP_SUB;
    *addend = rhs == mul.def ? lhs : rhs;
    return anvil_mir_isel_in_place(facts, *addend) ? SIZE_MAX : reader;
}

/* Whether the instruction at `index` (`info`) complements one value of
 * its width, given in *source. */
static bool complement_of(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                          anvil_mir_vreg_t *source)
{
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || def->size_bits == 0 || def->size_bits > 64)
        return false;
    if (info->op == ANVIL_MIR_OP_NOT && info->num_uses == 1) {
        *source = anvil_mir_get_instr_use(mir, index, 0);
        return *source != ANVIL_MIR_NO_VREG;
    }
    /* An XOR the facts call zero above its width leaves the register's
     * upper bits zero, which a complement of the whole register would not. */
    if (info->op != ANVIL_MIR_OP_XOR || info->num_uses != 2 || info->has_imm || anvil_mir_isel_zero_extended(facts, info->def))
        return false;
    uint64_t ones = anvil_opt_width_mask(def->size_bits);
    for (size_t side = 0; side < 2; side++) {
        int64_t value;
        if (anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, index, side), &value) && ((uint64_t)value & ones) == ones) {
            *source = anvil_mir_get_instr_use(mir, index, 1 - side);
            return *source != ANVIL_MIR_NO_VREG;
        }
    }
    return false;
}

/* Whether `info` is an AND, OR or XOR of two distinct values in registers,
 * as wide as `bits`. */
static bool register_logic(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                           unsigned bits)
{
    if ((info->op != ANVIL_MIR_OP_AND && info->op != ANVIL_MIR_OP_OR && info->op != ANVIL_MIR_OP_XOR) || info->num_uses != 2 || info->has_imm ||
        info->def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info->def);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, index, 0), rhs = anvil_mir_get_instr_use(mir, index, 1);
    return def && lhs != rhs && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits == bits && !anvil_mir_isel_in_place(facts, lhs) &&
           !anvil_mir_isel_in_place(facts, rhs);
}

/* The complement at `index` read only by a logic operation: that reader,
 * the complemented value in *source and the reader's other operand in
 * *other. */
static size_t complement_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_vreg_t *source,
                                anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t info, next;
    if (!anvil_mir_get_instr_info(mir, index, &info) || !complement_of(mir, facts, index, &info, source))
        return SIZE_MAX;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (anvil_mir_isel_in_place(facts, *source) || reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &next) ||
        !register_logic(mir, facts, reader, &next, anvil_mir_get_vreg_info(mir, info.def)->size_bits))
        return SIZE_MAX;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, reader, 0);
    *other = lhs == info.def ? anvil_mir_get_instr_use(mir, reader, 1) : lhs;
    return reader;
}

/* The logic operation at `index` read only by its complement: that
 * reader. */
static size_t complemented_logic(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, next;
    anvil_mir_vreg_t source;
    const anvil_mir_vreg_info_t *def;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.def == ANVIL_MIR_NO_VREG || !(def = anvil_mir_get_vreg_info(mir, info.def)) ||
        !register_logic(mir, facts, index, &info, def->size_bits))
        return SIZE_MAX;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &next) || !complement_of(mir, facts, reader, &next, &source) || source != info.def)
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(mir, next.def);
    return result->size_bits == def->size_bits ? reader : SIZE_MAX;
}

bool anvil_mir_isel_complement(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_isel_complement_t *found)
{
    anvil_mir_vreg_t source, other;
    anvil_mir_instr_info_t logic;
    size_t at = complement_reader(mir, facts, index, &source, &other);
    if (at != SIZE_MAX && anvil_mir_get_instr_info(mir, at, &logic)) {
        *found = (anvil_mir_isel_complement_t){at, logic.op, false, {other, source}};
        return true;
    }
    at = complemented_logic(mir, facts, index);
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(mir, index, &logic))
        return false;
    *found = (anvil_mir_isel_complement_t){at, logic.op, true, {anvil_mir_get_instr_use(mir, index, 0), anvil_mir_get_instr_use(mir, index, 1)}};
    return true;
}

/* Whether `info` (at `index`) extends a 32-bit general-register value in a
 * register to 64 bits; not a load only it reads, which printers load
 * extended into the extension's register instead
 * (anvil_mir_isel_extending_reader). */
static bool widening_extension(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                               anvil_mir_vreg_t *source)
{
    if ((info->op != ANVIL_MIR_OP_SEXT && info->op != ANVIL_MIR_OP_ZEXT) || info->num_uses != 1 || info->def == ANVIL_MIR_NO_VREG)
        return false;
    *source = anvil_mir_get_instr_use(mir, index, 0);
    const anvil_mir_vreg_info_t *wide = anvil_mir_get_vreg_info(mir, info->def);
    const anvil_mir_vreg_info_t *narrow = *source == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, *source);
    return wide && narrow && wide->reg_class == ANVIL_MIR_REG_GPR && narrow->reg_class == ANVIL_MIR_REG_GPR && wide->size_bits == 64 &&
           narrow->size_bits == 32 && !anvil_mir_isel_in_place(facts, *source) && *source < facts->num_vregs &&
           !(anvil_mir_isel_def_op(facts, *source) == ANVIL_MIR_OP_LOAD && facts->use_count[*source] == 1);
}

size_t anvil_mir_isel_widening_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, reader;
    anvil_mir_vreg_t source;
    if (!anvil_mir_get_instr_info(mir, index, &info) || !widening_extension(mir, facts, index, &info, &source))
        return SIZE_MAX;
    size_t at = anvil_mir_isel_only_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW);
    return at != SIZE_MAX && anvil_mir_get_instr_info(mir, at, &reader) && reader.op == ANVIL_MIR_OP_MUL ? at : SIZE_MAX;
}

size_t anvil_mir_isel_widening_start(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_widening_t *found,
                                     size_t *later)
{
    size_t at = anvil_mir_isel_widening_reader(mir, facts, index);
    if (at == SIZE_MAX || !anvil_mir_isel_widening_multiply(mir, facts, at, ANVIL_MIR_WIDENING_BOTH, found))
        return SIZE_MAX;
    bool lhs_first = found->extension[0] < found->extension[1];
    if (found->extension[lhs_first ? 0 : 1] != index)
        return SIZE_MAX;
    *later = found->extension[lhs_first ? 1 : 0];
    return at;
}

bool anvil_mir_isel_widening_multiply(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, unsigned operands,
                                      anvil_mir_widening_t *out)
{
    anvil_mir_instr_info_t mul, info;
    if (!anvil_mir_get_instr_info(mir, index, &mul) || mul.op != ANVIL_MIR_OP_MUL || mul.num_uses != 2 || mul.has_imm || mul.def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *product = anvil_mir_get_vreg_info(mir, mul.def);
    anvil_mir_vreg_t uses[2] = {anvil_mir_get_instr_use(mir, index, 0), anvil_mir_get_instr_use(mir, index, 1)};
    if (!product || product->reg_class != ANVIL_MIR_REG_GPR || product->size_bits != 64 || uses[0] == uses[1])
        return false;
    size_t unprinted[2];
    size_t count = 0;
    for (size_t u = 0; u < 2; u++) {
        out->extension[u] = SIZE_MAX;
        out->source[u] = ANVIL_MIR_NO_VREG;
        out->is_signed[u] = false;
        if (!(operands & ANVIL_MIR_WIDENING_OPERAND(u)))
            continue;
        if (uses[u] >= facts->num_vregs || facts->use_count[uses[u]] != 1)
            return false;
        size_t at = anvil_mir_isel_definition_before(mir, index, uses[u], ANVIL_MIR_ISEL_FOLD_WINDOW);
        if (at == SIZE_MAX || !anvil_mir_get_instr_info(mir, at, &info) || !widening_extension(mir, facts, at, &info, &out->source[u]))
            return false;
        out->extension[u] = at;
        out->is_signed[u] = info.op == ANVIL_MIR_OP_SEXT;
        unprinted[count++] = out->extension[u];
    }
    for (size_t u = 0; u < 2; u++) {
        if (out->extension[u] != SIZE_MAX &&
            !anvil_mir_isel_keeps_past(mir, facts, out->extension[u], index, out->source[u], unprinted, count))
            return false;
    }
    return count > 0;
}

size_t anvil_mir_isel_saved_registers(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, const int *pool,
                                      size_t count, uint64_t call_clobbers, int *saved)
{
    size_t found = 0;
    for (size_t i = 0; i < count; i++) {
        int reg = pool[i];
        if (reg >= 0 && reg < 64 && !((call_clobbers >> reg) & 1) && anvil_mir_isel_writes(mir, facts, reg_class, reg))
            saved[found++] = reg;
    }
    return found;
}

size_t anvil_mir_isel_pool_without(const int *pool, size_t count, uint64_t excluded, int *kept)
{
    size_t found = 0;
    for (size_t i = 0; i < count; i++)
        if (pool[i] < 0 || pool[i] >= 64 || !((excluded >> pool[i]) & 1))
            kept[found++] = pool[i];
    return found;
}

bool anvil_mir_isel_save_frame_base(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, int reg, int *saved,
                                    size_t *count, size_t capacity)
{
    if (anvil_mir_isel_writes(mir, facts, reg_class, reg))
        return false;
    for (size_t i = 0; i < *count; i++)
        if (saved[i] == reg)
            return true;
    if (*count >= capacity)
        return false;
    saved[(*count)++] = reg;
    return true;
}

size_t anvil_mir_isel_definition_before(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg, size_t window)
{
    anvil_mir_instr_info_t info, earlier;
    if (vreg == ANVIL_MIR_NO_VREG || !anvil_mir_get_instr_info(mir, index, &info))
        return SIZE_MAX;
    for (size_t back = 1; back <= window && back <= index; back++) {
        if (!anvil_mir_get_instr_info(mir, index - back, &earlier) || earlier.block != info.block)
            return SIZE_MAX;
        if (earlier.def == vreg)
            return index - back;
    }
    return SIZE_MAX;
}

size_t anvil_mir_isel_only_reader(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window)
{
    anvil_mir_instr_info_t info, next;
    if (!anvil_mir_get_instr_info(mir, index, &info) || info.def == ANVIL_MIR_NO_VREG || facts->use_count[info.def] != 1)
        return SIZE_MAX;
    size_t count = anvil_mir_num_instrs(mir);
    for (size_t at = index + 1; at < count && at <= index + window; at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return SIZE_MAX;
        for (size_t u = 0; u < next.num_uses; u++) {
            if (anvil_mir_get_instr_use(mir, at, u) == info.def)
                return at;
        }
        if (next.op == ANVIL_MIR_OP_CALL || anvil_mir_op_moves_stack_pointer(next.op) || next.op == ANVIL_MIR_OP_CALL_STACK_ARG)
            return SIZE_MAX;
    }
    return SIZE_MAX;
}

bool anvil_mir_isel_writes(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_reg_class_t reg_class, int phys)
{
    anvil_mir_instr_info_t info;
    for (size_t at = 0; at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &info))
            return true;
        if (phys < 64 && names_storage(mir, info.scratch, reg_class, phys))
            return true;
        if (info.def == ANVIL_MIR_NO_VREG || silent(facts, &info))
            continue;
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info.def);
        int written = fold_phys(mir, info.def);
        if (def && written >= 0 && anvil_mir_registers_overlap(mir, def->reg_class, written, reg_class, phys))
            return true;
    }
    return false;
}

static bool mark_registerless(anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts)
{
    anvil_mir_instr_info_t info;
    /* Definitions per value (facts->def_count counts constants only). */
    uint8_t *definitions = calloc(facts->num_vregs ? facts->num_vregs : 1, sizeof(*definitions));
    if (!definitions)
        return false;
    for (size_t at = 0; at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &info)) {
            free(definitions);
            return false;
        }
        if (info.def != ANVIL_MIR_NO_VREG && info.def < facts->num_vregs && definitions[info.def] < 2)
            definitions[info.def]++;
    }
    bool ok = true;
    for (size_t at = 0; ok && at < anvil_mir_num_instrs(mir); at++) {
        if (!anvil_mir_get_instr_info(mir, at, &info)) {
            ok = false;
            break;
        }
        if (info.def == ANVIL_MIR_NO_VREG || info.def >= facts->num_vregs)
            continue;
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info.def);
        if (!def || def->has_fixed_reg || def->is_live_in || def->reg_class != ANVIL_MIR_REG_GPR)
            continue;
        bool constant = silent(facts, &info);
        /* Every printer branches or selects on the flags of a compare
         * right before its only reader (anvil_mir_unbundle_selects gives a
         * select's compare its register back where they come apart). */
        bool flags = anvil_mir_op_is_any_compare(info.op) && definitions[info.def] == 1 && facts->use_count[info.def] == 1 &&
                     (anvil_mir_isel_feeds_next_branch(facts, at, &info) || anvil_mir_isel_feeds_next_select(facts, at, &info));
        if ((constant || flags) && !anvil_mir_set_registerless(mir, info.def, true))
            ok = false;
    }
    free(definitions);
    return ok;
}

bool anvil_mir_isel_extension_unobserved(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_mir_instr_info_t info, reader;
    if (!anvil_mir_get_instr_info(mir, index, &info) || (info.op != ANVIL_MIR_OP_ZEXT && info.op != ANVIL_MIR_OP_SEXT) || info.num_uses != 1 ||
        info.def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info.def), *source = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0));
    size_t at = anvil_mir_isel_only_reader(mir, facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW);
    int64_t count;
    return def && source && def->reg_class == ANVIL_MIR_REG_GPR && source->reg_class == ANVIL_MIR_REG_GPR && source->size_bits < def->size_bits &&
           at != SIZE_MAX && anvil_mir_get_instr_info(mir, at, &reader) && reader.op == ANVIL_MIR_OP_SHL && reader.num_uses == 2 &&
           anvil_mir_get_instr_use(mir, at, 0) == info.def && anvil_mir_get_instr_use(mir, at, 1) != info.def &&
           anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, at, 1), &count) && count >= def->size_bits - source->size_bits &&
           count < def->size_bits;
}

static bool mark_copy_extensions(anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_isel_extension_copy_fn extension_copy, void *ctx)
{
    for (size_t at = 0; extension_copy && at < anvil_mir_num_instrs(mir); at++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, at, &info))
            return false;
        if ((info.op != ANVIL_MIR_OP_ZEXT && info.op != ANVIL_MIR_OP_SEXT) || info.num_uses != 1 || info.def == ANVIL_MIR_NO_VREG)
            continue;
        anvil_mir_vreg_t src = anvil_mir_get_instr_use(mir, at, 0);
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info.def), *source = anvil_mir_get_vreg_info(mir, src);
        if (def && source && def->reg_class == ANVIL_MIR_REG_GPR && source->reg_class == ANVIL_MIR_REG_GPR &&
            extension_copy(ctx, facts, at, info.op, src, source, def) && !anvil_mir_set_instr_prints_copy(mir, at, true))
            return false;
    }
    return true;
}

bool anvil_mir_isel_mark_registerless(anvil_mir_func_t *mir, anvil_mir_isel_facts_t *facts, anvil_mir_isel_takes_imm_fn takes_imm,
                                      anvil_mir_isel_takes_symbol_fn takes_symbol, anvil_mir_isel_load_zero_extends_fn zero_extends,
                                      anvil_mir_isel_extension_copy_fn extension_copy, void *ctx)
{
    if (!anvil_mir_sink_compares(mir) || !anvil_mir_isel_facts_build(facts, mir, takes_imm, takes_symbol, zero_extends, ctx))
        return false;
    bool ok = mark_copy_extensions(mir, facts, extension_copy, ctx) && mark_registerless(mir, facts);
    anvil_mir_isel_facts_destroy(facts);
    return ok;
}

bool anvil_mir_isel_in_place(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = facts && facts->mir ? anvil_mir_get_vreg_info(facts->mir, vreg) : NULL;
    return info && (info->registerless || !anvil_mir_isel_materialize(facts, vreg));
}

bool anvil_mir_isel_registerless_ok(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    if (!def || !def->registerless)
        return true;
    return silent(facts, info) || (anvil_mir_op_is_any_compare(info->op) &&
                                   (anvil_mir_isel_feeds_next_branch(facts, index, info) || anvil_mir_isel_feeds_next_select(facts, index, info)));
}

bool anvil_mir_layout_build(anvil_mir_layout_t *layout, const anvil_mir_func_t *mir)
{
    memset(layout, 0, sizeof(*layout));
    size_t blocks = anvil_mir_num_blocks(mir);
    layout->num_blocks = blocks;
    layout->forward = malloc((blocks ? blocks : 1) * sizeof(*layout->forward));
    layout->next = malloc((blocks ? blocks : 1) * sizeof(*layout->next));
    layout->skip = calloc(blocks ? blocks : 1, sizeof(*layout->skip));
    layout->aligned = calloc(blocks ? blocks : 1, sizeof(*layout->aligned));
    if (!layout->forward || !layout->next || !layout->skip || !layout->aligned || !anvil_mir_block_forwards(mir, layout->forward) ||
        (anvil_mir_func_loop_alignment(mir, NULL) > 1 && !anvil_mir_loop_header_blocks(mir, layout->aligned))) {
        anvil_mir_layout_destroy(layout);
        return false;
    }
    for (size_t b = 0; b < blocks; b++)
        layout->skip[b] = layout->forward[b] != (anvil_mir_block_t)b;
    anvil_mir_block_t following = (anvil_mir_block_t)blocks;
    for (size_t b = blocks; b-- > 0;) {
        layout->next[b] = following;
        if (!layout->skip[b])
            following = (anvil_mir_block_t)b;
    }
    return true;
}

void anvil_mir_layout_destroy(anvil_mir_layout_t *layout)
{
    free(layout->forward);
    free(layout->next);
    free(layout->skip);
    free(layout->aligned);
    memset(layout, 0, sizeof(*layout));
}

void anvil_mir_layout_print_alignment(anvil_strbuf_t *code, const anvil_mir_layout_t *layout, const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    if (!layout->aligned || block >= layout->num_blocks || !layout->aligned[block])
        return;
    unsigned max_skip;
    unsigned bytes = anvil_mir_func_loop_alignment(mir, &max_skip);
    anvil_obj_emit_align_skip(code, bytes, max_skip);
}

anvil_mir_block_t anvil_mir_layout_target(const anvil_mir_layout_t *layout, anvil_mir_block_t block)
{
    return layout && layout->forward && block < layout->num_blocks ? layout->forward[block] : block;
}

bool anvil_mir_layout_falls_into(const anvil_mir_layout_t *layout, anvil_mir_block_t from, anvil_mir_block_t target)
{
    if (!layout || !layout->next || from >= layout->num_blocks)
        return target == from + 1;
    return anvil_mir_layout_target(layout, target) == layout->next[from];
}

bool anvil_mir_isel_frameless_prefix(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, anvil_mir_block_t frame_block)
{
    if (frame_block == 0 || frame_block >= anvil_mir_num_blocks(mir))
        return false;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info))
            return false;
        if (info.block >= frame_block)
            continue;
        for (size_t c = 0; c < ANVIL_MIR_REG_CLASS_COUNT; c++)
            if (info.clobbers[c] || info.scratch[c])
                return false;
        for (size_t u = 0; u < info.num_uses; u++) {
            const anvil_regalloc_assignment_t *a = anvil_mir_get_assignment(mir, anvil_mir_get_instr_use(mir, i, u));
            if (!a || a->spilled)
                return false;
        }
        const anvil_mir_vreg_info_t *def = info.def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info.def) : NULL;
        bool ok = info.op == ANVIL_MIR_OP_BR || info.op == ANVIL_MIR_OP_BR_COND || (info.op == ANVIL_MIR_OP_RET && info.num_uses == 0) ||
                  (anvil_mir_op_is_compare(info.op) && def && def->registerless && anvil_mir_isel_feeds_next_branch(facts, i, &info)) ||
                  silent(facts, &info);
        if (!ok)
            return false;
    }
    return true;
}

/* The integer compare at `index`, of general registers, read only by the
 * ZEXT at `widen_at` (`widen`) in its block, itself read only once. */
static bool condition_extension(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t widen_at, anvil_mir_instr_info_t *widen)
{
    anvil_mir_instr_info_t compare;
    if (!anvil_mir_get_instr_info(mir, index, &compare) || !anvil_mir_op_is_compare(compare.op) ||
        compare.op == ANVIL_MIR_OP_CMP || compare.def == ANVIL_MIR_NO_VREG || compare.def >= facts->num_vregs || facts->use_count[compare.def] != 1 ||
        !anvil_mir_get_instr_info(mir, widen_at, widen) || widen->block != compare.block || widen->op != ANVIL_MIR_OP_ZEXT || widen->num_uses != 1 ||
        anvil_mir_get_instr_use(mir, widen_at, 0) != compare.def || widen->def == ANVIL_MIR_NO_VREG || widen->def >= facts->num_vregs ||
        facts->use_count[widen->def] != 1)
        return false;
    const anvil_mir_vreg_info_t *lhs = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0));
    return lhs && lhs->reg_class == ANVIL_MIR_REG_GPR;
}

/* The instruction at `at`, in `block`, adds `value` to a general register
 * (*other), or with `subtract` subtracts `value` from it. */
static bool steps_value(const anvil_mir_func_t *mir, size_t at, anvil_mir_block_t block, anvil_mir_vreg_t value, bool subtract, anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t sum;
    anvil_mir_opcode_t op = subtract ? ANVIL_MIR_OP_SUB : ANVIL_MIR_OP_ADD;
    if (!anvil_mir_get_instr_info(mir, at, &sum) || sum.block != block || sum.op != op || sum.num_uses != 2 || sum.def == ANVIL_MIR_NO_VREG)
        return false;
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(mir, at, 0), b = anvil_mir_get_instr_use(mir, at, 1);
    if ((a == value) == (b == value) || (subtract && b != value))
        return false;
    *other = a == value ? b : a;
    const anvil_mir_vreg_info_t *o = anvil_mir_get_vreg_info(mir, *other), *d = anvil_mir_get_vreg_info(mir, sum.def);
    return o && d && o->reg_class == ANVIL_MIR_REG_GPR && d->reg_class == ANVIL_MIR_REG_GPR;
}

/* x + (a cmp b), or with `subtract` x - (a cmp b): the compare at `index`,
 * its extension at `widen_at` and the add or subtract at `step_at`, all in
 * one block, each the only reader of the one before (the subtract reading
 * the extension on its right). */
static bool condition_step(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t widen_at, size_t step_at, bool subtract,
                           anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t widen;
    return condition_extension(mir, facts, index, widen_at, &widen) && steps_value(mir, step_at, widen.block, widen.def, subtract, other);
}

bool anvil_mir_isel_condition_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t *extension, size_t *add,
                                  anvil_mir_vreg_t *other)
{
    if (!condition_step(mir, facts, index, index + 1, index + 2, false, other))
        return false;
    *extension = index + 1;
    *add = index + 2;
    return true;
}

/* Fills `out` from the compare at `compare`, its extension at `widen_at`,
 * the step at `step_at` and what is chained to the step: its only reader
 * right after it, adding a value to it (subtracting one from it), of the
 * step's width and class. */
static bool carry_fill(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t compare, size_t widen_at, size_t step_at, bool subtract,
                       anvil_mir_isel_carry_t *out)
{
    if (!condition_step(mir, facts, compare, widen_at, step_at, subtract, &out->incoming))
        return false;
    out->compare = compare;
    out->extension = widen_at;
    out->step = step_at;
    out->subtract = subtract;
    out->chained = SIZE_MAX;
    out->constant = SIZE_MAX;
    out->addend = ANVIL_MIR_NO_VREG;
    anvil_mir_instr_info_t info, next;
    size_t chained = anvil_mir_isel_next_printed(mir, facts, out->step);
    if (!anvil_mir_get_instr_info(mir, out->step, &info) || info.def >= facts->num_vregs || facts->use_count[info.def] != 1 ||
        !anvil_mir_get_instr_info(mir, chained, &next) || next.block != info.block || next.op != info.op || next.num_uses != 2 ||
        next.def == ANVIL_MIR_NO_VREG)
        return true;
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(mir, chained, 0), b = anvil_mir_get_instr_use(mir, chained, 1);
    if ((a == info.def) == (b == info.def) || (subtract && a != info.def))
        return true;
    const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(mir, info.def), *to = anvil_mir_get_vreg_info(mir, next.def);
    const anvil_mir_vreg_info_t *other = anvil_mir_get_vreg_info(mir, a == info.def ? b : a);
    if (from && to && other && to->reg_class == ANVIL_MIR_REG_GPR && to->size_bits == from->size_bits && other->reg_class == ANVIL_MIR_REG_GPR) {
        out->chained = chained;
        out->addend = a == info.def ? b : a;
    }
    return true;
}

/* The same value: one vreg, or two holding one constant (each use of a
 * constant may have a vreg of its own). */
static bool same_operand(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    int64_t x, y;
    return a == b || (anvil_mir_isel_constant(facts, a, &x) && anvil_mir_isel_constant(facts, b, &y) && x == y);
}

/* The printed instruction before the compare at `compare` when it moves
 * into a register a constant only that compare reads (SIZE_MAX: none). */
static size_t compare_constant_move(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t compare)
{
    size_t at = compare == SIZE_MAX ? SIZE_MAX : previous_printed(mir, facts, compare);
    anvil_mir_instr_info_t move;
    int64_t value;
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(mir, at, &move) || move.op != ANVIL_MIR_OP_MOV || move.num_uses != 0 ||
        move.def == ANVIL_MIR_NO_VREG || move.def >= facts->num_vregs || facts->use_count[move.def] != 1 ||
        !anvil_mir_isel_constant(facts, move.def, &value))
        return SIZE_MAX;
    for (size_t u = 0; u < 2; u++)
        if (anvil_mir_get_instr_use(mir, compare, u) == move.def)
            return at;
    return SIZE_MAX;
}

bool anvil_mir_isel_carry_chain(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_isel_carry_t *out)
{
    anvil_mir_instr_info_t sum, compare;
    if (!anvil_mir_get_instr_info(mir, index, &sum) || (sum.op != ANVIL_MIR_OP_ADD && sum.op != ANVIL_MIR_OP_SUB) || sum.num_uses != 2 ||
        sum.def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, sum.def);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR)
        return false;
    bool subtract = sum.op == ANVIL_MIR_OP_SUB;
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(mir, index, 0), b = anvil_mir_get_instr_use(mir, index, 1);
    /* An add carries exactly when its result is below either operand (the
     * compare after it, then its extension and the step); a subtract
     * borrows when its minuend is below its subtrahend (either way round),
     * the compare before it so that the minuend may end at the subtract:
     * right before it, the extension and the step after it, or before the
     * extension, the step right after the subtract. */
    for (int layout = 0; layout < (subtract ? 2 : 1); layout++) {
        size_t before = subtract ? previous_printed(mir, facts, index) : SIZE_MAX, widen_at, step_at, at;
        if (!subtract) {
            at = anvil_mir_isel_next_printed(mir, facts, index);
            size_t after = at == SIZE_MAX ? SIZE_MAX : anvil_mir_isel_next_printed(mir, facts, at);
            if (after != SIZE_MAX && compare_constant_move(mir, facts, after) == at)
                at = after;
            widen_at = at == SIZE_MAX ? SIZE_MAX : anvil_mir_isel_next_printed(mir, facts, at);
            step_at = widen_at == SIZE_MAX ? SIZE_MAX : anvil_mir_isel_next_printed(mir, facts, widen_at);
        } else if (layout == 0) {
            at = before;
            widen_at = anvil_mir_isel_next_printed(mir, facts, index);
            step_at = widen_at == SIZE_MAX ? SIZE_MAX : anvil_mir_isel_next_printed(mir, facts, widen_at);
        } else {
            widen_at = before;
            at = before == SIZE_MAX ? SIZE_MAX : previous_printed(mir, facts, before);
            step_at = anvil_mir_isel_next_printed(mir, facts, index);
        }
        if (at == SIZE_MAX || widen_at == SIZE_MAX || step_at == SIZE_MAX || !anvil_mir_get_instr_info(mir, at, &compare) ||
            compare.block != sum.block || compare.num_uses != 2)
            continue;
        anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, at, 0), rhs = anvil_mir_get_instr_use(mir, at, 1);
        bool borrows = (compare.op == ANVIL_MIR_OP_CMP_ULT && same_operand(facts, lhs, a) && same_operand(facts, rhs, b)) ||
                       (compare.op == ANVIL_MIR_OP_CMP_UGT && same_operand(facts, lhs, b) && same_operand(facts, rhs, a));
        bool answers = subtract ? borrows : compare.op == ANVIL_MIR_OP_CMP_ULT && lhs == sum.def && (same_operand(facts, rhs, a) || same_operand(facts, rhs, b));
        const anvil_mir_vreg_info_t *operand = anvil_mir_get_vreg_info(mir, lhs);
        if (answers && operand && operand->size_bits == def->size_bits && carry_fill(mir, facts, at, widen_at, step_at, subtract, out)) {
            out->constant = compare_constant_move(mir, facts, at);
            return true;
        }
    }
    return false;
}

bool anvil_mir_isel_flag_reader_add(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t last, size_t *extension,
                                    size_t *add, anvil_mir_vreg_t *other)
{
    anvil_mir_instr_info_t widen;
    if (anvil_mir_isel_flag_extensions(mir, index, last, extension) != 1 || !anvil_mir_get_instr_info(mir, *extension, &widen) ||
        widen.def == ANVIL_MIR_NO_VREG || widen.def >= facts->num_vregs || facts->use_count[widen.def] != 1)
        return false;
    for (size_t at = *extension + 1; at < last; at++) {
        if (steps_value(mir, at, widen.block, widen.def, false, other)) {
            *add = at;
            return true;
        }
    }
    return false;
}

bool anvil_mir_isel_carry_step(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t compare, bool subtract, anvil_mir_isel_carry_t *out)
{
    size_t widen_at = anvil_mir_isel_next_printed(mir, facts, compare);
    size_t step_at = widen_at == SIZE_MAX ? SIZE_MAX : anvil_mir_isel_next_printed(mir, facts, widen_at);
    return step_at != SIZE_MAX && carry_fill(mir, facts, compare, widen_at, step_at, subtract, out);
}

/* The farthest, in printed instructions, a chain's step lies after the
 * instruction the chain is found at (anvil_mir_isel_carry_step's compare,
 * anvil_mir_isel_carry_chain's subtract): the extension between. */
enum { CARRY_STEP_REACH = 2 };

/* Whether a chain or step found at most CARRY_STEP_REACH printed
 * instructions before `step` has its step there (`chained`: its chained
 * instruction the printed one after). */
static bool carry_reaches(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, bool chained)
{
    anvil_mir_isel_carry_t carry;
    size_t step = chained ? previous_printed(mir, facts, index) : index, start = step;
    for (int back = 0; back < CARRY_STEP_REACH && start != SIZE_MAX; back++) {
        start = previous_printed(mir, facts, start);
        if (start == SIZE_MAX)
            break;
        for (int subtract = 0; subtract < 2; subtract++)
            if (anvil_mir_isel_carry_step(mir, facts, start, subtract, &carry) && carry.step == step && (!chained || carry.chained == index))
                return true;
        if (anvil_mir_isel_carry_chain(mir, facts, start, &carry) && carry.step == step && (!chained || carry.chained == index))
            return true;
    }
    return false;
}

bool anvil_mir_isel_reads_carry(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    return carry_reaches(mir, facts, index, false) || carry_reaches(mir, facts, index, true);
}

void anvil_mir_isel_carry_state_init(anvil_mir_isel_carry_state_t *state)
{
    memset(state, 0, sizeof(*state));
    state->carry.compare = state->carry.extension = state->carry.step = state->carry.chained = state->carry.constant = SIZE_MAX;
    state->source = state->chained = SIZE_MAX;
}

anvil_mir_isel_carry_action_t anvil_mir_isel_carry_next(anvil_mir_isel_carry_state_t *state, const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts,
                                                        size_t index, anvil_mir_isel_carry_accept_fn accept, void *printer)
{
    if (index == state->chained) {
        state->chained = SIZE_MAX;
        return ANVIL_MIR_CARRY_NOTHING;
    }
    if (state->active) {
        if (index == state->carry.step) {
            state->active = false;
            return ANVIL_MIR_CARRY_STEP;
        }
        if (index == state->source)
            return ANVIL_MIR_CARRY_SOURCE;
        return index == state->carry.compare || index == state->carry.extension || index == state->carry.constant ? ANVIL_MIR_CARRY_NOTHING
                                                                                                                     : ANVIL_MIR_CARRY_PRINT;
    }
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return ANVIL_MIR_CARRY_PRINT;
    anvil_mir_isel_carry_t carry;
    /* An add decides at itself, a subtract at its compare, before it. */
    if (info.op == ANVIL_MIR_OP_ADD && anvil_mir_isel_carry_chain(mir, facts, index, &carry) && accept(printer, ANVIL_MIR_CARRY_CHAIN, index, &carry)) {
        state->carry = carry;
        state->source = index;
        state->active = true;
        return ANVIL_MIR_CARRY_SOURCE;
    }
    size_t compare = index;
    if (info.op == ANVIL_MIR_OP_MOV) {
        compare = anvil_mir_isel_next_printed(mir, facts, index);
        if (compare_constant_move(mir, facts, compare) != index)
            return ANVIL_MIR_CARRY_PRINT;
    } else if (!anvil_mir_op_is_compare(info.op)) {
        return ANVIL_MIR_CARRY_PRINT;
    }
    size_t source = compare;
    for (int ahead = 0; ahead < CARRY_STEP_REACH; ahead++) {
        source = anvil_mir_isel_next_printed(mir, facts, source);
        if (source == SIZE_MAX)
            break;
        anvil_mir_instr_info_t next;
        if (anvil_mir_get_instr_info(mir, source, &next) && next.op == ANVIL_MIR_OP_SUB && anvil_mir_isel_carry_chain(mir, facts, source, &carry) &&
            carry.compare == compare &&
            accept(printer, ANVIL_MIR_CARRY_CHAIN, source, &carry)) {
            state->carry = carry;
            state->source = source;
            state->active = true;
            return ANVIL_MIR_CARRY_NOTHING;
        }
    }
    if (compare != index)
        return ANVIL_MIR_CARRY_PRINT;
    for (int subtract = 0; subtract < 2; subtract++) {
        if (anvil_mir_isel_carry_step(mir, facts, index, subtract, &carry) && accept(printer, ANVIL_MIR_CARRY_COMPARE, index, &carry)) {
            state->carry = carry;
            state->source = SIZE_MAX;
            state->active = true;
            return ANVIL_MIR_CARRY_FLAGS;
        }
    }
    return ANVIL_MIR_CARRY_PRINT;
}

void anvil_mir_isel_carry_drop(anvil_mir_isel_carry_state_t *state)
{
    state->active = false;
}

void anvil_mir_isel_carry_took_chained(anvil_mir_isel_carry_state_t *state)
{
    state->chained = state->carry.chained;
}

bool anvil_mir_isel_carry_claims(const anvil_mir_isel_carry_state_t *state, size_t index)
{
    if (index == SIZE_MAX)
        return false;
    if (index == state->chained)
        return true;
    return state->active && (index == state->source || index == state->carry.compare || index == state->carry.extension || index == state->carry.step ||
                             index == state->carry.chained || index == state->carry.constant);
}

bool anvil_mir_isel_condition_mask(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t *extension, size_t *negate)
{
    anvil_mir_instr_info_t widen, neg;
    if (!condition_extension(mir, facts, index, index + 1, &widen) || !anvil_mir_get_instr_info(mir, index + 2, &neg) || neg.block != widen.block ||
        neg.op != ANVIL_MIR_OP_NEG || neg.num_uses != 1 || anvil_mir_get_instr_use(mir, index + 2, 0) != widen.def || neg.def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *d = anvil_mir_get_vreg_info(mir, neg.def);
    if (!d || d->reg_class != ANVIL_MIR_REG_GPR)
        return false;
    *extension = index + 1;
    *negate = index + 2;
    return true;
}

size_t anvil_mir_isel_select_arm(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, size_t window, unsigned *arm)
{
    anvil_mir_instr_info_t info, select;
    size_t reader = anvil_mir_isel_fold_reader(mir, facts, index, window, false);
    if (!anvil_mir_get_instr_info(mir, index, &info) || reader == SIZE_MAX || !anvil_mir_get_instr_info(mir, reader, &select) ||
        select.op != ANVIL_MIR_OP_SELECT || select.num_uses != 3 || anvil_mir_get_instr_use(mir, reader, 0) == info.def)
        return SIZE_MAX;
    bool then_arm = anvil_mir_get_instr_use(mir, reader, 1) == info.def, else_arm = anvil_mir_get_instr_use(mir, reader, 2) == info.def;
    if (then_arm == else_arm)
        return SIZE_MAX;
    *arm = then_arm ? 1 : 2;
    return reader;
}

bool anvil_mir_isel_already_extended(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info, int src_bytes,
                                     int dst_bytes, bool sign_extend, int load_bytes)
{
    if (src_bytes < load_bytes && src_info->is_signed == sign_extend && (!sign_extend || dst_bytes <= load_bytes) &&
        anvil_mir_isel_def_op(facts, src) == ANVIL_MIR_OP_LOAD)
        return true;
    const anvil_mir_vreg_info_t *handed = facts && facts->extended_as && src < facts->num_vregs && facts->extended_as[src] != ANVIL_MIR_NO_VREG
                                              ? anvil_mir_get_vreg_info(facts->mir, facts->extended_as[src])
                                              : NULL;
    if (handed && handed->extended_signed == sign_extend && (unsigned)dst_bytes * 8 <= handed->extended_bits)
        return true;
    /* Zero above a width below the source's: its sign bit is clear too. */
    return src_bytes <= 4 && anvil_mir_isel_zero_extended(facts, src) && (!sign_extend || facts->width[src] < (unsigned)src_bytes * 8);
}

bool anvil_mir_isel_writes_zero_extended(anvil_mir_opcode_t op)
{
    switch (op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_MOV:
    case ANVIL_MIR_OP_SCALAR:
        return true;
    default:
        return false;
    }
}

static void glue_span(bool *glued, size_t first, size_t last)
{
    for (size_t at = first; at < last; at++)
        glued[at] = true;
}

/* The next instruction of `index`'s block within the fold window that
 * reads `vreg`, or with `writes` writes it too (SIZE_MAX: none). */
static size_t next_touch(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t vreg, bool writes)
{
    anvil_mir_instr_info_t info, next;
    if (vreg == ANVIL_MIR_NO_VREG || !anvil_mir_get_instr_info(mir, index, &info))
        return SIZE_MAX;
    size_t count = anvil_mir_num_instrs(mir);
    for (size_t at = index + 1; at < count && at <= index + ANVIL_MIR_ISEL_FOLD_WINDOW; at++) {
        if (!anvil_mir_get_instr_info(mir, at, &next) || next.block != info.block)
            return SIZE_MAX;
        for (size_t u = 0; u < next.num_uses; u++) {
            if (anvil_mir_get_instr_use(mir, at, u) == vreg)
                return at;
        }
        if (writes && next.def == vreg)
            return at;
    }
    return SIZE_MAX;
}

static bool is_access(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_LOAD || op == ANVIL_MIR_OP_STORE;
}

static bool is_shift(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_SHL || op == ANVIL_MIR_OP_SHR || op == ANVIL_MIR_OP_SAR;
}

static bool is_extension(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_ZEXT || op == ANVIL_MIR_OP_SEXT;
}

static bool is_add_or_logic(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_SUB || op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR;
}

/* Whether the value `producer` defines, read by `reader` alone, folds
 * into it by one of `folds`, or by the mask test every printer makes;
 * beyond a load, only general registers fold. */
static bool value_folds(unsigned folds, anvil_mir_opcode_t producer, anvil_mir_opcode_t reader, bool gpr)
{
    if (producer == ANVIL_MIR_OP_LOAD)
        return (folds & ANVIL_MIR_GLUE_LOAD_OPERAND) || ((folds & ANVIL_MIR_GLUE_EXTENDING_LOAD) && gpr && is_extension(reader));
    if (!gpr)
        return false;
    if (producer == ANVIL_MIR_OP_AND && anvil_mir_op_is_any_compare(reader))
        return true;
    if ((folds & ANVIL_MIR_GLUE_SHIFTED_OPERAND) && (is_shift(producer) || is_extension(producer) || producer == ANVIL_MIR_OP_MUL) &&
        is_add_or_logic(reader))
        return true;
    if ((folds & ANVIL_MIR_GLUE_MULTIPLY_ADD) && producer == ANVIL_MIR_OP_MUL && (reader == ANVIL_MIR_OP_ADD || reader == ANVIL_MIR_OP_SUB))
        return true;
    /* A multiply may be by a power of two: a shift. */
    bool rotates = is_shift(producer) || is_extension(producer) || producer == ANVIL_MIR_OP_AND || producer == ANVIL_MIR_OP_OR || producer == ANVIL_MIR_OP_MUL;
    if ((folds & ANVIL_MIR_GLUE_ROTATE_MASK) && rotates &&
        (is_shift(reader) || is_extension(reader) || reader == ANVIL_MIR_OP_AND || reader == ANVIL_MIR_OP_OR || reader == ANVIL_MIR_OP_MUL))
        return true;
    return (folds & ANVIL_MIR_GLUE_SELECT_ARM) && reader == ANVIL_MIR_OP_SELECT;
}

/* Whether two addresses are one value: one vreg or constant, or one
 * symbol's or frame slot's address (each use may have its own copy until
 * the block's constants merge). */
static bool same_address(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    const char *symbol, *other;
    int64_t offset, other_offset;
    int slot, other_slot;
    if (same_operand(facts, a, b))
        return true;
    if (anvil_mir_isel_symbol(facts, a, &symbol, &offset) && anvil_mir_isel_symbol(facts, b, &other, &other_offset))
        return offset == other_offset && strcmp(symbol, other) == 0;
    return anvil_mir_isel_frame_address(facts, a, &slot, &offset) && anvil_mir_isel_frame_address(facts, b, &other_slot, &other_offset) &&
           slot == other_slot && offset == other_offset;
}

bool anvil_mir_isel_schedule_glue(const anvil_mir_func_t *mir, unsigned folds, bool *glued)
{
    size_t count = anvil_mir_num_instrs(mir);
    memset(glued, 0, count * sizeof(*glued));
    anvil_mir_isel_facts_t facts;
    if (!anvil_mir_isel_facts_build(&facts, mir, NULL, NULL, NULL, NULL))
        return false;
    for (size_t index = 0; index < count; index++) {
        anvil_mir_instr_info_t info, next;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            continue;
        anvil_mir_isel_carry_t carry;
        if (anvil_mir_isel_carry_chain(mir, &facts, index, &carry)) {
            size_t first = carry.compare < index ? carry.compare : index, last = carry.chained != SIZE_MAX ? carry.chained : carry.step;
            glue_span(glued, first, last > index ? last : index);
        }
        if (anvil_mir_op_is_any_compare(info.op)) {
            for (int subtract = 0; subtract < 2; subtract++) {
                if (anvil_mir_isel_carry_step(mir, &facts, index, subtract, &carry))
                    glue_span(glued, index, carry.chained != SIZE_MAX ? carry.chained : carry.step);
            }
            size_t extension, add, negate;
            anvil_mir_vreg_t other;
            if (anvil_mir_isel_condition_add(mir, &facts, index, &extension, &add, &other))
                glue_span(glued, index, add);
            if (anvil_mir_isel_condition_mask(mir, &facts, index, &extension, &negate))
                glue_span(glued, index, negate);
        }
        /* A value and a compare of it after nothing but moves and
         * constants, which may keep the flags the value's operation set. */
        size_t compare = index + 1;
        while (info.def != ANVIL_MIR_NO_VREG && compare <= index + ANVIL_MIR_ISEL_FOLD_WINDOW && anvil_mir_get_instr_info(mir, compare, &next) &&
               next.block == info.block && (anvil_mir_isel_moves_data(next.op) || anvil_mir_instr_recomputable(mir, compare)) && next.def != info.def)
            compare++;
        if (info.def != ANVIL_MIR_NO_VREG && anvil_mir_get_instr_info(mir, compare, &next) && next.block == info.block && anvil_mir_op_is_any_compare(next.op)) {
            for (size_t u = 0; u < next.num_uses; u++) {
                if (anvil_mir_get_instr_use(mir, compare, u) == info.def)
                    glue_span(glued, index, compare);
            }
        }
        size_t reader = anvil_mir_isel_only_reader(mir, &facts, index, ANVIL_MIR_ISEL_FOLD_WINDOW);
        const anvil_mir_vreg_info_t *def = info.def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info.def);
        bool gpr = def && def->reg_class == ANVIL_MIR_REG_GPR;
        /* A value only a copy reads stays with it: the allocator joins
         * the two in one register. */
        if (reader != SIZE_MAX && anvil_mir_get_instr_info(mir, reader, &next) &&
            (anvil_mir_op_is_any_compare(info.op) || next.op == ANVIL_MIR_OP_COPY ||
             (!info.memory_access.is_volatile && value_folds(folds, info.op, next.op, gpr))))
            glue_span(glued, index, reader);
        /* An add in place (coalescing has run) and the access through it
         * next: a pre-indexed or update form. */
        if ((folds & ANVIL_MIR_GLUE_WRITEBACK) && info.op == ANVIL_MIR_OP_ADD && gpr && anvil_mir_get_instr_use(mir, index, 0) == info.def) {
            size_t access = next_touch(mir, index, info.def, false);
            if (access != SIZE_MAX && anvil_mir_get_instr_info(mir, access, &next) && is_access(next.op))
                glue_span(glued, index, access);
        }
        if (!is_access(info.op))
            continue;
        /* The access and the add in place of its base next: post-indexed. */
        anvil_mir_vreg_t base = anvil_mir_get_instr_use(mir, index, anvil_mir_op_address_operand(info.op));
        size_t touch = (folds & ANVIL_MIR_GLUE_WRITEBACK) ? next_touch(mir, index, base, true) : SIZE_MAX;
        if (touch != SIZE_MAX && anvil_mir_get_instr_info(mir, touch, &next) && next.op == ANVIL_MIR_OP_ADD && next.def == base &&
            anvil_mir_get_instr_use(mir, touch, 0) == base)
            glue_span(glued, index, touch);
        /* The next access past constants (which may print nothing), of
         * the same kind through the same base: a pair. */
        size_t partner = index + 1;
        while (partner < count && partner <= index + ANVIL_MIR_ISEL_FOLD_WINDOW && anvil_mir_get_instr_info(mir, partner, &next) &&
               next.block == info.block && anvil_mir_instr_recomputable(mir, partner))
            partner++;
        if ((folds & ANVIL_MIR_GLUE_PAIRS) && anvil_mir_get_instr_info(mir, partner, &next) && next.block == info.block && next.op == info.op &&
            same_address(&facts, anvil_mir_get_instr_use(mir, partner, anvil_mir_op_address_operand(next.op)), base))
            glue_span(glued, index, partner);
    }
    anvil_mir_isel_facts_destroy(&facts);
    return true;
}
