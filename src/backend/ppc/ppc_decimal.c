/* Decimal operations in POWER's BCD instructions (doc/BACKENDS.md, "Decimal
 * arithmetic"): ANVIL_MIR_OP_DECIMAL, which the lowering puts in place of a
 * decimal run-time routine's call when the CPU's instructions take its
 * operands (ppc_decimal_inline).  ISA 2.07 (POWER8,
 * ANVIL_FEATURE_PPC_POWER8_VEC, with ANVIL_FEATURE_PPC_DIRECT_MOVE to bring
 * the operands in) adds and subtracts signed packed decimals
 * of 31 digits in vector registers (bcdadd., bcdsub., which also compares
 * through CR6); ISA 3.0 (POWER9, ANVIL_FEATURE_PPC_POWER9_VEC) converts
 * zoned decimals of 16 digits, IBM's and ASCII's (bcdcfz., bcdctz.), and
 * signed quadwords (bcdcfsq., bcdctsq.).  A move between packed decimals
 * needs no BCD instruction: it is done on any 64-bit CPU.
 *
 * An operand comes to a register pair as a packed field of 16 bytes (31
 * digits and the sign, the high doubleword first): its bytes copied right-
 * aligned into the operation's frame slot over zeros (a zoned operand over
 * the zero digit's zone, which bcdcfz. requires of every byte), the two
 * doublewords loaded in big-endian order (on a little-endian target the
 * bytes are placed reversed within each doubleword).  An unsigned operand is made positive; a moved or converted
 * one's sign is made C or D.  Scales are aligned by
 * shifting the 128 bits around the sign nibble, which a right shift
 * truncates.  A result is checked for the digits its receiver drops (the
 * overflow result), cut to the receiver's digits, a zero made positive, and
 * its last bytes stored.  The shapes keep every instruction's operands
 * within 30 digits, so none overflows.  r5-r12 and f0 (vs0) are the
 * operation's scratch registers, v0 and v1 (vs32, vs33) the printer's own
 * temporaries. */
#include "ppc_internal.h"

#include <stdarg.h>

enum {
    /* r5 gathers the result; r6 and r7 are temporaries; r8-r11 hold the operands; r12 addresses the frame slot. */
    RESULT = 5,
    TEMP = 6,
    SIGN = 7,
    B_LO = 8,
    B_HI = 9,
    A_LO = 10,
    A_HI = 11,
    AREA = 12,
    BYTE = 0,
    DOUBLEWORD_BITS = 64,
    NIBBLE_BITS = ANVIL_DECIMAL_NIBBLE_BITS,
    /* Zoned bytes the conversions take, and the zero digit of each zoned encoding. */
    ZONED_DIGITS = 16,
    IBM_ZERO = ANVIL_DECIMAL_IBM_ZERO,
    ASCII_ZERO = ANVIL_DECIMAL_ASCII_ZERO,
    SIGN_PLUS = ANVIL_DECIMAL_SIGN_PLUS,
    SIGN_MINUS = ANVIL_DECIMAL_SIGN_MINUS,
    SIGN_MINUS_ALTERNATE = ANVIL_DECIMAL_SIGN_MINUS_ALTERNATE,
    SIGN_UNSIGNED = ANVIL_DECIMAL_SIGN_UNSIGNED,
    /* f0, the operation's FP scratch, as a VSX register (vs0). */
    FPR_SCRATCH = 0,
    /* The sign nibble's bits in a doubleword: rldicl ..,0,SIGN_FIRST keeps them, rldicr ..,0,DIGITS_LAST clears them. */
    SIGN_FIRST = DOUBLEWORD_BITS - NIBBLE_BITS,
    DIGITS_LAST = DOUBLEWORD_BITS - NIBBLE_BITS - 1,
    /* A word's low nibble (rlwinm's bits 28-31), and a doubleword's sign bit. */
    WORD_NIBBLE_FIRST = 32 - NIBBLE_BITS,
    WORD_LAST = 31,
    SIGN_BIT = DOUBLEWORD_BITS - 1,
    LAST_BYTE = DECIMAL_FIELD_BYTES - 1,
    SECOND_DOUBLEWORD = DOUBLEWORD_BITS / 8,
    /* CR6's LT and GT bits (4 * 6 + 0, + 1) and CR0's EQ (2); bc's BO for a branch when the bit is set and when it
     * is clear. */
    CR6_LT = 24,
    CR6_GT = 25,
    CR0_EQ = 2,
    BRANCH_TRUE = 12,
    BRANCH_FALSE = 4
};

