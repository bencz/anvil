/* Decimal operations in SystemZ's decimal instructions (doc/MAINFRAME.md,
 * "Decimal arithmetic"): ANVIL_MIR_OP_DECIMAL, which the lowering puts in
 * place of a decimal run-time routine's call when the instructions take its
 * operands (systemz_decimal_inline).
 *
 * The operation works in three packed fields of 16 bytes (31 digits, the
 * most a decimal instruction takes) in its frame slot, addressed from R14;
 * R0 gathers the result (not R15: a function past one base register's
 * reach branches through R15).  Neither register is allocatable.  An operand is
 * brought into a field normalized (ZAP; IBM zoned through PACK first), an
 * unsigned one made positive, its scale aligned by SRP (a right shift
 * with a rounding digit of 0 truncates).  The shapes are chosen so that no
 * instruction overflows and no division is by zero or too large: the
 * program mask's decimal overflow, whatever it is, never interrupts.  A
 * result is stored by MVC of its low-order bytes, after a CLC and a TM of
 * the high-order digits it drops have set the overflow result, then ZAP of
 * the receiver onto itself (a zero made positive); an IBM zoned receiver
 * is unpacked from such a packed field. */
#include "../systemz_internal.h"

#include <stdarg.h>

enum {
    FIELD_BYTES = DECIMAL_FIELD_BYTES,
    FIELD_DIGITS = DECIMAL_FIELD_DIGITS,
    FIELD_A = 0,
    FIELD_B = FIELD_BYTES,
    FIELD_C = 2 * FIELD_BYTES,
    /* MP's and DP's second operand at most. */
    MULTIPLIER_BYTES = 8,
    /* PACK's source and UNPK's receiver at most. */
    ZONED_BYTES = 16,
    /* SRP shifts right by n as a shift of 64 - n. */
    SRP_RIGHT = 64,
    /* CVB's 32-bit result holds every integer of 9 digits; CVBG's 64-bit one every integer of 18. */
    CVB_DIGITS = 9,
    CVBG_DIGITS = 18,
    AREA_REG = 14,
    RESULT_REG = 0,
    /* CVB's operand: a doubleword. */
    CVB_BYTES = 8,
    /* Masks of a byte's nibbles: the digit nibble (NI keeps it), and the pad one (TM tests it). */
    LOW_NIBBLE = 0x0F,
    HIGH_NIBBLE = 0xF0
};

const size_t systemz_decimal_area_bytes = 3 * FIELD_BYTES;

/* An operand a field takes in: packed, or IBM zoned within PACK's reach; and a receiver one is stored to. */
static bool field_operand(anvil_decimal_operand_t operand)
{
    return operand.precision >= 1 && operand.precision <= FIELD_DIGITS && operand.scale <= operand.precision &&
           (operand.encoding == ANVIL_DECIMAL_PACKED || (operand.encoding == ANVIL_DECIMAL_ZONED && operand.precision <= ZONED_BYTES));
}

