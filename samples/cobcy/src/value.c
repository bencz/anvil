/* Operands, numeric conversions and data movement.  Arithmetic follows the
 * operands' types: integer items and literals are int64, items with an
 * implied point and decimal literals are double, and an operation with a
 * double operand is done in double.  A store converts to the target's
 * type, truncating toward zero into an integer item. */
#include "cobcy.h"

#include <string.h>

static value_class picture_class(const picture *pic)
{
    switch (pic->kind) {
    case PIC_INTEGER:
        return CLASS_INT;
    case PIC_FLOAT:
        return CLASS_FLOAT;
    default:
        return CLASS_ALNUM;
    }
}

operand item_operand(symbol *item)
{
    operand op = { .cls = picture_class(&item->pic), .item = item };
    return op;
}

anvil_value_t *is_zero(anvil_value_t *value)
{
    if (anvil_value_get_type(value) == cg.f64)
        return anvil_build_fcmp(cg.ctx, ANVIL_FCMP_OEQ, value, cg_f64(0.0), "zero");
    return anvil_build_cmp_eq(cg.ctx, value, cg_i64(0), "zero");
}

bool operand_from_entry(const stack_entry *entry, operand *out)
{
    memset(out, 0, sizeof *out);
    switch (entry->kind) {
    case SE_IDENTIFIER:
        out->item = lookup_variable(entry->text);
        if (!out->item)
            return false;
        out->cls = picture_class(&out->item->pic);
        return true;
    case SE_INTEGER:
        out->cls = CLASS_INT;
        break;
    case SE_FLOAT:
        out->cls = CLASS_FLOAT;
        break;
    case SE_STRING:
    case SE_QUOTE:
        out->cls = CLASS_ALNUM;
        break;
    default:
        cob_error("an identifier or a literal is expected");
        return false;
    }
    out->constant = entry;
    return true;
}

const char *constant_text(const stack_entry *entry)
{
    return entry->text ? entry->text : "";
}

anvil_value_t *operand_value(const operand *op)
{
    if (op->cls == CLASS_ALNUM) {
        cob_error("'%s' is not numeric", op->item ? op->item->name : constant_text(op->constant));
        return cg_i64(0);
    }
    if (!op->item)
        return op->cls == CLASS_INT ? cg_i64(op->constant->ival) : cg_f64(op->constant->fval);
    if (op->item->figurative == FIG_ZERO)
        return cg_i64(0);
    anvil_type_t *type = op->cls == CLASS_INT ? cg.i64 : cg.f64;
    return anvil_build_load(cg.ctx, type, data_address(op->item), op->item->name);
}

anvil_value_t *convert_numeric(anvil_value_t *value, value_class to)
{
    bool is_float = anvil_value_get_type(value) == cg.f64;
    if (to == CLASS_FLOAT && !is_float)
        return anvil_build_sitofp(cg.ctx, value, cg.f64, "to_float");
    if (to == CLASS_INT && is_float)
        return anvil_build_fptosi(cg.ctx, value, cg.i64, "to_int");
    return value;
}

bool item_is_writable(const symbol *item)
{
    if (item->figurative != FIG_NONE) {
        cob_error("a figurative constant cannot be changed");
        return false;
    }
    return true;
}

void store_numeric(const symbol *target, anvil_value_t *value)
{
    if (!item_is_writable(target))
        return;
    value_class cls = picture_class(&target->pic);
    if (cls == CLASS_ALNUM) {
        cob_error("'%s' is not numeric", target->name);
        return;
    }
    /* The item holds what its picture holds (cob_fit_int, cob_fit_float,
     * cob_fit_float_int: a double stored into an integer item). */
    anvil_value_t *is_signed = cg_i32(target->pic.is_signed);
    bool from_float = anvil_value_get_type(value) == cg.f64;
    if (cls == CLASS_INT || !from_float) {
        /* An integer into a v item drops its leading digits exactly in i64
         * first: no fraction digit appears. */
        anvil_value_t *args[] = {value, cg_i32((int32_t)target->pic.digits_before), is_signed};
        value = rt_call(from_float ? RT_FIT_FLOAT_INT : RT_FIT_INT, args, 3);
        if (cls == CLASS_FLOAT)
            value = convert_numeric(value, cls);
    } else {
        anvil_value_t *args[] = {value, cg_i32((int32_t)target->pic.digits_before), cg_i32((int32_t)target->pic.digits_after), is_signed};
        value = rt_call(RT_FIT_FLOAT, args, 4);
    }
    anvil_build_store(cg.ctx, value, data_address(target));
}

