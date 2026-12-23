/* The vector facility's operations (z13): MIR VECTOR instructions printed
 * from the variant's table (systemz_isa.c).  Every form names its result
 * first and leaves the condition code alone; V0 (F0) is the temporary. */
#include "../systemz_internal.h"

/* The element-size letter of a mnemonic (VLVGF, VREPIB...). */
static char systemz_vector_size_letter(int64_t lane_bits)
{
    return lane_bits == 8 ? 'B' : lane_bits == 16 ? 'H' : lane_bits == 32 ? 'F' : 'G';
}

static bool systemz_vector_shift(anvil_op_t operation)
{
    return operation == ANVIL_OP_SHL || operation == ANVIL_OP_SHR || operation == ANVIL_OP_SAR || operation == ANVIL_OP_ROTL;
}

/* A broadcast of a general register's constant is VREPI when the lane's
 * value is a signed halfword (VREPI sign-extends its I2 to the element);
 * a common shift count is the storage operand's displacement, taken modulo
 * the lane width. */
bool systemz_vector_takes_immediate(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    anvil_mir_vreg_t vreg = use < info->num_uses ? anvil_mir_get_instr_use(emit->mir, index, use) : ANVIL_MIR_NO_VREG;
    const anvil_mir_vreg_info_t *scalar = vreg != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(emit->mir, vreg) : NULL;
    if (info->op != ANVIL_MIR_OP_VECTOR || !info->has_imm || !scalar || scalar->reg_class != ANVIL_MIR_REG_GPR)
        return false;
    if (info->ir_op == ANVIL_OP_SPLAT)
        return use == 0 && systemz_simm16(anvil_opt_sign_extend((uint64_t)value, (unsigned)info->imm));
    return use == 1 && info->num_uses == 2 && systemz_vector_shift(info->ir_op);
}

static bool systemz_vector_constant(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t *value)
{
    anvil_mir_vreg_t vreg = anvil_mir_get_instr_use(emit->mir, index, use);
    return anvil_mir_isel_constant(&emit->isel, vreg, value) && systemz_vector_takes_immediate(emit, index, info, use, *value);
}

/* A broadcast: an FPR's value is element 0 of its vector register; a
 * general register's low bits go into element 0 (VLVG; a doubleword into
 * both, VLVGP), then VREP copies that element to the others. */
static void systemz_vector_splat(systemz_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *instr, size_t index,
                                 const char *dst)
{
    anvil_mir_vreg_t scalar = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *source = anvil_mir_get_vreg_info(emit->mir, scalar);
    char size = systemz_vector_size_letter(instr->imm);
    char op[SYSTEMZ_MNEMONIC_CAP];
    int64_t value;
    if (!source) {
        emit->code.failed = true;
        return;
    }
    if (source->reg_class == ANVIL_MIR_REG_FPR) {
        systemz_op(emit, isa->mnemonic, "%s,%s,0", dst, systemz_vr(emit, systemz_phys_reg(emit, scalar)));
        return;
    }
    if (systemz_vector_constant(emit, index, instr, 0, &value)) {
        snprintf(op, sizeof(op), "VREPI%c", size);
        systemz_op(emit, op, "%s,%lld", dst, (long long)anvil_opt_sign_extend((uint64_t)value, (unsigned)instr->imm));
        return;
    }
    const char *gpr = systemz_vreg_reg_name(emit, scalar);
    if (instr->imm == 64) {
        systemz_op(emit, isa->mnemonic, "%s,%s,%s", dst, gpr, gpr);
        return;
    }
    snprintf(op, sizeof(op), "VLVG%c", size);
    systemz_op(emit, op, "%s,%s,0", dst, gpr);
    systemz_op(emit, isa->mnemonic, "%s,%s,0", dst, dst);
}

/* FP compares from VFCE, VFCHE and VFCH (all ones where the compare holds,
 * zeros on a NaN), planned by anvil_mir_vector_fcmp; value 1: operands
 * swapped (b >= a is a <= b). */