bool systemz_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, bool has_64bit_gprs)
{
    switch (routine) {
    case ANVIL_DECIMAL_MOVE: {
        anvil_decimal_operand_t dst = operands[0], src = operands[1];
        return field_operand(dst) && field_operand(src) && anvil_decimal_shift_fits(src.precision, (int)dst.scale - (int)src.scale);
    }
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB:
        return field_operand(operands[0]) && field_operand(operands[1]) && field_operand(operands[2]) && anvil_decimal_sum_fits(operands);
    case ANVIL_DECIMAL_MUL: {
        anvil_decimal_operand_t dst = operands[0], a = operands[1], b = operands[2];
        /* MP: the multiplier of 8 bytes at most, the multiplicand with as many leading zero bytes as it has. */
        return field_operand(dst) && field_operand(a) && field_operand(b) && anvil_decimal_operand_bytes(b) <= MULTIPLIER_BYTES &&
               anvil_decimal_operand_bytes(a) + anvil_decimal_operand_bytes(b) <= FIELD_BYTES &&
               anvil_decimal_shift_fits(a.precision + b.precision, (int)dst.scale - (int)(a.scale + b.scale));
    }
    case ANVIL_DECIMAL_DIV: {
        anvil_decimal_operand_t dst = operands[0], a = operands[1], b = operands[2];
        if (!field_operand(dst) || !field_operand(a) || !field_operand(b) || anvil_decimal_operand_bytes(b) > MULTIPLIER_BYTES)
            return false;
        /* DP: the quotient, no longer than the dividend shifted, fits the field's first 16 - L2 bytes with a digit to
         * spare. */
        int shift = (int)dst.scale - (int)a.scale + (int)b.scale;
        unsigned dividend = a.precision + (shift > 0 ? (unsigned)shift : 0);
        unsigned quotient_bytes = FIELD_BYTES - anvil_decimal_operand_bytes(b);
        return shift >= -(int)FIELD_DIGITS && dividend + 2 <= 2 * quotient_bytes;
    }
    case ANVIL_DECIMAL_COMPARE:
        /* CP never overflows: aligned operands of a whole field. */
        return field_operand(operands[0]) && field_operand(operands[1]) && anvil_decimal_compare_fits(operands, FIELD_DIGITS);
    case ANVIL_DECIMAL_TO_INT:
        return field_operand(operands[0]) && operands[0].precision <= (has_64bit_gprs ? CVBG_DIGITS : CVB_DIGITS);
    case ANVIL_DECIMAL_FROM_INT:
        /* CVDG; a 64-bit integer on a target of 32-bit registers is a register pair, which CVD does not take. */
        return has_64bit_gprs && field_operand(operands[0]);
    default:
        return false;
    }
}

bool systemz_decimal_call_inline(const anvil_instr_t *call, anvil_decimal_routine_t routine, bool has_64bit_gprs, anvil_decimal_operand_t *operands)
{
    return anvil_decimal_call_operands(call, routine, operands) && systemz_decimal_inline(routine, operands, has_64bit_gprs);
}

bool systemz_declaration_referenced(const anvil_module_t *mod, const anvil_func_t *declared, bool has_64bit_gprs)
{
    anvil_decimal_routine_t routine = anvil_decimal_routine_of(declared->name);
    if (routine == ANVIL_DECIMAL_ROUTINES)
        return true;
    for (const anvil_func_t *func = mod->funcs; func; func = func->next)
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                for (size_t i = 0; i < instr->num_operands; i++) {
                    anvil_decimal_operand_t operands[DECIMAL_MIR_OPERANDS];
                    if (instr->operands[i] == declared->value &&
                        (i != 0 || !systemz_decimal_call_inline(instr, routine, has_64bit_gprs, operands)))
                        return true;
                }
    return false;
}

typedef struct {
    systemz_emit_t *emit;
    unsigned label;
    unsigned stores;
    const char *area;
    const char *result;
} decimal_emit_t;

/* One statement: the operation, then its operands as `format` spells them. */
static void op(decimal_emit_t *d, const char *operation, const char *format, ...) ANVIL_PRINTF_LIKE(3, 4);

static void op(decimal_emit_t *d, const char *operation, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    systemz_vop(d->emit, operation, format, args);
    va_end(args);
}

static void label_text(decimal_emit_t *d, const char *role, unsigned number, char *out, size_t size)
{
    systemz_local_label(d->emit, out, size, "DEC%u_%s%u", d->label, role, number);
}

/* Two fields of the area: `operation` D1(L1,R14),D2(L2,R14). */
static void fields(decimal_emit_t *d, const char *operation, unsigned first, unsigned first_bytes, unsigned second, unsigned second_bytes)
{
    op(d, operation, "%u(%u,%s),%u(%u,%s)", first, first_bytes, d->area, second, second_bytes, d->area);
}

