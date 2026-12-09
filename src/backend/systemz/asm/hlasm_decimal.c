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

enum {
    FIELD_BYTES = 16,
    FIELD_DIGITS = 2 * FIELD_BYTES - 1,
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
    RESULT_REG = 0
};

const size_t systemz_decimal_area_bytes = 3 * FIELD_BYTES;

static unsigned packed_bytes(unsigned precision)
{
    return (precision + 2) / 2;
}

/* An operand a field takes in: packed, or IBM zoned within PACK's reach; and a receiver one is stored to. */
static bool field_operand(anvil_decimal_operand_t operand)
{
    return operand.precision >= 1 && operand.precision <= FIELD_DIGITS && operand.scale <= operand.precision &&
           (operand.encoding == ANVIL_DECIMAL_PACKED || (operand.encoding == ANVIL_DECIMAL_ZONED && operand.precision <= ZONED_BYTES));
}

/* Digits a value of `digits` keeps after a shift left by `shift` (none for a shift right): within a field. */
static bool shift_fits(unsigned digits, int shift)
{
    return shift <= 0 || digits + (unsigned)shift <= FIELD_DIGITS;
}

static unsigned larger(unsigned a, unsigned b)
{
    return a > b ? a : b;
}

bool systemz_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, bool has_64bit_gprs)
{
    switch (routine) {
    case ANVIL_DECIMAL_MOVE: {
        anvil_decimal_operand_t dst = operands[0], src = operands[1];
        return field_operand(dst) && field_operand(src) && shift_fits(src.precision, (int)dst.scale - (int)src.scale);
    }
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB: {
        anvil_decimal_operand_t dst = operands[0], a = operands[1], b = operands[2];
        unsigned scale = larger(a.scale, b.scale);
        unsigned a_digits = a.precision + scale - a.scale;
        unsigned b_digits = b.precision + scale - b.scale;
        /* A digit of room for the carry. */
        return field_operand(dst) && field_operand(a) && field_operand(b) && a_digits < FIELD_DIGITS && b_digits < FIELD_DIGITS &&
               shift_fits(larger(a_digits, b_digits) + 1, (int)dst.scale - (int)scale);
    }
    case ANVIL_DECIMAL_MUL: {
        anvil_decimal_operand_t dst = operands[0], a = operands[1], b = operands[2];
        /* MP: the multiplier of 8 bytes at most, the multiplicand with as many leading zero bytes as it has. */
        return field_operand(dst) && field_operand(a) && field_operand(b) && packed_bytes(b.precision) <= MULTIPLIER_BYTES &&
               packed_bytes(a.precision) + packed_bytes(b.precision) <= FIELD_BYTES &&
               shift_fits(a.precision + b.precision, (int)dst.scale - (int)(a.scale + b.scale));
    }
    case ANVIL_DECIMAL_DIV: {
        anvil_decimal_operand_t dst = operands[0], a = operands[1], b = operands[2];
        if (!field_operand(dst) || !field_operand(a) || !field_operand(b) || packed_bytes(b.precision) > MULTIPLIER_BYTES)
            return false;
        /* DP: the quotient, no longer than the dividend shifted, fits the field's first 16 - L2 bytes with a digit to
         * spare. */
        int shift = (int)dst.scale - (int)a.scale + (int)b.scale;
        unsigned dividend = a.precision + (shift > 0 ? (unsigned)shift : 0);
        unsigned quotient_bytes = FIELD_BYTES - packed_bytes(b.precision);
        return shift >= -(int)FIELD_DIGITS && dividend + 2 <= 2 * quotient_bytes;
    }
    case ANVIL_DECIMAL_COMPARE: {
        anvil_decimal_operand_t a = operands[0], b = operands[1];
        unsigned scale = larger(a.scale, b.scale);
        return field_operand(a) && field_operand(b) && shift_fits(a.precision, (int)(scale - a.scale)) &&
               shift_fits(b.precision, (int)(scale - b.scale));
    }
    case ANVIL_DECIMAL_TO_INT:
        return field_operand(operands[0]) && operands[0].precision <= (has_64bit_gprs ? CVBG_DIGITS : CVB_DIGITS);
    case ANVIL_DECIMAL_FROM_INT:
        /* CVDG; a 64-bit integer on a target of 32-bit registers is a register pair, which CVD does not take. */
        return has_64bit_gprs && field_operand(operands[0]);
    default:
        return false;
    }
}

unsigned systemz_decimal_operand_count(anvil_decimal_routine_t routine)
{
    return routine <= ANVIL_DECIMAL_DIV ? 3 : routine <= ANVIL_DECIMAL_COMPARE ? 2 : 1;
}

bool systemz_decimal_call_inline(const anvil_instr_t *call, anvil_decimal_routine_t routine, bool has_64bit_gprs, anvil_decimal_operand_t *operands)
{
    unsigned count = systemz_decimal_operand_count(routine);
    bool takes_integer = routine == ANVIL_DECIMAL_FROM_INT;
    if (call->op != ANVIL_OP_CALL || call->num_operands != 1 + 2 * count + takes_integer || !call->result)
        return false;
    for (unsigned i = 0; i < count; i++) {
        const anvil_value_t *descriptor = call->operands[2 + 2 * i];
        if (descriptor->kind != ANVIL_VAL_CONST_INT)
            return false;
        operands[i] = anvil_decimal_operand_of((uint32_t)descriptor->data.i);
    }
    return systemz_decimal_inline(routine, operands, has_64bit_gprs);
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
} decimal_emit_t;