const uint64_t ppc_decimal_scratch_gprs = (UINT64_C(1) << RESULT) | (UINT64_C(1) << TEMP) | (UINT64_C(1) << SIGN) | (UINT64_C(1) << B_LO) |
                                          (UINT64_C(1) << B_HI) | (UINT64_C(1) << A_LO) | (UINT64_C(1) << A_HI) | (UINT64_C(1) << AREA);
const uint64_t ppc_decimal_scratch_fprs = UINT64_C(1) << FPR_SCRATCH;

static bool zoned(anvil_decimal_operand_t operand)
{
    return operand.encoding == ANVIL_DECIMAL_ZONED || operand.encoding == ANVIL_DECIMAL_ZONED_ASCII;
}

/* An operand a field takes: packed of 31 digits, or (ISA 3.0) zoned of 16. */
static bool field_operand(anvil_decimal_operand_t operand, bool isa300)
{
    return operand.precision >= 1 && operand.precision <= DECIMAL_FIELD_DIGITS && operand.scale <= operand.precision &&
           (operand.encoding == ANVIL_DECIMAL_PACKED || (isa300 && zoned(operand) && operand.precision <= ZONED_DIGITS));
}

bool ppc_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, anvil_cpu_features_t features, bool word64)
{
    const anvil_cpu_features_t isa207_features = ANVIL_FEATURE_PPC_POWER8_VEC | ANVIL_FEATURE_PPC_DIRECT_MOVE;
    bool isa207 = word64 && (features & isa207_features) == isa207_features;
    bool isa300 = isa207 && (features & ANVIL_FEATURE_PPC_POWER9_VEC);
    switch (routine) {
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB:
        return isa207 && field_operand(operands[0], isa300) && field_operand(operands[1], isa300) && field_operand(operands[2], isa300) &&
               anvil_decimal_sum_fits(operands);
    case ANVIL_DECIMAL_COMPARE:
        /* bcdsub. of operands of 30 digits does not overflow. */
        return isa207 && field_operand(operands[0], isa300) && field_operand(operands[1], isa300) &&
               anvil_decimal_compare_fits(operands, DECIMAL_FIELD_DIGITS - 1);
    case ANVIL_DECIMAL_MOVE:
        /* Between packed fields, shifts of the register pair; a zoned operand's conversion is ISA 3.0's. */
        return word64 && field_operand(operands[0], isa300) && field_operand(operands[1], isa300) &&
               anvil_decimal_shift_fits(operands[1].precision, (int)operands[0].scale - (int)operands[1].scale);
    case ANVIL_DECIMAL_TO_INT:
        return isa300 && field_operand(operands[0], isa300) && operands[0].precision <= ANVIL_DECIMAL_INTEGER_DIGITS;
    case ANVIL_DECIMAL_FROM_INT:
        return isa300 && field_operand(operands[0], isa300);
    default:
        /* POWER has no decimal multiply or divide. */
        return false;
    }
}

typedef struct {
    ppc_mir_emit_t *emit;
    size_t id;
    unsigned labels;
    bool isa300;
    bool little_endian;
} decimal_emit_t;

static void line(decimal_emit_t *d, const char *format, ...) ANVIL_PRINTF_LIKE(2, 3);

static void line(decimal_emit_t *d, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    anvil_strbuf_append(&d->emit->code, "\t");
    anvil_strbuf_vappendf(&d->emit->code, format, args);
    anvil_strbuf_append(&d->emit->code, "\n");
    va_end(args);
}

static const char *r(int reg)
{
    return ppc_gpr_names[reg];
}

/* The operation's local labels: .L<function>_decimal_<operation>_<label>. */
static unsigned new_label(decimal_emit_t *d)
{
    return d->labels++;
}

static void place_label(decimal_emit_t *d, unsigned label)
{
    anvil_strbuf_appendf(&d->emit->code, ".L%s_decimal_%zu_%u:\n", anvil_mir_func_name(d->emit->mir), d->id, label);
}

static void branch(decimal_emit_t *d, int bo, int bi, unsigned label)
{
    if (bo < 0)
        anvil_strbuf_appendf(&d->emit->code, "\tb .L%s_decimal_%zu_%u\n", anvil_mir_func_name(d->emit->mir), d->id, label);
    else
        anvil_strbuf_appendf(&d->emit->code, "\tbc %d, %d, .L%s_decimal_%zu_%u\n", bo, bi, anvil_mir_func_name(d->emit->mir), d->id, label);
}