/* The operand at 0(,reg) into the field at `field` of `bytes`, normalized; the condition code tells its sign. */
static void load_field(decimal_emit_t *d, unsigned field, unsigned bytes, anvil_decimal_operand_t operand, int reg)
{
    if (operand.encoding == ANVIL_DECIMAL_ZONED) {
        op(d, "PACK", "%u(%u,%s),0(%u,%s)", field, bytes, d->area, operand.precision, systemz_gpr(d->emit, reg));
        fields(d, "ZAP", field, bytes, field, bytes);
    } else
        op(d, "ZAP", "%u(%u,%s),0(%u,%s)", field, bytes, d->area, anvil_decimal_operand_bytes(operand), systemz_gpr(d->emit, reg));
}

/* An unsigned operand holds a magnitude: its sign made F (plus). */
static void make_positive(decimal_emit_t *d, unsigned field, unsigned bytes, anvil_decimal_operand_t operand)
{
    if (!operand.is_signed)
        op(d, "OI", "%u(%s),%u", field + bytes - 1, d->area, ANVIL_DECIMAL_SIGN_UNSIGNED);
}

static void shift(decimal_emit_t *d, unsigned field, unsigned bytes, int by)
{
    if (by != 0)
        op(d, "SRP", "%u(%u,%s),%d,0", field, bytes, d->area, by > 0 ? by : SRP_RIGHT + by);
}

/* The packed value of the field at `field` of `bytes` (at the receiver's scale) stored as a packed receiver of
 * `precision` at `offset` from register `reg`; the result register set to 1 when nonzero digits are dropped. */
static void store_packed(decimal_emit_t *d, unsigned field, unsigned bytes, unsigned precision, bool is_signed, int reg, unsigned offset)
{
    unsigned receiver = (unsigned)anvil_decimal_storage_bytes(ANVIL_DECIMAL_PACKED, precision);
    const char *base = systemz_gpr(d->emit, reg);
    if (bytes < receiver) {
        op(d, "ZAP", "%u(%u,%s),%u(%u,%s)", offset, receiver, base, field, bytes, d->area);
    } else {
        unsigned dropped = bytes - receiver;
        bool pad = precision % 2 == 0;
        if (dropped || pad) {
            char overflow[SYSTEMZ_INTERNAL_LABEL_CAP];
            char stored[SYSTEMZ_INTERNAL_LABEL_CAP];
            label_text(d, "O", d->stores, overflow, sizeof overflow);
            label_text(d, "S", d->stores, stored, sizeof stored);
            d->stores++;
            if (dropped) {
                /* Field C is zeroed to compare the dropped bytes with; the field stored is A. */
                op(d, "XC", "%u(%u,%s),%u(%s)", FIELD_C, FIELD_BYTES, d->area, FIELD_C, d->area);
                op(d, "CLC", "%u(%u,%s),%u(%s)", field, dropped, d->area, FIELD_C, d->area);
                systemz_branch(d->emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_ZERO, overflow);
            }
            if (pad) {
                op(d, "TM", "%u(%s),%u", field + dropped, d->area, HIGH_NIBBLE);
                systemz_branch(d->emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_ZERO, overflow);
            }
            systemz_branch(d->emit, SYSTEMZ_CC_ANY, stored);
            systemz_label(d->emit, overflow);
            op(d, "LA", "%s,1", d->result);
            systemz_label(d->emit, stored);
        }
        op(d, "MVC", "%u(%u,%s),%u(%s)", offset, receiver, base, field + dropped, d->area);
        if (pad)
            op(d, "NI", "%u(%s),%u", offset, base, LOW_NIBBLE);
        op(d, "ZAP", "%u(%u,%s),%u(%u,%s)", offset, receiver, base, offset, receiver, base);
    }
    if (!is_signed)
        op(d, "OI", "%u(%s),%u", offset + receiver - 1, base, ANVIL_DECIMAL_SIGN_UNSIGNED);
}

/* The field's value stored into the receiver at 0(,reg): packed directly, IBM zoned unpacked from a packed copy in
 * field C. */
