/* The SSE and AVX printer both x86 GAS printers share (see x86_sse_vector.h). */
#include "x86_sse_vector.h"
#include "x86_gas.h"

#include <stdio.h>
#include <string.h>

bool x86_sse_vex(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_X86_AVX) != 0;
}

unsigned x86_sse_register_bytes(unsigned size_bits)
{
    return size_bits > 256 ? 64 : size_bits > 128 ? 32 : 16;
}

static char sse_lane_suffix(int64_t lane_bits)
{
    return lane_bits == 8 ? 'b' : lane_bits == 16 ? 'w' : lane_bits == 32 ? 'd' : 'q';
}

const char *x86_sse_move_op(unsigned bytes)
{
    return bytes >= 16 ? "movups" : bytes <= 4 ? "movss" : "movsd";
}

void x86_sse_print2(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *dst)
{
    anvil_strbuf_appendf(code, "\t%s%s %s, %s\n", vex ? "v" : "", mnemonic, src, dst);
}

bool x86_sse_print3(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *src1, const char *dst)
{
    if (vex) {
        anvil_strbuf_appendf(code, "\tv%s %s, %s, %s\n", mnemonic, src, src1, dst);
        return true;
    }
    if (strcmp(src1, dst) != 0) {
        if (strcmp(src, dst) == 0)
            return false;
        anvil_strbuf_appendf(code, "\t" X86_SSE_COPY " %s, %s\n", src1, dst);
    }
    anvil_strbuf_appendf(code, "\t%s %s, %s\n", mnemonic, src, dst);
    return true;
}

void x86_sse_print_low_lane(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *dst)
{
    if (!vex && strcmp(src, dst) != 0)
        x86_sse_print3(code, vex, "xorps", dst, dst, dst);
    x86_sse_print3(code, vex, mnemonic, src, vex ? src : dst, dst);
}

static int sse_phys(x86_sse_printer_t *p, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_assignment(p->mir, vreg);
    if (!assignment || assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= p->num_xmm) {
        p->failed = true;
        return -1;
    }
    return assignment->phys_reg;
}

/* The register bytes a vreg's value occupies (16 for scalars). */
static unsigned sse_bytes(x86_sse_printer_t *p, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(p->mir, vreg);
    if (!info) {
        p->failed = true;
        return 16;
    }
    return x86_sse_register_bytes(info->size_bits);
}

/* A vector vreg's register at `bytes`, and at its own width. */
static const char *sse_reg_at(x86_sse_printer_t *p, anvil_mir_vreg_t vreg, unsigned bytes)
{
    int phys = sse_phys(p, vreg);
    return phys < 0 ? "?" : x86_gas_vector_operand(phys, bytes);
}

static const char *sse_reg(x86_sse_printer_t *p, anvil_mir_vreg_t vreg)
{
    return sse_reg_at(p, vreg, sse_bytes(p, vreg));
}

static const char *sse_temp(x86_sse_printer_t *p, unsigned bytes)
{
    return x86_gas_vector_operand(p->temp, bytes);
}

static const char *sse_temp2(x86_sse_printer_t *p, unsigned bytes)
{
    return x86_gas_vector_operand(p->temp2, bytes);
}

/* The general register `phys` with `bits` (64 only where the target has
 * them). */
static const char *sse_gpr(x86_sse_printer_t *p, int phys, unsigned bits)
{
    if ((bits > 32 && !p->gpr64) || phys < 0) {
        p->failed = true;
        return "?";
    }
    return x86_gas_gpr_operand(phys, bits > 32 ? 8 : 4);
}

/* The general register a vreg holds, with `bits`. */
static const char *sse_gpr_of(x86_sse_printer_t *p, anvil_mir_vreg_t vreg, unsigned bits)
{
    const anvil_regalloc_assignment_t *assignment = vreg == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_assignment(p->mir, vreg);
    return sse_gpr(p, assignment && !assignment->spilled ? assignment->phys_reg : -1, bits);
}

static void sse_op2(x86_sse_printer_t *p, const char *mnemonic, const char *src, const char *dst)
{
    x86_sse_print2(p->code, p->vex, mnemonic, src, dst);
}

static void sse_op3(x86_sse_printer_t *p, const char *mnemonic, const char *src, const char *src1, const char *dst)
{
    if (!x86_sse_print3(p->code, p->vex, mnemonic, src, src1, dst))
        p->failed = true;
}

