/* Atomic operations (MIR ATOMIC instructions) on every SystemZ form, as
 * the CPU model allows; both syntaxes print the same statements.
 *
 * z/Architecture orders storage strongly: a CPU's loads are not passed by
 * its later loads or stores, nor its stores by later stores, so only a
 * store followed by a load of another location may appear reordered
 * (SA22-7832, "Storage-Operand Consistency").  An acquire load, a release
 * store and their fences need no instruction; a sequentially consistent
 * store or fence ends with a serialization: BCR 14,0 with the
 * fast-BCR-serialization facility (z196), BCR 15,0 before it (every model
 * from S/370 on), once where a fence follows such a store or fence.
 * COMPARE AND SWAP serializes before and after its update, and the
 * interlocked updates (LAA... with the interlocked-access facility 1,
 * z196; NI, OI and XI with facility 2, zEC12) are atomic in the order the
 * model gives them: GCC and clang print no serialization around either,
 * and neither does ANVIL.
 *
 * A word or doubleword is updated by CS or CSG (a loop for a computed new
 * value), or by the interlocked LAA (LAAL where the linkage does not mask
 * the fixed-point overflow), LAN, LAO and LAX.  A byte or halfword works
 * on the aligned word holding it: R14 is the word's address, R1 the
 * field's bit offset in it (big-endian: 8 times its byte offset), an
 * operand is shifted to the word's top and then right by that offset (its
 * other bits zero), and CS on the word replaces the field alone (LAN, LAO
 * and LAX on the shifted operand with the interlocked-access facility 1,
 * or NI, OI and XI of a constant whose result nothing reads with facility
 * 2).  R0, R1 and R14 are the printer's temporaries; a field's mask and
 * shifted operands use pool registers the instruction declares its
 * scratch (systemz_atomic_scratch). */

#include "../systemz_internal.h"

/* The pool registers a field's update works through, in this order: the
 * shifted operand (the expected one for a compare), the field's mask, the
 * shifted new value of a compare.  Call-clobbered under the Linux linkage,
 * and none of the spill scratch registers. */
static const int systemz_atomic_temps[] = {5, 4, 3};
enum { SYSTEMZ_ATOMIC_ADDRESS = 14, SYSTEMZ_WORD_BYTES = 4, SYSTEMZ_BYTE_SHIFT = 3, SYSTEMZ_WORD_BITS = SYSTEMZ_WORD_BYTES * CHAR_BIT };
/* BCR's masks that serialize with no branch (register 0): every condition
 * code, or all but 3, the fast form (SA22-7832, "BRANCH ON CONDITION"). */
enum { SYSTEMZ_SERIALIZE = SYSTEMZ_CC_ANY, SYSTEMZ_FAST_SERIALIZE = SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_THREE };

static unsigned systemz_atomic_bits(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = info->def != ANVIL_MIR_NO_VREG ? info->def : info->num_uses > 1 ? anvil_mir_get_instr_use(mir, index, 1) : ANVIL_MIR_NO_VREG;
    const anvil_mir_vreg_info_t *type = value == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, value);
    return type ? type->size_bits : 0;
}

static bool systemz_logic(anvil_atomic_rmw_t rmw)
{
    return rmw == ANVIL_ATOMIC_AND || rmw == ANVIL_ATOMIC_OR || rmw == ANVIL_ATOMIC_XOR;
}

/* A field's temporaries: the shifted operand alone for a logical
 * operation, which leaves the other fields by its own bits; the mask too
 * for one that may carry or borrow into them, or replaces the field; and
 * a compare's shifted new value. */
static unsigned systemz_field_temps(const anvil_mir_instr_info_t *info)
{
    if (info->ir_op == ANVIL_OP_ATOMIC_CMPXCHG)
        return 3;
    if (info->ir_op != ANVIL_OP_ATOMIC_RMW)
        return 0;
    return systemz_logic(info->atomic.rmw) ? 1 : 2;
}