static void store_field(decimal_emit_t *d, unsigned field, unsigned bytes, anvil_decimal_operand_t receiver, int reg)
{
    if (receiver.encoding == ANVIL_DECIMAL_PACKED) {
        store_packed(d, field, bytes, receiver.precision, receiver.is_signed, reg, 0);
        return;
    }
    store_packed(d, field, bytes, receiver.precision, true, AREA_REG, FIELD_C);
    op(d, "UNPK", "0(%u,%s),%u(%u,%s)", receiver.precision, systemz_gpr(d->emit, reg), FIELD_C,
       (unsigned)anvil_decimal_storage_bytes(ANVIL_DECIMAL_PACKED, receiver.precision), d->area);
    if (!receiver.is_signed)
        op(d, "OI", "%u(%s),%u", receiver.precision - 1, systemz_gpr(d->emit, reg), ANVIL_DECIMAL_IBM_ZERO);
}

/* Both operands in fields A and B of 16 bytes at their larger scale; that scale. */
static unsigned load_pair(decimal_emit_t *d, anvil_decimal_operand_t a, int a_reg, anvil_decimal_operand_t b, int b_reg)
{
    unsigned scale = anvil_decimal_larger(a.scale, b.scale);
    load_field(d, FIELD_A, FIELD_BYTES, a, a_reg);
    make_positive(d, FIELD_A, FIELD_BYTES, a);
    load_field(d, FIELD_B, FIELD_BYTES, b, b_reg);
    make_positive(d, FIELD_B, FIELD_BYTES, b);
    shift(d, FIELD_A, FIELD_BYTES, (int)(scale - a.scale));
    shift(d, FIELD_B, FIELD_BYTES, (int)(scale - b.scale));
    return scale;
}