static void sse_copy(x86_sse_printer_t *p, const char *src, const char *dst)
{
    if (strcmp(src, dst) != 0)
        sse_op2(p, X86_SSE_COPY, src, dst);
}

/* dst = src under a shift by an immediate (`mnemonic` ends in it): the VEX
 * form takes a source apart, the legacy one shifts its register in place. */
static void sse_shift_imm(x86_sse_printer_t *p, const char *mnemonic, const char *src, const char *dst)
{
    if (p->vex) {
        sse_op2(p, mnemonic, src, dst);
        return;
    }
    sse_copy(p, src, dst);
    anvil_strbuf_appendf(p->code, "\t%s %s\n", mnemonic, dst);
}

/* Whether `def`'s register holds the right operand `rhs` alone, which a
 * destructive form would overwrite before reading it. */
static bool sse_overlaps_rhs(x86_sse_printer_t *p, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    const char *dst = sse_reg(p, def), *a = sse_reg(p, lhs), *b = sse_reg(p, rhs);
    return !p->failed && strcmp(dst, b) == 0 && strcmp(a, b) != 0;
}

void x86_sse_emit_destructive(x86_sse_printer_t *p, const char *mnemonic, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs,
                              bool commutative)
{
    const char *dst = sse_reg(p, def), *a = sse_reg(p, lhs), *b = sse_reg(p, rhs);
    if (p->failed)
        return;
    if (p->vex) {
        sse_op3(p, mnemonic, b, a, dst);
        return;
    }
    bool overlaps_rhs = sse_overlaps_rhs(p, def, lhs, rhs);
    if (overlaps_rhs && commutative) {
        sse_op3(p, mnemonic, a, dst, dst);
        return;
    }
    const char *work = overlaps_rhs ? sse_temp(p, sse_bytes(p, def)) : dst;
    sse_op3(p, mnemonic, b, a, work);
    if (overlaps_rhs)
        sse_copy(p, work, dst);
}

/* Broadcast of lane 0.  An FP scalar is already in a vector register; an
 * integer one moves from its general register first.  AVX2 broadcasts
 * either in one instruction; without it 64-bit lanes duplicate the low
 * quadword, 32-bit FP lanes shuffle, narrow integer lanes widen to a dword
 * (bytes pair up, words fill the low quadword) before pshufd, and a
 * 256-bit FP vector (AVX) inserts the broadcast 128 bits into its upper
 * half. */
static void sse_splat(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t scalar)
{
    unsigned bytes = sse_bytes(p, info->def);
    const char *dst = sse_reg(p, info->def), *low = sse_reg_at(p, info->def, 16);
    const anvil_mir_vreg_info_t *source = anvil_mir_get_vreg_info(p->mir, scalar);
    bool avx2 = (p->features & ANVIL_FEATURE_X86_AVX2) != 0;
    if (p->failed || !source) {
        p->failed = true;
        return;
    }
    bool wide_lane = info->imm == 64;
    if (source->reg_class == ANVIL_MIR_REG_FPR) {
        const char *s = sse_reg_at(p, scalar, 16);
        if (p->failed)
            return;
        if (avx2) {
            sse_op2(p, wide_lane ? (bytes > 16 ? "broadcastsd" : "movddup") : "broadcastss", s, dst);
        } else if (p->vex) {
            sse_op2(p, wide_lane ? "movddup" : "permilps $0,", s, low);
            if (bytes > 16)
                anvil_strbuf_appendf(p->code, "\tvinsertf128 $1, %s, %s, %s\n", low, dst, dst);
        } else {
            sse_copy(p, s, dst);
            sse_op3(p, wide_lane ? isa->mnemonic : "shufps $0,", dst, dst, dst);
        }
        return;
    }
    const char *gpr = sse_gpr_of(p, scalar, wide_lane ? 64 : 32);
    if (p->failed)
        return;
    sse_op2(p, wide_lane ? "movq" : "movd", gpr, low);
    if (avx2) {
        anvil_strbuf_appendf(p->code, "\tvpbroadcast%c %s, %s\n", sse_lane_suffix(info->imm), low, dst);
        return;
    }
    if (wide_lane) {
        sse_op3(p, "punpcklqdq", low, low, low);
        return;
    }
    if (info->imm == 8)
        sse_op3(p, "punpcklbw", low, low, low);
    if (info->imm <= 16)
        sse_op2(p, "pshuflw $0,", low, low);
    sse_op2(p, "pshufd $0,", low, low);
}

