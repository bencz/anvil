/* Arithmetic: numeric expressions in fixed point and the arithmetic
 * statements.
 *
 * A numeric value is an integer and a scale (decimal places) known at
 * compile time.  While every intermediate result provably holds at most
 * COB_DIGITS_MAX digits it is an i64 computed inline (a narrow value);
 * otherwise, and for every division and power, it is a cob_decimal of
 * coblib, exact to COB_DECIMAL_PRECISION digits (a wide value).  Operands of other usages
 * (COMP-1, COMP-2, function results) enter as decimals. */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

/* The decimals a quotient keeps inside an expression: as many as an item
 * has digits (COB_DIGITS_MAX); a receiver of more decimals, or a COMP-1 or
 * COMP-2 one, gets more (quotient_scale_for). */
enum { QUOTIENT_SCALE = COB_DIGITS_MAX };

typedef struct value {
    bool wide;
    bool owned;
    anvil_value_t *v;
    int scale;
    int digits;
} value;

static int64_t power_of_ten(int n)
{
    int64_t p = 1;
    for (int i = 0; i < n; i++)
        p *= 10;
    return p;
}

/* Whether a numeric item's value is read inline: a native binary item at
 * an address aligned for its size. */
static bool inline_native(const data_item *item)
{
    if (item->is_index_name)
        return true;
    if (item->usage != USAGE_COMP5 || item->category != CAT_NUMERIC || (item->size != 2 && item->size != 4 && item->size != 8))
        return false;
    data_item *record = item->record;
    if (!record || (record->section != SECTION_WORKING && record->section != SECTION_SPECIAL))
        return false;
    if ((item->offset - record->offset) % item->size)
        return false;
    for (const data_item *up = item; up; up = up->parent)
        if (up->occurs_max && up->size % item->size)
            return false;
    return true;
}

static anvil_type_t *int_type(int size)
{
    return size == 2 ? cg.i16 : size == 4 ? cg.i32 : cg.i64;
}

static value narrow(anvil_value_t *v, int scale, int digits)
{
    value r = { false, true, v, scale, digits };
    return r;
}

static value literal_value(const literal *lit)
{
    if (lit->kind == LIT_FIGURATIVE)
        return narrow(cg_i64(0), 0, 1);
    int64_t v = 0;
    for (size_t i = 0; i < lit->length; i++)
        v = v * 10 + (lit->bytes[i] - '0');
    return narrow(cg_i64(lit->negative ? -v : v), lit->scale, lit->digits ? lit->digits : 1);
}

static value wide_of(anvil_value_t *decimal)
{
    value r = { true, true, decimal, 0, COB_DECIMAL_PRECISION };
    return r;
}

/* A packed item that ANVIL's decimal operations read and write (anvil_build_decimal_to_int, _from_int): 18 digits at
 * most and a scale within them (no P positions); NULL otherwise. */
static anvil_type_t *packed_type(const data_item *item)
{
    if (item->usage != USAGE_PACKED || item->category != CAT_NUMERIC || item->digits > COB_DIGITS_MAX || item->scale < 0 ||
        item->scale > item->digits)
        return NULL;
    unsigned digits = (unsigned)item->digits;
    unsigned scale = (unsigned)item->scale;
    return item->is_signed ? anvil_type_decimal_packed(cg.ctx, digits, scale) : anvil_type_decimal_unsigned(cg.ctx, ANVIL_DECIMAL_PACKED, digits, scale);
}