uint64_t systemz_atomic_scratch(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    if (info->op != ANVIL_MIR_OP_ATOMIC || systemz_atomic_bits(mir, index, info) >= SYSTEMZ_WORD_BITS)
        return 0;
    uint64_t mask = 0;
    for (unsigned i = 0; i < systemz_field_temps(info); i++)
        mask |= UINT64_C(1) << systemz_atomic_temps[i];
    return mask;
}

/* Whether the instruction at `index` is a sequentially consistent store or
 * fence, which ends with a serialization. */
static bool systemz_serializes(const anvil_mir_func_t *mir, size_t index)
{
    anvil_mir_instr_info_t info;
    return anvil_mir_get_instr_info(mir, index, &info) && info.op == ANVIL_MIR_OP_ATOMIC && info.atomic.order == ANVIL_ORDER_SEQ_CST &&
           (info.ir_op == ANVIL_OP_ATOMIC_STORE || info.ir_op == ANVIL_OP_ATOMIC_FENCE);
}

static void systemz_serialize(systemz_emit_t *emit)
{
    systemz_op(emit, "BCR", "%d,0", emit->features & ANVIL_FEATURE_ZARCH_FAST_SERIAL ? SYSTEMZ_FAST_SERIALIZE : SYSTEMZ_SERIALIZE);
}

/* The storage operand at the register `base`: RX and RXY forms name no
 * index, RS and RSY forms take none. */
static void systemz_atomic_operand(systemz_emit_t *emit, const char *base, bool indexed, char *dest, size_t len)
{
    snprintf(dest, len, "0(%s%s)", indexed ? systemz_no_index(emit) : "", base);
}

/* An RS shift of register `reg` by temporary `count`'s value, or by
 * `bits` where `count` is negative. */
static void systemz_shift(systemz_emit_t *emit, const char *op, const char *reg, int count, unsigned bits)
{
    if (count < 0)
        systemz_op(emit, op, "%s,%u", reg, bits);
    else
        systemz_op(emit, op, "%s,0(%s)", reg, systemz_temp(emit, count));
}

static bool systemz_result_read(const systemz_emit_t *emit, anvil_mir_vreg_t def)
{
    return def != ANVIL_MIR_NO_VREG && (!emit->isel.use_count || emit->isel.use_count[def]);
}

/* An atomic load: the plain load of an aligned operand (block-concurrent),
 * a narrow value extended by its signedness as any load leaves it. */
static void systemz_atomic_load(systemz_emit_t *emit, anvil_mir_vreg_t def, int pointer)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, def);
    char memory[SYSTEMZ_OPERAND_CAP];
    systemz_atomic_operand(emit, systemz_gpr(emit, pointer), true, memory, sizeof(memory));
    if (systemz_emit_narrow_load(emit, info, def, memory, systemz_phys_reg(emit, def) == pointer, false))
        return;
    systemz_emit_narrow_load_prefix(emit, info, def);
    systemz_op(emit, systemz_load_op(emit, info->size_bits, ANVIL_MIR_REG_GPR, false), "%s,%s", systemz_vreg_reg_name(emit, def), memory);
    systemz_emit_narrow_load_suffix(emit, info, def);
}

/* Temporary `reg` = the byte offset of the field at `pointer` in its
 * word, times 8: the field's bit offset from the word's top. */
static void systemz_field_offset(systemz_emit_t *emit, int reg, const char *pointer)
{
    systemz_emit_load_imm(emit, reg, SYSTEMZ_WORD_BYTES - 1);
    systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", systemz_temp(emit, reg), pointer);
    systemz_op(emit, "SLL", "%s,%d", systemz_temp(emit, reg), SYSTEMZ_BYTE_SHIFT);
}

/* R14 = the aligned word holding the field at `pointer`, R1 = the field's
 * bit offset in it. */
static void systemz_field_word(systemz_emit_t *emit, const char *pointer)
{
    const char *address = systemz_temp(emit, SYSTEMZ_ATOMIC_ADDRESS), *offset = systemz_temp(emit, 1);
    systemz_emit_load_imm(emit, 1, SYSTEMZ_WORD_BYTES - 1);
    systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", offset, pointer);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", address, pointer);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_SUB), "%s,%s", address, offset);
    systemz_op(emit, "SLL", "%s,%d", offset, SYSTEMZ_BYTE_SHIFT);
}