static bool sse_commutative(anvil_op_t operation)
{
    return operation == ANVIL_OP_FADD || operation == ANVIL_OP_FMUL || operation == ANVIL_OP_ADD || operation == ANVIL_OP_MUL ||
           operation == ANVIL_OP_AND || operation == ANVIL_OP_OR || operation == ANVIL_OP_XOR || operation == ANVIL_OP_ADD_SAT_U ||
           operation == ANVIL_OP_ADD_SAT_S;
}

/* dst = ~dst, against all ones in the temp. */
static void sse_not(x86_sse_printer_t *p, const char *dst, unsigned bytes)
{
    const char *ones = sse_temp(p, bytes);
    sse_op3(p, "pcmpeqd", ones, ones, ones);
    sse_op3(p, "pxor", ones, dst, dst);
}

/* Integer lane compares from pcmpeq/pcmpgt (signed) and the unsigned
 * max/min (a <=u b is max(a, b) == b; a >=u b is min(a, b) == b). */
static void sse_int_compare(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs,
                            anvil_mir_vreg_t rhs)
{
    bool complement = false;
    unsigned bytes = sse_bytes(p, info->def);
    switch (info->ir_op) {
    case ANVIL_OP_CMP_NE:
        complement = true;
        /* fallthrough */
    case ANVIL_OP_CMP_EQ:
        x86_sse_emit_destructive(p, isa->mnemonic, info->def, lhs, rhs, true);
        break;
    case ANVIL_OP_CMP_LE:
        complement = true;
        /* fallthrough */
    case ANVIL_OP_CMP_GT:
        x86_sse_emit_destructive(p, isa->mnemonic, info->def, lhs, rhs, false);
        break;
    case ANVIL_OP_CMP_GE:
        complement = true;
        /* fallthrough */
    case ANVIL_OP_CMP_LT:
        x86_sse_emit_destructive(p, isa->mnemonic, info->def, rhs, lhs, false);
        break;
    default: {
        /* Unsigned order: the max or min in the temp, compared with b
         * into dst (inputs stay intact until then). */
        complement = info->ir_op == ANVIL_OP_CMP_UGT || info->ir_op == ANVIL_OP_CMP_ULT;
        const char *dst = sse_reg(p, info->def), *a = sse_reg(p, lhs), *b = sse_reg(p, rhs), *t = sse_temp(p, bytes);
        char equal[8];
        snprintf(equal, sizeof(equal), "pcmpeq%c", sse_lane_suffix(info->imm));
        if (p->failed)
            return;
        sse_op3(p, isa->mnemonic, b, a, t);
        sse_op3(p, equal, t, b, dst);
        break;
    }
    }
    if (complement && !p->failed)
        sse_not(p, sse_reg(p, info->def), bytes);
}

/* cmpps/cmppd predicates by their immediate (the code's name): eq lt le
 * unord neq nlt nle ord, the unordered outcome included in neq, nlt and
 * nle; value 1: operands swapped (b < a is a > b). */