static value operand_value(operand *op)
{
    if (op->lit)
        return literal_value(op->lit);
    data_item *item = op->item;
    bool plain = item && (!op->source || !op->source->refmod_start);
    if (plain && inline_native(item)) {
        anvil_value_t *raw = cg_load(int_type(item->size), op->data, "binary");
        anvil_value_t *v = raw;
        if (item->size != 8)
            v = item->is_signed ? anvil_build_sext(cg.ctx, raw, cg.i64, "binary") : anvil_build_zext(cg.ctx, raw, cg.i64, "binary");
        bool high_bit = !item->is_signed && item->size == 8;
        int digits = cob_binary_digits(item->size, item->is_signed || item->is_index_name);
        if (digits <= COB_DIGITS_MAX && !high_bit)
            return narrow(v, item->scale, digits);
        if (high_bit) {
            /* An unsigned 8-byte value may pass INT64_MAX: coblib reads it. */
            anvil_value_t *slot = cg_decimal_slot();
            anvil_value_t *args[] = { slot, cg_field(op) };
            rt_call(RT_DECIMAL_SET_FIELD, args, 2);
            return wide_of(slot);
        }
        anvil_value_t *slot = cg_decimal_slot();
        anvil_value_t *args[] = { slot, v, cg_i32(item->scale) };
        rt_call(RT_DECIMAL_SET_INT, args, 3);
        return wide_of(slot);
    }
    bool narrow_ok = plain && !op->is_float && op->numeric && item->category == CAT_NUMERIC &&
                     item->usage != USAGE_COMP5 && item->digits <= COB_DIGITS_MAX;
    if (plain && item->usage == USAGE_COMP5 && cob_binary_digits(item->size, item->is_signed) <= COB_DIGITS_MAX && !op->is_float)
        narrow_ok = true;
    if (narrow_ok) {
        anvil_type_t *packed = packed_type(item);
        anvil_value_t *v;
        if (packed)
            v = anvil_build_decimal_to_int(cg.ctx, op->data, packed, "packed");
        else {
            anvil_value_t *args[] = { cg_field(op) };
            v = rt_call(RT_GET_INT, args, 1);
        }
        int digits = item->usage == USAGE_COMP5 ? cob_binary_digits(item->size, item->is_signed) : item->digits;
        return narrow(v, item->scale, digits);
    }
    anvil_value_t *slot = cg_decimal_slot();
    anvil_value_t *args[] = { slot, cg_field(op) };
    rt_call(RT_DECIMAL_SET_FIELD, args, 2);
    return wide_of(slot);
}

static value widen(value v)
{
    if (v.wide)
        return v;
    anvil_value_t *slot = cg_decimal_slot();
    anvil_value_t *args[] = { slot, v.v, cg_i32(v.scale) };
    rt_call(RT_DECIMAL_SET_INT, args, 3);
    return wide_of(slot);
}

/* A decimal of its own (a copy when `v` is shared). */
static value owned_wide(value v)
{
    v = widen(v);
    if (v.owned)
        return v;
    anvil_value_t *slot = cg_decimal_slot();
    anvil_value_t *zero[] = { slot, cg_i64(0), cg_i32(0) };
    rt_call(RT_DECIMAL_SET_INT, zero, 3);
    anvil_value_t *add[] = { slot, v.v };
    rt_call(RT_DECIMAL_ADD, add, 2);
    return wide_of(slot);
}

static value align(value v, int scale)
{
    if (v.scale >= scale)
        return v;
    int shift = scale - v.scale;
    v.v = anvil_build_mul(cg.ctx, v.v, cg_i64(power_of_ten(shift)), "aligned");
    v.digits += shift;
    v.scale = scale;
    return v;
}

static int integer_digits(value v)
{
    return v.digits - v.scale;
}