static void line(decimal_emit_t *d, const char *text)
{
    anvil_strbuf_appendf(&d->emit->code, "         %s\n", text);
}

static const char *reg_name(int reg)
{
    static const char *const names[] = { "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15" };
    return names[reg & 15];
}

static void label_text(decimal_emit_t *d, const char *role, unsigned number, char *out, size_t size)
{
    snprintf(out, size, "%s#DEC%u_%s%u", d->emit->func_label, d->label, role, number);
}

static void place_label(decimal_emit_t *d, const char *label)
{
    anvil_strbuf_appendf(&d->emit->code, "%-8s DS    0H\n", label);
}

/* The operand at 0(,reg) into the field at `field` of `bytes`, normalized; the condition code tells its sign. */
static void load_field(decimal_emit_t *d, unsigned field, unsigned bytes, anvil_decimal_operand_t operand, int reg)
{
    if (operand.encoding == ANVIL_DECIMAL_ZONED) {
        anvil_strbuf_appendf(&d->emit->code, "         PACK  %u(%u,R14),0(%u,%s)\n", field, bytes, operand.precision, reg_name(reg));
        anvil_strbuf_appendf(&d->emit->code, "         ZAP   %u(%u,R14),%u(%u,R14)\n", field, bytes, field, bytes);
    } else
        anvil_strbuf_appendf(&d->emit->code, "         ZAP   %u(%u,R14),0(%u,%s)\n", field, bytes, packed_bytes(operand.precision), reg_name(reg));
}

/* An unsigned operand holds a magnitude: its sign made F (plus). */
static void make_positive(decimal_emit_t *d, unsigned field, unsigned bytes, anvil_decimal_operand_t operand)
{
    if (!operand.is_signed)
        anvil_strbuf_appendf(&d->emit->code, "         OI    %u(R14),X'0F'\n", field + bytes - 1);
}

static void shift(decimal_emit_t *d, unsigned field, unsigned bytes, int by)
{
    if (by > 0)
        anvil_strbuf_appendf(&d->emit->code, "         SRP   %u(%u,R14),%d,0\n", field, bytes, by);
    else if (by < 0)
        anvil_strbuf_appendf(&d->emit->code, "         SRP   %u(%u,R14),%d,0\n", field, bytes, SRP_RIGHT + by);
}

/* The packed value of the field at `field` of `bytes` (at the receiver's scale) stored as a packed receiver of
 * `precision` at `offset` from register `reg`; R0 set to 1 when nonzero digits are dropped. */
static void store_packed(decimal_emit_t *d, unsigned field, unsigned bytes, unsigned precision, bool is_signed, int reg, unsigned offset)
{
    unsigned receiver = packed_bytes(precision);
    const char *base = reg_name(reg);
    if (bytes < receiver) {
        anvil_strbuf_appendf(&d->emit->code, "         ZAP   %u(%u,%s),%u(%u,R14)\n", offset, receiver, base, field, bytes);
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
                line(d, "XC    32(16,R14),32(R14)");
                anvil_strbuf_appendf(&d->emit->code, "         CLC   %u(%u,R14),32(R14)\n", field, dropped);
                anvil_strbuf_appendf(&d->emit->code, "         BNE   %s\n", overflow);
            }
            if (pad) {
                anvil_strbuf_appendf(&d->emit->code, "         TM    %u(R14),X'F0'\n", field + dropped);
                anvil_strbuf_appendf(&d->emit->code, "         BNZ   %s\n", overflow);
            }
            anvil_strbuf_appendf(&d->emit->code, "         B     %s\n", stored);
            place_label(d, overflow);
            line(d, "LA    R0,1");
            place_label(d, stored);
        }
        anvil_strbuf_appendf(&d->emit->code, "         MVC   %u(%u,%s),%u(R14)\n", offset, receiver, base, field + dropped);
        if (pad)
            anvil_strbuf_appendf(&d->emit->code, "         NI    %u(%s),X'0F'\n", offset, base);
        anvil_strbuf_appendf(&d->emit->code, "         ZAP   %u(%u,%s),%u(%u,%s)\n", offset, receiver, base, offset, receiver, base);
    }
    if (!is_signed)
        anvil_strbuf_appendf(&d->emit->code, "         OI    %u(%s),X'0F'\n", offset + receiver - 1, base);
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
    anvil_strbuf_appendf(&d->emit->code, "         UNPK  0(%u,%s),32(%u,R14)\n", receiver.precision, reg_name(reg), packed_bytes(receiver.precision));
    if (!receiver.is_signed)
        anvil_strbuf_appendf(&d->emit->code, "         OI    %u(%s),X'F0'\n", receiver.precision - 1, reg_name(reg));
}

