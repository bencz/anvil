/* The rewrites the facts of integer values (value_facts.c) allow. */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

typedef struct {
    anvil_ctx_t *ctx;
    anvil_func_t *func;
    anvil_def_use_t uses;
    anvil_opt_cfg_t cfg;
    bool cfg_built;
    anvil_value_facts_t *facts;
} facts_pass_t;

static bool known_constant(const facts_pass_t *pass, const anvil_value_t *value)
{
    uint64_t constant;
    return value->kind != ANVIL_VAL_CONST_INT && anvil_opt_int_width(value) && anvil_opt_facts_is_constant(anvil_opt_facts_of(pass->facts, value), &constant);
}

/* Points the readers `uses` lists of instruction `index`'s result at
 * `same`. */
static void redirect_readers(const anvil_def_use_t *uses, size_t index, anvil_value_t *same)
{
    anvil_value_t *result = uses->instructions[index]->result;
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
    {
        anvil_instr_t *user = uses->instructions[uses->users[use]];
        for (size_t operand = 0; operand < user->num_operands; operand++)
            if (user->operands[operand] == result)
                user->operands[operand] = same;
    }
}

/* Points the readers of instruction `index`'s result at `same`, which is
 * not a value the constant sweep below erases (a reader it hands over
 * would not be in that value's list of readers). */
static bool replace_result(const facts_pass_t *pass, size_t index, anvil_value_t *same)
{
    if (known_constant(pass, same))
        return false;
    redirect_readers(&pass->uses, index, same);
    return true;
}

/* The truncation that `instr`, a zext or sext, extends back to its
 * source's type, or NULL. */
static const anvil_instr_t *own_truncation(const anvil_instr_t *instr)
{
    if ((instr->op != ANVIL_OP_ZEXT && instr->op != ANVIL_OP_SEXT) || instr->num_operands != 1 || !instr->result)
        return NULL;
    const anvil_value_t *narrow = instr->operands[0];
    const anvil_instr_t *trunc = narrow->kind == ANVIL_VAL_INSTR && narrow->data.instr->op == ANVIL_OP_TRUNC ? narrow->data.instr : NULL;
    return trunc && anvil_types_equal(trunc->operands[0]->type, instr->result->type) ? trunc : NULL;
}

/* Partial facts, for a value not fully known, read where the instruction
 * runs: a sign bit known zero makes a signed operation its unsigned form
 * (sar -> shr, sdiv and smod by 2^k -> shr and and; a sext stays, as the
 * loop passes read an extension matching its source's signedness, and
 * codegen preparation makes it a zext), an AND
 * clearing only bits already known zero is its operand, and so is an
 * extension of its own truncation when the bits the truncation dropped
 * (and, for sext, its sign bit) are known zero.  The constant is made
 * before anything changes. */
static bool rewrite_partial(const facts_pass_t *pass, size_t index)
{
    anvil_instr_t *instr = pass->uses.instructions[index];
    unsigned width = anvil_opt_int_width(instr->result);
    anvil_int_facts_t left = anvil_opt_facts_at(pass->facts, instr->operands[0], instr->parent);
    bool sign_zero = left.smin >= 0;
    int shift;
    switch (instr->op)
    {
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_SEXT:
    {
        const anvil_instr_t *trunc = own_truncation(instr);
        unsigned source = anvil_opt_int_width(instr->operands[0]);
        if (!trunc || !source)
            return false;
        uint64_t dropped = anvil_opt_width_mask(width) & ~anvil_opt_width_mask(instr->op == ANVIL_OP_SEXT ? source - 1 : source);
        return (anvil_opt_facts_at(pass->facts, trunc->operands[0], instr->parent).zero & dropped) == dropped &&
               replace_result(pass, index, trunc->operands[0]);
    }
    case ANVIL_OP_SAR:
        if (!sign_zero)
            return false;
        instr->op = ANVIL_OP_SHR;
        return true;
    case ANVIL_OP_SDIV:
    case ANVIL_OP_SMOD:
    {
        if (!sign_zero || instr->num_operands != 2 || !anvil_opt_power_of_two(instr->operands[1], &shift))
            return false;
        bool divide = instr->op == ANVIL_OP_SDIV;
        int64_t value = divide ? shift : (int64_t)(anvil_opt_width_mask((unsigned)shift));
        anvil_value_t *operand = anvil_opt_make_const_int(pass->ctx, instr->result->type, value);
        if (!operand)
            return false;
        instr->op = divide ? ANVIL_OP_SHR : ANVIL_OP_AND;
        instr->no_wrap = false;
        instr->operands[1] = operand;
        return true;
    }
    case ANVIL_OP_AND:
    {
        if (instr->num_operands != 2)
            return false;
        uint64_t mask = anvil_opt_width_mask(width);
        for (size_t side = 0; side < 2; side++)
        {
            const anvil_value_t *constant = instr->operands[1 - side];
            if (constant->kind != ANVIL_VAL_CONST_INT)
                continue;
            anvil_int_facts_t value = anvil_opt_facts_at(pass->facts, instr->operands[side], instr->parent);
            if (~constant->data.u & mask & ~value.zero)
                continue;
            if (replace_result(pass, index, instr->operands[side]))
                return true;
        }
        return false;
    }
    default:
        return false;
    }
}

/* A branch's or select's condition the facts decide where it is read
 * (its compare evaluated there, under the guards of that block) becomes
 * the constant: an implied check, which CFG simplification then drops. */
static bool fold_condition(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    anvil_value_t *condition = instr->operands[0];
    if (condition->kind == ANVIL_VAL_CONST_INT || condition->type->kind != ANVIL_TYPE_I1)
        return true;
    anvil_int_facts_t facts = condition->kind == ANVIL_VAL_INSTR ? anvil_opt_facts_evaluate_at(pass->facts, condition->data.instr, instr->parent)
                                                                 : anvil_opt_facts_at(pass->facts, condition, instr->parent);
    uint64_t value;
    if (!anvil_opt_facts_is_constant(facts, &value))
        return true;
    anvil_value_t *constant = anvil_const_i1(pass->ctx, value != 0);
    if (!constant)
        return false;
    instr->operands[0] = constant;
    *changed = true;
    return true;
}