/* Temporary `reg`'s low `bits` moved into the field's bits of the word,
 * zero elsewhere. */
static void systemz_field_position(systemz_emit_t *emit, int reg, unsigned bits)
{
    systemz_shift(emit, "SLL", systemz_temp(emit, reg), -1, SYSTEMZ_WORD_BITS - bits);
    systemz_shift(emit, "SRL", systemz_temp(emit, reg), 1, 0);
}

/* Temporary `reg` = `value` (NULL: ones) in the field's bits of the word,
 * zero elsewhere. */
static void systemz_field_value(systemz_emit_t *emit, int reg, const char *value, unsigned bits)
{
    if (value)
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", systemz_temp(emit, reg), value);
    else
        systemz_emit_load_imm(emit, reg, -1);
    systemz_field_position(emit, reg, bits);
}

/* The field's old value from the word in temporary `word`: shifted to the
 * word's top, then down to the result's low bits, extended by its
 * signedness (through the whole register as a narrow load would be). */
static void systemz_field_result(systemz_emit_t *emit, anvil_mir_vreg_t def, const char *pointer, int word, unsigned bits)
{
    if (!systemz_result_read(emit, def))
        return;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, def);
    const char *dst = systemz_vreg_reg_name(emit, def);
    systemz_field_offset(emit, SYSTEMZ_ATOMIC_ADDRESS, pointer);
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", dst, systemz_temp(emit, word));
    systemz_shift(emit, "SLL", dst, SYSTEMZ_ATOMIC_ADDRESS, 0);
    systemz_shift(emit, info->is_signed ? "SRA" : "SRL", dst, -1, SYSTEMZ_WORD_BITS - bits);
    systemz_emit_narrow_result_extension(emit, info, def);
}

/* A loop label of the instruction's own. */
static void systemz_atomic_label(systemz_emit_t *emit, char *dest, size_t len, const char *role, unsigned number)
{
    systemz_local_label(emit, dest, len, "ATOM_%s_%u", role, number);
}

/* A read-modify-write of a word or doubleword. */
static void systemz_rmw_whole(systemz_emit_t *emit, const anvil_mir_instr_info_t *instr, const char *pointer, const char *value, bool wide)
{
    anvil_atomic_rmw_t rmw = instr->atomic.rmw;
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1);
    char memory[SYSTEMZ_OPERAND_CAP];
    systemz_atomic_operand(emit, pointer, false, memory, sizeof(memory));
    if ((emit->features & ANVIL_FEATURE_ZARCH_INTERLOCKED) && rmw != ANVIL_ATOMIC_EXCHANGE) {
        static const char *const forms[ANVIL_ATOMIC_RMW_COUNT][2] = {
            [ANVIL_ATOMIC_AND] = {"LAN", "LANG"},
            [ANVIL_ATOMIC_OR] = {"LAO", "LAOG"},
            [ANVIL_ATOMIC_XOR] = {"LAX", "LAXG"},
        };
        /* LAA adds arithmetically (a fixed-point overflow interrupts where
         * the mask enables it); LAAL adds the same bits logically.  A
         * subtraction adds the negated operand: LCR only where the
         * overflow is masked, as the most negative value overflows. */
        bool masked = emit->desc->abi_ops->overflow_masked;
        const char *add = masked ? (wide ? "LAAG" : "LAA") : (wide ? "LAALG" : "LAAL");
        const char *operand = value;
        if (rmw == ANVIL_ATOMIC_SUB) {
            if (masked) {
                systemz_op(emit, systemz_form(SYSTEMZ_NEGATE, wide), "%s,%s", r1, value);
            } else {
                systemz_op(emit, systemz_form(SYSTEMZ_XOR, wide), "%s,%s", r1, r1);
                systemz_op(emit, systemz_form(SYSTEMZ_SUB, wide), "%s,%s", r1, value);
            }
            operand = r1;
        }
        const char *form = rmw == ANVIL_ATOMIC_ADD || rmw == ANVIL_ATOMIC_SUB ? add : forms[rmw][wide];
        const char *previous = systemz_result_read(emit, instr->def) ? systemz_vreg_reg_name(emit, instr->def) : r0;
        systemz_op(emit, form, "%s,%s,%s", previous, operand, memory);
        return;
    }
    static const systemz_form_t operations[ANVIL_ATOMIC_RMW_COUNT] = {
        [ANVIL_ATOMIC_ADD] = SYSTEMZ_ADD, [ANVIL_ATOMIC_SUB] = SYSTEMZ_SUB, [ANVIL_ATOMIC_AND] = SYSTEMZ_AND,
        [ANVIL_ATOMIC_OR] = SYSTEMZ_OR,   [ANVIL_ATOMIC_XOR] = SYSTEMZ_XOR,
    };
    const char *swap = wide ? "CSG" : "CS";
    char fetch[SYSTEMZ_OPERAND_CAP], loop[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_atomic_operand(emit, pointer, true, fetch, sizeof(fetch));
    systemz_atomic_label(emit, loop, sizeof(loop), "L", emit->label_counter++);
    systemz_op(emit, systemz_form(SYSTEMZ_LOAD, wide), "%s,%s", r0, fetch);
    systemz_label(emit, loop);
    if (rmw == ANVIL_ATOMIC_EXCHANGE) {
        systemz_op(emit, swap, "%s,%s,%s", r0, value, memory);
    } else {
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", r1, r0);
        systemz_op(emit, systemz_form(operations[rmw], wide), "%s,%s", r1, value);
        systemz_op(emit, swap, "%s,%s,%s", r0, r1, memory);
    }
    systemz_branch(emit, SYSTEMZ_CC_LOW, loop);
    if (systemz_result_read(emit, instr->def))
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", systemz_vreg_reg_name(emit, instr->def), r0);
}

