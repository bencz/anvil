/*
 * MCC - Micro C Compiler
 * Code Generator - Type Conversion
 * 
 * This file handles conversion from MCC types to ANVIL types.
 */

#include "codegen_internal.h"
#include <limits.h>

static anvil_type_t *codegen_check_object_layout(mcc_codegen_t *cg,
                                                  mcc_type_t *source,
                                                  anvil_type_t *lowered)
{
    if (!lowered) return NULL;
    if (source && anvil_type_size(lowered) == source->size &&
        anvil_type_align(lowered) == source->align) return lowered;
    mcc_error(cg->mcc_ctx,
              "C/ANVIL DataLayout mismatch lowering '%s' (%zu/%zu vs %zu/%zu)",
              source ? mcc_type_kind_name(source->kind) : "missing",
              source ? source->size : 0, source ? source->align : 0,
              anvil_type_size(lowered), anvil_type_align(lowered));
    return NULL;
}

bool codegen_type_is_record(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    return type && (type->kind == TYPE_STRUCT || type->kind == TYPE_UNION);
}

anvil_type_t *codegen_param_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    anvil_abi_value_plan_t plan;
    return codegen_abi_plan(cg, type, false, &plan) ? plan.transport_type : NULL;
}

static anvil_type_t *codegen_record_fail(mcc_codegen_t *cg,
                                         mcc_type_t *type,
                                         const char *message)
{
    type->anvil_lowering = false;
    type->anvil_lower_failed = true;
    if (message) mcc_error(cg->mcc_ctx, "%s", message);
    return NULL;
}

/* Whether a named bit-field has bits in bytes [from, to) of its record. */
static bool holds_bitfield(const mcc_type_t *type, size_t from, size_t to)
{
    for (const mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
        if (!f->is_bitfield || !f->name || !f->bitfield_width)
            continue;
        uint64_t first = f->bit_offset / CHAR_BIT, last = (f->bit_offset + (uint64_t)f->bitfield_width - 1) / CHAR_BIT;
        if (first < to && last >= from)
            return true;
    }
    return false;
}

/* The bit-fields with bits in [from, to) are held by ANVIL field `index`,
 * an array of those bytes. */
static void hold_bitfields(mcc_type_t *type, size_t from, size_t to, unsigned index)
{
    for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
        if (!f->is_bitfield || !f->name || !f->bitfield_width)
            continue;
        uint64_t first = f->bit_offset / CHAR_BIT;
        if (first >= from && first < to) {
            f->anvil_index = index;
            f->storage_offset = from;
            f->storage_size = to - from;
        }
    }
}

typedef struct {
    anvil_type_t **types;
    size_t *aligns;
    size_t count;
} lowered_fields_t;

static unsigned add_lowered(lowered_fields_t *lowered, anvil_type_t *type, size_t align)
{
    lowered->types[lowered->count] = type;
    lowered->aligns[lowered->count] = align;
    return (unsigned)lowered->count++;
}

/* Bytes [from, to) before a member placed at `to` with alignment
 * `align` (or the record's end, `align` the record's): the arrays holding
 * the bit-fields there, one between two zero-width bit-fields, which
 * separate the memory locations around them (C11 3.14), else padding,
 * which needs an array only where the member's alignment does not reach
 * `to` from `from`. */
static bool lower_gap(mcc_codegen_t *cg, mcc_type_t *type, lowered_fields_t *lowered, size_t from, size_t to, size_t align)
{
    if (to <= from)
        return to == from;
    if (!holds_bitfield(type, from, to) && mcc_align_up(from, align) == to)
        return true;
    for (size_t start = from; start < to;) {
        size_t end = to;
        for (const mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
            size_t at = (size_t)(f->bit_offset / CHAR_BIT);
            if (f->is_bitfield && !f->bitfield_width && at > start && at < end)
                end = at;
        }
        anvil_type_t *bytes = anvil_type_array(cg->anvil_ctx, anvil_type_u8(cg->anvil_ctx), end - start);
        if (!bytes)
            return false;
        hold_bitfields(type, start, end, add_lowered(lowered, bytes, 0));
        start = end;
    }
    return true;
}

/* A member's ANVIL type: its own, or that type alone in a packed struct
 * where the record places it below its alignment (#pragma pack) or the
 * record is less aligned than it; the packed struct keeps its offset and
 * the record's alignment, and the target ABIs see an unaligned member as
 * the C ABIs do. */