static value combine(expr_kind kind, value a, value b, int quotient_scale)
{
    if (!a.wide && !b.wide) {
        if (kind == EXPR_ADD || kind == EXPR_SUBTRACT) {
            int scale = a.scale > b.scale ? a.scale : b.scale;
            int whole = (integer_digits(a) > integer_digits(b) ? integer_digits(a) : integer_digits(b)) + 1;
            if (whole + scale <= COB_DIGITS_MAX) {
                a = align(a, scale);
                b = align(b, scale);
                anvil_value_t *r = kind == EXPR_ADD ? anvil_build_add(cg.ctx, a.v, b.v, "sum") : anvil_build_sub(cg.ctx, a.v, b.v, "difference");
                return narrow(r, scale, whole + scale);
            }
        } else if (kind == EXPR_MULTIPLY && a.digits + b.digits <= COB_DIGITS_MAX) {
            return narrow(anvil_build_mul(cg.ctx, a.v, b.v, "product"), a.scale + b.scale, a.digits + b.digits);
        }
    }
    a = owned_wide(a);
    b = widen(b);
    anvil_value_t *args[] = { a.v, b.v, cg_i32(quotient_scale) };
    switch (kind) {
    case EXPR_ADD:
        rt_call(RT_DECIMAL_ADD, args, 2);
        break;
    case EXPR_SUBTRACT:
        rt_call(RT_DECIMAL_SUBTRACT, args, 2);
        break;
    case EXPR_MULTIPLY:
        rt_call(RT_DECIMAL_MULTIPLY, args, 2);
        break;
    case EXPR_DIVIDE:
        rt_call(RT_DECIMAL_DIVIDE, args, 3);
        break;
    case EXPR_POWER:
        rt_call(RT_DECIMAL_POWER, args, 2);
        break;
    default:
        break;
    }
    return a;
}

static value eval(const expr *e, int quotient_scale)
{
    switch (e->kind) {
    case EXPR_OPERAND: {
        if (!ref_is_numeric(e->operand) && !(e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_FIGURATIVE)) {
            error_at(e->loc, "a numeric operand is needed here");
            return narrow(cg_i64(0), 0, 1);
        }
        if (e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_FIGURATIVE && e->operand->lit.figurative != FIG_ZERO) {
            error_at(e->loc, "only ZERO is a numeric figurative constant");
            return narrow(cg_i64(0), 0, 1);
        }
        operand op = cg_operand(e->operand);
        return operand_value(&op);
    }
    case EXPR_NEGATE: {
        value v = eval(e->left, quotient_scale);
        if (!v.wide)
            return narrow(anvil_build_neg(cg.ctx, v.v, "negated"), v.scale, v.digits);
        v = owned_wide(v);
        anvil_value_t *minus = cg_decimal_slot();
        anvil_value_t *set[] = { minus, cg_i64(-1), cg_i32(0) };
        rt_call(RT_DECIMAL_SET_INT, set, 3);
        anvil_value_t *args[] = { v.v, minus };
        rt_call(RT_DECIMAL_MULTIPLY, args, 2);
        return v;
    }
    default: {
        value a = eval(e->left, quotient_scale);
        value b = eval(e->right, quotient_scale);
        return combine(e->kind, a, b, quotient_scale);
    }
    }
}

anvil_value_t *cg_decimal_of(const expr *e)
{
    return owned_wide(eval(e, QUOTIENT_SCALE)).v;
}

/* The integer part of a value as an i64 (truncated); a wide one through
 * cob_decimal_get_integer (a run-time error without a value). */
static anvil_value_t *integer_of(value v)
{
    if (!v.wide && (v.scale > COB_DIGITS_MAX || integer_digits(v) > COB_DIGITS_MAX))
        v = widen(v);
    if (!v.wide) {
        if (v.scale > 0)
            return anvil_build_sdiv(cg.ctx, v.v, cg_i64(power_of_ten(v.scale)), "integer");
        if (v.scale < 0)
            return anvil_build_mul(cg.ctx, v.v, cg_i64(power_of_ten(-v.scale)), "integer");
        return v.v;
    }
    anvil_value_t *args[] = { v.v };
    return rt_call(RT_DECIMAL_GET_INTEGER, args, 1);
}

/* Stores `v` into the target with the store options; returns the size
 * error (i32, nonzero for an error). */