/* Where the field's byte `index` (in big-endian order) lies in the frame slot: on a little-endian target each
 * doubleword's bytes are reversed, so that ld and std move the field's doublewords in big-endian order. */
static unsigned slot_byte(const decimal_emit_t *d, unsigned index)
{
    unsigned in_doubleword = index % SECOND_DOUBLEWORD;
    return d->little_endian ? index - in_doubleword + SECOND_DOUBLEWORD - 1 - in_doubleword : index;
}

/* The frame slot's 16 bytes as the field's doublewords to or from a register pair. */
static void area_doublewords(decimal_emit_t *d, int hi, int lo, bool store)
{
    line(d, "%s %s, 0(%s)", store ? "std" : "ld", r(hi), r(AREA));
    line(d, "%s %s, %d(%s)", store ? "std" : "ld", r(lo), SECOND_DOUBLEWORD, r(AREA));
}

/* A register pair into the printer's vector temporary `vector` (PPC_VECTOR_TEMP or PPC_VECTOR_TEMP2) and back. */
static void to_vector(decimal_emit_t *d, int hi, int lo, int vector)
{
    const char *vsr = ppc_vector_vsr(vector);
    if (d->isa300) {
        line(d, "mtvsrdd %s, %s, %s", vsr, r(hi), r(lo));
        return;
    }
    line(d, "mtvsrd %s, %s", vsr, r(hi));
    line(d, "mtvsrd %s, %s", ppc_fpr_vsr(FPR_SCRATCH), r(lo));
    line(d, "xxpermdi %s, %s, %s, 0", vsr, vsr, ppc_fpr_vsr(FPR_SCRATCH));
}

static void from_vector(decimal_emit_t *d, int vector, int hi, int lo)
{
    const char *vsr = ppc_vector_vsr(vector);
    line(d, "mfvsrd %s, %s", r(hi), vsr);
    if (d->isa300) {
        line(d, "mfvsrld %s, %s", r(lo), vsr);
        return;
    }
    line(d, "xxpermdi %s, %s, %s, 2", ppc_fpr_vsr(FPR_SCRATCH), vsr, vsr);
    line(d, "mfvsrd %s, %s", r(lo), ppc_fpr_vsr(FPR_SCRATCH));
}

/* The vector temporary `vector` converted in place by `mnemonic` (with its PS operand when not negative). */
static void convert(decimal_emit_t *d, const char *mnemonic, int vector, int ps)
{
    const char *vr = ppc_vector_vr(vector);
    if (ps < 0)
        line(d, "%s %s, %s", mnemonic, vr, vr);
    else
        line(d, "%s %s, %s, %d", mnemonic, vr, vr, ps);
}

/* lo's sign nibble made D for either minus (D, B) and C for every plus. */
static void normalize_sign(decimal_emit_t *d, int lo)
{
    unsigned minus = new_label(d);
    unsigned done = new_label(d);
    line(d, "rldicl %s, %s, 0, %d", r(SIGN), r(lo), SIGN_FIRST);
    line(d, "rldicr %s, %s, 0, %d", r(lo), r(lo), DIGITS_LAST);
    line(d, "cmpldi %s, %d", r(SIGN), SIGN_MINUS);
    branch(d, BRANCH_TRUE, CR0_EQ, minus);
    line(d, "cmpldi %s, %d", r(SIGN), SIGN_MINUS_ALTERNATE);
    branch(d, BRANCH_TRUE, CR0_EQ, minus);
    line(d, "ori %s, %s, %d", r(lo), r(lo), SIGN_PLUS);
    branch(d, -1, 0, done);
    place_label(d, minus);
    line(d, "ori %s, %s, %d", r(lo), r(lo), SIGN_MINUS);
    place_label(d, done);
}