static const anvil_mir_cond_code_t systemz_vector_fp_compare_codes[] = {
    {"CE", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0}, {"CHE", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0}, {"CH", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
    {"CHE", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1}, {"CH", MIR_LT, ANVIL_MIR_ORDERS_FP, 1},
};
static const anvil_mir_cond_table_t systemz_vector_fp_compares = {
    systemz_vector_fp_compare_codes, sizeof(systemz_vector_fp_compare_codes) / sizeof(systemz_vector_fp_compare_codes[0])};

/* VGBM sets each byte from a bit of its 16-bit mask. */
enum { SYSTEMZ_VGBM_ALL_ONES = 0xFFFF };

typedef struct {
    systemz_emit_t *emit;
    const char *dst, *a, *b;
    bool single;
} systemz_vector_fcmp_t;

static void systemz_fcmp_compare(void *user, const anvil_mir_cond_code_t *code, bool into_temp)
{
    systemz_vector_fcmp_t *f = user;
    char op[SYSTEMZ_MNEMONIC_CAP];
    snprintf(op, sizeof(op), "VF%s%s", code->name, f->single ? "SB" : "DB");
    systemz_op(f->emit, op, "%s,%s,%s", into_temp ? systemz_vr(f->emit, SYSTEMZ_VECTOR_TEMP) : f->dst, code->value ? f->b : f->a, code->value ? f->a : f->b);
}

static void systemz_fcmp_or_temp(void *user)
{
    systemz_vector_fcmp_t *f = user;
    systemz_op(f->emit, "VO", "%s,%s,%s", f->dst, f->dst, systemz_vr(f->emit, SYSTEMZ_VECTOR_TEMP));
}

static void systemz_fcmp_invert(void *user)
{
    systemz_vector_fcmp_t *f = user;
    systemz_op(f->emit, "VNO", "%s,%s,%s", f->dst, f->dst, f->dst);
}

static void systemz_fcmp_constant(void *user, bool ones)
{
    systemz_vector_fcmp_t *f = user;
    systemz_op(f->emit, "VGBM", "%s,%d", f->dst, ones ? SYSTEMZ_VGBM_ALL_ONES : 0);
}

static void systemz_vector_fcmp(systemz_emit_t *emit, const anvil_mir_instr_info_t *instr, const char *dst, const char *a, const char *b)
{
    static const anvil_mir_vector_fcmp_ops_t ops = {systemz_fcmp_compare, systemz_fcmp_or_temp, systemz_fcmp_invert, systemz_fcmp_constant};
    systemz_vector_fcmp_t f = {emit, dst, a, b, instr->imm == 32};
    if (!anvil_mir_vector_fcmp_emit(&systemz_vector_fp_compares, instr->fcmp_pred, &ops, &f))
        emit->code.failed = true;
}

void systemz_emit_vector(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(table, count, emit->mir, index, &instr, emit->features);
    if (!isa || instr.def == ANVIL_MIR_NO_VREG || instr.num_uses == 0 || instr.num_uses > 3) {
        emit->code.failed = true;
        return;
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    if (instr.ir_op == ANVIL_OP_SPLAT) {
        systemz_vector_splat(emit, isa, &instr, index, dst);
        return;
    }
    const char *operand[3] = {NULL, NULL, NULL};
    for (size_t use = 0; use < instr.num_uses; use++)
        operand[use] = systemz_vreg_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, use));
    const char *a = operand[0], *b = operand[1], *c = operand[2];
    if (instr.num_uses == 1) {
        if (instr.ir_op == ANVIL_OP_NOT)
            systemz_op(emit, isa->mnemonic, "%s,%s,%s", dst, a, a);
        else
            systemz_op(emit, isa->mnemonic, "%s,%s", dst, a);
        return;
    }
    if (instr.num_uses == 3) {
        /* VSEL takes the then lanes where the mask (use 0) is one; VFMA
         * is a * b + c. */
        if (instr.ir_op == ANVIL_OP_SELECT)
            systemz_op(emit, isa->mnemonic, "%s,%s,%s,%s", dst, b, c, a);
        else
            systemz_op(emit, isa->mnemonic, "%s,%s,%s,%s", dst, a, b, c);
        return;
    }
    if (isa->shape == ANVIL_VECTOR_SHAPE_UNIFORM) {
        int64_t amount;
        anvil_mir_vreg_t counter = anvil_mir_get_instr_use(emit->mir, index, 1);
        if (systemz_vector_constant(emit, index, &instr, 1, &amount))
            systemz_op(emit, isa->mnemonic, "%s,%s,%lld", dst, a, (long long)(amount & (instr.imm - 1)));
        else if (systemz_phys_reg(emit, counter) == 0)
            emit->code.failed = true;
        else
            systemz_op(emit, isa->mnemonic, "%s,%s,0(%s)", dst, a, b);
        return;
    }
    if (instr.ir_op == ANVIL_OP_FCMP) {
        systemz_vector_fcmp(emit, &instr, dst, a, b);
        return;
    }
    if (instr.ir_op >= ANVIL_OP_CMP_EQ && instr.ir_op <= ANVIL_OP_CMP_UGE) {
        bool swap, complement;
        anvil_vector_compare_from_eq_gt(instr.ir_op, &swap, &complement);
        systemz_op(emit, isa->mnemonic, "%s,%s,%s", dst, swap ? b : a, swap ? a : b);
        if (complement)
            systemz_op(emit, "VNO", "%s,%s,%s", dst, dst, dst);
        return;
    }
    systemz_op(emit, isa->mnemonic, "%s,%s,%s", dst, a, b);
}