static anvil_value_t *store(value v, operand *target, int options)
{
    data_item *item = target->item;
    bool plain = item && (!target->source || !target->source->refmod_start);
    /* An unsigned receiver keeps the magnitude: coblib stores into it. */
    if (!v.wide && plain && options == 0 && inline_native(item) && item->is_signed && v.scale == item->scale && !item->is_index_name) {
        anvil_value_t *raw = item->size == 8 ? v.v : anvil_build_trunc(cg.ctx, v.v, int_type(item->size), "binary");
        cg_store(raw, target->data);
        return cg_i32(0);
    }
    if (item && item->is_index_name) {
        cg_index_store(item, integer_of(v));
        return cg_i32(0);
    }
    if (v.wide) {
        anvil_value_t *args[] = { v.v, cg_field(target), cg_i32(options) };
        return rt_call(RT_DECIMAL_GET_FIELD, args, 3);
    }
    /* A packed receiver at the value's scale with neither ROUNDED nor SIZE ERROR takes the digits, its high-order
     * ones dropped where they do not fit. */
    anvil_type_t *packed = plain && options == 0 && v.scale == item->scale ? packed_type(item) : NULL;
    if (packed)
        return anvil_build_decimal_from_int(cg.ctx, target->data, packed, v.v, "packed");
    anvil_value_t *args[] = { cg_field(target), v.v, cg_i32(v.scale), cg_i32(options) };
    return rt_call(RT_SET_INT, args, 4);
}

anvil_value_t *cg_compute_into(const expr *e, operand *target, int options)
{
    value v = eval(e, QUOTIENT_SCALE);
    anvil_value_t *error = store(v, target, options);
    return anvil_build_cmp_ne(cg.ctx, error, cg_i32(0), "size_error");
}

void cg_store_integer(operand *target, anvil_value_t *integer)
{
    store(narrow(integer, 0, COB_DIGITS_MAX), target, 0);
}

anvil_value_t *cg_integer(const expr *e)
{
    if (e->kind == EXPR_OPERAND && e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_NUMERIC)
        return cg_i64(literal_integer(&e->operand->lit));
    return integer_of(eval(e, 0));
}

anvil_value_t *cg_relation_of(anvil_value_t *order, relation rel)
{
    anvil_value_t *zero = anvil_value_get_type(order) == cg.i64 ? cg_i64(0) : cg_i32(0);
    switch (rel) {
    case REL_EQUAL:
        return anvil_build_cmp_eq(cg.ctx, order, zero, "equal");
    case REL_NOT_EQUAL:
        return anvil_build_cmp_ne(cg.ctx, order, zero, "not_equal");
    case REL_LESS:
        return anvil_build_cmp_lt(cg.ctx, order, zero, "less");
    case REL_LESS_EQUAL:
        return anvil_build_cmp_le(cg.ctx, order, zero, "less_equal");
    case REL_GREATER:
        return anvil_build_cmp_gt(cg.ctx, order, zero, "greater");
    case REL_GREATER_EQUAL:
        return anvil_build_cmp_ge(cg.ctx, order, zero, "greater_equal");
    }
    return zero;
}

static anvil_value_t *compare_values(value a, value b, relation rel)
{
    if (!a.wide && !b.wide) {
        int scale = a.scale > b.scale ? a.scale : b.scale;
        if (integer_digits(a) + scale <= COB_DIGITS_MAX && integer_digits(b) + scale <= COB_DIGITS_MAX) {
            a = align(a, scale);
            b = align(b, scale);
            switch (rel) {
            case REL_EQUAL:
                return anvil_build_cmp_eq(cg.ctx, a.v, b.v, "equal");
            case REL_NOT_EQUAL:
                return anvil_build_cmp_ne(cg.ctx, a.v, b.v, "not_equal");
            case REL_LESS:
                return anvil_build_cmp_lt(cg.ctx, a.v, b.v, "less");
            case REL_LESS_EQUAL:
                return anvil_build_cmp_le(cg.ctx, a.v, b.v, "less_equal");
            case REL_GREATER:
                return anvil_build_cmp_gt(cg.ctx, a.v, b.v, "greater");
            case REL_GREATER_EQUAL:
                return anvil_build_cmp_ge(cg.ctx, a.v, b.v, "greater_equal");
            }
        }
    }
    a = widen(a);
    b = widen(b);
    anvil_value_t *args[] = { a.v, b.v };
    return cg_relation_of(rt_call(RT_DECIMAL_COMPARE, args, 2), rel);
}

