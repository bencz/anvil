#include "va_cursor.h"

/* `address` rounded up to `align` bytes, through an integer as wide as an
 * address. */
static anvil_value_t *va_align_up(anvil_ctx_t *ctx, anvil_value_t *address, size_t align, const char *name)
{
    anvil_value_t *raw = anvil_build_ptrtoint(ctx, address, anvil_address_integer(ctx, true), "va.address");
    anvil_value_t *bump = anvil_address_offset(ctx, (int64_t)align - 1), *mask = anvil_address_offset(ctx, -(int64_t)align);
    raw = anvil_build_and(ctx, anvil_build_add(ctx, raw, bump, "va.address.bumped"), mask, "va.address.aligned");
    return anvil_build_inttoptr(ctx, raw, address->type, name);
}

bool anvil_va_arg_type_ok(const anvil_type_t *type)
{
    if (!type || !type->size)
        return false;
    if (type->kind == ANVIL_TYPE_STRUCT || type->kind == ANVIL_TYPE_ARRAY)
        return true;
    return (anvil_type_is_integer((anvil_type_t *)type) || anvil_type_is_floating((anvil_type_t *)type) || type->kind == ANVIL_TYPE_PTR) &&
           type->size <= 8;
}

anvil_value_t *anvil_va_cursor_arg(anvil_ctx_t *ctx, const anvil_va_cursor_rules_t *rules, anvil_value_t *storage, anvil_type_t *type,
                                   const char *abi_name, const char *name)
{
    anvil_type_t *byte = anvil_type_i8(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, byte);
    if (!anvil_types_equal(storage->type, anvil_type_ptr(ctx, pointer)) || !anvil_va_arg_type_ok(type)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "%s va_arg requires an i8** cursor and a scalar or a sized aggregate", abi_name);
        return NULL;
    }

    bool aggregate = type->kind == ANVIL_TYPE_STRUCT || type->kind == ANVIL_TYPE_ARRAY;
    bool by_reference = aggregate && rules->aggregate_by_value && !rules->aggregate_by_value(type);
    size_t bytes = by_reference ? rules->slot : (type->size + rules->slot - 1) / rules->slot * rules->slot;

    anvil_value_t *cursor = anvil_build_load(ctx, pointer, storage, "va.cursor");
    size_t align = aggregate && !by_reference && rules->aggregate_align ? rules->aggregate_align(rules->user, type) : 0;
    if (cursor && align > rules->slot)
        cursor = va_align_up(ctx, cursor, align, "va.cursor");
    anvil_value_t *step = anvil_address_offset(ctx, (int64_t)bytes);
    anvil_value_t *next = anvil_build_gep(ctx, byte, cursor, &step, 1, "va.cursor.next");
    if (!next || !anvil_build_store(ctx, next, storage))
        return NULL;

    anvil_value_t *address = cursor;
    if (by_reference) {
        anvil_value_t *slot = anvil_build_bitcast(ctx, cursor, anvil_type_ptr(ctx, pointer), "va.reference.slot");
        address = anvil_build_load(ctx, pointer, slot, "va.reference");
    } else if (rules->right_justify && type->size < rules->slot) {
        anvil_value_t *skip = anvil_address_offset(ctx, (int64_t)(rules->slot - type->size));
        address = anvil_build_gep(ctx, byte, cursor, &skip, 1, "va.value");
    }
    return address ? anvil_build_bitcast(ctx, address, anvil_type_ptr(ctx, type), name) : NULL;
}

static bool va_cursor_ok(anvil_ctx_t *ctx, anvil_value_t *cursor, const char *abi_name, const char *operation)
{
    if (anvil_types_equal(cursor->type, anvil_type_ptr(ctx, anvil_type_i8(ctx))))
        return true;
    anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "%s %s requires an i8* cursor", abi_name, operation);
    return false;
}

anvil_value_t *anvil_va_cursor_copy(anvil_ctx_t *ctx, anvil_value_t *cursor, const char *abi_name, const char *name)
{
    if (!va_cursor_ok(ctx, cursor, abi_name, "va_copy"))
        return NULL;
    return anvil_build_bitcast(ctx, cursor, cursor->type, name);
}

/* A NULL state is a type the ABI failed to build, its error already set. */
static bool va_state_cursor_ok(anvil_ctx_t *ctx, anvil_type_t *state, anvil_value_t *cursor, const char *abi_name, const char *operation)
{
    return state && va_cursor_ok(ctx, cursor, abi_name, operation);
}

bool anvil_va_state_copy_into(anvil_ctx_t *ctx, anvil_type_t *state, anvil_value_t *destination, anvil_value_t *cursor, const char *abi_name)
{
    if (!va_state_cursor_ok(ctx, state, cursor, abi_name, "va_copy_into"))
        return false;
    anvil_value_t *to = anvil_build_bitcast(ctx, destination, anvil_type_ptr(ctx, state), "va.copy.destination");
    anvil_value_t *from = anvil_build_bitcast(ctx, cursor, anvil_type_ptr(ctx, state), "va.copy.source");
    for (size_t field = 0; field < state->data.struc.num_fields; field++) {
        anvil_value_t *source = anvil_build_struct_gep(ctx, state, from, field, "va.copy.from");
        anvil_value_t *target = anvil_build_struct_gep(ctx, state, to, field, "va.copy.to");
        anvil_value_t *value = anvil_build_load(ctx, state->data.struc.fields[field], source, "va.copy.field");
        if (!value || !anvil_build_store(ctx, value, target))
            return false;
    }
    return true;
}