/* `value` as `type`, an integer type no wider: a constant made in it, or
 * a truncation (*made) to place before its reader; NULL when out of
 * memory. */
static anvil_value_t *narrowed(const facts_pass_t *pass, anvil_value_t *value, anvil_type_t *type, anvil_instr_t **made)
{
    *made = NULL;
    if (value->kind == ANVIL_VAL_CONST_INT)
        return anvil_opt_make_const_int(pass->ctx, type, (int64_t)value->data.u);
    anvil_op_t op = anvil_opt_int_width(value) == anvil_type_bit_width(type) ? ANVIL_OP_BITCAST : ANVIL_OP_TRUNC;
    *made = anvil_opt_make_instr(pass->ctx, op, type, value, NULL, "narrow");
    return *made ? (*made)->result : NULL;
}

/* Rewrites `instr` in place as unary `op` of `operand` (its readers keep
 * reading it), after the instructions `before` (NULL entries skipped). */
static void commit_in_place(anvil_instr_t *instr, anvil_op_t op, anvil_value_t *operand, anvil_instr_t **before, size_t count)
{
    for (size_t k = 0; k < count; k++)
        if (before[k])
            anvil_opt_insert_before(instr, before[k]);
    instr->op = op;
    instr->no_wrap = false;
    instr->operands[0] = operand;
    instr->num_operands = 1;
}

/* A signed division or remainder of a dividend known non-negative by a
 * positive constant is the unsigned one (the integer type's bits are the
 * same), which divides by a constant without the sign fix-ups: the
 * instruction becomes the cast back of an unsigned operation on the
 * operands cast. */
static bool unsigned_division(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    unsigned width = anvil_opt_int_width(instr->result);
    const anvil_value_t *divisor = instr->operands[1];
    if (divisor->kind != ANVIL_VAL_CONST_INT || anvil_opt_sign_extend(divisor->data.u, width) <= 0 ||
        anvil_opt_facts_at(pass->facts, instr->operands[0], instr->parent).smin < 0)
        return true;
    anvil_type_t *type = anvil_type_int_of_width(pass->ctx, width, false);
    if (!type)
        return true;
    bool divide = instr->op == ANVIL_OP_SDIV;
    anvil_instr_t *cast = anvil_opt_make_instr(pass->ctx, ANVIL_OP_BITCAST, type, instr->operands[0], NULL, "unsigned");
    anvil_value_t *constant = anvil_opt_make_const_int(pass->ctx, type, (int64_t)divisor->data.u);
    anvil_instr_t *operation =
        cast ? anvil_opt_make_binary(pass->ctx, divide ? ANVIL_OP_UDIV : ANVIL_OP_UMOD, type, cast->result, constant, divide ? "quotient" : "remainder") : NULL;
    if (!operation)
        return false;
    operation->no_wrap = instr->no_wrap;
    anvil_instr_t *before[] = { cast, operation };
    commit_in_place(instr, ANVIL_OP_BITCAST, operation->result, before, 2);
    *changed = true;
    return true;
}

/* An add, sub or mul whose exact result the facts of its operands, where
 * it runs, keep in its type's range is no-wrap. */
static void infer_no_wrap(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    unsigned width = anvil_opt_int_width(instr->result);
    if (instr->no_wrap || width < 2 || instr->num_operands != 2)
        return;
    anvil_int_facts_t left = anvil_opt_facts_at(pass->facts, instr->operands[0], instr->parent);
    anvil_int_facts_t right = anvil_opt_facts_at(pass->facts, instr->operands[1], instr->parent);
    if (!anvil_opt_facts_exact(instr->op, left, right, width, !anvil_type_is_signed(instr->result->type)))
        return;
    instr->no_wrap = true;
    *changed = true;
}

/* The integer type of the target's word, signed or not, that both facts
 * fit (NULL: none, or `width` no wider than the word). */
static anvil_type_t *word_type_fitting(const facts_pass_t *pass, unsigned width, anvil_int_facts_t left, anvil_int_facts_t right, bool is_signed)
{
    unsigned word = anvil_opt_word_bits(pass->ctx);
    if (!word || width <= word)
        return NULL;
    if (is_signed)
    {
        int64_t lowest, highest;
        anvil_opt_int_limits(word, false, &lowest, &highest);
        bool fits = left.smin >= lowest && left.smax <= highest && right.smin >= lowest && right.smax <= highest;
        return fits ? anvil_type_int_of_width(pass->ctx, word, true) : NULL;
    }
    uint64_t mask = anvil_opt_width_mask(word);
    return left.umax <= mask && right.umax <= mask ? anvil_type_int_of_width(pass->ctx, word, false) : NULL;
}

/* Operations wider than the target's word (register pairs, run-time
 * calls for division) on values that fit the word: a compare of both
 * truncated; a division, remainder or a multiply whose product fits
 * done in the word and extended. */