/* The operand at 0(reg) into hi:lo as a packed field. */
static void load_operand(decimal_emit_t *d, anvil_decimal_operand_t operand, int reg, int hi, int lo)
{
    unsigned bytes = anvil_decimal_operand_bytes(operand);
    unsigned fill = operand.encoding == ANVIL_DECIMAL_PACKED ? 0 : operand.encoding == ANVIL_DECIMAL_ZONED ? IBM_ZERO : ASCII_ZERO;
    line(d, "li %s, %u", r(BYTE), fill);
    for (unsigned i = 0; i < DECIMAL_FIELD_BYTES - bytes; i++)
        line(d, "stb %s, %u(%s)", r(BYTE), slot_byte(d, i), r(AREA));
    for (unsigned i = 0; i < bytes; i++) {
        line(d, "lbz %s, %u(%s)", r(BYTE), i, r(reg));
        line(d, "stb %s, %u(%s)", r(BYTE), slot_byte(d, DECIMAL_FIELD_BYTES - bytes + i), r(AREA));
    }
    area_doublewords(d, hi, lo, false);
    if (zoned(operand)) {
        to_vector(d, hi, lo, PPC_VECTOR_TEMP);
        convert(d, "bcdcfz.", PPC_VECTOR_TEMP, operand.encoding == ANVIL_DECIMAL_ZONED);
        from_vector(d, PPC_VECTOR_TEMP, hi, lo);
        /* The ISA lets PS select F as the positive sign. */
        normalize_sign(d, lo);
    }
    if (!operand.is_signed) {
        line(d, "rldicr %s, %s, 0, %d", r(lo), r(lo), DIGITS_LAST);
        line(d, "ori %s, %s, %d", r(lo), r(lo), SIGN_PLUS);
    }
}

/* hi:lo's digits shifted left by `digits` (right, truncating, when negative), the sign nibble kept. */
static void shift(decimal_emit_t *d, int hi, int lo, int digits)
{
    if (digits == 0)
        return;
    unsigned bits = (unsigned)(digits > 0 ? digits : -digits) * NIBBLE_BITS;
    line(d, "rldicl %s, %s, 0, %d", r(SIGN), r(lo), SIGN_FIRST);
    line(d, "rldicr %s, %s, 0, %d", r(lo), r(lo), DIGITS_LAST);
    if (digits > 0 && bits < DOUBLEWORD_BITS) {
        line(d, "sldi %s, %s, %u", r(hi), r(hi), bits);
        line(d, "srdi %s, %s, %u", r(TEMP), r(lo), DOUBLEWORD_BITS - bits);
        line(d, "or %s, %s, %s", r(hi), r(hi), r(TEMP));
        line(d, "sldi %s, %s, %u", r(lo), r(lo), bits);
    } else if (digits > 0) {
        if (bits == DOUBLEWORD_BITS)
            line(d, "mr %s, %s", r(hi), r(lo));
        else
            line(d, "sldi %s, %s, %u", r(hi), r(lo), bits - DOUBLEWORD_BITS);
        line(d, "li %s, 0", r(lo));
    } else if (bits < DOUBLEWORD_BITS) {
        line(d, "srdi %s, %s, %u", r(lo), r(lo), bits);
        line(d, "sldi %s, %s, %u", r(TEMP), r(hi), DOUBLEWORD_BITS - bits);
        line(d, "or %s, %s, %s", r(lo), r(lo), r(TEMP));
        line(d, "srdi %s, %s, %u", r(hi), r(hi), bits);
        /* The last digit shifted out lands where the sign goes. */
        line(d, "rldicr %s, %s, 0, %d", r(lo), r(lo), DIGITS_LAST);
    } else {
        if (bits == DOUBLEWORD_BITS)
            line(d, "mr %s, %s", r(lo), r(hi));
        else
            line(d, "srdi %s, %s, %u", r(lo), r(hi), bits - DOUBLEWORD_BITS);
        line(d, "li %s, 0", r(hi));
        line(d, "rldicr %s, %s, 0, %d", r(lo), r(lo), DIGITS_LAST);
    }
    line(d, "or %s, %s, %s", r(lo), r(lo), r(SIGN));
}

/* A zero in hi:lo made positive (sign C). */
static void positive_zero(decimal_emit_t *d, int hi, int lo)
{
    unsigned nonzero = new_label(d);
    line(d, "srdi %s, %s, %d", r(BYTE), r(lo), NIBBLE_BITS);
    line(d, "or. %s, %s, %s", r(BYTE), r(BYTE), r(hi));
    branch(d, BRANCH_FALSE, CR0_EQ, nonzero);
    line(d, "li %s, %d", r(lo), SIGN_PLUS);
    place_label(d, nonzero);
}

/* hi:lo (at the receiver's scale) stored into the receiver at 0(reg): the dropped digits' overflow into RESULT,
 * the field cut to the receiver's digits and sign, a zero made positive, converted to zoned, its last bytes
 * copied. */