anvil_value_t *anvil_va_save_area_next(anvil_ctx_t *ctx, const anvil_va_save_area_rules_t *rules, anvil_value_t *state)
{
    anvil_type_t *byte = anvil_type_i8(ctx), *pointer = anvil_type_ptr(ctx, byte);
    bool wide = anvil_type_size(pointer) == 8;
    anvil_type_t *index_type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *count_type = rules->count_field < rules->state->data.struc.num_fields ? rules->state->data.struc.fields[rules->count_field] : NULL;
    bool same = count_type && anvil_types_equal(count_type, index_type);
    if (!count_type || !anvil_type_is_integer(count_type) || (!same && count_type->size >= index_type->size) || rules->taken == 0 ||
        rules->taken > rules->registers) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "va_arg register count must be an integer narrower than an address");
        return NULL;
    }
#define VA_INDEX(n) (wide ? anvil_const_i64(ctx, (int64_t)(n)) : anvil_const_i32(ctx, (int32_t)(n)))
#define VA_COUNT(n) anvil_const_int_typed(ctx, count_type, (int64_t)(n))
    anvil_value_t *count_address = anvil_build_struct_gep(ctx, rules->state, state, rules->count_field, "va.count.address");
    anvil_value_t *overflow_address = anvil_build_struct_gep(ctx, rules->state, state, rules->overflow_field, "va.overflow.address");
    anvil_value_t *save_address = anvil_build_struct_gep(ctx, rules->state, state, rules->save_field, "va.save.address");
    anvil_value_t *count = anvil_build_load(ctx, count_type, count_address, "va.count");
    anvil_value_t *overflow = anvil_build_load(ctx, pointer, overflow_address, "va.overflow");
    anvil_value_t *save = anvil_build_load(ctx, pointer, save_address, "va.save");
    /* The count computes in its own type (never negative: either
     * signedness compares it), stored back as it was loaded; only the
     * save-area index widens. */
    if (rules->taken > 1)
        count = anvil_build_add(ctx, count, anvil_build_and(ctx, count, VA_COUNT(1), "va.odd"), "va.count.even");
    anvil_value_t *last = VA_COUNT(rules->registers - rules->taken);
    anvil_value_t *available = anvil_type_is_signed(count_type) ? anvil_build_cmp_le(ctx, count, last, "va.register.available")
                                                                : anvil_build_cmp_ule(ctx, count, last, "va.register.available");

    anvil_value_t *index = same ? count : anvil_build_zext(ctx, count, index_type, "va.count.index");
    index = anvil_build_mul(ctx, index, VA_INDEX(rules->register_bytes), "va.index.bytes");
    index = anvil_build_add(ctx, index, VA_INDEX(rules->save_offset + rules->register_skip), "va.index");
    anvil_value_t *register_address = anvil_build_gep(ctx, byte, save, &index, 1, "va.register");

    anvil_value_t *stack = rules->stack_align ? va_align_up(ctx, overflow, rules->stack_align, "va.overflow.aligned") : overflow;
    anvil_value_t *skip = VA_INDEX(rules->stack_skip), *step = VA_INDEX(rules->stack_bytes);
    anvil_value_t *stack_address = rules->stack_skip ? anvil_build_gep(ctx, byte, stack, &skip, 1, "va.stack") : stack;
    anvil_value_t *stack_next = anvil_build_gep(ctx, byte, stack, &step, 1, "va.overflow.next");

    anvil_value_t *address = anvil_build_select(ctx, available, register_address, stack_address, "va.argument");
    anvil_value_t *next_count = anvil_build_select(ctx, available, anvil_build_add(ctx, count, VA_COUNT(rules->taken), "va.count.next"),
                                                   VA_COUNT(rules->registers), "va.count.selected");
#undef VA_INDEX
#undef VA_COUNT
    anvil_value_t *next_overflow = anvil_build_select(ctx, available, overflow, stack_next, "va.overflow.selected");
    if (!address || !anvil_build_store(ctx, next_count, count_address) || !anvil_build_store(ctx, next_overflow, overflow_address))
        return NULL;
    return address;
}

anvil_value_t *anvil_va_state_copy(anvil_ctx_t *ctx, anvil_type_t *state, anvil_value_t *cursor, const char *abi_name, const char *name)
{
    if (!va_state_cursor_ok(ctx, state, cursor, abi_name, "va_copy"))
        return NULL;
    anvil_value_t *copy = anvil_build_alloca(ctx, state, "va.copy.state");
    if (!copy || !anvil_va_state_copy_into(ctx, state, copy, cursor, abi_name))
        return NULL;
    return anvil_build_bitcast(ctx, copy, anvil_type_ptr(ctx, anvil_type_i8(ctx)), name);
}

bool anvil_va_cursor_copy_into(anvil_ctx_t *ctx, anvil_value_t *destination, anvil_value_t *cursor, const char *abi_name)
{
    if (!va_cursor_ok(ctx, cursor, abi_name, "va_copy_into"))
        return false;
    anvil_value_t *slot = anvil_build_bitcast(ctx, destination, anvil_type_ptr(ctx, cursor->type), "va.copy.destination");
    return slot && anvil_build_store(ctx, cursor, slot);
}