static bool narrow_to_word(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    if (instr->num_operands != 2 || !anvil_opt_int_width(instr->operands[0]) || !anvil_opt_int_width(instr->operands[1]))
        return true;
    unsigned width = anvil_opt_int_width(instr->operands[0]);
    anvil_int_facts_t left = anvil_opt_facts_at(pass->facts, instr->operands[0], instr->parent);
    anvil_int_facts_t right = anvil_opt_facts_at(pass->facts, instr->operands[1], instr->parent);
    bool is_signed = anvil_type_is_signed(instr->operands[0]->type);
    bool compare = anvil_op_is_compare(instr->op);
    bool equality = instr->op == ANVIL_OP_CMP_EQ || instr->op == ANVIL_OP_CMP_NE;
    anvil_type_t *type = word_type_fitting(pass, width, left, right, is_signed);
    if (!type && equality)
        type = word_type_fitting(pass, width, left, right, !is_signed);
    if (!type)
        return true;
    unsigned word = anvil_type_bit_width(type);
    if ((instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_SMOD) && left.smin <= anvil_opt_sign_extend(anvil_opt_sign_bit(word), word) &&
        right.smin <= -1 && right.smax >= -1)
        return true;
    if (instr->op == ANVIL_OP_MUL && !anvil_opt_facts_exact(ANVIL_OP_MUL, left, right, word, !is_signed))
        return true;
    anvil_instr_t *truncations[2];
    anvil_value_t *first = narrowed(pass, instr->operands[0], type, &truncations[0]);
    anvil_value_t *second = first ? narrowed(pass, instr->operands[1], type, &truncations[1]) : NULL;
    if (!second)
        return false;
    if (compare)
    {
        for (size_t k = 0; k < 2; k++)
            if (truncations[k])
                anvil_opt_insert_before(instr, truncations[k]);
        instr->operands[0] = first;
        instr->operands[1] = second;
        *changed = true;
        return true;
    }
    anvil_instr_t *operation = anvil_opt_make_binary(pass->ctx, instr->op, type, first, second, "narrow");
    if (!operation)
        return false;
    operation->no_wrap = instr->op == ANVIL_OP_MUL || instr->no_wrap;
    anvil_instr_t *before[] = { truncations[0], truncations[1], operation };
    commit_in_place(instr, is_signed ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT, operation->result, before, 3);
    *changed = true;
    return true;
}

/* Whether switch `term`'s case `left` has a value below case `right`'s,
 * ordered in the selector's signedness. */
static bool case_below(const anvil_instr_t *term, size_t left, size_t right)
{
    unsigned width = anvil_opt_int_width(term->operands[0]);
    uint64_t a = term->operands[left + 1]->data.u, b = term->operands[right + 1]->data.u;
    if (anvil_type_is_signed(term->operands[0]->type))
        return anvil_opt_sign_extend(a, width) < anvil_opt_sign_extend(b, width);
    return a < b;
}

/* The case of switch `term` to take as its default where the selector is
 * always one of its cases (the facts on the default edge are empty, as
 * for `switch (x & 7)` over every value), so that no compare tests the
 * range: a case inside the cases' range (a switch table then keeps its
 * span), of the block the most cases reach, the first such; SIZE_MAX for
 * none. */
static size_t default_case(const facts_pass_t *pass, const anvil_instr_t *term)
{
    if (term->op != ANVIL_OP_SWITCH || term->num_switch_cases < 2 || !term->true_block || !term->parent)
        return SIZE_MAX;
    for (size_t index = 0; index < term->num_switch_cases; index++)
        if (term->switch_blocks[index] == term->true_block)
            return SIZE_MAX;
    anvil_int_facts_t facts = anvil_opt_facts_on_edge(pass->facts, term->operands[0], term->parent, term->true_block);
    if (facts.umin <= facts.umax)
        return SIZE_MAX;
    size_t lowest = 0, highest = 0;
    for (size_t index = 1; index < term->num_switch_cases; index++)
    {
        lowest = case_below(term, index, lowest) ? index : lowest;
        highest = case_below(term, highest, index) ? index : highest;
    }
    size_t chosen = SIZE_MAX, chosen_count = 0;
    bool chosen_inside = false;
    for (size_t index = 0; index < term->num_switch_cases; index++)
    {
        bool inside = index != lowest && index != highest;
        size_t count = 0;
        for (size_t other = 0; other < term->num_switch_cases; other++)
            count += term->switch_blocks[other] == term->switch_blocks[index];
        if (chosen == SIZE_MAX || (inside && !chosen_inside) || (inside == chosen_inside && count > chosen_count))
        {
            chosen = index;
            chosen_count = count;
            chosen_inside = inside;
        }
    }
    return chosen;
}

/* Rewrites switch `term` to take case `chosen`'s block as its default: its
 * cases to that block go, and so does the edge to the old default. */
