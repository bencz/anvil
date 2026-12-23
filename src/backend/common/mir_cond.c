#include "mir_cond.h"

bool anvil_mir_cond_of(anvil_mir_opcode_t op, int64_t imm, anvil_mir_cond_t *cond)
{
    static const uint8_t predicates[] = {
        [ANVIL_FCMP_FALSE] = 0, [ANVIL_FCMP_OEQ] = MIR_EQ, [ANVIL_FCMP_OGT] = MIR_GT, [ANVIL_FCMP_OGE] = MIR_GT | MIR_EQ,
        [ANVIL_FCMP_OLT] = MIR_LT, [ANVIL_FCMP_OLE] = MIR_LT | MIR_EQ, [ANVIL_FCMP_ONE] = MIR_LT | MIR_GT, [ANVIL_FCMP_ORD] = MIR_LT | MIR_GT | MIR_EQ,
        [ANVIL_FCMP_UEQ] = MIR_EQ | MIR_UN, [ANVIL_FCMP_UGT] = MIR_GT | MIR_UN, [ANVIL_FCMP_UGE] = MIR_GT | MIR_EQ | MIR_UN, [ANVIL_FCMP_ULT] = MIR_LT | MIR_UN,
        [ANVIL_FCMP_ULE] = MIR_LT | MIR_EQ | MIR_UN, [ANVIL_FCMP_UNE] = MIR_LT | MIR_GT | MIR_UN, [ANVIL_FCMP_UNO] = MIR_UN, [ANVIL_FCMP_TRUE] = MIR_LT | MIR_GT | MIR_EQ | MIR_UN,
    };
    anvil_mir_order_t order = ANVIL_MIR_ORDER_SIGNED;
    uint8_t outcomes;
    switch (op) {
    case ANVIL_MIR_OP_CMP_EQ:
        outcomes = MIR_EQ;
        break;
    case ANVIL_MIR_OP_CMP:
    case ANVIL_MIR_OP_CMP_NE:
        outcomes = MIR_LT | MIR_GT;
        break;
    case ANVIL_MIR_OP_CMP_LT:
        outcomes = MIR_LT;
        break;
    case ANVIL_MIR_OP_CMP_LE:
        outcomes = MIR_LT | MIR_EQ;
        break;
    case ANVIL_MIR_OP_CMP_GT:
        outcomes = MIR_GT;
        break;
    case ANVIL_MIR_OP_CMP_GE:
        outcomes = MIR_GT | MIR_EQ;
        break;
    case ANVIL_MIR_OP_CMP_ULT:
    case ANVIL_MIR_OP_CMP_ULE:
    case ANVIL_MIR_OP_CMP_UGT:
    case ANVIL_MIR_OP_CMP_UGE:
        order = ANVIL_MIR_ORDER_UNSIGNED;
        outcomes = op == ANVIL_MIR_OP_CMP_ULT ? MIR_LT : op == ANVIL_MIR_OP_CMP_ULE ? MIR_LT | MIR_EQ : op == ANVIL_MIR_OP_CMP_UGT ? MIR_GT : MIR_GT | MIR_EQ;
        break;
    case ANVIL_MIR_OP_FCMP:
        if (imm < 0 || imm > ANVIL_FCMP_TRUE)
            return false;
        order = ANVIL_MIR_ORDER_FP;
        outcomes = predicates[imm];
        break;
    default:
        return false;
    }
    cond->outcomes = outcomes;
    cond->order = (uint8_t)order;
    return true;
}

bool anvil_mir_cond_of_instr(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_cond_t *cond)
{
    if (!anvil_mir_cond_of(info->op, info->imm, cond))
        return false;
    const anvil_mir_vreg_info_t *lhs = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0));
    if (!lhs)
        return false;
    if (lhs->reg_class == ANVIL_MIR_REG_FPR && cond->order != ANVIL_MIR_ORDER_FP) {
        if (cond->outcomes == (MIR_LT | MIR_GT))
            cond->outcomes |= MIR_UN;
        cond->order = ANVIL_MIR_ORDER_FP;
    }
    return true;
}

anvil_mir_cond_t anvil_mir_cond_nonzero(void)
{
    anvil_mir_cond_t cond = {MIR_LT | MIR_GT, ANVIL_MIR_ORDER_SIGNED};
    return cond;
}

anvil_mir_cond_t anvil_mir_cond_of_compare(anvil_mir_opcode_t op)
{
    anvil_mir_cond_t cond = anvil_mir_cond_nonzero();
    anvil_mir_cond_of(op, 0, &cond);
    return cond;
}