static const anvil_mir_cond_code_t sse_fp_compares[] = {
    {"0", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"1", MIR_LT, ANVIL_MIR_ORDERS_FP, 0},
    {"2", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"3", MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"4", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"5", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"6", MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"7", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"1", MIR_GT, ANVIL_MIR_ORDERS_FP, 1},
    {"2", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1},
    {"5", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"6", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
};

/* The VEX forms' predicates (vcmpps/vcmppd immediates up to 15): every
 * outcome set in one compare. */
static const anvil_mir_cond_code_t sse_vex_fp_compares[] = {
    {"0", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"1", MIR_LT, ANVIL_MIR_ORDERS_FP, 0},
    {"2", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"3", MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"4", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"5", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"6", MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"7", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"8", MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"9", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"10", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"12", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
    {"13", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"14", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
};

/* Whether a compare's operands may be exchanged: its outcomes hold less
 * exactly when they hold greater. */
static bool sse_symmetric(const anvil_mir_cond_code_t *code)
{
    return !(code->outcomes & MIR_LT) == !(code->outcomes & MIR_GT);
}

/* Whether the compare `code` into the destination `def` needs the
 * temporary (x86_sse_emit_destructive: dst holds its right operand). */
static bool sse_needs_temp(x86_sse_printer_t *p, const anvil_mir_cond_code_t *code, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    anvil_mir_vreg_t left = code->value ? rhs : lhs, right = code->value ? lhs : rhs;
    return !p->vex && !sse_symmetric(code) && sse_overlaps_rhs(p, def, left, right);
}

/* Planned by anvil_mir_vector_fcmp: of two compares, the first into the
 * temporary, the second (one that does not need it) into dst.  The VEX
 * forms take every predicate in one three-operand compare. */
static void sse_fcmp(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs,
                     anvil_mir_vreg_t rhs)
{
    static const anvil_mir_cond_table_t legacy = {sse_fp_compares, sizeof(sse_fp_compares) / sizeof(sse_fp_compares[0])};
    static const anvil_mir_cond_table_t vex = {sse_vex_fp_compares, sizeof(sse_vex_fp_compares) / sizeof(sse_vex_fp_compares[0])};
    anvil_mir_vector_fcmp_t plan;
    const char *dst = sse_reg(p, info->def);
    unsigned bytes = sse_bytes(p, info->def);
    if (p->failed || !anvil_mir_vector_fcmp(p->vex ? &vex : &legacy, info->fcmp_pred, &plan)) {
        p->failed = true;
        return;
    }
    if (plan.constant) {
        sse_op3(p, plan.invert ? "pcmpeqd" : "pxor", dst, dst, dst);
        return;
    }
    const anvil_mir_cond_code_t *codes[2] = {plan.compares.code[0], plan.compares.code[1]};
    if (plan.compares.count == 2 && sse_needs_temp(p, codes[1], info->def, lhs, rhs)) {
        codes[0] = plan.compares.code[1];
        codes[1] = plan.compares.code[0];
    }
    if (plan.compares.count == 2 && sse_needs_temp(p, codes[1], info->def, lhs, rhs)) {
        p->failed = true;
        return;
    }
    char mnemonic[24];
    const char *t = plan.compares.count == 2 ? sse_temp(p, bytes) : NULL;
    for (size_t i = 0; i < plan.compares.count; i++) {
        snprintf(mnemonic, sizeof(mnemonic), "%s $%s,", isa->mnemonic, codes[i]->name);
        anvil_mir_vreg_t left = codes[i]->value ? rhs : lhs, right = codes[i]->value ? lhs : rhs;
        if (i + 1 < plan.compares.count)
            sse_op3(p, mnemonic, sse_reg(p, right), sse_reg(p, left), t);
        else
            x86_sse_emit_destructive(p, mnemonic, info->def, left, right, sse_symmetric(codes[i]));
    }
    if (t)
        sse_op3(p, "orps", t, dst, dst);
    if (plan.invert)
        sse_not(p, dst, bytes);
}

/* Lane select: one vpblendvb by the mask's bytes with AVX (every lane of a
 * mask is all ones or zero); else (mask & then) | (~mask & else), the
 * second half in the temp before dst (which may hold an input) is
 * written. */
static void sse_select(x86_sse_printer_t *p, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t mask = anvil_mir_get_instr_use(p->mir, index, 0);
    anvil_mir_vreg_t then_value = anvil_mir_get_instr_use(p->mir, index, 1);
    anvil_mir_vreg_t else_value = anvil_mir_get_instr_use(p->mir, index, 2);
    const char *dst = sse_reg(p, info->def), *m = sse_reg(p, mask), *a = sse_reg(p, then_value), *b = sse_reg(p, else_value);
    if (p->failed)
        return;
    if (p->vex) {
        anvil_strbuf_appendf(p->code, "\tvpblendvb %s, %s, %s, %s\n", m, a, b, dst);
        return;
    }
    const char *t = sse_temp(p, 16);
    sse_copy(p, m, t);
    sse_op3(p, "pandn", b, t, t);
    if (strcmp(dst, a) == 0)
        sse_op3(p, "pand", m, dst, dst);
    else
        sse_op3(p, "pand", a, m, dst);
    sse_op3(p, "por", t, dst, dst);
}

/* A reduction: halves folded with the table's lane operation in the two
 * temporaries (a wider vector's upper halves first, then quadwords,
 * dwords, words and bytes down to the lane width), lane 0 then moved to the
 * result.  A lane mask ORs faster through its sign bits. */
static void sse_reduce(x86_sse_printer_t *p, size_t index, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info,
                       anvil_mir_vreg_t source)
{
    unsigned bytes = sse_bytes(p, source);
    const char *t1 = sse_temp(p, 16), *t2 = sse_temp2(p, 16);
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(p->mir, info->def);
    if (p->failed || !result) {
        p->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_REDUCE_OR && anvil_vector_mir_is_mask(p->mir, index, source)) {
        /* All ones in the result when any sign bit is set. */
        const char *low = sse_gpr_of(p, info->def, 32), *whole = p->gpr64 ? sse_gpr_of(p, info->def, 64) : low;
        sse_op2(p, "pmovmskb", sse_reg(p, source), low);
        if (!p->failed)
            anvil_strbuf_appendf(p->code, "\tnegl %s\n\tsbb%c %s, %s\n", low, p->gpr64 ? 'q' : 'l', whole, whole);
        return;
    }
    const char *m = isa->mnemonic, *x = sse_reg_at(p, source, 16);
    if (bytes > 16) {
        const char *extract = isa->lanes == ANVIL_VECTOR_LANES_FP ? "vextractf128" : "vextracti128";
        anvil_strbuf_appendf(p->code, "\t%s $1, %s, %s\n", extract, sse_reg(p, source), t1);
        sse_op3(p, m, x, t1, t1);
        x = t1;
    }
    /* The quadwords swapped and folded: t1 holds the result's lanes from
     * here on. */
    const char *swapped = strcmp(x, t1) == 0 ? t2 : t1;
    sse_op2(p, "pshufd $0x4e,", x, swapped);
    sse_op3(p, m, strcmp(swapped, t1) == 0 ? x : swapped, t1, t1);
    if (info->imm <= 32) {
        sse_op2(p, "pshufd $0x55,", t1, t2);
        sse_op3(p, m, t2, t1, t1);
    }
    if (info->imm <= 16) {
        sse_op2(p, "pshuflw $0x55,", t1, t2);
        sse_op3(p, m, t2, t1, t1);
    }
    if (info->imm <= 8) {
        sse_shift_imm(p, "psrlw $8,", t1, t2);
        sse_op3(p, m, t2, t1, t1);
    }
    if (result->reg_class == ANVIL_MIR_REG_FPR)
        sse_copy(p, t1, sse_reg(p, info->def));
    else
        sse_op2(p, info->imm == 64 ? "movq" : "movd", t1, sse_gpr_of(p, info->def, info->imm == 64 ? 64 : 32));
}

/* dst = acc + the narrow lanes of x summed into acc's lanes (ACCUM_*): the
 * partial sums of x in the first temporary (the second helps), then one
 * add, so dst may hold acc or x. */
static void sse_accumulate(x86_sse_printer_t *p, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t acc, anvil_mir_vreg_t lanes)
{
    unsigned bytes = sse_bytes(p, info->def);
    const char *dst = sse_reg(p, info->def), *a = sse_reg(p, acc), *x = sse_reg(p, lanes);
    const char *t1 = sse_temp(p, bytes), *t2 = sse_temp2(p, bytes);
    if (p->failed)
        return;
    bool sign = info->ir_op == ANVIL_OP_ACCUM_SEXT;
    if (!sign && info->widening >= 4) {
        sse_op3(p, "pxor", t2, t2, t2);
        sse_op3(p, "psadbw", t2, x, t1);
    } else if (!sign) {
        /* The high halves shifted down, plus the low ones. */
        sse_shift_imm(p, "psrld $16,", x, t1);
        sse_shift_imm(p, "pslld $16,", x, t2);
        sse_shift_imm(p, "psrld $16,", t2, t2);
        sse_op3(p, "paddd", t2, t1, t1);
    } else if (info->widening == 2) {
        sse_op3(p, "pcmpeqw", t2, t2, t2);
        sse_shift_imm(p, "psrlw $15,", t2, t2);
        sse_op3(p, "pmaddwd", t2, x, t1);
    } else {
        /* pmaddubsw multiplies its first source's unsigned bytes (ones) by
         * the other's signed ones (x); pmaddwd by ones then sums the
         * words' pairs. */
        sse_op3(p, "pcmpeqb", t2, t2, t2);
        sse_op2(p, "pabsb", t2, t2);
        sse_op3(p, "pmaddubsw", x, t2, t2);
        sse_op3(p, "pcmpeqw", t1, t1, t1);
        sse_shift_imm(p, "psrlw $15,", t1, t1);
        sse_op3(p, "pmaddwd", t2, t1, t1);
    }
    sse_op3(p, info->imm == 64 ? "paddq" : "paddd", t1, a, dst);
}

/* dst = a * b + c in one FMA3 instruction whichever input dst holds: the
 * 213 form (`OP c, y, dst` computes y * dst + c) when it holds a
 * multiplicand, else the 231 form (`OP b, a, dst` computes a * b + dst)
 * after c is copied in. */
static void sse_fma(x86_sse_printer_t *p, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t a, anvil_mir_vreg_t b, anvil_mir_vreg_t c)
{
    const char *dst = sse_reg(p, info->def), *x = sse_reg(p, a), *y = sse_reg(p, b), *z = sse_reg(p, c);
    if (p->failed)
        return;
    char packing = info->op == ANVIL_MIR_OP_SCALAR ? 's' : 'p', precision = info->imm == 32 ? 's' : 'd';
    if (strcmp(dst, x) == 0 || strcmp(dst, y) == 0) {
        anvil_strbuf_appendf(p->code, "\tvfmadd213%c%c %s, %s, %s\n", packing, precision, z, strcmp(dst, x) == 0 ? y : x, dst);
        return;
    }
    sse_copy(p, z, dst);
    anvil_strbuf_appendf(p->code, "\tvfmadd231%c%c %s, %s, %s\n", packing, precision, y, x, dst);
}

void x86_sse_emit_vector(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(p->mir, index, 0);
    anvil_mir_vreg_t rhs = info->num_uses > 1 ? anvil_mir_get_instr_use(p->mir, index, 1) : ANVIL_MIR_NO_VREG;
    if (!isa || lhs == ANVIL_MIR_NO_VREG) {
        p->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_SPLAT) {
        sse_splat(p, isa, info, lhs);
        return;
    }
    if (info->ir_op == ANVIL_OP_SELECT) {
        sse_select(p, index, info);
        return;
    }
    if (info->ir_op == ANVIL_OP_FMA) {
        sse_fma(p, info, lhs, rhs, anvil_mir_get_instr_use(p->mir, index, 2));
        return;
    }
    if (anvil_op_is_reduction(info->ir_op)) {
        sse_reduce(p, index, isa, info, lhs);
        return;
    }
    if (info->widening) {
        sse_accumulate(p, info, lhs, rhs);
        return;
    }
    if (info->num_uses == 1) {
        /* A unary operation writes its destination from one source (a
         * scalar one only its low lane). */
        const char *dst = sse_reg(p, info->def), *source = sse_reg(p, lhs);
        if (p->failed)
            return;
        if (info->op != ANVIL_MIR_OP_SCALAR) {
            sse_op2(p, isa->mnemonic, source, dst);
            return;
        }
        x86_sse_print_low_lane(p->code, p->vex, isa->mnemonic, source, dst);
        return;
    }
    if (rhs == ANVIL_MIR_NO_VREG) {
        p->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_FCMP) {
        sse_fcmp(p, isa, info, lhs, rhs);
        return;
    }
    if (info->ir_op >= ANVIL_OP_CMP_EQ && info->ir_op <= ANVIL_OP_CMP_UGE) {
        sse_int_compare(p, isa, info, lhs, rhs);
        return;
    }
    if (isa->shape == ANVIL_VECTOR_SHAPE_UNIFORM) {
        /* One count for every lane, from its general register into the
         * temp (an XMM register at any vector width). */
        const anvil_mir_vreg_info_t *count = anvil_mir_get_vreg_info(p->mir, rhs);
        bool wide = count && count->size_bits > 32;
        const char *dst = sse_reg(p, info->def), *a = sse_reg(p, lhs), *t = sse_temp(p, 16), *source = sse_gpr_of(p, rhs, wide ? 64 : 32);
        if (p->failed || !count) {
            p->failed = true;
            return;
        }
        sse_op2(p, wide ? "movq" : "movd", source, t);
        sse_op3(p, isa->mnemonic, t, a, dst);
        return;
    }
    x86_sse_emit_destructive(p, isa->mnemonic, info->def, lhs, rhs, sse_commutative(info->ir_op));
}
