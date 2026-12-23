/* Conditions: relations (numeric by value, others by the standard's
 * character comparison), class, sign and condition-name tests, combined
 * with AND, OR and NOT (evaluated left to right, stopping once decided). */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

bool cg_is_alphanumeric_operand(const expr *e)
{
    return e->kind == EXPR_OPERAND && !ref_is_numeric(e->operand);
}

bool cg_byte_type(int type)
{
    return type == COB_TYPE_GROUP || type == COB_TYPE_ALPHANUMERIC || type == COB_TYPE_ALPHABETIC;
}

/* The order of two nonnumeric operands, an i32 of its sign.  Operands of bytes and of one known size compare as their
 * bytes (cob_compare pads only a shorter one, and the program has the native collating sequence): ANVIL's block
 * compare. */
static anvil_value_t *character_order(const ref *left, const ref *right)
{
    operand a = cg_operand(left);
    operand b = cg_operand(right);
    if (cg_byte_type(a.attr.type) && cg_byte_type(b.attr.type) && a.static_size >= 0 && a.static_size == b.static_size && a.data && b.data)
        return anvil_build_mem_compare(cg.ctx, a.data, b.data, cg_i32(a.static_size), NULL, "order");
    anvil_value_t *args[] = { cg_field(&a), cg_field(&b) };
    return rt_call(RT_COMPARE, args, 2);
}

anvil_value_t *cg_compare(const expr *left, relation rel, const expr *right)
{
    if (!cg_is_alphanumeric_operand(left) && !cg_is_alphanumeric_operand(right))
        return cg_numeric_compare(left, rel, right);
    if (left->kind != EXPR_OPERAND || right->kind != EXPR_OPERAND) {
        error_at(left->loc, "an arithmetic expression is compared with a nonnumeric operand");
        return anvil_const_i1(cg.ctx, false);
    }
    return cg_relation_of(character_order(left->operand, right->operand), rel);
}

/* The order of two operands: an i32 negative, zero or positive. */
anvil_value_t *cg_order(const expr *left, const expr *right)
{
    if (!cg_is_alphanumeric_operand(left) && !cg_is_alphanumeric_operand(right)) {
        anvil_value_t *args[] = { cg_decimal_of(left), cg_decimal_of(right) };
        return rt_call(RT_DECIMAL_COMPARE, args, 2);
    }
    if (left->kind != EXPR_OPERAND || right->kind != EXPR_OPERAND) {
        error_at(left->loc, "an arithmetic expression is compared with a nonnumeric operand");
        return cg_i32(0);
    }
    return character_order(left->operand, right->operand);
}

/* An operand made for one comparison: its reference and expression held by the caller. */
typedef struct made_operand {
    ref r;
    expr e;
} made_operand;

static const expr *made_expr(made_operand *m)
{
    m->e.kind = EXPR_OPERAND;
    m->e.loc = m->r.loc;
    m->e.left = NULL;
    m->e.right = NULL;
    m->e.operand = &m->r;
    return &m->e;
}

static const expr *literal_expr(const literal *lit, location loc, made_operand *m)
{
    memset(m, 0, sizeof *m);
    m->r.kind = REF_LITERAL;
    m->r.loc = loc;
    m->r.lit = *lit;
    return made_expr(m);
}

/* The conditional variable of a condition name, with the name's own
 * subscripts and reference modification. */
static const expr *conditional_variable(const ref *name, made_operand *m)
{
    memset(m, 0, sizeof *m);
    m->r = *name;
    m->r.kind = REF_ITEM;
    m->r.item = name->item->parent;
    return made_expr(m);
}

static anvil_value_t *condition_name(const ref *name)
{
    data_item *condition = name->item;
    if (!condition || condition->level != 88 || !condition->parent) {
        error_at(name->loc, "'%s' is not a condition name", condition && condition->name ? condition->name : "?");
        return anvil_const_i1(cg.ctx, false);
    }
    made_operand held;
    made_operand value;
    const expr *variable = conditional_variable(name, &held);
    anvil_value_t *result = NULL;
    for (size_t i = 0; i < condition->condition_values.count; i++) {
        value_range *range = VEC_AT(condition->condition_values, i);
        anvil_value_t *test;
        if (range->has_thru) {
            anvil_value_t *low = cg_compare(variable, REL_GREATER_EQUAL, literal_expr(&range->from, name->loc, &value));
            anvil_value_t *high = cg_compare(variable, REL_LESS_EQUAL, literal_expr(&range->thru, name->loc, &value));
            test = anvil_build_and(cg.ctx, low, high, "in_range");
        } else
            test = cg_compare(variable, REL_EQUAL, literal_expr(&range->from, name->loc, &value));
        result = result ? anvil_build_or(cg.ctx, result, test, "any_value") : test;
    }
    return result ? result : anvil_const_i1(cg.ctx, false);
}