anvil_mir_opcode_t anvil_mir_cond_compare(anvil_mir_cond_t cond)
{
    static const anvil_mir_opcode_t compares[] = {ANVIL_MIR_OP_CMP_EQ,  ANVIL_MIR_OP_CMP_NE,  ANVIL_MIR_OP_CMP_LT,  ANVIL_MIR_OP_CMP_LE,  ANVIL_MIR_OP_CMP_GT,
                                                  ANVIL_MIR_OP_CMP_GE,  ANVIL_MIR_OP_CMP_ULT, ANVIL_MIR_OP_CMP_ULE, ANVIL_MIR_OP_CMP_UGT, ANVIL_MIR_OP_CMP_UGE};
    for (size_t c = 0; c < sizeof(compares) / sizeof(compares[0]); c++) {
        anvil_mir_cond_t candidate = anvil_mir_cond_of_compare(compares[c]);
        if (candidate.outcomes == cond.outcomes && candidate.order == cond.order)
            return compares[c];
    }
    return ANVIL_MIR_OP_INVALID;
}

uint8_t anvil_mir_cond_all(anvil_mir_order_t order)
{
    return order == ANVIL_MIR_ORDER_FP ? MIR_LT | MIR_GT | MIR_EQ | MIR_UN : MIR_LT | MIR_GT | MIR_EQ;
}

bool anvil_mir_cond_adjacent(anvil_mir_cond_t cond, int64_t c, unsigned bits, anvil_mir_cond_t *adjacent, int64_t *adjacent_c)
{
    if (cond.order == ANVIL_MIR_ORDER_FP || bits == 0 || bits > 64)
        return false;
    uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1, sign = UINT64_C(1) << (bits - 1);
    uint64_t value = (uint64_t)c & mask;
    bool is_signed = cond.order == ANVIL_MIR_ORDER_SIGNED;
    /* The bounds of the order: below `low` nothing, above `high` nothing. */
    uint64_t low = is_signed ? sign : 0, high = is_signed ? sign - 1 : mask;
    uint8_t strict = cond.outcomes & (MIR_LT | MIR_GT);
    bool down;
    if (cond.outcomes == MIR_LT || cond.outcomes == (MIR_GT | MIR_EQ))
        down = true;
    else if (cond.outcomes == MIR_GT || cond.outcomes == (MIR_LT | MIR_EQ))
        down = false;
    else
        return false;
    if (value == (down ? low : high))
        return false;
    value = (value + (down ? mask : 1)) & mask;
    adjacent->order = cond.order;
    adjacent->outcomes = (uint8_t)(strict | (cond.outcomes & MIR_EQ ? 0 : MIR_EQ));
    *adjacent_c = is_signed && (value & sign) ? (int64_t)(value | ~mask) : (int64_t)value;
    return true;
}

anvil_mir_cond_t anvil_mir_cond_inverse(anvil_mir_cond_t cond)
{
    cond.outcomes ^= anvil_mir_cond_all((anvil_mir_order_t)cond.order);
    return cond;
}

anvil_mir_cond_t anvil_mir_cond_swapped(anvil_mir_cond_t cond)
{
    uint8_t lt = cond.outcomes & MIR_LT, gt = cond.outcomes & MIR_GT;
    cond.outcomes = (uint8_t)((cond.outcomes & ~(MIR_LT | MIR_GT)) | (lt ? MIR_GT : 0) | (gt ? MIR_LT : 0));
    return cond;
}

bool anvil_mir_cond_always(anvil_mir_cond_t cond)
{
    return cond.outcomes == anvil_mir_cond_all((anvil_mir_order_t)cond.order);
}

bool anvil_mir_cond_never(anvil_mir_cond_t cond)
{
    return cond.outcomes == 0;
}

static bool reads(const anvil_mir_cond_code_t *code, anvil_mir_cond_t cond)
{
    return (code->orders & (1u << cond.order)) != 0;
}

const anvil_mir_cond_code_t *anvil_mir_cond_code(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond)
{
    for (size_t i = 0; table && i < table->count; i++)
        if (reads(&table->codes[i], cond) && table->codes[i].outcomes == cond.outcomes)
            return &table->codes[i];
    return NULL;
}

const anvil_mir_cond_code_t *anvil_mir_cond_code_inverse(const anvil_mir_cond_table_t *table, const anvil_mir_cond_code_t *code, anvil_mir_order_t order)
{
    anvil_mir_cond_t cond = {code->outcomes, (uint8_t)order};
    return anvil_mir_cond_code(table, anvil_mir_cond_inverse(cond));
}