static anvil_type_t *member_type(mcc_codegen_t *cg, mcc_type_t *record, mcc_struct_field_t *field, size_t *align)
{
    anvil_type_t *type = codegen_type(cg, field->type);
    if (!type)
        return NULL;
    size_t natural = anvil_type_align(type);
    size_t declared = field->alignment ? mcc_object_alignment(field->type, field->alignment) : 0;
    field->anvil_wrapped = field->offset % natural != 0 || natural > record->align;
    if (field->anvil_wrapped) {
        *align = 0;
        return anvil_type_literal_struct(cg->anvil_ctx, &type, 1, true);
    }
    *align = declared > natural && field->offset % declared == 0 && declared <= record->align ? declared : 0;
    return type;
}

/* The ANVIL fields of a record: its members (anonymous ones included) and
 * byte arrays holding its bit-fields and the padding its members' own
 * alignments do not make; the first field's alignment makes the record's
 * where no member does (bit-fields only). */
static bool lower_record_fields(mcc_codegen_t *cg, mcc_type_t *type, lowered_fields_t *lowered)
{
    bool in_union = type->kind == TYPE_UNION;
    size_t position = 0;
    for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
        if (f->is_bitfield || !mcc_field_is_member(f))
            continue;
        size_t align = 0;
        anvil_type_t *member = member_type(cg, type, f, &align);
        if (!member)
            return false;
        size_t placement = f->anvil_wrapped ? 1 : align ? align : anvil_type_align(member);
        if (!in_union && (f->offset < position || !lower_gap(cg, type, lowered, position, f->offset, placement)))
            return false;
        f->anvil_index = add_lowered(lowered, member, align);
        if (!in_union || f->type->size > position)
            position = f->offset + f->type->size;
    }
    if (in_union) {
        /* The bytes of its bit-fields, or of an unnamed one wider than
         * every member. */
        if (holds_bitfield(type, 0, type->size) || mcc_align_up(position, type->align) < type->size) {
            anvil_type_t *bytes = anvil_type_array(cg->anvil_ctx, anvil_type_u8(cg->anvil_ctx), type->size);
            if (!bytes)
                return false;
            hold_bitfields(type, 0, type->size, add_lowered(lowered, bytes, 0));
        }
    } else if (position > type->size || !lower_gap(cg, type, lowered, position, type->size, type->align)) {
        return false;
    }
    size_t align = 1;
    for (size_t i = 0; i < lowered->count; i++) {
        size_t own = lowered->aligns[i] ? lowered->aligns[i] : anvil_type_align(lowered->types[i]);
        if (own > align)
            align = own;
    }
    if (lowered->count && align < type->align)
        lowered->aligns[0] = type->align;
    return true;
}

static anvil_type_t *codegen_record_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    /* A qualified variant lowers as the record itself. */
    type = mcc_type_canonical(type);
    if (type->anvil_lower_failed) {
        mcc_error(cg->mcc_ctx, "record type lowering previously failed");
        return NULL;
    }

    anvil_type_t *record_type = type->anvil_cached;
    if (!record_type) {
        char record_name[64];
        snprintf(record_name, sizeof(record_name), "mcc.%s.%p",
                 type->kind == TYPE_UNION ? "union" : "struct",
                 (void *)type);
        record_type = anvil_type_named_struct(cg->anvil_ctx, record_name);
        if (!record_type) {
            return codegen_record_fail(cg, type,
                                       "failed to create ANVIL record type");
        }
        type->anvil_cached = record_type;
    }

    /* An incomplete tag intentionally lowers to an opaque identified struct.
     * If that same C tag is completed later, revisit it and install the body.
     * During recursive lowering the cached opaque type breaks the cycle. */
    if (!type->data.record.is_complete || type->anvil_body_lowered ||
        type->anvil_lowering) {
        return record_type;
    }
    type->anvil_lowering = true;

    /* At most a gap before each member and after the last, and an array
     * after each zero-width bit-field. */
    size_t capacity = 1;
    for (mcc_struct_field_t *field = type->data.record.fields; field; field = field->next) {
        if (capacity > SIZE_MAX / 2 - 1)
            return codegen_record_fail(cg, type, "record field count overflow");
        capacity += 2;
    }
    lowered_fields_t lowered = { mcc_alloc_array(cg->mcc_ctx, capacity, sizeof(anvil_type_t *)),
                                 mcc_alloc_array(cg->mcc_ctx, capacity, sizeof(size_t)), 0 };
    if (!lowered.types || !lowered.aligns || !lower_record_fields(cg, type, &lowered))
        return codegen_record_fail(cg, type, NULL);
    size_t num_fields = lowered.count;

    /* A union is a native union layout: every member at offset 0, so
     * member access is a struct GEP and target ABIs classify it from all
     * members. */
    bool body_ok = type->kind == TYPE_UNION && num_fields != 0
        ? anvil_type_union_set_body_aligned(record_type, lowered.types, lowered.aligns, num_fields)
        : anvil_type_struct_set_body_aligned(record_type, lowered.types, lowered.aligns, num_fields);
    if (!body_ok) {
        mcc_error(cg->mcc_ctx, "failed to lower %s layout: %s",
                  type->kind == TYPE_UNION ? "union" : "struct",
                  anvil_ctx_get_error(cg->anvil_ctx));
        return codegen_record_fail(cg, type, NULL);
    }
    type->anvil_lowering = false;
    type->anvil_body_lowered = true;
    if (!codegen_check_object_layout(cg, type, record_type)) {
        type->anvil_lower_failed = true;
        return NULL;
    }
    return record_type;
}