static void take_default(anvil_instr_t *term, size_t chosen)
{
    anvil_block_t *target = term->switch_blocks[chosen];
    anvil_block_t *fallback = term->true_block;
    size_t kept = 0;
    for (size_t index = 0; index < term->num_switch_cases; index++)
        if (term->switch_blocks[index] != target)
        {
            term->operands[kept + 1] = term->operands[index + 1];
            term->switch_blocks[kept] = term->switch_blocks[index];
            kept++;
        }
    term->num_switch_cases = kept;
    term->num_operands = kept + 1;
    term->true_block = target;
    for (anvil_instr_t *phi = fallback->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
        anvil_opt_phi_remove_incoming(phi, term->parent);
}

/* Gives every switch whose default edge cannot be taken a case as its
 * default, then removes the blocks that leaves unreachable (their PHI
 * entries in the blocks they reach first), walking the CFG built before
 * the change without the dropped default edges.  Everything it needs is
 * allocated before the first change, which anvil_func_remove_unreachable_blocks
 * does not do (the verifier rejects an unreachable block). */
static bool defaults_from_cases(facts_pass_t *pass, bool *changed)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t count = cfg->count;
    bool any = false;
    for (anvil_block_t *block = pass->func->blocks; block && !any; block = block->next)
        any = block->last && default_case(pass, block->last) != SIZE_MAX;
    if (!any)
        return true;
    bool *reached = anvil_ctx_calloc(pass->ctx, count ? count : 1, sizeof(*reached));
    size_t *dropped = anvil_ctx_malloc(pass->ctx, (count ? count : 1) * sizeof(*dropped));
    size_t *stack = anvil_ctx_malloc(pass->ctx, (count ? count : 1) * sizeof(*stack));
    if (!reached || !dropped || !stack)
    {
        free(reached);
        free(dropped);
        free(stack);
        return false;
    }
    for (size_t index = 0; index < count; index++)
        dropped[index] = SIZE_MAX;
    for (anvil_block_t *block = pass->func->blocks; block; block = block->next)
    {
        size_t chosen = block->last ? default_case(pass, block->last) : SIZE_MAX;
        size_t index = anvil_opt_cfg_index(cfg, block);
        if (chosen == SIZE_MAX || index >= count)
            continue;
        dropped[index] = anvil_opt_cfg_index(cfg, block->last->true_block);
        take_default(block->last, chosen);
    }
    *changed = true;
    size_t depth = 0;
    if (cfg->entry < count)
    {
        reached[cfg->entry] = true;
        stack[depth++] = cfg->entry;
    }
    while (depth)
    {
        size_t block = stack[--depth];
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
        {
            size_t target = cfg->successors[edge];
            if (target != dropped[block] && !reached[target])
            {
                reached[target] = true;
                stack[depth++] = target;
            }
        }
    }
    for (size_t block = 0; block < count; block++)
    {
        if (reached[block] || block == cfg->entry)
            continue;
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
            for (anvil_instr_t *phi = cfg->blocks[cfg->successors[edge]]->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
                anvil_opt_phi_remove_incoming(phi, cfg->blocks[block]);
    }
    for (size_t block = 0; block < count; block++)
        if (!reached[block] && block != cfg->entry)
            anvil_func_unlink_block(pass->func, cfg->blocks[block]);
    free(reached);
    free(dropped);
    free(stack);
    return true;
}

/* Whether `value`, an operand of an operation narrowed to `narrow` bits,
 * narrows for nothing: a constant, or an extension from at most that
 * width. */
static bool free_to_narrow(const anvil_value_t *value, unsigned narrow)
{
    if (value->kind == ANVIL_VAL_CONST_INT)
        return true;
    const anvil_instr_t *def = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    return def && (def->op == ANVIL_OP_ZEXT || def->op == ANVIL_OP_SEXT) && def->num_operands == 1 && anvil_opt_int_width(def->operands[0]) &&
           anvil_opt_int_width(def->operands[0]) <= narrow;
}

/* Operand `value` of an operation narrowed to `type`: an extension's
 * source (cast, or extended to `type` when narrower), else what
 * `narrowed` makes. */
static anvil_value_t *narrow_operand(const facts_pass_t *pass, anvil_value_t *value, anvil_type_t *type, anvil_instr_t **made)
{
    *made = NULL;
    unsigned narrow = anvil_type_bit_width(type);
    if (value->kind == ANVIL_VAL_CONST_INT || !free_to_narrow(value, narrow))
        return narrowed(pass, value, type, made);
    const anvil_instr_t *def = value->data.instr;
    anvil_value_t *source = def->operands[0];
    if (anvil_types_equal(source->type, type))
        return source;
    anvil_op_t op = anvil_opt_int_width(source) == narrow ? ANVIL_OP_BITCAST : def->op;
    *made = anvil_opt_make_instr(pass->ctx, op, type, source, NULL, "narrow");
    return *made ? (*made)->result : NULL;
}

/* ((x >> k) & m) << k, the shift right logical or arithmetic, is
 * x & (m << k) (the bits of m shifted past the width drop); (x >> k) << k,
 * with no mask, is x with its low k bits cleared. */
static bool mask_in_place(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    unsigned width = anvil_opt_int_width(instr->result);
    const anvil_value_t *count = instr->operands[1];
    if (!width || count->kind != ANVIL_VAL_CONST_INT || count->data.u == 0 || count->data.u >= width)
        return true;
    unsigned shift = (unsigned)count->data.u;
    const anvil_value_t *shifted = instr->operands[0];
    uint64_t bits = anvil_opt_width_mask(width - shift);
    const anvil_instr_t *mask = shifted->kind == ANVIL_VAL_INSTR ? shifted->data.instr : NULL;
    if (mask && mask->op == ANVIL_OP_AND && mask->operands[1]->kind == ANVIL_VAL_CONST_INT) {
        bits = mask->operands[1]->data.u & anvil_opt_width_mask(width);
        shifted = mask->operands[0];
    }
    const anvil_instr_t *right = shifted->kind == ANVIL_VAL_INSTR ? shifted->data.instr : NULL;
    if (!right || (right->op != ANVIL_OP_SHR && right->op != ANVIL_OP_SAR) || right->operands[1]->kind != ANVIL_VAL_CONST_INT ||
        right->operands[1]->data.u != shift)
        return true;
    anvil_value_t *constant = anvil_opt_make_const_int(pass->ctx, instr->result->type, (int64_t)((bits << shift) & anvil_opt_width_mask(width)));
    if (!constant)
        return false;
    instr->op = ANVIL_OP_AND;
    instr->operands[0] = right->operands[0];
    instr->operands[1] = constant;
    instr->no_wrap = false;
    *changed = true;
    return true;
}

/* The rewrites that read facts where an instruction runs. */
static bool rewrite_in_place(const facts_pass_t *pass, anvil_instr_t *instr, bool *changed)
{
    if ((instr->op == ANVIL_OP_BR_COND || instr->op == ANVIL_OP_SELECT) && instr->num_operands)
        return fold_condition(pass, instr, changed);
    if (!instr->result || !anvil_opt_int_width(instr->result))
        return true;
    switch (instr->op)
    {
    case ANVIL_OP_SDIV:
    case ANVIL_OP_SMOD:
        if (!narrow_to_word(pass, instr, changed))
            return false;
        return instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_SMOD ? unsigned_division(pass, instr, changed) : true;
    case ANVIL_OP_UDIV:
    case ANVIL_OP_UMOD:
    case ANVIL_OP_CMP_EQ:
    case ANVIL_OP_CMP_NE:
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_LE:
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_ULT:
    case ANVIL_OP_CMP_ULE:
    case ANVIL_OP_CMP_UGT:
    case ANVIL_OP_CMP_UGE:
        return narrow_to_word(pass, instr, changed);
    case ANVIL_OP_MUL:
        infer_no_wrap(pass, instr, changed);
        return narrow_to_word(pass, instr, changed);
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
        infer_no_wrap(pass, instr, changed);
        return true;
    case ANVIL_OP_SHL:
        return instr->num_operands != 2 || mask_in_place(pass, instr, changed);
    default:
        return true;
    }
}

/* Replaces each value whose facts are one constant by that constant. */
static bool fold_constants(facts_pass_t *pass, bool *changed)
{
    for (size_t index = 0; index < pass->uses.count; index++)
    {
        anvil_instr_t *instr = pass->uses.instructions[index];
        uint64_t value;
        if (!instr->result || !anvil_opt_int_width(instr->result) || !instr->parent || !anvil_opt_facts_is_constant(anvil_opt_facts_of(pass->facts, instr->result), &value))
            continue;
        anvil_value_t *constant = anvil_opt_int_width(instr->result) == 1 ? anvil_const_i1(pass->ctx, value != 0)
                                                                          : anvil_opt_make_const_int(pass->ctx, instr->result->type, (int64_t)value);
        if (!constant)
            return false;
        redirect_readers(&pass->uses, index, constant);
        anvil_opt_erase_instr(instr);
        *changed = true;
    }
    return true;
}

/* `value`'s magnitude as a signed integer of `width` bits. */
static uint64_t magnitude(uint64_t value, unsigned width)
{
    return anvil_opt_magnitude(anvil_opt_sign_extend(value, width));
}

/* The constant for operand 1 of `instr` (an AND, OR, XOR, ADD, SUB or MUL
 * of `width` bits, its constant `constant`) whose readers observe the
 * `kept` bits.  The candidates agree with it on every kept bit: for a
 * bitwise operation the other bits clear or set, for an add, sub or mul
 * every bit up to the highest kept one, that low part zero- or
 * sign-extended.  One the target takes as an immediate
 * (anvil_ctx_operation_immediate) beats one it does not, then the
 * smaller magnitude wins; `constant` stays unless a candidate beats it. */
static uint64_t smallest_constant(const facts_pass_t *pass, const anvil_instr_t *instr, uint64_t constant, uint64_t kept, unsigned width)
{
    uint64_t all = anvil_opt_width_mask(width);
    uint64_t candidates[2];
    if (instr->op == ANVIL_OP_ADD || instr->op == ANVIL_OP_SUB || instr->op == ANVIL_OP_MUL)
    {
        unsigned bits = anvil_bit_length(kept & all);
        uint64_t low = constant & anvil_opt_width_mask(bits);
        candidates[0] = low;
        candidates[1] = bits ? (uint64_t)anvil_opt_sign_extend(low, bits) & all : 0;
    }
    else
    {
        candidates[0] = constant & kept & all;
        candidates[1] = (constant | ~kept) & all;
    }
    uint64_t best = constant & all;
    bool best_immediate = anvil_ctx_operation_immediate(pass->ctx, instr->op, anvil_opt_sign_extend(best, width), width);
    for (size_t k = 0; k < 2; k++)
    {
        bool immediate = anvil_ctx_operation_immediate(pass->ctx, instr->op, anvil_opt_sign_extend(candidates[k], width), width);
        if ((immediate && !best_immediate) || (immediate == best_immediate && magnitude(candidates[k], width) < magnitude(best, width)))
        {
            best = candidates[k];
            best_immediate = immediate;
        }
    }
    return best;
}

/* Redirects the readers of instruction `index` to `same`, whose demanded
 * bits grow by theirs.  `same` and those readers are `pinned` until the
 * facts are solved again: `same` has new readers, and each reader a new
 * operand whose facts may differ from the old one's where it reads them. */
static void redirect_to(const anvil_def_use_t *uses, size_t index, anvil_value_t *same, bool *pinned)
{
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
        pinned[uses->users[use]] = true;
    redirect_readers(uses, index, same);
    size_t target = anvil_def_use_definition(uses, same);
    if (target != SIZE_MAX)
        pinned[target] = true;
}

/* An AND, OR or XOR that changes no bit its readers observe, or an
 * extension of a truncation back to the source's type whose readers
 * observe none of the bits the truncation dropped, is the value it
 * reads: its readers read that value instead.  Values change only in bits
 * no reader observes, and every fact a redirect or the demand relies on
 * is at a bit its value's readers observe (anvil_opt_demanded_bits), so
 * the facts still hold where they are read.  A value readers were
 * redirected to, and a reader given a new operand, is not redirected in
 * turn until the facts are solved again: the new operand's facts were
 * solved for other readers, so a bit they leave unobserved may differ
 * (`((u & ~8) | 1 | 8) & ~8` would lose its mask). */
static bool redirect_undemanded(const facts_pass_t *pass, const anvil_def_use_t *uses, const anvil_demanded_bits_t *demanded, size_t index,
                                bool *pinned)
{
    anvil_instr_t *instr = uses->instructions[index];
    if (pinned[index] || !instr->parent || !instr->result || !anvil_opt_int_width(instr->result) || uses->use_offsets[index] == uses->use_offsets[index + 1])
        return false;
    uint64_t observed = anvil_opt_demanded(demanded, instr->result);
    const anvil_instr_t *trunc = own_truncation(instr);
    if (trunc)
    {
        if (observed & ~anvil_opt_width_mask(anvil_opt_int_width(instr->operands[0])))
            return false;
        redirect_to(uses, index, trunc->operands[0], pinned);
        return true;
    }
    if ((instr->op != ANVIL_OP_AND && instr->op != ANVIL_OP_OR && instr->op != ANVIL_OP_XOR) || instr->num_operands != 2)
        return false;
    for (size_t side = 0; side < 2; side++)
    {
        anvil_int_facts_t kept = anvil_opt_facts_of(pass->facts, instr->operands[side]);
        anvil_int_facts_t other = anvil_opt_facts_of(pass->facts, instr->operands[1 - side]);
        uint64_t changes = instr->op == ANVIL_OP_AND ? ~other.one & ~kept.zero : instr->op == ANVIL_OP_OR ? ~other.zero & ~kept.one : ~other.zero;
        if (observed & changes)
            continue;
        redirect_to(uses, index, instr->operands[side], pinned);
        return true;
    }
    return false;
}

/* Rewrites that change bits of a value no reader observes: a SEXT whose
 * sign copies nothing reads is a ZEXT, and a constant operand of an AND,
 * OR, XOR, ADD, SUB or MUL takes its best form with the same observed
 * bits (`(x & 0x7ffff) * K & 0xfffff` multiplies by K modulo 2^20).  The
 * operands' demanded bits stay as they were, so these compose. */
static bool change_undemanded(const facts_pass_t *pass, const anvil_def_use_t *uses, const anvil_demanded_bits_t *demanded, size_t index, bool *changed)
{
    anvil_instr_t *instr = uses->instructions[index];
    if (!instr->parent || !instr->result || !anvil_opt_int_width(instr->result))
        return true;
    unsigned width = anvil_opt_int_width(instr->result);
    uint64_t observed = anvil_opt_demanded(demanded, instr->result);
    if (instr->op == ANVIL_OP_SEXT && instr->num_operands == 1 && anvil_opt_int_width(instr->operands[0]) &&
        !(observed & ~anvil_opt_width_mask(anvil_opt_int_width(instr->operands[0]))))
    {
        instr->op = ANVIL_OP_ZEXT;
        *changed = true;
        return true;
    }
    bool bitwise = instr->op == ANVIL_OP_AND || instr->op == ANVIL_OP_OR || instr->op == ANVIL_OP_XOR;
    bool arithmetic = instr->op == ANVIL_OP_ADD || instr->op == ANVIL_OP_SUB || instr->op == ANVIL_OP_MUL;
    anvil_value_t *constant = instr->num_operands == 2 ? instr->operands[1] : NULL;
    if ((!bitwise && !arithmetic) || !constant || constant->kind != ANVIL_VAL_CONST_INT || !observed)
        return true;
    uint64_t smallest = smallest_constant(pass, instr, constant->data.u, observed, width);
    if (smallest == (constant->data.u & anvil_opt_width_mask(width)))
        return true;
    anvil_value_t *replacement = anvil_opt_make_const_int(pass->ctx, instr->result->type, (int64_t)smallest);
    if (!replacement)
        return false;
    instr->operands[1] = replacement;
    instr->no_wrap = false;
    *changed = true;
    return true;
}

/* The demanded-bits rewrites, on the IR as the rewrites above left it and
 * the facts solved before them: the redirects, or when there are none,
 * the changes (the next run of the pass takes the rest, on facts solved
 * again). */
static bool rewrite_by_demand(const facts_pass_t *pass, bool *changed)
{
    anvil_def_use_t uses;
    if (!anvil_def_use_build(pass->func, &uses))
        return false;
    anvil_demanded_bits_t *demanded = anvil_opt_demanded_bits(pass->func, &uses, pass->facts);
    bool *pinned = demanded ? anvil_ctx_calloc(pass->ctx, uses.count ? uses.count : 1, sizeof(*pinned)) : NULL;
    bool ok = pinned != NULL;
    bool redirected = false;
    for (size_t index = 0; ok && index < uses.count; index++)
        redirected |= redirect_undemanded(pass, &uses, demanded, index, pinned);
    for (size_t index = 0; ok && !redirected && index < uses.count; index++)
        ok = change_undemanded(pass, &uses, demanded, index, changed);
    free(pinned);
    anvil_opt_demanded_bits_destroy(demanded);
    anvil_def_use_destroy(&uses);
    *changed |= redirected;
    return ok;
}

enum { WEB_LIMIT = 32 };

/* Operations of one wide integer type that compute in a narrow one
 * (narrow_webs): PHIs and operations whose low result bits read only
 * their operands' low bits, `narrow` their counterparts. */
typedef struct {
    anvil_instr_t *members[WEB_LIMIT];
    anvil_instr_t *narrow[WEB_LIMIT];
    size_t count;
} narrow_web_t;

static size_t web_index(const narrow_web_t *web, const anvil_value_t *value)
{
    for (size_t k = 0; value && value->kind == ANVIL_VAL_INSTR && k < web->count; k++)
        if (web->members[k] && web->members[k]->result == value)
            return k;
    return SIZE_MAX;
}

/* Whether `value` may join a web of `wide` values narrowed to `narrow`
 * bits: a PHI, or an add, sub, mul, and, or, xor or a shift left by a
 * constant below `narrow`, that the def-use lists. */
static bool web_operation(const anvil_def_use_t *uses, const anvil_value_t *value, const anvil_type_t *wide, unsigned narrow)
{
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!instr || !instr->parent || !anvil_types_equal(value->type, wide) || anvil_def_use_definition(uses, value) == SIZE_MAX)
        return false;
    if (instr->op == ANVIL_OP_PHI)
        return instr->num_phi_incoming > 0;
    if (instr->num_operands != 2 || !anvil_opt_low_bits_from_low(instr->op))
        return false;
    return instr->op != ANVIL_OP_SHL || (instr->operands[1]->kind == ANVIL_VAL_CONST_INT && instr->operands[1]->data.u < narrow);
}