bool anvil_mir_cond_union(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, anvil_mir_cond_union_t *out)
{
    const anvil_mir_cond_code_t *single = anvil_mir_cond_code(table, cond);
    if (single) {
        out->code[0] = single;
        out->code[1] = NULL;
        out->count = 1;
        return true;
    }
    for (size_t i = 0; table && i < table->count; i++) {
        const anvil_mir_cond_code_t *a = &table->codes[i];
        if (!reads(a, cond) || (a->outcomes & ~cond.outcomes))
            continue;
        for (size_t j = i + 1; j < table->count; j++) {
            const anvil_mir_cond_code_t *b = &table->codes[j];
            if (reads(b, cond) && !(b->outcomes & ~cond.outcomes) && (a->outcomes | b->outcomes) == cond.outcomes) {
                out->code[0] = a;
                out->code[1] = b;
                out->count = 2;
                return true;
            }
        }
    }
    return false;
}

/* anvil_mir_cond_decide, the inverse costing `inverse_cost` codes more. */
static bool decide(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, size_t inverse_cost, anvil_mir_cond_union_t *out, bool *inverted)
{
    anvil_mir_cond_union_t direct, inverse;
    bool has_direct = anvil_mir_cond_union(table, cond, &direct);
    bool has_inverse = anvil_mir_cond_union(table, anvil_mir_cond_inverse(cond), &inverse);
    if (!has_direct && !has_inverse)
        return false;
    *inverted = !has_direct || (has_inverse && inverse.count + inverse_cost < direct.count);
    *out = *inverted ? inverse : direct;
    return true;
}

bool anvil_mir_cond_decide(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, anvil_mir_cond_union_t *out, bool *inverted)
{
    return decide(table, cond, 0, out, inverted);
}

bool anvil_mir_select_plan(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, unsigned dst_arms, unsigned avoid, anvil_mir_select_plan_t *plan)
{
    anvil_mir_cond_union_t decided;
    bool inverted = avoid == 1;
    if (avoid ? !anvil_mir_cond_union(table, inverted ? anvil_mir_cond_inverse(cond) : cond, &decided)
              : !anvil_mir_cond_decide(table, cond, &decided, &inverted))
        return false;
    plan->taken = inverted ? 2 : 1;
    plan->codes[0] = decided.code[0];
    plan->codes[1] = decided.code[1];
    plan->count = decided.count;
    plan->skips = 0;
    unsigned other = 3 - plan->taken;
    if ((dst_arms & plan->taken) && !(dst_arms & other))
        plan->skips = avoid ? plan->count : plan->count - 1;
    return true;
}

/* How many codes decide `cond`, read either way round (3: none do). */
static size_t codes_needed(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond)
{
    anvil_mir_cond_union_t decided;
    bool inverted;
    return anvil_mir_cond_decide(table, cond, &decided, &inverted) ? decided.count : 3;
}

bool anvil_mir_cond_prefers_swap(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond)
{
    return codes_needed(table, anvil_mir_cond_swapped(cond)) < codes_needed(table, cond);
}

/* The branches of a union `taken` (to `to`, else to `other`); false when
 * an inverse they need is missing. */
static bool union_branches(const anvil_mir_cond_table_t *table, anvil_mir_order_t order, const anvil_mir_cond_union_t *taken, const anvil_mir_layout_t *layout,
                           anvil_mir_block_t current, anvil_mir_block_t to, anvil_mir_block_t other, anvil_mir_branch_plan_t *plan)
{
    plan->jump = ANVIL_MIR_NO_BLOCK;
    if (anvil_mir_layout_falls_into(layout, current, to)) {
        /* Into `to` past the last code's inverse to `other`. */
        const anvil_mir_cond_code_t *last = anvil_mir_cond_code_inverse(table, taken->code[taken->count - 1], order);
        if (!last)
            return false;
        plan->steps = taken->count;
        if (taken->count == 2) {
            plan->code[0] = taken->code[0];
            plan->target[0] = to;
        }
        plan->code[taken->count - 1] = last;
        plan->target[taken->count - 1] = other;
        return true;
    }
    plan->steps = taken->count;
    for (size_t i = 0; i < taken->count; i++) {
        plan->code[i] = taken->code[i];
        plan->target[i] = to;
    }
    if (!anvil_mir_layout_falls_into(layout, current, other))
        plan->jump = other;
    return true;
}

static size_t plan_cost(const anvil_mir_branch_plan_t *plan)
{
    return plan->steps + (plan->jump != ANVIL_MIR_NO_BLOCK);
}