/* Convert MCC type to ANVIL type */
anvil_type_t *codegen_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type) {
        mcc_error(cg->mcc_ctx,
                  "cannot lower an unresolved or missing C type");
        return NULL;
    }

    switch (type->kind) {
        case TYPE_VOID:
            return anvil_type_void(cg->anvil_ctx);
        case TYPE_CHAR:
            /* char signedness depends on is_unsigned flag */
            return type->is_unsigned ? anvil_type_u8(cg->anvil_ctx) 
                                     : anvil_type_i8(cg->anvil_ctx);
        case TYPE_SHORT:
            return type->is_unsigned ? anvil_type_u16(cg->anvil_ctx)
                                     : anvil_type_i16(cg->anvil_ctx);
        case TYPE_INT:
        case TYPE_ENUM:
            return type->is_unsigned ? anvil_type_u32(cg->anvil_ctx)
                                     : anvil_type_i32(cg->anvil_ctx);
        case TYPE_LONG: {
            /* The frontend's target DataLayout already selected ILP32/LP64.
             * Never infer this again from the host or a backend default. */
            if (type->size == anvil_type_size(anvil_type_i64(cg->anvil_ctx))) {
                return type->is_unsigned ? anvil_type_u64(cg->anvil_ctx)
                                         : anvil_type_i64(cg->anvil_ctx);
            }
            if (type->size == anvil_type_size(anvil_type_i32(cg->anvil_ctx))) {
                return type->is_unsigned ? anvil_type_u32(cg->anvil_ctx)
                                         : anvil_type_i32(cg->anvil_ctx);
            }
            mcc_error(cg->mcc_ctx, "unsupported target layout for C long");
            return NULL;
        }
        case TYPE_LONG_LONG:
            return type->is_unsigned ? anvil_type_u64(cg->anvil_ctx)
                                     : anvil_type_i64(cg->anvil_ctx);
        case TYPE_FLOAT:
            return anvil_type_f32(cg->anvil_ctx);
        case TYPE_DOUBLE:
            return anvil_type_f64(cg->anvil_ctx);
        case TYPE_LONG_DOUBLE:
            mcc_error(cg->mcc_ctx,
                      "long double ABI lowering is not implemented by MCC");
            return NULL;
        case TYPE_BOOL:
            return anvil_type_i1(cg->anvil_ctx);
        case TYPE_POINTER: {
            anvil_type_t *pointee = codegen_type(cg,
                type->data.pointer.pointee);
            if (!pointee) return NULL;
            return codegen_check_object_layout(cg, type,
                anvil_type_ptr(cg->anvil_ctx, pointee));
        }
        case TYPE_ARRAY: {
            anvil_type_t *element = codegen_type(cg, type->data.array.element);
            if (!element) return NULL;
            return codegen_check_object_layout(cg, type,
                anvil_type_array(cg->anvil_ctx, element,
                                 type->data.array.length));
        }
        case TYPE_STRUCT:
        case TYPE_UNION:
            return codegen_record_type(cg, type);
        case TYPE_FUNCTION: {
            /* Each call lowers its callee's type: lower each one once. */
            if (type->anvil_cached)
                return type->anvil_cached;
            anvil_abi_value_plan_t result_plan;
            if (!codegen_abi_plan(cg, type->data.function.return_type, true, &result_plan))
                return NULL;

            anvil_type_t *ret_type = result_plan.transport_type;
            size_t hidden = result_plan.kind == ANVIL_ABI_VALUE_INDIRECT ? 1 : 0;
            int num_params = type->data.function.num_params;
            if (num_params < 0 ||
                (size_t)num_params > SIZE_MAX / sizeof(anvil_type_t *)) {
                mcc_error(cg->mcc_ctx, "function parameter table overflow");
                return NULL;
            }
            anvil_type_t **param_types = mcc_alloc_array(cg->mcc_ctx,
                (size_t)num_params + 1, sizeof(*param_types));
            bool attrs_mode = codegen_abi_uses_param_attrs(cg);
            anvil_param_attr_t *attrs = attrs_mode
                ? mcc_alloc_array(cg->mcc_ctx, (size_t)num_params + 1, sizeof(*attrs))
                : NULL;
            if (!param_types || (attrs_mode && !attrs)) return NULL;
            if (hidden) {
                param_types[0] = ret_type;
                if (attrs_mode) {
                    attrs[0] = ANVIL_PARAM_SRET;
                    ret_type = anvil_type_void(cg->anvil_ctx);
                }
            }
            
            int i = 0;
            for (mcc_func_param_t *p = type->data.function.params; p; p = p->next, i++) {
                if (i >= num_params) {
                    mcc_error(cg->mcc_ctx,
                              "function parameter count does not match list");
                    return NULL;
                }
                param_types[i + hidden] = codegen_param_type(cg, p->type);
                if (!param_types[i + hidden])
                    return NULL;
                if (attrs_mode && codegen_type_is_record(p->type))
                    attrs[i + hidden] = ANVIL_PARAM_BYVAL;
            }
            if (i != num_params) {
                mcc_error(cg->mcc_ctx,
                          "function parameter count does not match list");
                return NULL;
            }
            
            type->anvil_cached = anvil_type_func_attrs(cg->anvil_ctx, ret_type, param_types, attrs,
                                                       (size_t)num_params + hidden,
                                                       type->data.function.is_variadic, ANVIL_CC_DEFAULT);
            return type->anvil_cached;
        }
        default:
            mcc_error(cg->mcc_ctx,
                      "code generation does not support type '%s'",
                      mcc_type_kind_name(type->kind));
            return NULL;
    }
}