anvil_value_t *cg_numeric_compare(const expr *left, relation rel, const expr *right)
{
    value a = eval(left, QUOTIENT_SCALE);
    value b = eval(right, QUOTIENT_SCALE);
    return compare_values(a, b, rel);
}

void cg_add_to(operand *target, const expr *delta)
{
    value current = operand_value(target);
    value step = eval(delta, QUOTIENT_SCALE);
    store(combine(EXPR_ADD, current, step, QUOTIENT_SCALE), target, 0);
}

/* The ADD nodes sum_of made (the operands are the statement's). */
static void free_sum(expr *sum, size_t operands)
{
    for (size_t i = 1; i < operands; i++) {
        expr *add = sum;
        sum = sum->left;
        free(add);
    }
}

static expr *sum_of(vec *operands)
{
    expr *sum = NULL;
    for (size_t i = 0; i < operands->count; i++) {
        expr *e = VEC_AT(*operands, i);
        if (!sum)
            sum = e;
        else {
            expr *add = xcalloc(1, sizeof *add);
            add->kind = EXPR_ADD;
            add->left = sum;
            add->right = e;
            add->loc = e->loc;
            sum = add;
        }
    }
    return sum;
}

static int target_options(const stmt *s, const arith_target *t)
{
    int options = t->rounded ? COB_STORE_ROUNDED : 0;
    if (s->has_on || s->has_not_on)
        options |= COB_STORE_SIZE_ERROR;
    return options;
}

static anvil_value_t *any_error(anvil_value_t *flags, anvil_value_t *error)
{
    anvil_value_t *bit = anvil_build_cmp_ne(cg.ctx, error, cg_i32(0), "size_error");
    return flags ? anvil_build_or(cg.ctx, flags, bit, "size_errors") : bit;
}

static bool check_target(const arith_target *t)
{
    const ref *r = t->target;
    /* A literal receiver is diagnosed by the parser (check_targets); an item not found, where it is referenced. */
    if (r->kind != REF_ITEM && r->kind != REF_LITERAL)
        error_at(r->loc, "only a data item receives a numeric result");
    if (r->kind != REF_ITEM || !r->item)
        return false;
    category c = r->item->category;
    if (c != CAT_NUMERIC && c != CAT_NUMERIC_EDITED && c != CAT_INDEX) {
        error_at(r->loc, "'%s' receives a numeric result: it must be numeric or numeric edited", r->item->name ? r->item->name : "FILLER");
        return false;
    }
    if (r->refmod_start) {
        error_at(r->loc, "a reference-modified item cannot receive a numeric result");
        return false;
    }
    return true;
}

static bool check_operands(const stmt *s)
{
    bool ok = true;
    for (size_t i = 0; i < s->u.arith.operands.count; i++)
        if (!expr_is_numeric(VEC_AT(s->u.arith.operands, i))) {
            const expr *e = VEC_AT(s->u.arith.operands, i);
            if (e->kind == EXPR_OPERAND && e->operand->kind == REF_LITERAL && e->operand->lit.kind == LIT_FIGURATIVE &&
                e->operand->lit.figurative == FIG_ZERO)
                continue;
            error_at(e->loc, "a numeric operand is needed here");
            ok = false;
        }
    return ok;
}

/* The decimals a quotient stored into a receiver needs: its own (one more when ROUNDED), or for a COMP-1 or COMP-2
 * receiver a COMPUTE's quotient's. */