void cg_set_condition(const ref *name, bool truth)
{
    data_item *condition = name->item;
    if (!condition || condition->level != 88 || !condition->condition_values.count) {
        error_at(name->loc, "SET ... TO %s takes a condition name", truth ? "TRUE" : "FALSE");
        return;
    }
    if (!truth && !condition->has_false_value) {
        error_at(name->loc, "SET ... TO FALSE takes a condition name with a WHEN SET TO FALSE value");
        return;
    }
    value_range *first = VEC_AT(condition->condition_values, 0);
    made_operand held;
    const expr *variable = conditional_variable(name, &held);
    operand target = cg_operand(variable->operand);
    operand source = cg_literal_operand(truth ? &first->from : &condition->false_value);
    cg_move(&source, &target);
}

static anvil_value_t *class_test(const cond *c)
{
    if (c->subject->kind != EXPR_OPERAND) {
        error_at(c->loc, "a class condition tests an identifier");
        return anvil_const_i1(cg.ctx, false);
    }
    anvil_value_t *field = cg_ref_field(c->subject->operand);
    anvil_value_t *result;
    switch (c->class_kind) {
    case CLASS_NUMERIC: {
        anvil_value_t *args[] = { field };
        result = rt_call(RT_IS_NUMERIC, args, 1);
        break;
    }
    case CLASS_USER: {
        user_class *uc = c->user_class;
        if (!uc->table)
            uc->table = cg_bytes(uc->set, sizeof uc->set, false);
        anvil_value_t *args[] = { field, uc->table };
        result = rt_call(RT_IS_CLASS, args, 2);
        break;
    }
    default: {
        int which = c->class_kind == CLASS_ALPHABETIC_LOWER ? COB_ALPHABETIC_LOWER
                    : c->class_kind == CLASS_ALPHABETIC_UPPER ? COB_ALPHABETIC_UPPER
                                                              : COB_ALPHABETIC;
        anvil_value_t *args[] = { field, cg_i32(which) };
        result = rt_call(RT_IS_ALPHABETIC, args, 2);
        break;
    }
    }
    return anvil_build_cmp_ne(cg.ctx, result, cg_i32(0), "class");
}

static anvil_value_t *short_circuit(const cond *c)
{
    bool is_and = c->kind == COND_AND;
    anvil_value_t *left = cg_condition(c->left);
    anvil_block_t *from = anvil_get_insert_block(cg.ctx);
    anvil_block_t *rhs = cg_block(is_and ? "and_rhs" : "or_rhs");
    anvil_block_t *join = cg_block(is_and ? "and_end" : "or_end");
    if (is_and)
        cg_cond_branch(left, rhs, join);
    else
        cg_cond_branch(left, join, rhs);
    cg_set_block(rhs);
    anvil_value_t *right = cg_condition(c->right);
    anvil_block_t *rhs_end = anvil_get_insert_block(cg.ctx);
    anvil_build_br(cg.ctx, join);
    cg_set_block(join);
    anvil_value_t *phi = anvil_build_phi(cg.ctx, cg.i1, is_and ? "and" : "or");
    anvil_phi_add_incoming(phi, left, from);
    anvil_phi_add_incoming(phi, right, rhs_end);
    return phi;
}

anvil_value_t *cg_condition(const cond *c)
{
    switch (c->kind) {
    case COND_AND:
    case COND_OR:
        return short_circuit(c);
    case COND_NOT:
        return anvil_build_xor(cg.ctx, cg_condition(c->left), anvil_const_i1(cg.ctx, true), "not");
    case COND_RELATION:
        return cg_compare(c->subject, c->relation, c->object);
    case COND_CLASS:
        return class_test(c);
    case COND_SIGN: {
        literal zero = { 0 };
        zero.kind = LIT_NUMERIC;
        zero.bytes = "0";
        zero.length = 1;
        zero.digits = 1;
        zero.loc = c->loc;
        made_operand value;
        if (!expr_is_numeric(c->subject)) {
            error_at(c->loc, "a sign condition tests a numeric operand");
            return anvil_const_i1(cg.ctx, false);
        }
        return cg_numeric_compare(c->subject, c->relation, literal_expr(&zero, c->loc, &value));
    }
    case COND_NAME:
        return condition_name(c->name);
    case COND_CONSTANT:
        return anvil_const_i1(cg.ctx, c->constant);
    }
    return anvil_const_i1(cg.ctx, false);
}