/* Build an integer constant whose width and signedness match `anvil_type`.
 * Keep this aligned with the public ANVIL type API so verifier-visible
 * constants have the exact type expected by comparisons and stores. */
anvil_value_t *codegen_const_int_for_type(mcc_codegen_t *cg, anvil_type_t *anvil_type, int64_t val)
{
    if (!anvil_type || !anvil_type_is_integer(anvil_type)) {
        mcc_error(cg->mcc_ctx,
                  "integer constant requires a resolved Anvil integer type");
        return NULL;
    }
    if (anvil_type_is_bool(anvil_type))
        return anvil_const_i1(cg->anvil_ctx, val != 0);
    size_t sz = anvil_type_size(anvil_type);
    bool is_signed = anvil_type_is_signed(anvil_type);
    switch (sz) {
        case 1:
            return is_signed
                ? anvil_const_i8(cg->anvil_ctx, (int8_t)val)
                : anvil_const_u8(cg->anvil_ctx, (uint8_t)val);
        case 2:
            return is_signed
                ? anvil_const_i16(cg->anvil_ctx, (int16_t)val)
                : anvil_const_u16(cg->anvil_ctx, (uint16_t)val);
        case 4:
            return is_signed
                ? anvil_const_i32(cg->anvil_ctx, (int32_t)val)
                : anvil_const_u32(cg->anvil_ctx, (uint32_t)val);
        case 8:
            return is_signed
                ? anvil_const_i64(cg->anvil_ctx, val)
                : anvil_const_u64(cg->anvil_ctx, (uint64_t)val);
        default:
            mcc_error(cg->mcc_ctx,
                      "unsupported Anvil integer width for constant");
            return NULL;
    }
}