static int target_quotient_scale(const arith_target *t)
{
    const data_item *item = t->target->item;
    bool floating = item->usage == USAGE_FLOAT || item->usage == USAGE_DOUBLE;
    return floating ? QUOTIENT_SCALE : item->scale + (t->rounded ? 1 : 0);
}

static int quotient_scale_for(const stmt *s)
{
    int scale = 0;
    for (size_t i = 0; i < s->u.arith.targets.count; i++) {
        arith_target *t = VEC_AT(s->u.arith.targets, i);
        if (!t->target->item)
            continue;
        int needed = target_quotient_scale(t);
        if (needed > scale)
            scale = needed;
    }
    return scale;
}

static void corresponding(stmt *s)
{
    const expr *source_expr = VEC_AT(s->u.arith.operands, 0);
    data_item *source = source_expr->operand ? source_expr->operand->item : NULL;
    for (size_t i = 0; i < s->u.arith.targets.count && source; i++) {
        arith_target *t = VEC_AT(s->u.arith.targets, i);
        if (!t->target->item || source->category != CAT_GROUP || t->target->item->category != CAT_GROUP) {
            error_at(s->loc, "CORRESPONDING takes group items");
            continue;
        }
        vec sources = { 0 }, targets = { 0 };
        corresponding_pairs(source, t->target->item, true, &sources, &targets);
        anvil_value_t *errors = NULL;
        operand source_group = cg_operand(source_expr->operand);
        operand target_group = cg_operand(t->target);
        for (size_t k = 0; k < sources.count; k++) {
            operand from = cg_sub_operand(&source_group, VEC_AT(sources, k));
            operand to = cg_sub_operand(&target_group, VEC_AT(targets, k));
            value a = operand_value(&to);
            value b = operand_value(&from);
            value r = combine(s->u.arith.op == ARITH_ADD ? EXPR_ADD : EXPR_SUBTRACT, a, b, 0);
            errors = any_error(errors, store(r, &to, target_options(s, t)));
        }
        if (errors && (s->has_on || s->has_not_on))
            cg_phrase(s, errors, NULL);
        free(sources.items);
        free(targets.items);
    }
}