bool anvil_mir_cond_branch_plan(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, const anvil_mir_layout_t *layout, anvil_mir_block_t current,
                                anvil_mir_block_t true_block, anvil_mir_block_t false_block, anvil_mir_branch_plan_t *plan)
{
    plan->steps = 0;
    plan->jump = ANVIL_MIR_NO_BLOCK;
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        anvil_mir_block_t to = anvil_mir_cond_always(cond) ? true_block : false_block;
        if (!anvil_mir_layout_falls_into(layout, current, to))
            plan->jump = to;
        return true;
    }
    anvil_mir_cond_union_t direct, inverse;
    anvil_mir_branch_plan_t by_direct, by_inverse;
    anvil_mir_order_t order = (anvil_mir_order_t)cond.order;
    bool has_direct = anvil_mir_cond_union(table, cond, &direct) &&
                      union_branches(table, order, &direct, layout, current, true_block, false_block, &by_direct);
    bool has_inverse = anvil_mir_cond_union(table, anvil_mir_cond_inverse(cond), &inverse) &&
                       union_branches(table, order, &inverse, layout, current, false_block, true_block, &by_inverse);
    if (!has_direct && !has_inverse)
        return false;
    *plan = has_direct && (!has_inverse || plan_cost(&by_direct) <= plan_cost(&by_inverse)) ? by_direct : by_inverse;
    return true;
}

void anvil_mir_layout_branch(const anvil_mir_layout_t *layout, anvil_mir_block_t current, anvil_mir_block_t true_block, anvil_mir_block_t false_block,
                             anvil_mir_layout_branch_t *branch)
{
    branch->inverted = anvil_mir_layout_falls_into(layout, current, true_block);
    branch->target = branch->inverted ? false_block : true_block;
    branch->jump = branch->inverted || anvil_mir_layout_falls_into(layout, current, false_block) ? ANVIL_MIR_NO_BLOCK : false_block;
}

bool anvil_mir_vector_fcmp(const anvil_mir_cond_table_t *compares, anvil_fcmp_pred_t pred, anvil_mir_vector_fcmp_t *plan)
{
    anvil_mir_cond_t cond;
    return anvil_mir_cond_of(ANVIL_MIR_OP_FCMP, pred, &cond) && anvil_mir_vector_fcmp_of(compares, cond, plan);
}

bool anvil_mir_vector_fcmp_of(const anvil_mir_cond_table_t *compares, anvil_mir_cond_t cond, anvil_mir_vector_fcmp_t *plan)
{
    plan->compares.count = 0;
    plan->constant = anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond);
    plan->invert = anvil_mir_cond_always(cond);
    if (plan->constant)
        return true;
    /* The complement is one instruction more. */
    return decide(compares, cond, 1, &plan->compares, &plan->invert);
}

/* An FP constant other than +0 and -0 (a NaN too). */
static bool fp_nonzero(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t vreg)
{
    bool zero;
    return anvil_mir_isel_fp_known(facts, vreg, &zero) && !zero;
}

/* Whether two FP vregs hold one value: the same vreg, or constants of one
 * width and bit pattern (allocation rematerializes a constant for each
 * reader). */
static bool same_fp_value(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t first, anvil_mir_vreg_t second)
{
    if (first == second)
        return true;
    uint64_t first_bits, second_bits;
    const anvil_mir_vreg_info_t *first_info = anvil_mir_get_vreg_info(facts->mir, first);
    const anvil_mir_vreg_info_t *second_info = anvil_mir_get_vreg_info(facts->mir, second);
    return first_info && second_info && first_info->size_bits == second_info->size_bits && anvil_mir_isel_fp_constant(facts, first, &first_bits) &&
           anvil_mir_isel_fp_constant(facts, second, &second_bits) && first_bits == second_bits;
}