/* The web of `root` narrowed to `narrow` bits: the operations it reads
 * through web operations, less every one read by anything but a member or
 * a truncation to at most `narrow` bits (and the members that read it,
 * which still read it wide).  False when `root` leaves the web or the web
 * passes WEB_LIMIT. */
static bool collect_web(const anvil_def_use_t *uses, narrow_web_t *web, anvil_instr_t *root, unsigned narrow)
{
    const anvil_type_t *wide = root->result->type;
    web->count = 0;
    web->members[web->count++] = root;
    for (size_t k = 0; k < web->count; k++)
        for (size_t operand = 0; operand < web->members[k]->num_operands; operand++)
        {
            anvil_value_t *value = web->members[k]->operands[operand];
            if (!web_operation(uses, value, wide, narrow) || web_index(web, value) != SIZE_MAX)
                continue;
            if (web->count == WEB_LIMIT)
                return false;
            web->members[web->count++] = value->data.instr;
        }
    for (bool dropped = true; dropped;)
    {
        dropped = false;
        for (size_t k = 0; k < web->count; k++)
        {
            if (!web->members[k])
                continue;
            size_t index = anvil_def_use_definition(uses, web->members[k]->result);
            for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
            {
                const anvil_instr_t *user = uses->instructions[uses->users[use]];
                bool kept = (user->result && web_index(web, user->result) != SIZE_MAX) ||
                            (user->op == ANVIL_OP_TRUNC && anvil_opt_int_width(user->result) <= narrow);
                if (!kept)
                {
                    web->members[k] = NULL;
                    dropped = true;
                    break;
                }
            }
        }
    }
    if (!web->members[0])
        return false;
    size_t kept = 0;
    for (size_t k = 0; k < web->count; k++)
        if (web->members[k])
            web->members[kept++] = web->members[k];
    web->count = kept;
    return true;
}