anvil_value_t *alnum_pointer(const operand *op)
{
    if (op->item)
        return cg_byte_pointer(data_address(op->item));
    return cg_string(constant_text(op->constant));
}

anvil_value_t *alnum_length(const operand *op)
{
    if (op->item)
        return cg_i32((int32_t)op->item->pic.size);
    return cg_i32((int32_t)strlen(constant_text(op->constant)));
}

anvil_value_t *picture_value(const symbol *item)
{
    return cg_string(item->pic.text);
}

void move_operand(const operand *source, symbol *target)
{
    if (!item_is_writable(target))
        return;
    value_class target_class = picture_class(&target->pic);
    if (target_class != CLASS_ALNUM) {
        if (source->cls != CLASS_ALNUM) {
            store_numeric(target, operand_value(source));
            return;
        }
        anvil_value_t *args[] = { alnum_pointer(source), alnum_length(source) };
        store_numeric(target, rt_call(target_class == CLASS_INT ? RT_ALNUM_TO_INT : RT_ALNUM_TO_FLOAT, args, 2));
        return;
    }
    anvil_value_t *target_pointer = cg_byte_pointer(data_address(target));
    anvil_value_t *target_length = cg_i32((int32_t)target->pic.size);
    if (source->cls == CLASS_ALNUM || !source->item) {
        anvil_value_t *args[] = { target_pointer, target_length, alnum_pointer(source), alnum_length(source) };
        rt_call(RT_MOVE_ALNUM, args, 4);
        return;
    }
    anvil_value_t *args[] = { target_pointer, target_length, operand_value(source), picture_value(source->item) };
    rt_call(source->cls == CLASS_INT ? RT_MOVE_INT_ALNUM : RT_MOVE_FLOAT_ALNUM, args, 4);
}

/* Half away from zero to `digits` decimals (cob_round). */
anvil_value_t *round_value(anvil_value_t *value, uint32_t digits)
{
    anvil_value_t *args[] = {value, cg_i32((int32_t)digits)};
    return rt_call(RT_ROUND, args, 2);
}

/* An integer quotient truncated toward zero, as an integer item stores it.
 * MIN / -1 overflows a signed division; its wrapped result is -MIN = MIN,
 * which the negation gives without the undefined division. */
anvil_value_t *divide_integers(anvil_value_t *dividend, anvil_value_t *divisor)
{
    anvil_value_t *minus_one = anvil_build_cmp_eq(cg.ctx, divisor, cg_i64(-1), "minus_one");
    anvil_value_t *safe = anvil_build_select(cg.ctx, minus_one, cg_i64(1), divisor, "safe_divisor");
    anvil_value_t *quotient = anvil_build_sdiv(cg.ctx, dividend, safe, "quotient");
    anvil_value_t *negated = anvil_build_sub(cg.ctx, cg_i64(0), dividend, "negated");
    return anvil_build_select(cg.ctx, minus_one, negated, quotient, "quotient");
}

void write_item(anvil_value_t *file, const symbol *item)
{
    if (item->kind == SYM_RECORD) {
        for (size_t i = 0; i < item->child_count; i++)
            write_item(file, item->children[i]);
        return;
    }
    operand op = item_operand((symbol *)item);
    if (op.cls == CLASS_ALNUM) {
        anvil_value_t *args[] = { file, alnum_pointer(&op), alnum_length(&op), picture_value(item) };
        rt_call(RT_WRITE_ALNUM, args, 4);
        return;
    }
    anvil_value_t *args[] = { file, operand_value(&op), picture_value(item) };
    rt_call(op.cls == CLASS_INT ? RT_WRITE_INT : RT_WRITE_FLOAT, args, 3);
}

void read_item(anvil_value_t *file, const symbol *item)
{
    if (item->kind == SYM_RECORD) {
        for (size_t i = 0; i < item->child_count; i++)
            read_item(file, item->children[i]);
        return;
    }
    if (!item_is_writable(item))
        return;
    value_class cls = picture_class(&item->pic);
    if (cls == CLASS_ALNUM) {
        anvil_value_t *args[] = { file, data_address(item), cg_i32((int32_t)item->pic.size), picture_value(item) };
        rt_call(RT_READ_ALNUM, args, 4);
        return;
    }
    anvil_value_t *args[] = { file, data_address(item), picture_value(item) };
    rt_call(cls == CLASS_INT ? RT_READ_INT : RT_READ_FLOAT, args, 3);
}