static void store_operand(decimal_emit_t *d, anvil_decimal_operand_t receiver, int reg, int hi, int lo)
{
    unsigned kept = (receiver.precision + 1) * NIBBLE_BITS;
    if (kept < 2 * DOUBLEWORD_BITS) {
        if (kept < DOUBLEWORD_BITS) {
            line(d, "srdi %s, %s, %u", r(TEMP), r(lo), kept);
            line(d, "or %s, %s, %s", r(TEMP), r(TEMP), r(hi));
            line(d, "li %s, 0", r(hi));
            line(d, "rldicl %s, %s, 0, %u", r(lo), r(lo), DOUBLEWORD_BITS - kept);
        } else {
            if (kept == DOUBLEWORD_BITS) {
                line(d, "mr %s, %s", r(TEMP), r(hi));
                line(d, "li %s, 0", r(hi));
            } else {
                line(d, "srdi %s, %s, %u", r(TEMP), r(hi), kept - DOUBLEWORD_BITS);
                line(d, "rldicl %s, %s, 0, %u", r(hi), r(hi), 2 * DOUBLEWORD_BITS - kept);
            }
        }
        /* TEMP nonzero: its sign bit or its negation's is set. */
        line(d, "neg %s, %s", r(BYTE), r(TEMP));
        line(d, "or %s, %s, %s", r(BYTE), r(BYTE), r(TEMP));
        line(d, "srdi %s, %s, %d", r(BYTE), r(BYTE), SIGN_BIT);
        line(d, "or %s, %s, %s", r(RESULT), r(RESULT), r(BYTE));
    }
    if (receiver.is_signed)
        positive_zero(d, hi, lo);
    else if (receiver.encoding == ANVIL_DECIMAL_PACKED) {
        line(d, "ori %s, %s, %d", r(lo), r(lo), SIGN_UNSIGNED);
    }
    if (zoned(receiver)) {
        to_vector(d, hi, lo, PPC_VECTOR_TEMP);
        convert(d, "bcdctz.", PPC_VECTOR_TEMP, receiver.encoding == ANVIL_DECIMAL_ZONED);
        from_vector(d, PPC_VECTOR_TEMP, hi, lo);
    }
    area_doublewords(d, hi, lo, true);
    unsigned bytes = anvil_decimal_operand_bytes(receiver);
    if (zoned(receiver) && !receiver.is_signed) {
        /* bcdctz. gives the last byte a sign zone: an unsigned receiver has the digit's. */
        line(d, "lbz %s, %u(%s)", r(BYTE), slot_byte(d, LAST_BYTE), r(AREA));
        line(d, "rlwinm %s, %s, 0, %d, %d", r(BYTE), r(BYTE), WORD_NIBBLE_FIRST, WORD_LAST);
        line(d, "ori %s, %s, %d", r(BYTE), r(BYTE), receiver.encoding == ANVIL_DECIMAL_ZONED ? IBM_ZERO : ASCII_ZERO);
        line(d, "stb %s, %u(%s)", r(BYTE), slot_byte(d, LAST_BYTE), r(AREA));
    }
    for (unsigned i = 0; i < bytes; i++) {
        line(d, "lbz %s, %u(%s)", r(BYTE), slot_byte(d, DECIMAL_FIELD_BYTES - bytes + i), r(AREA));
        line(d, "stb %s, %u(%s)", r(BYTE), i, r(reg));
    }
}

/* Both operands into A and B at their larger scale (for a comparison, a negative zero made positive: bcdsub.'s CR6
 * may tell -0 - +0 negative), then into v0 and v1; that scale. */
static unsigned load_pair(decimal_emit_t *d, anvil_decimal_operand_t a, int a_reg, anvil_decimal_operand_t b, int b_reg, bool compare)
{
    unsigned scale = anvil_decimal_larger(a.scale, b.scale);
    load_operand(d, a, a_reg, A_HI, A_LO);
    shift(d, A_HI, A_LO, (int)(scale - a.scale));
    load_operand(d, b, b_reg, B_HI, B_LO);
    shift(d, B_HI, B_LO, (int)(scale - b.scale));
    if (compare) {
        positive_zero(d, A_HI, A_LO);
        positive_zero(d, B_HI, B_LO);
    }
    to_vector(d, A_HI, A_LO, PPC_VECTOR_TEMP);
    to_vector(d, B_HI, B_LO, PPC_VECTOR_TEMP2);
    return scale;
}