/* NI, OI or XI of a constant byte nothing reads the previous value of
 * (interlocked with the interlocked-access facility 2). */
static bool systemz_byte_update(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr, int64_t *value)
{
    if (instr->op != ANVIL_MIR_OP_ATOMIC || instr->ir_op != ANVIL_OP_ATOMIC_RMW || !(emit->features & ANVIL_FEATURE_ZARCH_INTERLOCKED2) ||
        !systemz_logic(instr->atomic.rmw) || systemz_atomic_bits(emit->mir, index, instr) != CHAR_BIT || !emit->isel.use_count ||
        systemz_result_read(emit, instr->def))
        return false;
    return anvil_mir_isel_constant(&emit->isel, anvil_mir_get_instr_use(emit->mir, index, 1), value);
}

bool systemz_atomic_takes_immediate(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr, size_t use)
{
    int64_t value;
    return use == 1 && systemz_byte_update(emit, index, instr, &value);
}

/* A read-modify-write of a byte or halfword through its word. */
static void systemz_rmw_field(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr, const char *pointer, const char *value,
                              unsigned bits)
{
    anvil_atomic_rmw_t rmw = instr->atomic.rmw;
    int64_t constant;
    if (systemz_byte_update(emit, index, instr, &constant)) {
        static const char *const forms[ANVIL_ATOMIC_RMW_COUNT] = {[ANVIL_ATOMIC_AND] = "NI", [ANVIL_ATOMIC_OR] = "OI", [ANVIL_ATOMIC_XOR] = "XI"};
        systemz_op(emit, forms[rmw], "0(%s),%u", pointer, (unsigned)(uint8_t)constant);
        return;
    }
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *word = systemz_temp(emit, SYSTEMZ_ATOMIC_ADDRESS);
    const char *operand = systemz_temp(emit, systemz_atomic_temps[0]), *mask = systemz_temp(emit, systemz_atomic_temps[1]);
    systemz_field_word(emit, pointer);
    if (rmw == ANVIL_ATOMIC_AND) {
        /* Ones outside the field keep the other fields: the complemented
         * operand in the field's bits, complemented again. */
        systemz_emit_load_imm(emit, 0, -1);
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", operand, value);
        systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", operand, r0);
        systemz_field_position(emit, systemz_atomic_temps[0], bits);
        systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", operand, r0);
    } else {
        systemz_field_value(emit, systemz_atomic_temps[0], value, bits);
    }
    if (!systemz_logic(rmw))
        systemz_field_value(emit, systemz_atomic_temps[1], NULL, bits);
    char memory[SYSTEMZ_OPERAND_CAP];
    systemz_atomic_operand(emit, word, false, memory, sizeof(memory));
    if ((emit->features & ANVIL_FEATURE_ZARCH_INTERLOCKED) && systemz_logic(rmw)) {
        static const char *const forms[ANVIL_ATOMIC_RMW_COUNT] = {[ANVIL_ATOMIC_AND] = "LAN", [ANVIL_ATOMIC_OR] = "LAO", [ANVIL_ATOMIC_XOR] = "LAX"};
        systemz_op(emit, forms[rmw], "%s,%s,%s", r0, operand, memory);
        systemz_field_result(emit, instr->def, pointer, 0, bits);
        return;
    }
    char fetch[SYSTEMZ_OPERAND_CAP], loop[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_atomic_operand(emit, word, true, fetch, sizeof(fetch));
    systemz_atomic_label(emit, loop, sizeof(loop), "L", emit->label_counter++);
    systemz_op(emit, systemz_form(SYSTEMZ_LOAD, false), "%s,%s", r0, fetch);
    systemz_label(emit, loop);
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", r1, r0);
    switch (rmw) {
    case ANVIL_ATOMIC_ADD:
    case ANVIL_ATOMIC_SUB:
    case ANVIL_ATOMIC_EXCHANGE:
        /* The field of `old op operand` (the operand itself for an
         * exchange) put into old: old ^ ((old ^ new) & mask). */
        if (rmw != ANVIL_ATOMIC_EXCHANGE) {
            systemz_op(emit, systemz_form(rmw == ANVIL_ATOMIC_ADD ? SYSTEMZ_ADD : SYSTEMZ_SUB, false), "%s,%s", r1, operand);
            systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", r1, r0);
        } else {
            systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", r1, operand);
        }
        systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", r1, mask);
        systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", r1, r0);
        break;
    case ANVIL_ATOMIC_AND:
        systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", r1, operand);
        break;
    case ANVIL_ATOMIC_OR:
        systemz_op(emit, systemz_form(SYSTEMZ_OR, false), "%s,%s", r1, operand);
        break;
    case ANVIL_ATOMIC_XOR:
        systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", r1, operand);
        break;
    default:
        emit->code.failed = true;
        return;
    }
    systemz_op(emit, "CS", "%s,%s,%s", r0, r1, memory);
    systemz_branch(emit, SYSTEMZ_CC_LOW, loop);
    systemz_field_result(emit, instr->def, pointer, 0, bits);
}

/* A compare-and-swap of a byte or halfword through its word: the word's
 * other fields as they are, the field expected and replaced; a failure
 * that changed only the other fields retries. */
static void systemz_cmpxchg_field(systemz_emit_t *emit, const anvil_mir_instr_info_t *instr, const char *pointer, const char *expected,
                                  const char *desired, unsigned bits)
{
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *word = systemz_temp(emit, SYSTEMZ_ATOMIC_ADDRESS);
    const char *old = systemz_temp(emit, systemz_atomic_temps[0]), *mask = systemz_temp(emit, systemz_atomic_temps[1]);
    const char *new_value = systemz_temp(emit, systemz_atomic_temps[2]);
    systemz_field_word(emit, pointer);
    systemz_field_value(emit, systemz_atomic_temps[0], expected, bits);
    systemz_field_value(emit, systemz_atomic_temps[1], NULL, bits);
    systemz_field_value(emit, systemz_atomic_temps[2], desired, bits);
    char fetch[SYSTEMZ_OPERAND_CAP], memory[SYSTEMZ_OPERAND_CAP], loop[SYSTEMZ_INTERNAL_LABEL_CAP], done[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_atomic_operand(emit, word, true, fetch, sizeof(fetch));
    systemz_atomic_operand(emit, word, false, memory, sizeof(memory));
    unsigned number = emit->label_counter++;
    systemz_atomic_label(emit, loop, sizeof(loop), "L", number);
    systemz_atomic_label(emit, done, sizeof(done), "D", number);
    systemz_op(emit, systemz_form(SYSTEMZ_LOAD, false), "%s,%s", r1, fetch);
    systemz_label(emit, loop);
    /* R1 = the word with the field cleared, R0 = with the new field, R1
     * then with the expected one: CS stores R0 where the word is R1. */
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", r0, r1);
    systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", r0, mask);
    systemz_op(emit, systemz_form(SYSTEMZ_XOR, false), "%s,%s", r1, r0);
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", r0, r1);
    systemz_op(emit, systemz_form(SYSTEMZ_OR, false), "%s,%s", r0, new_value);
    systemz_op(emit, systemz_form(SYSTEMZ_OR, false), "%s,%s", r1, old);
    systemz_op(emit, "CS", "%s,%s,%s", r1, r0, memory);
    systemz_branch(emit, SYSTEMZ_CC_ZERO, done);
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, false), "%s,%s", r0, r1);
    systemz_op(emit, systemz_form(SYSTEMZ_AND, false), "%s,%s", r0, mask);
    systemz_op(emit, systemz_form(SYSTEMZ_COMPARE, false), "%s,%s", r0, old);
    systemz_branch(emit, SYSTEMZ_CC_ZERO, loop);
    systemz_label(emit, done);
    systemz_field_result(emit, instr->def, pointer, 1, bits);
}