void systemz_emit_decimal(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    decimal_emit_t d = { emit, emit->label_counter++, 0, systemz_temp(emit, AREA_REG), systemz_temp(emit, RESULT_REG) };
    anvil_decimal_routine_t routine = anvil_decimal_mir_routine(instr.imm);
    int regs[DECIMAL_MIR_OPERANDS + 1] = { 0, 0, 0, 0 };
    for (size_t u = 0; u < instr.num_uses && u < DECIMAL_MIR_OPERANDS + 1; u++)
        regs[u] = systemz_phys_reg(emit, anvil_mir_get_instr_use(emit->mir, index, u));
    anvil_decimal_operand_t first = anvil_decimal_mir_operand(instr.imm, 0);
    anvil_decimal_operand_t second = anvil_decimal_mir_operand(instr.imm, 1);
    anvil_decimal_operand_t third = anvil_decimal_mir_operand(instr.imm, 2);
    char done[SYSTEMZ_INTERNAL_LABEL_CAP];
    label_text(&d, "E", 0, done, sizeof done);
    systemz_emit_frame_address(emit, AREA_REG, emit->frame_offsets[instr.frame_slot]);
    op(&d, "LA", "%s,0", d.result);
    switch (routine) {
    case ANVIL_DECIMAL_MOVE:
        load_field(&d, FIELD_A, FIELD_BYTES, second, regs[1]);
        make_positive(&d, FIELD_A, FIELD_BYTES, second);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)second.scale);
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB: {
        unsigned scale = load_pair(&d, second, regs[1], third, regs[2]);
        fields(&d, routine == ANVIL_DECIMAL_ADD ? "AP" : "SP", FIELD_A, FIELD_BYTES, FIELD_B, FIELD_BYTES);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)scale);
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    }
    case ANVIL_DECIMAL_MUL: {
        unsigned multiplier = anvil_decimal_operand_bytes(third);
        load_field(&d, FIELD_A, FIELD_BYTES, second, regs[1]);
        make_positive(&d, FIELD_A, FIELD_BYTES, second);
        load_field(&d, FIELD_B, multiplier, third, regs[2]);
        make_positive(&d, FIELD_B, multiplier, third);
        fields(&d, "MP", FIELD_A, FIELD_BYTES, FIELD_B, multiplier);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)(second.scale + third.scale));
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    }
    case ANVIL_DECIMAL_DIV: {
        unsigned divisor = anvil_decimal_operand_bytes(third);
        char zero[SYSTEMZ_INTERNAL_LABEL_CAP];
        label_text(&d, "Z", 0, zero, sizeof zero);
        /* A zero divisor (ZAP's condition code 0) stores nothing. */
        load_field(&d, FIELD_B, divisor, third, regs[2]);
        systemz_branch(d.emit, SYSTEMZ_CC_ZERO, zero);
        make_positive(&d, FIELD_B, divisor, third);
        load_field(&d, FIELD_A, FIELD_BYTES, second, regs[1]);
        make_positive(&d, FIELD_A, FIELD_BYTES, second);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)second.scale + (int)third.scale);
        fields(&d, "DP", FIELD_A, FIELD_BYTES, FIELD_B, divisor);
        store_field(&d, FIELD_A, FIELD_BYTES - divisor, first, regs[0]);
        systemz_branch(d.emit, SYSTEMZ_CC_ANY, done);
        systemz_label(d.emit, zero);
        op(&d, "LA", "%s,1", d.result);
        break;
    }
    case ANVIL_DECIMAL_COMPARE: {
        char low[SYSTEMZ_INTERNAL_LABEL_CAP];
        char high[SYSTEMZ_INTERNAL_LABEL_CAP];
        label_text(&d, "L", 0, low, sizeof low);
        label_text(&d, "H", 0, high, sizeof high);
        load_pair(&d, first, regs[0], second, regs[1]);
        fields(&d, "CP", FIELD_A, FIELD_BYTES, FIELD_B, FIELD_BYTES);
        /* With load on condition 2 (z13), no branch: the result's 0 replaced by -1 or 1 under CP's condition code,
         * as an integer compare's value is (systemz_emit_compare_value). */
        if (emit->features & ANVIL_FEATURE_ZARCH_LOADSTORE2) {
            const char *load = systemz_load_immediate_on_condition(emit);
            op(&d, load, "%s,-1,%u", d.result, SYSTEMZ_CC_LOW);
            op(&d, load, "%s,1,%u", d.result, SYSTEMZ_CC_HIGH);
            break;
        }
        systemz_branch(d.emit, SYSTEMZ_CC_LOW, low);
        systemz_branch(d.emit, SYSTEMZ_CC_HIGH, high);
        systemz_branch(d.emit, SYSTEMZ_CC_ANY, done);
        systemz_label(d.emit, low);
        systemz_emit_load_imm(emit, RESULT_REG, -1);
        systemz_branch(d.emit, SYSTEMZ_CC_ANY, done);
        systemz_label(d.emit, high);
        op(&d, "LA", "%s,1", d.result);
        break;
    }
    case ANVIL_DECIMAL_TO_INT:
        load_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        make_positive(&d, FIELD_A, FIELD_BYTES, first);
        /* CVBG reads the whole field; CVB its last 8 bytes, which hold 15 digits. */
        if (emit->desc->has_64bit_gprs)
            op(&d, "CVBG", "%s,%u(%s%s)", d.result, FIELD_A, systemz_no_index(emit), d.area);
        else
            op(&d, "CVB", "%s,%u(%s%s)", d.result, FIELD_A + FIELD_BYTES - CVB_BYTES, systemz_no_index(emit), d.area);
        break;
    case ANVIL_DECIMAL_FROM_INT:
        op(&d, "CVDG", "%s,%u(%s%s)", systemz_gpr(emit, regs[1]), FIELD_A, systemz_no_index(emit), d.area);
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    default:
        emit->code.failed = true;
        return;
    }
    systemz_label(emit, done);
    op(&d, emit->desc->has_64bit_gprs ? "LGR" : "LR", "%s,%s", systemz_gpr(emit, systemz_phys_reg(emit, instr.def)), d.result);
}