/* Whether narrowing `web` to `type` pays: always where its wide type is a
 * register pair and `type` is not, otherwise when it reads an extension
 * from outside (which it then reads unextended) and every other operand
 * from outside narrows for nothing, but for no more operands than it narrows operations
 * (a PHI pays none).  Within the word an operation costs the same at
 * either width, so a web dropping no extension gains nothing, and may
 * split what a target folds (a wide shift read by a narrowed add). */
static bool web_pays(const facts_pass_t *pass, const narrow_web_t *web, anvil_type_t *type)
{
    anvil_type_t *wide = web->members[0]->result->type;
    if (anvil_opt_wider_than_word(pass->ctx, wide) && !anvil_opt_wider_than_word(pass->ctx, type))
        return true;
    size_t operations = 0, costly = 0, extensions = 0;
    for (size_t k = 0; k < web->count; k++)
    {
        operations += web->members[k]->op != ANVIL_OP_PHI;
        for (size_t operand = 0; operand < web->members[k]->num_operands; operand++)
        {
            const anvil_value_t *value = web->members[k]->operands[operand];
            if (web_index(web, value) != SIZE_MAX)
                continue;
            if (!free_to_narrow(value, anvil_type_bit_width(type)))
                costly++;
            else if (value->kind != ANVIL_VAL_CONST_INT)
                extensions++;
        }
    }
    return extensions > 0 && costly <= operations;
}

