/* The SSE and AVX printer both x86 GAS printers share (see x86_sse_vector.h). */
#include "x86_sse_vector.h"
#include "x86_gas.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool x86_sse_vex(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_X86_AVX) != 0;
}

bool x86_sse_evex(anvil_cpu_features_t features)
{
    return (features & X86_EVEX_FEATURES) == X86_EVEX_FEATURES;
}

bool x86_sse_evex_operand(const char *operand)
{
    return (strncmp(operand, "%xmm", 4) == 0 || strncmp(operand, "%ymm", 4) == 0) && atoi(operand + 4) >= 16;
}

/* VEX mnemonics whose EVEX form is named apart: the bitwise operations and
 * integer moves take a lane width (any one serves them unmasked). */
static const struct {
    const char *vex, *evex;
} sse_evex_names[] = {
    {"pand", "pandq"}, {"pandn", "pandnq"}, {"por", "porq"}, {"pxor", "pxorq"}, {"movdqu", "movdqu64"}, {"movdqa", "movdqa64"},
};

/* `mnemonic` as an instruction with these operands spells it (NULL
 * operands are absent): the EVEX name when one of them needs it. */
static const char *sse_encoded(const char *mnemonic, const char *a, const char *b, const char *c)
{
    if (!x86_sse_evex_operand(a) && !(b && x86_sse_evex_operand(b)) && !(c && x86_sse_evex_operand(c)))
        return mnemonic;
    for (size_t name = 0; name < sizeof(sse_evex_names) / sizeof(sse_evex_names[0]); name++) {
        if (strcmp(mnemonic, sse_evex_names[name].vex) == 0)
            return sse_evex_names[name].evex;
    }
    return mnemonic;
}

unsigned x86_sse_register_bytes(unsigned size_bits)
{
    return size_bits > 256 ? 0 : size_bits > 128 ? 32 : 16;
}

static bool sse_vex(const x86_sse_printer_t *p)
{
    return x86_sse_vex(p->features);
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
    anvil_strbuf_appendf(code, "\t%s%s %s, %s\n", vex ? "v" : "", sse_encoded(mnemonic, src, dst, NULL), src, dst);
}