void cg_arithmetic(stmt *s)
{
    if (s->u.arith.corresponding) {
        corresponding(s);
        return;
    }
    bool ok = check_operands(s);
    for (size_t i = 0; i < s->u.arith.targets.count; i++)
        ok &= check_target(VEC_AT(s->u.arith.targets, i));
    arith_target remainder_target = { s->u.arith.remainder, false };
    if (s->u.arith.remainder)
        ok &= check_target(&remainder_target);
    if (!ok)
        return;
    anvil_value_t *errors = NULL;
    arith_op op = s->u.arith.op;
    int quotient_scale = quotient_scale_for(s);
    vec *targets = &s->u.arith.targets;
    if (op == ARITH_COMPUTE) {
        value v = eval(s->u.arith.expression, quotient_scale > QUOTIENT_SCALE ? quotient_scale : QUOTIENT_SCALE);
        v.owned = false;
        for (size_t i = 0; i < targets->count; i++) {
            arith_target *t = VEC_AT(*targets, i);
            operand target = cg_operand(t->target);
            errors = any_error(errors, store(v, &target, target_options(s, t)));
        }
    } else if (s->u.arith.giving) {
        expr *first = op == ARITH_ADD || op == ARITH_SUBTRACT ? sum_of(&s->u.arith.operands) : VEC_AT(s->u.arith.operands, 0);
        expr *second = s->u.arith.second;
        value result;
        /* DIVIDE's operands, each evaluated once (the remainder uses them again). */
        value dividend = { 0 };
        value divisor = { 0 };
        if (op == ARITH_ADD) {
            value a = eval(first, 0);
            result = second ? combine(EXPR_ADD, a, eval(second, 0), 0) : a;
        } else if (op == ARITH_SUBTRACT)
            result = combine(EXPR_SUBTRACT, eval(second, 0), eval(first, 0), 0);
        else if (op == ARITH_MULTIPLY)
            result = combine(EXPR_MULTIPLY, eval(first, 0), eval(second, 0), 0);
        else {
            dividend = eval(s->u.arith.by ? first : second, quotient_scale);
            divisor = eval(s->u.arith.by ? second : first, quotient_scale);
            dividend.owned = false;
            divisor.owned = false;
            result = combine(EXPR_DIVIDE, dividend, divisor, quotient_scale);
        }
        result.owned = false;
        if (op == ARITH_ADD || op == ARITH_SUBTRACT)
            free_sum(first, s->u.arith.operands.count);
        if (op == ARITH_DIVIDE && s->u.arith.remainder) {
            /* The remainder is the dividend minus the divisor times the
             * quotient truncated to the quotient item's own scale. */
            arith_target *t = VEC_AT(*targets, 0);
            int scale = t->target->item ? t->target->item->scale : 0;
            value truncated = combine(EXPR_DIVIDE, dividend, divisor, scale);
            anvil_value_t *rescale[] = { truncated.v, cg_i32(scale), cg_i32(0) };
            rt_call(RT_DECIMAL_RESCALE, rescale, 3);
            value product = combine(EXPR_MULTIPLY, truncated, divisor, 0);
            value remainder = combine(EXPR_SUBTRACT, dividend, product, 0);
            /* Stored after the remainder is computed: the quotient may be an operand. */
            operand quotient_target = cg_operand(t->target);
            anvil_value_t *quotient_error = store(result, &quotient_target, target_options(s, t));
            operand remainder_operand = cg_operand(s->u.arith.remainder);
            anvil_value_t *error_slot = cg_alloca(cg.i32, "size_error");
            cg_store(quotient_error, error_slot);
            anvil_block_t *store_remainder = cg_block("remainder");
            anvil_block_t *done = cg_block("remainder_done");
            cg_cond_branch(anvil_build_cmp_eq(cg.ctx, quotient_error, cg_i32(0), "quotient_ok"), store_remainder, done);
            cg_set_block(store_remainder);
            cg_store(store(remainder, &remainder_operand, target_options(s, &remainder_target)), error_slot);
            anvil_build_br(cg.ctx, done);
            cg_set_block(done);
            errors = any_error(NULL, cg_load(cg.i32, error_slot, "size_error"));
        } else {
            for (size_t i = 0; i < targets->count; i++) {
                arith_target *t = VEC_AT(*targets, i);
                operand target = cg_operand(t->target);
                errors = any_error(errors, store(result, &target, target_options(s, t)));
            }
        }
    } else {
        expr *operand_sum = op == ARITH_ADD || op == ARITH_SUBTRACT ? sum_of(&s->u.arith.operands) : VEC_AT(s->u.arith.operands, 0);
        value shared = eval(operand_sum, quotient_scale);
        shared.owned = false;
        for (size_t i = 0; i < targets->count; i++) {
            arith_target *t = VEC_AT(*targets, i);
            operand target = cg_operand(t->target);
            value current = operand_value(&target);
            int scale = op == ARITH_DIVIDE ? target_quotient_scale(t) : 0;
            value result;
            switch (op) {
            case ARITH_ADD:
                result = combine(EXPR_ADD, current, shared, 0);
                break;
            case ARITH_SUBTRACT:
                result = combine(EXPR_SUBTRACT, current, shared, 0);
                break;
            case ARITH_MULTIPLY:
                result = combine(EXPR_MULTIPLY, current, shared, 0);
                break;
            default:
                result = combine(EXPR_DIVIDE, current, shared, scale);
                break;
            }
            errors = any_error(errors, store(result, &target, target_options(s, t)));
        }
        if (op == ARITH_ADD || op == ARITH_SUBTRACT)
            free_sum(operand_sum, s->u.arith.operands.count);
    }
    if (errors && (s->has_on || s->has_not_on))
        cg_phrase(s, errors, NULL);
}