/* Whether narrowing `web` to `type` would erase an instruction `kept`
 * marks: its members, and the truncations to `type` reading them. */
static bool web_erases(const anvil_def_use_t *uses, const narrow_web_t *web, const anvil_type_t *type, const bool *kept)
{
    for (size_t k = 0; k < web->count; k++)
    {
        size_t index = anvil_def_use_definition(uses, web->members[k]->result);
        if (kept[index])
            return true;
        for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
        {
            const anvil_instr_t *user = uses->instructions[uses->users[use]];
            if (user->op == ANVIL_OP_TRUNC && user->parent && anvil_types_equal(user->result->type, type) && kept[uses->users[use]])
                return true;
        }
    }
    return false;
}

/* Narrows `web` to `type`: every member made in `type` beside the wide
 * one, its operands from outside narrowed (a PHI's at the end of the
 * incoming block), the truncations reading it replaced (or reading its
 * narrow counterpart, when narrower), the wide members erased.  Everything
 * is allocated before the first change.  The instructions the narrowed
 * operands read are marked in `kept`: the def-use does not list the
 * readers this makes, so a later web must not erase them. */
static bool narrow_web(const facts_pass_t *pass, const anvil_def_use_t *uses, narrow_web_t *web, anvil_type_t *type, bool *kept)
{
    size_t slots = 0;
    for (size_t k = 0; k < web->count; k++)
        slots += web->members[k]->num_operands;
    anvil_value_t **values = anvil_ctx_calloc(pass->ctx, slots, sizeof(*values));
    anvil_instr_t **made = anvil_ctx_calloc(pass->ctx, slots, sizeof(*made));
    bool ok = values && made;
    for (size_t k = 0, slot = 0; ok && k < web->count; k++)
    {
        anvil_instr_t *member = web->members[k];
        web->narrow[k] = member->op == ANVIL_OP_PHI ? anvil_opt_make_phi(pass->ctx, type, member->num_phi_incoming, member->result->name)
                                                     : anvil_opt_make_instr(pass->ctx, member->op, type, member->operands[0], member->operands[1], member->result->name);
        ok = web->narrow[k] != NULL;
        for (size_t operand = 0; ok && operand < member->num_operands; operand++, slot++)
            if (web_index(web, member->operands[operand]) == SIZE_MAX)
                ok = (values[slot] = narrow_operand(pass, member->operands[operand], type, &made[slot])) != NULL;
    }
    if (!ok)
    {
        free(values);
        free(made);
        return false;
    }
    for (size_t k = 0, slot = 0; k < web->count; k++)
    {
        anvil_instr_t *member = web->members[k], *narrow = web->narrow[k];
        anvil_opt_insert_before(member, narrow);
        for (size_t operand = 0; operand < member->num_operands; operand++, slot++)
        {
            size_t inside = web_index(web, member->operands[operand]);
            anvil_value_t *value = inside != SIZE_MAX ? web->narrow[inside]->result : values[slot];
            if (made[slot])
            {
                anvil_opt_insert_before(member->op == ANVIL_OP_PHI ? member->phi_blocks[operand]->last : narrow, made[slot]);
                size_t read = anvil_def_use_definition(uses, made[slot]->operands[0]);
                if (read != SIZE_MAX)
                    kept[read] = true;
            }
            if (member->op == ANVIL_OP_PHI)
                anvil_opt_phi_append(narrow, value, member->phi_blocks[operand]);
            else
                narrow->operands[operand] = value;
        }
    }
    for (size_t k = 0; k < web->count; k++)
    {
        size_t index = anvil_def_use_definition(uses, web->members[k]->result);
        for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
        {
            size_t reader = uses->users[use];
            anvil_instr_t *user = uses->instructions[reader];
            if (user->op != ANVIL_OP_TRUNC || !user->parent)
                continue;
            if (anvil_types_equal(user->result->type, type))
            {
                redirect_readers(uses, reader, web->narrow[k]->result);
                anvil_opt_erase_instr(user);
                continue;
            }
            /* A truncation's exact flag means nothing on the bitcast it
             * becomes (the verifier refuses it there). */
            if (anvil_opt_int_width(user->result) == anvil_type_bit_width(type)) {
                user->op = ANVIL_OP_BITCAST;
                user->no_wrap = false;
            }
            user->operands[0] = web->narrow[k]->result;
        }
    }
    for (size_t k = 0; k < web->count; k++)
        anvil_opt_erase_instr(web->members[k]);
    free(values);
    free(made);
    return true;
}