/* bcdadd. or bcdsub. of v0 and v1 into v0, positive results signed C. */
static void arithmetic(decimal_emit_t *d, const char *mnemonic)
{
    line(d, "%s %s, %s, %s, 0", mnemonic, ppc_vector_vr(PPC_VECTOR_TEMP), ppc_vector_vr(PPC_VECTOR_TEMP), ppc_vector_vr(PPC_VECTOR_TEMP2));
}

void ppc_emit_decimal(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_cpu_features_t features = anvil_mir_func_cpu_features(emit->mir);
    decimal_emit_t d = { emit, emit->label_counter++, 0, (features & ANVIL_FEATURE_PPC_POWER9_VEC) != 0, emit->desc->little_endian };
    int regs[DECIMAL_MIR_OPERANDS + 1] = { 0, 0, 0, 0 };
    for (size_t u = 0; u < info->num_uses && u < DECIMAL_MIR_OPERANDS + 1; u++) {
        const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, index, u));
        if (!assignment)
            return;
        regs[u] = assignment->phys_reg;
    }
    const anvil_regalloc_assignment_t *def = ppc_assignment_checked(emit, info->def);
    if (!def)
        return;
    anvil_decimal_routine_t routine = anvil_decimal_mir_routine(info->imm);
    anvil_decimal_operand_t first = anvil_decimal_mir_operand(info->imm, 0);
    anvil_decimal_operand_t second = anvil_decimal_mir_operand(info->imm, 1);
    anvil_decimal_operand_t third = anvil_decimal_mir_operand(info->imm, 2);
    ppc_emit_frame_slot_address(emit, AREA, info->frame_slot);
    line(&d, "li %s, 0", r(RESULT));
    switch (routine) {
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB: {
        unsigned scale = load_pair(&d, second, regs[1], third, regs[2], false);
        arithmetic(&d, routine == ANVIL_DECIMAL_ADD ? "bcdadd." : "bcdsub.");
        from_vector(&d, PPC_VECTOR_TEMP, A_HI, A_LO);
        shift(&d, A_HI, A_LO, (int)first.scale - (int)scale);
        store_operand(&d, first, regs[0], A_HI, A_LO);
        break;
    }
    case ANVIL_DECIMAL_COMPARE: {
        unsigned low = new_label(&d);
        unsigned high = new_label(&d);
        unsigned done = new_label(&d);
        load_pair(&d, first, regs[0], second, regs[1], true);
        arithmetic(&d, "bcdsub.");
        branch(&d, BRANCH_TRUE, CR6_LT, low);
        branch(&d, BRANCH_TRUE, CR6_GT, high);
        branch(&d, -1, 0, done);
        place_label(&d, low);
        line(&d, "li %s, -1", r(RESULT));
        branch(&d, -1, 0, done);
        place_label(&d, high);
        line(&d, "li %s, 1", r(RESULT));
        place_label(&d, done);
        break;
    }
    case ANVIL_DECIMAL_MOVE:
        load_operand(&d, second, regs[1], A_HI, A_LO);
        if (second.encoding == ANVIL_DECIMAL_PACKED && second.is_signed)
            normalize_sign(&d, A_LO);
        shift(&d, A_HI, A_LO, (int)first.scale - (int)second.scale);
        store_operand(&d, first, regs[0], A_HI, A_LO);
        break;
    case ANVIL_DECIMAL_TO_INT:
        load_operand(&d, first, regs[0], A_HI, A_LO);
        to_vector(&d, A_HI, A_LO, PPC_VECTOR_TEMP);
        convert(&d, "bcdctsq.", PPC_VECTOR_TEMP, -1);
        line(&d, "mfvsrld %s, %s", r(RESULT), ppc_vector_vsr(PPC_VECTOR_TEMP));
        break;
    case ANVIL_DECIMAL_FROM_INT:
        line(&d, "sradi %s, %s, %d", r(A_HI), r(regs[1]), SIGN_BIT);
        line(&d, "mr %s, %s", r(A_LO), r(regs[1]));
        to_vector(&d, A_HI, A_LO, PPC_VECTOR_TEMP);
        convert(&d, "bcdcfsq.", PPC_VECTOR_TEMP, 0);
        from_vector(&d, PPC_VECTOR_TEMP, A_HI, A_LO);
        store_operand(&d, first, regs[0], A_HI, A_LO);
        break;
    default:
        emit->failed = true;
        return;
    }
    line(&d, "mr %s, %s", r(def->phys_reg), r(RESULT));
}