bool x86_sse_print3(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *src1, const char *dst)
{
    if (vex) {
        anvil_strbuf_appendf(code, "\tv%s %s, %s, %s\n", sse_encoded(mnemonic, src, src1, dst), src, src1, dst);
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
    unsigned bytes = x86_sse_register_bytes(info->size_bits);
    p->failed |= bytes == 0;
    return bytes ? bytes : 16;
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
    x86_sse_print2(p->code, sse_vex(p), mnemonic, src, dst);
}

static void sse_op3(x86_sse_printer_t *p, const char *mnemonic, const char *src, const char *src1, const char *dst)
{
    if (!x86_sse_print3(p->code, sse_vex(p), mnemonic, src, src1, dst))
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
    if (sse_vex(p)) {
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
    if (sse_vex(p)) {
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
        } else if (sse_vex(p)) {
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
    return anvil_op_has(operation, ANVIL_OPF_COMMUTATIVE) || operation == ANVIL_OP_FADD || operation == ANVIL_OP_FMUL ||
           operation == ANVIL_OP_ADD_SAT_U || operation == ANVIL_OP_ADD_SAT_S;
}

bool x86_sse_memory_operand(const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, size_t use)
{
    if (!isa)
        return false;
    if (isa->form == X86_FORM_FMA3)
        return use < 3;
    if (info->op != ANVIL_MIR_OP_VECTOR || isa->form != ANVIL_VECTOR_FORM_PLAIN || isa->shape != ANVIL_VECTOR_SHAPE_LANES || info->num_uses != 2 ||
        info->widening || info->ir_op == ANVIL_OP_FCMP || anvil_op_is_compare(info->ir_op) || anvil_op_is_reduction(info->ir_op))
        return false;
    return use == 1 || (use == 0 && sse_commutative(info->ir_op));
}

/* Whether an operand of the instruction (its result `def`, its inputs `a`
 * and `b`; ANVIL_MIR_NO_VREG when absent) needs the EVEX encoding. */
static bool sse_evex_operands(x86_sse_printer_t *p, anvil_mir_vreg_t def, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    anvil_mir_vreg_t vregs[] = {def, a, b};
    for (size_t i = 0; i < sizeof(vregs) / sizeof(vregs[0]); i++) {
        if (vregs[i] != ANVIL_MIR_NO_VREG && x86_sse_evex_operand(sse_reg(p, vregs[i])))
            return true;
    }
    return false;
}

/* dst = all ones: a lane compare of a register with itself, or for a
 * register only EVEX reaches (whose compares write mask registers) the
 * ternary logic whose truth table is all ones. */
static void sse_all_ones(x86_sse_printer_t *p, const char *dst)
{
    if (x86_sse_evex_operand(dst))
        anvil_strbuf_appendf(p->code, "\tvpternlogd $0xff, %s, %s, %s\n", dst, dst, dst);
    else
        sse_op3(p, "pcmpeqd", dst, dst, dst);
}

/* dst = ~dst, against all ones in the temp. */
static void sse_not(x86_sse_printer_t *p, const char *dst, unsigned bytes)
{
    const char *ones = sse_temp(p, bytes);
    sse_all_ones(p, ones);
    sse_op3(p, "pxor", ones, dst, dst);
}

/* dst = the mask register's bits as lanes of `lane_bits`, all ones where
 * a bit is set (vpmovm2b/w/d/q). */
static void sse_mask_to_lanes(x86_sse_printer_t *p, int64_t lane_bits, const char *dst)
{
    anvil_strbuf_appendf(p->code, "\tvpmovm2%c %s, %s\n", sse_lane_suffix(lane_bits), X86_SSE_MASK_TEMP, dst);
}

/* The mask register = the sign bits of `src`'s lanes of `lane_bits`
 * (vpmovb2m/w2m/d2m/q2m): a vector mask's lanes as mask bits. */
static void sse_lanes_to_mask(x86_sse_printer_t *p, int64_t lane_bits, const char *src)
{
    anvil_strbuf_appendf(p->code, "\tvpmov%c2m %s, %s\n", sse_lane_suffix(lane_bits), src, X86_SSE_MASK_TEMP);
}

/* The immediate of an EVEX integer compare (vpcmp, vpcmpu: `a OP b`) for
 * a compare operation; -1 for another operation. */
static int sse_evex_predicate(anvil_op_t operation)
{
    switch (operation) {
    case ANVIL_OP_CMP_EQ:
        return 0;
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_ULT:
        return 1;
    case ANVIL_OP_CMP_LE:
    case ANVIL_OP_CMP_ULE:
        return 2;
    case ANVIL_OP_CMP_NE:
        return 4;
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_UGE:
        return 5;
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_UGT:
        return 6;
    default:
        return -1;
    }
}

/* An integer lane compare in its EVEX form: every predicate, signed or
 * unsigned, in one compare into the mask register, then expanded into
 * dst's lanes. */
static void sse_int_compare_evex(x86_sse_printer_t *p, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    int predicate = sse_evex_predicate(info->ir_op);
    const char *dst = sse_reg(p, info->def), *a = sse_reg(p, lhs), *b = sse_reg(p, rhs);
    if (p->failed || predicate < 0) {
        p->failed = true;
        return;
    }
    anvil_strbuf_appendf(p->code, "\tvpcmp%s%c $%d, %s, %s, %s\n", anvil_op_is_unsigned_compare(info->ir_op) ? "u" : "", sse_lane_suffix(info->imm),
                         predicate, b, a, X86_SSE_MASK_TEMP);
    sse_mask_to_lanes(p, info->imm, dst);
}

/* Integer lane compares from pcmpeq/pcmpgt (signed, by
 * anvil_vector_compare_from_eq_gt) and the unsigned max/min (a <=u b is
 * max(a, b) == b; a >=u b is min(a, b) == b), or in
 * the EVEX form the row names (an AVX-512 one) or an operand needs. */
static void sse_int_compare(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs,
                            anvil_mir_vreg_t rhs)
{
    if ((isa->features & ANVIL_FEATURE_X86_AVX512F) || sse_evex_operands(p, info->def, lhs, rhs)) {
        sse_int_compare_evex(p, info, lhs, rhs);
        return;
    }
    bool swap, complement;
    anvil_vector_compare_from_eq_gt(info->ir_op, &swap, &complement);
    unsigned bytes = sse_bytes(p, info->def);
    switch (info->ir_op) {
    case ANVIL_OP_CMP_EQ:
    case ANVIL_OP_CMP_NE:
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_LE: {
        bool commutes = info->ir_op == ANVIL_OP_CMP_EQ || info->ir_op == ANVIL_OP_CMP_NE;
        x86_sse_emit_destructive(p, isa->mnemonic, info->def, swap ? rhs : lhs, swap ? lhs : rhs, commutes);
        break;
    }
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
 * nle; value 1: operands swapped (b < a is a > b).  The legacy forms take
 * the swapped four and immediates up to 7 (SSE_LEGACY_COMPARES); the VEX
 * forms immediates up to 15 from SSE_VEX_FIRST, every outcome set in one
 * compare. */
static const anvil_mir_cond_code_t sse_fp_compares[] = {
    {"1", MIR_GT, ANVIL_MIR_ORDERS_FP, 1},
    {"2", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1},
    {"5", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"6", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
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
#define SSE_VEX_FIRST 4
#define SSE_LEGACY_COMPARES (SSE_VEX_FIRST + 8)

const anvil_mir_cond_table_t *x86_sse_fp_compares(bool vex)
{
    static const anvil_mir_cond_table_t legacy = {sse_fp_compares, SSE_LEGACY_COMPARES};
    static const anvil_mir_cond_table_t forms = {sse_fp_compares + SSE_VEX_FIRST, sizeof(sse_fp_compares) / sizeof(sse_fp_compares[0]) - SSE_VEX_FIRST};
    return vex ? &forms : &legacy;
}

/* The predicates that raise the invalid exception on a signaling NaN
 * only, as ucomiss does: the legacy forms' eq, unord, neq and ord, then
 * the VEX forms' others (EQ_UQ 8, NEQ_OQ 12, LT_OQ 17, LE_OQ 18, NLT_UQ
 * 21, NLE_UQ 22, NGE_UQ 25, NGT_UQ 26, GE_OQ 29, GT_OQ 30). */
static const anvil_mir_cond_code_t sse_fp_quiet_compares[] = {
    {"0", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"3", MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"4", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"7", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"8", MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"12", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
    {"17", MIR_LT, ANVIL_MIR_ORDERS_FP, 0},
    {"18", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"21", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"22", MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"25", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"26", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"29", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"30", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
};
#define SSE_LEGACY_QUIET_COMPARES 4

const anvil_mir_cond_table_t *x86_sse_fp_quiet_compares(bool vex)
{
    static const anvil_mir_cond_table_t legacy = {sse_fp_quiet_compares, SSE_LEGACY_QUIET_COMPARES};
    static const anvil_mir_cond_table_t forms = {sse_fp_quiet_compares, sizeof(sse_fp_quiet_compares) / sizeof(sse_fp_quiet_compares[0])};
    return vex ? &forms : &legacy;
}

const anvil_mir_cond_code_t *x86_sse_fp_mask_compare(bool vex, bool quiet, anvil_mir_cond_t cond)
{
    bool inverted;
    const anvil_mir_cond_code_t *code = anvil_mir_fp_mask_compare(quiet ? x86_sse_fp_quiet_compares(vex) : x86_sse_fp_compares(vex), cond, &inverted);
    return inverted ? NULL : code;
}

bool x86_sse_fp_select_masks(bool vex, bool quiet, anvil_mir_cond_t cond, bool arms_ready)
{
    return x86_sse_fp_mask_compare(vex, quiet, cond) && (vex || (arms_ready && x86_sse_fp_mask_compare(vex, quiet, anvil_mir_cond_inverse(cond))));
}

bool x86_select_branchless(const anvil_select_query_t *query, unsigned classes, anvil_cpu_features_t features)
{
    anvil_mir_cond_t cond;
    if (query->kind == ANVIL_SELECT_INTEGER)
        return (classes & (1u << ANVIL_MIR_REG_GPR)) != 0;
    if (query->kind != ANVIL_SELECT_FLOATING || !(classes & (1u << ANVIL_MIR_REG_FPR)) || !query->fp_compare ||
        !anvil_mir_cond_of(ANVIL_MIR_OP_FCMP, query->predicate, &cond))
        return false;
    return x86_sse_fp_select_masks(x86_sse_vex(features), query->fp_environment_kept, cond, !query->computed_arms);
}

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
    return !sse_vex(p) && !sse_symmetric(code) && sse_overlaps_rhs(p, def, left, right);
}

/* Planned by anvil_mir_vector_fcmp: of two compares, the first into the
 * temporary, the second (one that does not need it) into dst.  The VEX
 * forms take every predicate in one three-operand compare. */
static void sse_fcmp(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs,
                     anvil_mir_vreg_t rhs)
{
    anvil_mir_vector_fcmp_t plan;
    const char *dst = sse_reg(p, info->def);
    unsigned bytes = sse_bytes(p, info->def);
    if (p->failed || !anvil_mir_vector_fcmp(x86_sse_fp_compares(sse_vex(p)), info->fcmp_pred, &plan)) {
        p->failed = true;
        return;
    }
    if (plan.constant) {
        if (plan.invert)
            sse_all_ones(p, dst);
        else
            sse_op3(p, "pxor", dst, dst, dst);
        return;
    }
    if (sse_evex_operands(p, info->def, lhs, rhs)) {
        /* The VEX table's predicates, which EVEX encodes alike, into the
         * mask register: one compare covers every outcome set there. */
        const anvil_mir_cond_code_t *code = plan.compares.code[0];
        if (plan.compares.count != 1) {
            p->failed = true;
            return;
        }
        anvil_strbuf_appendf(p->code, "\tv%s $%s, %s, %s, %s\n", isa->mnemonic, code->name, sse_reg(p, code->value ? lhs : rhs),
                             sse_reg(p, code->value ? rhs : lhs), X86_SSE_MASK_TEMP);
        sse_mask_to_lanes(p, info->imm, dst);
        if (plan.invert)
            sse_not(p, dst, bytes);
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
 * mask is all ones or zero), with a register only EVEX reaches the bytes'
 * signs into the mask register and a vpblendmb by it; else (mask & then)
 * | (~mask & else), the second half in the temp before dst (which may hold
 * an input) is written. */
static void sse_select(x86_sse_printer_t *p, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t mask = anvil_mir_get_instr_use(p->mir, index, 0);
    anvil_mir_vreg_t then_value = anvil_mir_get_instr_use(p->mir, index, 1);
    anvil_mir_vreg_t else_value = anvil_mir_get_instr_use(p->mir, index, 2);
    const char *dst = sse_reg(p, info->def), *m = sse_reg(p, mask), *a = sse_reg(p, then_value), *b = sse_reg(p, else_value);
    if (p->failed)
        return;
    if (x86_sse_evex_operand(dst) || x86_sse_evex_operand(m) || x86_sse_evex_operand(a) || x86_sse_evex_operand(b)) {
        sse_lanes_to_mask(p, 8, m);
        anvil_strbuf_appendf(p->code, "\tvpblendmb %s, %s, %s{%s}\n", a, b, dst, X86_SSE_MASK_TEMP);
        return;
    }
    if (sse_vex(p)) {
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
        const char *low = sse_gpr_of(p, info->def, 32), *whole = p->gpr64 ? sse_gpr_of(p, info->def, 64) : low, *mask = sse_reg(p, source);
        if (x86_sse_evex_operand(mask)) {
            sse_lanes_to_mask(p, 8, mask);
            anvil_strbuf_appendf(p->code, "\tkmovd %s, %s\n", X86_SSE_MASK_TEMP, low);
        } else {
            sse_op2(p, "pmovmskb", mask, low);
        }
        if (!p->failed)
            anvil_strbuf_appendf(p->code, "\tnegl %s\n\tsbb%c %s, %s\n", low, p->gpr64 ? 'q' : 'l', whole, whole);
        return;
    }
    const char *m = isa->mnemonic, *x = sse_reg_at(p, source, 16), *extract = isa->lanes == ANVIL_VECTOR_LANES_FP ? "vextractf" : "vextracti";
    if (bytes > 16) {
        const char *whole = sse_reg(p, source);
        anvil_strbuf_appendf(p->code, "\t%s%s $1, %s, %s\n", extract, x86_sse_evex_operand(whole) ? "32x4" : "128", whole, t1);
        sse_op3(p, m, x, t1, t1);
        x = t1;
    }
    /* The quadwords swapped and folded (the first step of
     * anvil_vector_fold_steps): t1 holds the result's lanes from here on. */
    const char *swapped = strcmp(x, t1) == 0 ? t2 : t1;
    sse_op2(p, "pshufd $0x4e,", x, swapped);
    sse_op3(p, m, strcmp(swapped, t1) == 0 ? x : swapped, t1, t1);
    /* The planner's later folds: the second word, halfword or byte brought
     * down to the first and combined. */
    unsigned steps[ANVIL_VECTOR_FOLD_STEPS_MAX];
    size_t count = anvil_vector_fold_steps((unsigned)info->imm, false, steps);
    for (size_t step = 1; step < count; step++) {
        if (steps[step] == 1)
            sse_shift_imm(p, "psrlw $8,", t1, t2);
        else
            sse_op2(p, steps[step] == 4 ? "pshufd $0x55," : "pshuflw $0x55,", t1, t2);
        sse_op3(p, m, t2, t1, t1);
    }
    if (result->reg_class == ANVIL_MIR_REG_FPR)
        sse_copy(p, t1, sse_reg(p, info->def));
    else
        sse_op2(p, info->imm == 64 ? "movq" : "movd", t1, sse_gpr_of(p, info->def, info->imm == 64 ? 64 : 32));
}

/* t1 = the pairs of x's lanes summed into lanes of `wide_bits`: the upper
 * halves shifted down by `right` (logically, or arithmetically for signed
 * lanes) plus the lower ones shifted up and back down. */
static void sse_sum_halves(x86_sse_printer_t *p, const char *right, unsigned wide_bits, const char *x, unsigned bytes)
{
    const char *t1 = sse_temp(p, bytes), *t2 = sse_temp2(p, bytes);
    char lane = sse_lane_suffix(wide_bits), down[24], up[24], add[8];
    unsigned half = wide_bits / 2;
    snprintf(down, sizeof(down), "%s $%u,", right, half);
    snprintf(up, sizeof(up), "psll%c $%u,", lane, half);
    snprintf(add, sizeof(add), "padd%c", lane);
    sse_shift_imm(p, down, x, t1);
    sse_shift_imm(p, up, x, t2);
    sse_shift_imm(p, down, t2, t2);
    sse_op3(p, add, t2, t1, t1);
}

/* t1 = the dword lanes of t1, each of magnitude below 2^30, summed by
 * pairs and sign-extended into quadwords: the pairs' sums gathered into the
 * low half of each 128 bits, then interleaved with their sign masks. */
static void sse_small_dwords_to_qwords(x86_sse_printer_t *p, unsigned bytes)
{
    const char *t1 = sse_temp(p, bytes), *t2 = sse_temp2(p, bytes);
    sse_op2(p, "pshufd $0xf5,", t1, t2);
    sse_op3(p, "paddd", t2, t1, t1);
    sse_op2(p, "pshufd $0x08,", t1, t1);
    sse_shift_imm(p, "psrad $31,", t1, t2);
    sse_op3(p, "punpckldq", t2, t1, t1);
}

/* t1 = the dwords of `lanes` extended to quadwords and summed by pairs:
 * each half through pmovsxdq/pmovzxdq (SSE4.1), which extend the low half
 * of their source (the upper one moved down by pshufd, or by vextracti128
 * from a YMM), or each dword interleaved with its sign mask (or zero), the
 * low ones the other way round and swapped back within their quadwords. */
static void sse_dwords_to_qwords(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, bool sign, anvil_mir_vreg_t lanes, unsigned bytes)
{
    const char *x = sse_reg_at(p, lanes, bytes), *t1 = sse_temp(p, bytes), *t2 = sse_temp2(p, bytes);
    if (isa->form == X86_FORM_EXTEND_DWORDS) {
        const char *high = sse_temp2(p, 16);
        sse_op2(p, isa->mnemonic, sse_reg_at(p, lanes, 16), t1);
        if (bytes > 16)
            anvil_strbuf_appendf(p->code, "\tvextracti%s $1, %s, %s\n", x86_sse_evex_operand(x) ? "32x4" : "128", x, high);
        else
            sse_op2(p, "pshufd $0xee,", x, high);
        sse_op2(p, isa->mnemonic, high, t2);
    } else {
        if (sign)
            sse_shift_imm(p, "psrad $31,", x, t2);
        else
            sse_op3(p, "pxor", t2, t2, t2);
        sse_op3(p, "punpckhdq", t2, x, t1);
        sse_op3(p, "punpckldq", x, t2, t2);
        sse_op2(p, "pshufd $0xb1,", t2, t2);
    }
    sse_op3(p, "paddq", t2, t1, t1);
}

/* dst = acc + the narrow lanes of x summed into acc's lanes (ACCUM_*), by
 * the row's form: the partial sums of x in the first temporary (the second
 * helps), then one add, so dst may hold acc or x. */
static void sse_accumulate(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t acc,
                           anvil_mir_vreg_t lanes)
{
    unsigned bytes = sse_bytes(p, info->def);
    const char *dst = sse_reg(p, info->def), *a = sse_reg(p, acc), *x = sse_reg(p, lanes);
    const char *t1 = sse_temp(p, bytes), *t2 = sse_temp2(p, bytes);
    if (p->failed)
        return;
    bool sign = info->ir_op == ANVIL_OP_ACCUM_SEXT;
    unsigned wide = (unsigned)info->imm, narrow = wide / info->widening;
    switch (isa->form) {
    case X86_FORM_EXTEND_DWORDS:
    case X86_FORM_INTERLEAVE_DWORDS:
        sse_dwords_to_qwords(p, isa, sign, lanes, bytes);
        break;
    case X86_FORM_SUM_ABSOLUTE_DIFFERENCES:
        sse_op3(p, "pxor", t2, t2, t2);
        sse_op3(p, "psadbw", t2, x, t1);
        break;
    case X86_FORM_SUM_HALVES:
        sse_sum_halves(p, isa->mnemonic, narrow * 2, x, bytes);
        break;
    case X86_FORM_MULTIPLY_ADD_WORDS:
        sse_all_ones(p, t2);
        sse_shift_imm(p, "psrlw $15,", t2, t2);
        sse_op3(p, "pmaddwd", t2, x, t1);
        break;
    case X86_FORM_MULTIPLY_ADD_BYTES:
        /* pmaddubsw multiplies its first source's unsigned bytes (ones) by
         * the other's signed ones (x); pmaddwd by ones then sums the
         * words' pairs. */
        sse_all_ones(p, t2);
        sse_op2(p, "pabsb", t2, t2);
        sse_op3(p, "pmaddubsw", x, t2, t2);
        sse_all_ones(p, t1);
        sse_shift_imm(p, "psrlw $15,", t1, t1);
        sse_op3(p, "pmaddwd", t2, t1, t1);
        break;
    default:
        p->failed = true;
        return;
    }
    if (wide == 64 && narrow < 32 && isa->form != X86_FORM_SUM_ABSOLUTE_DIFFERENCES)
        sse_small_dwords_to_qwords(p, bytes);
    char add[8];
    snprintf(add, sizeof(add), "padd%c", sse_lane_suffix(wide));
    sse_op3(p, add, t1, a, dst);
}

/* dst = acc + the products of x's and y's signed words summed in pairs
 * (DOT_SEXT): the products in the temporary, so dst may hold any operand. */
static void sse_dot(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, size_t index)
{
    unsigned bytes = sse_bytes(p, info->def);
    const char *dst = sse_reg(p, info->def), *acc = sse_reg(p, anvil_mir_get_instr_use(p->mir, index, 0));
    const char *x = sse_reg(p, anvil_mir_get_instr_use(p->mir, index, 1)), *y = sse_reg(p, anvil_mir_get_instr_use(p->mir, index, 2));
    const char *t = sse_temp(p, bytes);
    if (p->failed)
        return;
    sse_op3(p, isa->mnemonic, y, x, t);
    sse_op3(p, "paddd", t, acc, dst);
}

/* FNEG and FABS: the sign bits flipped (xor) or cleared (and) against a
 * mask built in the temp from all ones. */
static void sse_sign(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source)
{
    unsigned bytes = sse_bytes(p, info->def);
    const char *dst = sse_reg(p, info->def), *x = sse_reg(p, source), *t = sse_temp(p, bytes);
    if (p->failed)
        return;
    bool neg = info->ir_op == ANVIL_OP_FNEG;
    char shift[24];
    snprintf(shift, sizeof(shift), "%s%c $%d,", neg ? "psll" : "psrl", sse_lane_suffix(info->imm), neg ? (int)info->imm - 1 : 1);
    sse_op3(p, "pcmpeqd", t, t, t);
    sse_shift_imm(p, shift, t, t);
    sse_op3(p, isa->mnemonic, t, x, dst);
}

/* WIDEN_LOW/HIGH: SSE4.1's extensions and the FP conversions read the low
 * half (pshufd brings the high one down); SSE2 interleaves the half with
 * zero, or with itself and shifts right arithmetically, dwords with their
 * sign mask (x >> 31). */
static void sse_widen(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source)
{
    const char *dst = sse_reg(p, info->def), *x = sse_reg(p, source), *t = sse_temp(p, 16);
    if (p->failed)
        return;
    bool extension = info->ir_op == ANVIL_OP_SEXT || info->ir_op == ANVIL_OP_ZEXT;
    if (!extension || (isa->features & ANVIL_FEATURE_X86_SSE41)) {
        if (info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH) {
            sse_op2(p, "pshufd $0xee,", x, dst);
            x = dst;
        }
        sse_op2(p, isa->mnemonic, x, dst);
        return;
    }
    bool sign = info->ir_op == ANVIL_OP_SEXT;
    if (sign && info->imm < 64) {
        char shift[24];
        snprintf(shift, sizeof(shift), "psra%c $%d,", sse_lane_suffix(info->imm), (int)info->imm / 2);
        sse_op3(p, isa->mnemonic, x, x, dst);
        sse_shift_imm(p, shift, dst, dst);
        return;
    }
    if (sign)
        sse_shift_imm(p, "psrad $31,", x, t);
    else
        sse_op3(p, "pxor", t, t, t);
    sse_op3(p, isa->mnemonic, t, x, dst);
}

/* NARROW: the high input's lanes formed in the temp, the low one's in dst,
 * then joined.  Doubles convert into the low half of each (movlhps or
 * punpcklqdq joins them); integers shift each lane's low half up and back
 * into a range the saturating pack keeps; shufps picks the even dwords of
 * both. */
static void sse_narrow(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t low,
                       anvil_mir_vreg_t high)
{
    const char *dst = sse_reg(p, info->def), *lo = sse_reg(p, low), *hi = sse_reg(p, high), *t = sse_temp(p, 16);
    if (p->failed)
        return;
    if (info->ir_op == ANVIL_OP_TRUNC && info->imm == 32) {
        char pick[24];
        snprintf(pick, sizeof(pick), "%s $0x88,", isa->mnemonic);
        sse_op3(p, pick, hi, lo, t);
        sse_copy(p, t, dst);
        return;
    }
    if (info->ir_op != ANVIL_OP_TRUNC) {
        sse_op2(p, isa->mnemonic, hi, t);
        sse_op2(p, isa->mnemonic, lo, dst);
        sse_op3(p, info->ir_op == ANVIL_OP_FPTRUNC ? "movlhps" : "punpcklqdq", t, dst, dst);
        return;
    }
    char up[24], down[24];
    snprintf(up, sizeof(up), "psll%c $%d,", sse_lane_suffix(2 * info->imm), (int)info->imm);
    snprintf(down, sizeof(down), "%s%c $%d,", info->imm == 8 ? "psrl" : "psra", sse_lane_suffix(2 * info->imm), (int)info->imm);
    sse_shift_imm(p, up, hi, t);
    sse_shift_imm(p, down, t, t);
    sse_shift_imm(p, up, lo, dst);
    sse_shift_imm(p, down, dst, dst);
    sse_op3(p, isa->mnemonic, t, dst, dst);
}

/* dst = a * b + c in one FMA3 instruction (X86_FORM_FMA3) whichever input
 * dst holds: the 231 form (`OP b, a, dst` computes a * b + dst) when it
 * holds c or none (c copied in first), the 213 form (`OP c, b, dst`
 * computes b * dst + c) when it holds a multiplicand.  A folded load is the
 * form's first operand, which may be memory: the addend of the 213 form
 * (the other operands as above, a multiplicand copied in when dst holds
 * none), or a multiplicand of the 231 form, or of the 132 form (`OP m, c,
 * dst` computes dst * m + c) when dst holds the other one.  x86_gas folds
 * a load only where dst holds another input, so no fold adds a copy. */
static void sse_fma(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, anvil_mir_vreg_t def, anvil_mir_vreg_t a, anvil_mir_vreg_t b,
                    anvil_mir_vreg_t c)
{
    const anvil_mir_vreg_t operands[] = {a, b, c};
    const char *names[3];
    int folded = -1;
    for (int i = 0; i < 3; i++) {
        if (p->memory && operands[i] == p->loaded)
            folded = i;
        names[i] = folded == i ? p->memory : sse_reg(p, operands[i]);
    }
    const char *dst = sse_reg(p, def);
    if (p->failed || (isa->lane_bits != 32 && isa->lane_bits != 64)) {
        p->failed = true;
        return;
    }
    /* The lane format: packed or scalar, single or double. */
    char packing = isa->shape == ANVIL_VECTOR_SHAPE_SCALAR ? 's' : 'p', precision = isa->lane_bits == 32 ? 's' : 'd';
    bool holds_x = folded != 0 && strcmp(dst, names[0]) == 0, holds_y = folded != 1 && strcmp(dst, names[1]) == 0;
    bool holds_z = folded != 2 && strcmp(dst, names[2]) == 0;
    int first, second;
    const char *form;
    if (folded == 2 || (folded < 0 && !holds_z && (holds_x || holds_y))) {
        if (!holds_x && !holds_y)
            sse_copy(p, names[0], dst);
        form = "213", first = 2, second = holds_y ? 0 : 1;
    } else {
        int other = folded == 0 ? 1 : 0;
        if (folded >= 0 && (other == 0 ? holds_x : holds_y)) {
            form = "132", first = folded, second = 2;
        } else {
            if (!holds_z)
                sse_copy(p, names[2], dst);
            form = "231", first = folded < 0 ? 1 : folded, second = other;
        }
    }
    anvil_strbuf_appendf(p->code, "\tvfmadd%s%c%c %s, %s, %s\n", form, packing, precision, names[first], names[second], dst);
}

/* A masked access (MASKED_LOAD: address, mask; MASKED_STORE: value,
 * address, mask): `OP (addr), mask, dst` and `OP src, mask, (addr)`, or
 * with a register only EVEX reaches the mask's lane signs into the mask
 * register and a move under it, which zeroes the lanes it leaves out of a
 * load and, as vmaskmov, faults on none of them. */
static void sse_masked_access(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, size_t index, const anvil_mir_instr_info_t *info)
{
    bool store = info->ir_op == ANVIL_OP_MASKED_STORE;
    anvil_mir_vreg_t address = anvil_mir_get_instr_use(p->mir, index, store ? 1 : 0);
    anvil_mir_vreg_t mask = anvil_mir_get_instr_use(p->mir, index, store ? 2 : 1);
    anvil_mir_vreg_t value = store ? anvil_mir_get_instr_use(p->mir, index, 0) : info->def;
    const char *base = sse_gpr_of(p, address, p->gpr64 ? 64 : 32), *control = sse_reg(p, mask), *data = sse_reg(p, value);
    if (p->failed || !x86_sse_vex(p->features)) {
        p->failed = true;
        return;
    }
    if (x86_sse_evex_operand(control) || x86_sse_evex_operand(data)) {
        char packing = isa->lane_bits == 64 ? 'd' : 's';
        sse_lanes_to_mask(p, isa->lane_bits, control);
        if (store)
            anvil_strbuf_appendf(p->code, "\tvmovup%c %s, (%s){%s}\n", packing, data, base, X86_SSE_MASK_TEMP);
        else
            anvil_strbuf_appendf(p->code, "\tvmovup%c (%s), %s{%s}{z}\n", packing, base, data, X86_SSE_MASK_TEMP);
        return;
    }
    if (store)
        anvil_strbuf_appendf(p->code, "\t%s %s, %s, (%s)\n", isa->mnemonic, data, control, base);
    else
        anvil_strbuf_appendf(p->code, "\t%s (%s), %s, %s\n", isa->mnemonic, base, control, data);
}

void x86_sse_emit_vector(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(p->mir, index, 0);
    anvil_mir_vreg_t rhs = info->num_uses > 1 ? anvil_mir_get_instr_use(p->mir, index, 1) : ANVIL_MIR_NO_VREG;
    if (!isa || lhs == ANVIL_MIR_NO_VREG) {
        p->failed = true;
        return;
    }
    /* A folded load is an operand this printer reads from memory. */
    size_t folded = SIZE_MAX;
    for (size_t use = 0; p->memory && use < info->num_uses; use++) {
        if (anvil_mir_get_instr_use(p->mir, index, use) == p->loaded)
            folded = use;
    }
    if (p->memory && !x86_sse_memory_operand(isa, info, folded)) {
        p->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_SPLAT) {
        sse_splat(p, isa, info, lhs);
        return;
    }
    if (anvil_op_is_masked_access(info->ir_op)) {
        sse_masked_access(p, isa, index, info);
        return;
    }
    if (info->ir_op == ANVIL_OP_SELECT) {
        sse_select(p, index, info);
        return;
    }
    if (isa->form == X86_FORM_FMA3) {
        sse_fma(p, isa, info->def, lhs, rhs, anvil_mir_get_instr_use(p->mir, index, 2));
        return;
    }
    if (anvil_op_is_reduction(info->ir_op)) {
        sse_reduce(p, index, isa, info, lhs);
        return;
    }
    if (anvil_op_is_dot(info->ir_op)) {
        sse_dot(p, isa, info, index);
        return;
    }
    if (info->widening) {
        sse_accumulate(p, isa, info, lhs, rhs);
        return;
    }
    if (info->ir_op == ANVIL_OP_FNEG || info->ir_op == ANVIL_OP_FABS) {
        sse_sign(p, isa, info, lhs);
        return;
    }
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_LOW || info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH) {
        sse_widen(p, isa, info, lhs);
        return;
    }
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_NARROW) {
        if (rhs == ANVIL_MIR_NO_VREG)
            p->failed = true;
        else
            sse_narrow(p, isa, info, lhs, rhs);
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
        x86_sse_print_low_lane(p->code, sse_vex(p), isa->mnemonic, source, dst);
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
    if (anvil_op_is_compare(info->ir_op)) {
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
    if (p->memory) {
        /* dst = kept OP memory, the operands exchanged when the left one
         * is the memory (x86_sse_memory_operand: a commutative operation). */
        const char *dst = sse_reg(p, info->def), *kept = sse_reg(p, folded == 1 ? lhs : rhs);
        if (!p->failed && !x86_sse_print3(p->code, sse_vex(p), isa->mnemonic, p->memory, kept, dst))
            p->failed = true;
        return;
    }
    x86_sse_emit_destructive(p, isa->mnemonic, info->def, lhs, rhs, sse_commutative(info->ir_op));
}