/* Both operands in fields A and B of 16 bytes at their larger scale; that scale. */
static unsigned load_pair(decimal_emit_t *d, anvil_decimal_operand_t a, int a_reg, anvil_decimal_operand_t b, int b_reg)
{
    unsigned scale = larger(a.scale, b.scale);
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
    decimal_emit_t d = { emit, emit->label_counter++, 0 };
    anvil_decimal_routine_t routine = anvil_decimal_mir_routine(instr.imm);
    int regs[4] = { 0, 0, 0, 0 };
    for (size_t u = 0; u < instr.num_uses && u < 4; u++)
        regs[u] = systemz_phys_reg(emit, anvil_mir_get_instr_use(emit->mir, index, u));
    anvil_decimal_operand_t first = anvil_decimal_mir_operand(instr.imm, 0);
    anvil_decimal_operand_t second = anvil_decimal_mir_operand(instr.imm, 1);
    anvil_decimal_operand_t third = anvil_decimal_mir_operand(instr.imm, 2);
    char done[SYSTEMZ_INTERNAL_LABEL_CAP];
    label_text(&d, "E", 0, done, sizeof done);
    systemz_emit_frame_address(emit, AREA_REG, emit->frame_offsets[instr.frame_slot]);
    line(&d, "LA    R0,0");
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
        line(&d, routine == ANVIL_DECIMAL_ADD ? "AP    0(16,R14),16(16,R14)" : "SP    0(16,R14),16(16,R14)");
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)scale);
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    }
    case ANVIL_DECIMAL_MUL: {
        unsigned multiplier = packed_bytes(third.precision);
        load_field(&d, FIELD_A, FIELD_BYTES, second, regs[1]);
        make_positive(&d, FIELD_A, FIELD_BYTES, second);
        load_field(&d, FIELD_B, multiplier, third, regs[2]);
        make_positive(&d, FIELD_B, multiplier, third);
        anvil_strbuf_appendf(&emit->code, "         MP    0(16,R14),16(%u,R14)\n", multiplier);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)(second.scale + third.scale));
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    }
    case ANVIL_DECIMAL_DIV: {
        unsigned divisor = packed_bytes(third.precision);
        char zero[SYSTEMZ_INTERNAL_LABEL_CAP];
        label_text(&d, "Z", 0, zero, sizeof zero);
        /* A zero divisor (ZAP's condition code 0) stores nothing. */
        load_field(&d, FIELD_B, divisor, third, regs[2]);
        anvil_strbuf_appendf(&emit->code, "         BZ    %s\n", zero);
        make_positive(&d, FIELD_B, divisor, third);
        load_field(&d, FIELD_A, FIELD_BYTES, second, regs[1]);
        make_positive(&d, FIELD_A, FIELD_BYTES, second);
        shift(&d, FIELD_A, FIELD_BYTES, (int)first.scale - (int)second.scale + (int)third.scale);
        anvil_strbuf_appendf(&emit->code, "         DP    0(16,R14),16(%u,R14)\n", divisor);
        store_field(&d, FIELD_A, FIELD_BYTES - divisor, first, regs[0]);
        anvil_strbuf_appendf(&emit->code, "         B     %s\n", done);
        place_label(&d, zero);
        line(&d, "LA    R0,1");
        break;
    }
    case ANVIL_DECIMAL_COMPARE: {
        char low[SYSTEMZ_INTERNAL_LABEL_CAP];
        char high[SYSTEMZ_INTERNAL_LABEL_CAP];
        label_text(&d, "L", 0, low, sizeof low);
        label_text(&d, "H", 0, high, sizeof high);
        load_pair(&d, first, regs[0], second, regs[1]);
        line(&d, "CP    0(16,R14),16(16,R14)");
        anvil_strbuf_appendf(&emit->code, "         BL    %s\n", low);
        anvil_strbuf_appendf(&emit->code, "         BH    %s\n", high);
        anvil_strbuf_appendf(&emit->code, "         B     %s\n", done);
        place_label(&d, low);
        systemz_emit_load_imm(emit, RESULT_REG, -1);
        anvil_strbuf_appendf(&emit->code, "         B     %s\n", done);
        place_label(&d, high);
        line(&d, "LA    R0,1");
        break;
    }
    case ANVIL_DECIMAL_TO_INT:
        load_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        make_positive(&d, FIELD_A, FIELD_BYTES, first);
        /* CVBG reads the whole field; CVB its last 8 bytes, which hold 15 digits. */
        line(&d, emit->desc->has_64bit_gprs ? "CVBG  R0,0(,R14)" : "CVB   R0,8(,R14)");
        break;
    case ANVIL_DECIMAL_FROM_INT:
        anvil_strbuf_appendf(&emit->code, "         CVDG  %s,0(,R14)\n", reg_name(regs[1]));
        store_field(&d, FIELD_A, FIELD_BYTES, first, regs[0]);
        break;
    default:
        emit->code.failed = true;
        return;
    }
    place_label(&d, done);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,R0\n", emit->desc->has_64bit_gprs ? "LGR" : "LR", reg_name(systemz_phys_reg(emit, instr.def)));
}