/* Operations whose results only truncations read compute in the narrow
 * type: trunc(a op b) for an add, sub, mul, and, or, xor or a shift left
 * by a constant, through further such operations and PHIs (a loop's or a
 * join's), is the operations in the narrow type, the low bits of their
 * results reading the low bits of their operands only.  Each web is
 * rooted at the operand of a truncation to an integer type wider than
 * i1, and narrowed where web_pays. */
static bool narrow_webs(const facts_pass_t *pass, bool *changed)
{
    anvil_def_use_t uses;
    if (!anvil_def_use_build(pass->func, &uses))
        return false;
    bool *kept = anvil_ctx_calloc(pass->ctx, uses.count ? uses.count : 1, sizeof(*kept));
    if (!kept)
    {
        anvil_def_use_destroy(&uses);
        return false;
    }
    narrow_web_t web;
    bool ok = true;
    for (size_t index = 0; ok && index < uses.count; index++)
    {
        anvil_instr_t *trunc = uses.instructions[index];
        if (!trunc->parent || trunc->op != ANVIL_OP_TRUNC || trunc->num_operands != 1 || !anvil_opt_int_width(trunc->result) ||
            trunc->result->type->kind == ANVIL_TYPE_I1)
            continue;
        anvil_type_t *type = trunc->result->type;
        unsigned narrow = anvil_type_bit_width(type);
        anvil_value_t *wide = trunc->operands[0];
        if (!web_operation(&uses, wide, wide->type, narrow) || !collect_web(&uses, &web, wide->data.instr, narrow) || !web_pays(pass, &web, type) ||
            web_erases(&uses, &web, type, kept))
            continue;
        ok = narrow_web(pass, &uses, &web, type, kept);
        *changed |= ok;
    }
    free(kept);
    anvil_def_use_destroy(&uses);
    return ok;
}

static void destroy_pass(facts_pass_t *pass)
{
    anvil_opt_value_facts_destroy(pass->facts);
    if (pass->cfg_built)
        anvil_opt_cfg_destroy(&pass->cfg);
    anvil_def_use_destroy(&pass->uses);
}

anvil_pass_result_t anvil_pass_known_bits(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->blocks)
        return ANVIL_PASS_RUN_UNCHANGED;

    facts_pass_t pass = { .ctx = ctx, .func = func };
    if (!anvil_def_use_build(func, &pass.uses))
        return ANVIL_PASS_RUN_ERROR;
    pass.cfg_built = anvil_opt_cfg_build(func, &pass.cfg);
    pass.facts = pass.cfg_built ? anvil_opt_value_facts(func, &pass.uses, &pass.cfg) : NULL;
    if (!pass.facts)
    {
        destroy_pass(&pass);
        return ANVIL_PASS_RUN_ERROR;
    }

    /* Values fully known become constants after the rewrites of partial
     * facts (rewriting one could hand its readers an operand that folding
     * then erases) and before the rewrites in place, which add readers
     * the def-use does not list. */
    bool changed = false;
    for (size_t index = 0; index < pass.uses.count; index++)
    {
        anvil_instr_t *instr = pass.uses.instructions[index];
        uint64_t value;
        if (instr->result && anvil_opt_int_width(instr->result) && instr->num_operands && !anvil_opt_facts_is_constant(anvil_opt_facts_of(pass.facts, instr->result), &value))
            changed |= rewrite_partial(&pass, index);
    }
    bool ok = fold_constants(&pass, &changed);
    for (size_t index = 0; ok && index < pass.uses.count; index++)
    {
        anvil_instr_t *instr = pass.uses.instructions[index];
        uint64_t value;
        if (instr->parent && (!instr->result || !anvil_opt_int_width(instr->result) || !anvil_opt_facts_is_constant(anvil_opt_facts_of(pass.facts, instr->result), &value)))
            ok = rewrite_in_place(&pass, instr, &changed);
    }
    ok = ok && defaults_from_cases(&pass, &changed) && rewrite_by_demand(&pass, &changed) && narrow_webs(&pass, &changed);
    destroy_pass(&pass);
    if (!ok || anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