void systemz_emit_atomic(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_print_flags_reset(&emit->flags);
    if (instr.ir_op == ANVIL_OP_ATOMIC_FENCE) {
        anvil_mir_instr_info_t previous;
        bool serialized = index > 0 && anvil_mir_get_instr_info(emit->mir, index - 1, &previous) && previous.block == instr.block &&
                          systemz_serializes(emit->mir, index - 1);
        if (instr.atomic.order == ANVIL_ORDER_SEQ_CST && !serialized)
            systemz_serialize(emit);
        return;
    }
    unsigned bits = systemz_atomic_bits(emit->mir, index, &instr);
    bool wide = bits > SYSTEMZ_WORD_BITS, field = bits < SYSTEMZ_WORD_BITS;
    if (!bits || (wide && !emit->desc->has_64bit_gprs)) {
        emit->code.failed = true;
        return;
    }
    int pointer_reg = systemz_phys_reg(emit, anvil_mir_get_instr_use(emit->mir, index, 0));
    const char *pointer = systemz_gpr(emit, pointer_reg);
    const char *value = instr.num_uses > 1 ? systemz_vreg_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, 1)) : NULL;
    char memory[SYSTEMZ_OPERAND_CAP];
    switch (instr.ir_op) {
    case ANVIL_OP_ATOMIC_LOAD:
        systemz_atomic_load(emit, instr.def, pointer_reg);
        return;
    case ANVIL_OP_ATOMIC_STORE:
        systemz_atomic_operand(emit, pointer, true, memory, sizeof(memory));
        systemz_op(emit, systemz_store_op(emit, (uint16_t)bits, ANVIL_MIR_REG_GPR, false), "%s,%s", value, memory);
        if (instr.atomic.order == ANVIL_ORDER_SEQ_CST)
            systemz_serialize(emit);
        return;
    case ANVIL_OP_ATOMIC_RMW:
        if (field)
            systemz_rmw_field(emit, index, &instr, pointer, value, bits);
        else
            systemz_rmw_whole(emit, &instr, pointer, value, wide);
        return;
    case ANVIL_OP_ATOMIC_CMPXCHG: {
        const char *desired = systemz_vreg_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, 2));
        if (field) {
            systemz_cmpxchg_field(emit, &instr, pointer, value, desired, bits);
            return;
        }
        const char *r0 = systemz_temp(emit, 0);
        systemz_atomic_operand(emit, pointer, false, memory, sizeof(memory));
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", r0, value);
        systemz_op(emit, wide ? "CSG" : "CS", "%s,%s,%s", r0, desired, memory);
        if (systemz_result_read(emit, instr.def))
            systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", systemz_vreg_reg_name(emit, instr.def), r0);
        return;
    }
    default:
        emit->code.failed = true;
        return;
    }
}