bool anvil_mir_fp_select(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info, bool exact_zeros, anvil_mir_fp_select_t *plan)
{
    anvil_mir_instr_info_t select;
    const anvil_mir_vreg_info_t *def;
    if (info->op != ANVIL_MIR_OP_FCMP || !anvil_mir_isel_feeds_next_select(facts, index, info) || !anvil_mir_get_instr_info(facts->mir, index + 1, &select) ||
        select.num_uses != 3 || !(def = anvil_mir_get_vreg_info(facts->mir, select.def)) || def->reg_class != ANVIL_MIR_REG_FPR ||
        !anvil_mir_cond_of(ANVIL_MIR_OP_FCMP, info->imm, &plan->cond))
        return false;
    plan->select = index + 1;
    plan->x = anvil_mir_get_instr_use(facts->mir, index, 0);
    plan->y = anvil_mir_get_instr_use(facts->mir, index, 1);
    plan->yes = anvil_mir_get_instr_use(facts->mir, index + 1, 1);
    plan->no = anvil_mir_get_instr_use(facts->mir, index + 1, 2);
    plan->bound = false;
    plan->max = false;
    plan->left = plan->right = ANVIL_MIR_NO_VREG;
    /* Arms in one register: the select is a copy, and the compare, which a
     * planned select prints nowhere, still prints where the flags it raises
     * are kept. */
    int yes = anvil_mir_isel_register(facts->mir, plan->yes);
    if (anvil_mir_func_fp_environment_kept(facts->mir) && yes >= 0 && yes == anvil_mir_isel_register(facts->mir, plan->no))
        return false;
    bool yes_x = same_fp_value(facts, plan->yes, plan->x);
    bool arms = !same_fp_value(facts, plan->x, plan->y) &&
                ((yes_x && same_fp_value(facts, plan->no, plan->y)) || (same_fp_value(facts, plan->yes, plan->y) && same_fp_value(facts, plan->no, plan->x)));
    bool nonzero = arms && (fp_nonzero(facts, plan->x) || fp_nonzero(facts, plan->y));
    if (!arms || (!exact_zeros && !nonzero))
        return true;
    /* The outcomes choosing x, read without the equal one where it makes
     * no difference: x > y ? x : y and x < y ? x : y choose x on GT or LT,
     * y > x ? y : x and y < x ? y : x on GT or LT with EQ and UN. */
    uint8_t chosen = yes_x ? plan->cond.outcomes : (uint8_t)(~plan->cond.outcomes & anvil_mir_cond_all(ANVIL_MIR_ORDER_FP));
    uint8_t either = nonzero ? MIR_EQ : 0;
    uint8_t read = (uint8_t)(chosen & ~either);
    if (read == MIR_GT || read == MIR_LT) {
        plan->max = read == MIR_GT;
        plan->left = plan->x;
        plan->right = plan->y;
    } else if (read == ((MIR_GT | MIR_EQ | MIR_UN) & ~either) || read == ((MIR_LT | MIR_EQ | MIR_UN) & ~either)) {
        plan->max = (read & MIR_GT) != 0;
        plan->left = plan->y;
        plan->right = plan->x;
    } else {
        return true;
    }
    plan->bound = true;
    return true;
}

static bool arm_ready(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t arm)
{
    if (arm >= facts->num_vregs)
        return false;
    if (facts->use_count[arm] > 1)
        return true;
    switch (facts->def_op[arm]) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_FDIV:
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_FABS:
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP:
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC:
    case ANVIL_MIR_OP_SELECT:
    case ANVIL_MIR_OP_SCALAR:
    case ANVIL_MIR_OP_VECTOR:
        return false;
    default:
        return true;
    }
}

bool anvil_mir_fp_select_mask_wanted(const anvil_mir_isel_facts_t *facts, const anvil_mir_fp_select_t *plan)
{
    return arm_ready(facts, plan->yes) && arm_ready(facts, plan->no);
}

bool anvil_mir_select_temp_fits(const size_t *held, size_t index, size_t pool)
{
    return held && held[index] < pool;
}

const anvil_mir_cond_code_t *anvil_mir_fp_mask_compare(const anvil_mir_cond_table_t *table, anvil_mir_cond_t cond, bool *inverted)
{
    anvil_mir_vector_fcmp_t mask;
    if (!anvil_mir_vector_fcmp_of(table, cond, &mask) || mask.constant || mask.compares.count != 1)
        return NULL;
    *inverted = mask.invert;
    return mask.compares.code[0];
}

bool anvil_mir_vector_fcmp_emit(const anvil_mir_cond_table_t *compares, anvil_fcmp_pred_t pred, const anvil_mir_vector_fcmp_ops_t *ops, void *user)
{
    anvil_mir_vector_fcmp_t plan;
    if (!anvil_mir_vector_fcmp(compares, pred, &plan))
        return false;
    if (plan.constant) {
        ops->constant(user, plan.invert);
        return true;
    }
    /* The first of two compares into the temporary: both read the operands. */
    for (size_t i = 0; i < plan.compares.count; i++)
        ops->compare(user, plan.compares.code[i], i + 1 < plan.compares.count);
    if (plan.compares.count == 2)
        ops->or_temp(user);
    if (plan.invert)
        ops->invert(user);
    return true;
}
