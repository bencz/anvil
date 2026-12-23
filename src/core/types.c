/*
 * ANVIL - Type system implementation
 */

#include "anvil/anvil_internal.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

anvil_type_t *anvil_type_create(anvil_ctx_t *ctx, anvil_type_kind_t kind)
{
    if (!ctx) return NULL;
    anvil_type_t *type = anvil_ctx_calloc(ctx, 1, sizeof(anvil_type_t));
    if (!type) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Out of memory creating type");
        return NULL;
    }
    type->kind = kind;
    type->owner_ctx = ctx;
    return type;
}

static anvil_type_t *type_register(anvil_ctx_t *ctx, anvil_type_t *type)
{
    if (!ctx || !type || type->owner_ctx != ctx) return NULL;
    type->ctx_next = ctx->types;
    ctx->types = type;
    return type;
}

/* Free a single type's owned allocations (strings, child arrays) but not the
 * type struct itself nor any referenced types. Used during anvil_ctx_destroy
 * where every type is walked exactly once. */
void anvil_type_free(anvil_type_t *type)
{
    if (!type) return;

    switch (type->kind) {
        case ANVIL_TYPE_STRUCT:
            free(type->data.struc.name);
            free(type->data.struc.fields);
            free(type->data.struc.offsets);
            break;
        case ANVIL_TYPE_FUNC:
            free(type->data.func.params);
            free(type->data.func.param_attrs);
            break;
        default:
            break;
    }
    free(type);
}

void anvil_type_init_sizes(anvil_ctx_t *ctx)
{
    if (!ctx) return;

    const anvil_data_layout_t *dl = &ctx->data_layout;

#define INIT_SCALAR(member, type_kind, entry, signedness)                       \
    do {                                                                        \
        if (!ctx->member) {                                                     \
            anvil_type_t *new_type = anvil_type_create(ctx, (type_kind));       \
            if (new_type) {                                                     \
                new_type->size = (entry).size;                                  \
                new_type->align = (entry).abi_align;                            \
                new_type->preferred_align = (entry).preferred_align;            \
                new_type->is_signed = (signedness);                             \
                ctx->member = type_register(ctx, new_type);                     \
            }                                                                   \
        } else {                                                                \
            ctx->member->size = (entry).size;                                   \
            ctx->member->align = (entry).abi_align;                             \
            ctx->member->preferred_align = (entry).preferred_align;             \
        }                                                                       \
    } while (0)

    anvil_layout_entry_t void_layout = { 0, 1, 1 };
    INIT_SCALAR(type_void, ANVIL_TYPE_VOID, void_layout, false);
    /* i1 is a one-bit integer with byte-addressable storage. */
    INIT_SCALAR(type_i1, ANVIL_TYPE_I1, dl->i1, false);
    INIT_SCALAR(type_i8, ANVIL_TYPE_I8, dl->i8, true);
    INIT_SCALAR(type_i16, ANVIL_TYPE_I16, dl->i16, true);
    INIT_SCALAR(type_i32, ANVIL_TYPE_I32, dl->i32, true);
    INIT_SCALAR(type_i64, ANVIL_TYPE_I64, dl->i64, true);
    INIT_SCALAR(type_u8, ANVIL_TYPE_U8, dl->i8, false);
    INIT_SCALAR(type_u16, ANVIL_TYPE_U16, dl->i16, false);
    INIT_SCALAR(type_u32, ANVIL_TYPE_U32, dl->i32, false);
    INIT_SCALAR(type_u64, ANVIL_TYPE_U64, dl->i64, false);
    INIT_SCALAR(type_f32, ANVIL_TYPE_F32, dl->f32, false);
    INIT_SCALAR(type_f64, ANVIL_TYPE_F64, dl->f64, false);

#undef INIT_SCALAR

    /* Cache i8* and void* pointer types; they dominate composite usage
     * (every string constant, every alloca-derived address, every byte
     * buffer); caching avoids a calloc+free cycle per call. */
    if (!ctx->type_ptr_i8) {
        anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_PTR);
        if (type && ctx->type_i8) {
            type->size = dl->pointer.size;
            type->align = dl->pointer.abi_align;
            type->preferred_align = dl->pointer.preferred_align;
            type->data.pointee = ctx->type_i8;
            ctx->type_ptr_i8 = type_register(ctx, type);
        } else {
            anvil_type_free(type);
        }
    }
    if (ctx->type_ptr_i8) {
        ctx->type_ptr_i8->size = dl->pointer.size;
        ctx->type_ptr_i8->align = dl->pointer.abi_align;
        ctx->type_ptr_i8->preferred_align = dl->pointer.preferred_align;
        ctx->type_ptr_i8->data.pointee = ctx->type_i8;
    }
    if (!ctx->type_ptr_void) {
        anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_PTR);
        if (type && ctx->type_void) {
            type->size = dl->pointer.size;
            type->align = dl->pointer.abi_align;
            type->preferred_align = dl->pointer.preferred_align;
            type->data.pointee = ctx->type_void;
            ctx->type_ptr_void = type_register(ctx, type);
        } else {
            anvil_type_free(type);
        }
    }
    if (ctx->type_ptr_void) {
        ctx->type_ptr_void->size = dl->pointer.size;
        ctx->type_ptr_void->align = dl->pointer.abi_align;
        ctx->type_ptr_void->preferred_align = dl->pointer.preferred_align;
        ctx->type_ptr_void->data.pointee = ctx->type_void;
    }
}

anvil_type_t *anvil_type_void(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_void : NULL;
}

anvil_type_t *anvil_type_i1(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_i1 : NULL;
}

anvil_type_t *anvil_type_i8(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_i8 : NULL;
}

anvil_type_t *anvil_type_i16(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_i16 : NULL;
}

anvil_type_t *anvil_type_i32(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_i32 : NULL;
}

anvil_type_t *anvil_type_i64(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_i64 : NULL;
}

anvil_type_t *anvil_type_u8(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_u8 : NULL;
}

anvil_type_t *anvil_type_u16(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_u16 : NULL;
}

anvil_type_t *anvil_type_u32(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_u32 : NULL;
}

anvil_type_t *anvil_type_u64(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_u64 : NULL;
}

anvil_type_t *anvil_type_f32(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_f32 : NULL;
}

anvil_type_t *anvil_type_f64(anvil_ctx_t *ctx)
{
    return ctx ? ctx->type_f64 : NULL;
}

static anvil_type_t *decimal_type(anvil_ctx_t *ctx, anvil_decimal_encoding_t encoding, unsigned precision, unsigned scale, bool is_signed)
{
    if (!ctx || !ctx->target_configured || precision == 0 || scale > precision) {
        if (ctx && !ctx->target_configured)
            anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                            "Select a target before creating types");
        return NULL;
    }
    if (encoding != ANVIL_DECIMAL_PACKED && encoding != ANVIL_DECIMAL_ZONED && encoding != ANVIL_DECIMAL_ZONED_ASCII) {
        return NULL;
    }
    if (encoding == ANVIL_DECIMAL_PACKED && precision > UINT_MAX - 2u) {
        return NULL;
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_DECIMAL);
    if (!type) return NULL;

    type->align = 1;
    type->preferred_align = 1;
    type->data.decimal.encoding = encoding;
    type->data.decimal.precision = precision;
    type->data.decimal.scale = scale;
    type->data.decimal.is_signed = is_signed;

    type->size = anvil_decimal_storage_bytes(encoding, precision);

    return type_register(ctx, type);
}

anvil_type_t *anvil_type_decimal(anvil_ctx_t *ctx,
                                  anvil_decimal_encoding_t encoding,
                                  unsigned precision,
                                  unsigned scale)
{
    return decimal_type(ctx, encoding, precision, scale, true);
}

anvil_type_t *anvil_type_decimal_unsigned(anvil_ctx_t *ctx, anvil_decimal_encoding_t encoding, unsigned precision, unsigned scale)
{
    return decimal_type(ctx, encoding, precision, scale, false);
}

anvil_type_t *anvil_type_decimal_packed(anvil_ctx_t *ctx,
                                         unsigned precision,
                                         unsigned scale)
{
    return anvil_type_decimal(ctx, ANVIL_DECIMAL_PACKED, precision, scale);
}

anvil_type_t *anvil_type_decimal_zoned(anvil_ctx_t *ctx,
                                        unsigned precision,
                                        unsigned scale)
{
    return anvil_type_decimal(ctx, ANVIL_DECIMAL_ZONED, precision, scale);
}

anvil_type_t *anvil_type_ptr(anvil_ctx_t *ctx, anvil_type_t *pointee)
{
    if (!ctx || !ctx->target_configured || !pointee ||
        pointee->owner_ctx != ctx) {
        if (ctx && !ctx->target_configured)
            anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                            "Select a target before creating types");
        return NULL;
    }
    /* Fast path: return the cached pointer type for the common cases. */
    if (pointee == ctx->type_i8 && ctx->type_ptr_i8) {
        anvil_ctx_freeze_target(ctx);
        return ctx->type_ptr_i8;
    }
    if (pointee == ctx->type_void && ctx->type_ptr_void) {
        anvil_ctx_freeze_target(ctx);
        return ctx->type_ptr_void;
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_PTR);
    if (!type) return NULL;

    type->size = ctx->data_layout.pointer.size;
    type->align = ctx->data_layout.pointer.abi_align;
    type->preferred_align = ctx->data_layout.pointer.preferred_align;
    type->data.pointee = pointee;

    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

static bool checked_align_up(size_t value, size_t align, size_t *result)
{
    if (!result || align == 0 || (align & (align - 1)) != 0 ||
        value > SIZE_MAX - (align - 1)) {
        return false;
    }
    *result = (value + align - 1) & ~(align - 1);
    return true;
}

static bool named_table_reserve(anvil_ctx_t *ctx, size_t needed)
{
    size_t old_cap = ctx->named_struct_bucket_count;
    if (old_cap && needed <= old_cap - old_cap / 4) return true;
    size_t new_cap = old_cap ? old_cap * 2 : 32;
    if (new_cap < old_cap || new_cap > SIZE_MAX / sizeof(anvil_type_t *)) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Named struct table overflow");
        return false;
    }
    anvil_type_t **buckets = anvil_ctx_calloc(ctx, new_cap, sizeof(*buckets));
    if (!buckets) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Out of memory growing named struct table");
        return false;
    }
    for (size_t i = 0; i < old_cap; i++) {
        anvil_type_t *cur = ctx->named_struct_buckets[i];
        while (cur) {
            anvil_type_t *next = cur->data.struc.symbol_next;
            size_t slot = (size_t)(anvil_hash_bytes(cur->data.struc.name, strlen(cur->data.struc.name)) &
                                   (uint64_t)(new_cap - 1));
            cur->data.struc.symbol_next = buckets[slot];
            buckets[slot] = cur;
            cur = next;
        }
    }
    free(ctx->named_struct_buckets);
    ctx->named_struct_buckets = buckets;
    ctx->named_struct_bucket_count = new_cap;
    return true;
}

anvil_type_t *anvil_type_named_struct(anvil_ctx_t *ctx, const char *name)
{
    if (!ctx || !ctx->target_configured || !name || !*name) {
        if (ctx && !ctx->target_configured) {
            anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                            "Select a target before creating types");
            return NULL;
        }
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                 "Identified struct requires a non-empty name");
        return NULL;
    }
    if (ctx->named_struct_bucket_count) {
        size_t slot = (size_t)(anvil_hash_bytes(name, strlen(name)) &
                               (uint64_t)(ctx->named_struct_bucket_count - 1));
        for (anvil_type_t *cur = ctx->named_struct_buckets[slot]; cur;
             cur = cur->data.struc.symbol_next) {
            if (strcmp(cur->data.struc.name, name) == 0) {
                anvil_ctx_freeze_target(ctx);
                return cur;
            }
        }
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_STRUCT);
    if (!type) return NULL;
    type->data.struc.name = anvil_ctx_strdup(ctx, name);
    if (!type->data.struc.name ||
        !named_table_reserve(ctx, ctx->named_struct_count + 1)) {
        anvil_type_free(type);
        return NULL;
    }
    type->data.struc.identified = true;
    type->data.struc.complete = false;
    size_t slot = (size_t)(anvil_hash_bytes(name, strlen(name)) &
                           (uint64_t)(ctx->named_struct_bucket_count - 1));
    type->data.struc.symbol_next = ctx->named_struct_buckets[slot];
    ctx->named_struct_buckets[slot] = type;
    ctx->named_struct_count++;
    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

anvil_type_t *anvil_type_int_of_width(anvil_ctx_t *ctx, unsigned bits, bool is_signed)
{
    switch (bits) {
    case 8:
        return is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx);
    case 16:
        return is_signed ? anvil_type_i16(ctx) : anvil_type_u16(ctx);
    case 32:
        return is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
    case 64:
        return is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
    default:
        return NULL;
    }
}

bool anvil_alignment_valid(size_t align)
{
    return !(align & (align - 1));
}

bool anvil_alignment_fits(size_t align, const anvil_type_t *type)
{
    return !align || (type && anvil_alignment_valid(align) && align >= type->align);
}

size_t anvil_object_alignment(const anvil_type_t *type, size_t align)
{
    size_t natural = type && type->align ? type->align : 1;
    return align > natural ? align : natural;
}

/* `aligns` (NULL: none) gives each member an alignment beyond its type's
 * (0: the type's), as C's _Alignas: a power of two at least the natural
 * one, which places the member and raises the record's alignment. */
static bool record_set_body(anvil_type_t *type, anvil_type_t **fields, const size_t *aligns,
                            size_t num_fields, bool packed, bool is_union)
{
    if (!type || type->kind != ANVIL_TYPE_STRUCT ||
        !type->data.struc.identified || type->data.struc.complete) {
        if (type && type->owner_ctx)
            anvil_set_error(type->owner_ctx, ANVIL_ERR_INVALID_TYPE,
                            "Struct body may only be set once on an opaque identified struct");
        return false;
    }
    anvil_ctx_t *ctx = type->owner_ctx;
    if (!ctx || !ctx->target_configured) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                                 "Select a target before defining types");
        return false;
    }
    if ((num_fields && !fields) ||
        num_fields > SIZE_MAX / sizeof(*fields) ||
        num_fields > SIZE_MAX / sizeof(size_t)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Invalid struct body");
        return false;
    }
    for (size_t i = 0; i < num_fields; i++) {
        if (!fields[i] || fields[i]->owner_ctx != ctx ||
            fields[i]->kind == ANVIL_TYPE_VOID ||
            fields[i]->kind == ANVIL_TYPE_FUNC || fields[i]->align == 0) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Struct fields must be sized first-class types from the same context");
            return false;
        }
        size_t align = aligns ? aligns[i] : 0;
        if ((align && packed) || !anvil_alignment_fits(align, fields[i])) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "A member alignment must be a power of two at least its type's, in a record that is not packed");
            return false;
        }
    }

    anvil_type_t **new_fields = NULL;
    size_t *new_offsets = NULL;
    if (num_fields) {
        new_fields = anvil_ctx_malloc(ctx, num_fields * sizeof(*new_fields));
        new_offsets = anvil_ctx_malloc(ctx, num_fields * sizeof(*new_offsets));
        if (!new_fields || !new_offsets) {
            free(new_fields);
            free(new_offsets);
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Out of memory defining struct body");
            return false;
        }
    }

    size_t offset = 0;
    size_t union_size = 0;
    size_t max_align = packed ? 1 : ctx->data_layout.aggregate_abi_align;
    size_t max_preferred = packed ? 1
                                  : ctx->data_layout.aggregate_preferred_align;
    for (size_t i = 0; i < num_fields; i++) {
        size_t field_align = packed ? 1 : aligns && aligns[i] ? aligns[i] : fields[i]->align;
        if (!checked_align_up(offset, field_align, &offset) ||
            fields[i]->size > SIZE_MAX - offset) {
            free(new_fields);
            free(new_offsets);
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Struct layout overflows size_t");
            return false;
        }
        new_fields[i] = fields[i];
        if (is_union) {
            /* Members overlap at offset 0; the size is the largest one. */
            new_offsets[i] = 0;
            if (fields[i]->size > union_size) union_size = fields[i]->size;
        } else {
            new_offsets[i] = offset;
            offset += fields[i]->size;
        }
        if (field_align > max_align) max_align = field_align;
        if (fields[i]->preferred_align > max_preferred)
            max_preferred = fields[i]->preferred_align;
        if (field_align > max_preferred)
            max_preferred = field_align;
    }
    if (is_union) offset = union_size;
    size_t total = offset;
    if (!packed && !checked_align_up(offset, max_align, &total)) {
        free(new_fields);
        free(new_offsets);
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                        "Struct tail padding overflows size_t");
        return false;
    }

    type->data.struc.fields = new_fields;
    type->data.struc.offsets = new_offsets;
    type->data.struc.num_fields = num_fields;
    type->data.struc.packed = packed;
    type->data.struc.is_union = is_union;
    type->data.struc.complete = true;
    type->size = total;
    type->align = packed ? 1 : max_align;
    type->preferred_align = packed ? 1 : max_preferred;
    return true;
}

bool anvil_type_struct_set_body(anvil_type_t *type, anvil_type_t **fields,
                                size_t num_fields, bool packed)
{
    return record_set_body(type, fields, NULL, num_fields, packed, false);
}

bool anvil_type_struct_set_body_aligned(anvil_type_t *type, anvil_type_t **fields, const size_t *aligns, size_t num_fields)
{
    return record_set_body(type, fields, aligns, num_fields, false, false);
}

bool anvil_type_union_set_body(anvil_type_t *type, anvil_type_t **members,
                               size_t num_members)
{
    return anvil_type_union_set_body_aligned(type, members, NULL, num_members);
}

bool anvil_type_union_set_body_aligned(anvil_type_t *type, anvil_type_t **members, const size_t *aligns, size_t num_members)
{
    if (num_members == 0) {
        if (type && type->owner_ctx)
            anvil_set_error(type->owner_ctx, ANVIL_ERR_INVALID_TYPE,
                            "A union needs at least one member");
        return false;
    }
    return record_set_body(type, members, aligns, num_members, false, true);
}

bool anvil_type_is_union(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT && type->data.struc.is_union;
}

anvil_type_t *anvil_type_literal_struct(anvil_ctx_t *ctx,
                                         anvil_type_t **fields,
                                         size_t num_fields, bool packed)
{
    if (!ctx || !ctx->target_configured) {
        if (ctx) anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                                 "Select a target before creating types");
        return NULL;
    }
    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_STRUCT);
    if (!type) return NULL;
    type->data.struc.identified = true; /* reuse transactional body builder */
    if (!anvil_type_struct_set_body(type, fields, num_fields, packed)) {
        anvil_type_free(type);
        return NULL;
    }
    type->data.struc.identified = false;
    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

anvil_type_t *anvil_type_struct(anvil_ctx_t *ctx, const char *name,
                                 anvil_type_t **fields, size_t num_fields)
{
    if (!name) return anvil_type_literal_struct(ctx, fields, num_fields, false);
    anvil_type_t *type = anvil_type_named_struct(ctx, name);
    if (!type || !anvil_type_struct_set_body(type, fields, num_fields, false))
        return NULL;
    return type;
}

anvil_type_t *anvil_type_array(anvil_ctx_t *ctx, anvil_type_t *elem, size_t count)
{
    if (!ctx || !ctx->target_configured || !elem || elem->owner_ctx != ctx || elem->align == 0 ||
        elem->kind == ANVIL_TYPE_VOID || elem->kind == ANVIL_TYPE_FUNC ||
        (count != 0 && elem->size > SIZE_MAX / count)) {
        if (ctx && !ctx->target_configured)
            anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                            "Select a target before creating types");
        return NULL;
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_ARRAY);
    if (!type) return NULL;

    type->data.array.elem = elem;
    type->data.array.count = count;
    type->size = elem->size * count;
    type->align = elem->align;
    type->preferred_align = elem->preferred_align;
    
    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

/* A vector's lanes are floating-point or integer values but i1. */
static bool vector_lane_type(anvil_type_t *element)
{
    return anvil_type_is_floating(element) || (anvil_type_is_integer(element) && element->kind != ANVIL_TYPE_I1);
}

anvil_type_t *anvil_type_vector(anvil_ctx_t *ctx, anvil_type_t *element, size_t lanes)
{
    if (!ctx || !ctx->target_configured || !element || element->owner_ctx != ctx || !vector_lane_type(element) ||
        lanes < 2 || lanes > ANVIL_VECTOR_MAX_LANES || (lanes & (lanes - 1)))
    {
        if (ctx)
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Vector requires 2 to %d (a power of two) floating-point or integer lanes in the current context",
                            ANVIL_VECTOR_MAX_LANES);

        return NULL;
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_VECTOR);
    if (!type)
        return NULL;

    type->data.vector.element = element;
    type->data.vector.lanes = lanes;
    type->size = element->size * lanes;
    type->align = element->align;
    type->preferred_align = type->size;
    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

anvil_type_t *anvil_type_vector_mask(anvil_ctx_t *ctx, anvil_type_t *vector)
{
    if (!ctx || !vector || vector->kind != ANVIL_TYPE_VECTOR)
        return NULL;
    anvil_type_t *lane = anvil_type_int_of_width(ctx, (unsigned)vector->data.vector.element->size * 8, true);
    return lane ? anvil_type_vector(ctx, lane, vector->data.vector.lanes) : NULL;
}

anvil_type_t *anvil_type_vector_element(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_VECTOR ? type->data.vector.element : NULL;
}

size_t anvil_type_vector_lanes(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_VECTOR ? type->data.vector.lanes : 0;
}

bool anvil_vector_shape_is_scalar(anvil_vector_shape_t shape)
{
    return shape == ANVIL_VECTOR_SHAPE_SCALAR || shape == ANVIL_VECTOR_SHAPE_LOAD || shape == ANVIL_VECTOR_SHAPE_STORE;
}

unsigned anvil_vector_shape_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    if (!ctx || !type || type->owner_ctx != ctx || (type->kind == ANVIL_TYPE_VECTOR) == anvil_vector_shape_is_scalar(shape) ||
        !ctx->backend || !ctx->backend->ops->vector_operation_cost)
        return 0;

    return ctx->backend->ops->vector_operation_cost(ctx->backend, operation, type, shape);
}

unsigned anvil_vector_operation_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type)
{
    return anvil_vector_shape_cost(ctx, operation, type, ANVIL_VECTOR_SHAPE_LANES);
}

size_t anvil_vector_preferred_bytes(anvil_ctx_t *ctx, anvil_type_t *element)
{
    if (!ctx || !element || element->owner_ctx != ctx || !vector_lane_type(element) || !ctx->backend ||
        !ctx->backend->ops->preferred_vector_bytes)
        return 0;
    const anvil_backend_ops_t *ops = ctx->backend->ops;
    size_t bytes = ops->preferred_vector_bytes(ctx->backend, element);
    if (!ctx->vector_width_limit)
        return bytes;
    /* A width the user sets replaces the tuning, within what the CPU runs. */
    size_t widest = ops->widest_vector_bytes ? ops->widest_vector_bytes(ctx->backend, element) : bytes;
    return ctx->vector_width_limit < widest ? ctx->vector_width_limit : widest;
}

unsigned anvil_ctx_register_count(anvil_ctx_t *ctx, anvil_register_file_t file)
{
    if (!ctx || !ctx->backend)
        return 0;
    if (ctx->backend->ops->register_count)
        return ctx->backend->ops->register_count(ctx->backend, file);
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    int count = !arch ? 0 : file == ANVIL_REGISTERS_GENERAL ? arch->num_gpr : arch->num_fpr;
    return count > 0 ? (unsigned)count : 0;
}

/* The target's price of `op`'s own form on a `bits`-wide word (32 or 64),
 * 0 where it has none. */
static unsigned bit_form_price(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    if (!ctx || (bits != 32 && bits != 64))
        return 0;
    return anvil_vector_shape_cost(ctx, op, bits == 64 ? anvil_type_u64(ctx) : anvil_type_u32(ctx), ANVIL_VECTOR_SHAPE_SCALAR);
}

bool anvil_bit_form_priced(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    return bit_form_price(ctx, op, bits) != 0;
}

/* The instructions ir_lower_bits.c adds around a count: the SWAR
 * population count; a 32-bit leading count's zero extension and
 * subtraction around the 64-bit one; a trailing count's ~x & (x - 1)
 * before the population count of it, and the subtraction from the width
 * after a leading count of it; the whole de Bruijn lookup of a trailing
 * count (x & -x, the multiply, the shift, the table's address, the index
 * added, the load, the stored count less one, and a zero operand's
 * correction: a subtraction, a shift, a mask and an add); the generic
 * leading count's OR and shift per doubling of the smear and the
 * complement before its population count; a 64-bit byte swap's halves
 * joined (a shift down, two zero extensions, a shift up and an OR); and
 * the generic byte swap's rotate by half where the target has none (two
 * shifts and an OR) and each narrower exchange (two masks, two shifts and
 * an OR). */
enum {
    BIT_SWAR_POPULATION_STEPS = 12,
    BIT_WIDER_LEADING_STEPS = 2,
    BIT_TRAILING_BELOW_STEPS = 3,
    BIT_TRAILING_LEADING_STEPS = BIT_TRAILING_BELOW_STEPS + 1,
    BIT_TRAILING_TABLE_STEPS = 12,
    BIT_SMEAR_STEPS = 2,
    BIT_COMPLEMENT_STEPS = 1,
    BIT_HALVES_STEPS = 5,
    BIT_ROTATE_STEPS = 3,
    BIT_EXCHANGE_STEPS = 5,
};

static unsigned bit_cost_sum(unsigned a, unsigned b)
{
    return a > UINT_MAX - b ? UINT_MAX : a + b;
}

static unsigned bit_word_cost(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits);

/* What `op` on a `bits`-wide word costs by the route `how`: the target's
 * price of each count it uses plus the instructions around them, UINT_MAX
 * where the route does not compute `op` at that width (a trailing count
 * has no generic sequence of its own). */
static unsigned bit_route_cost(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits, anvil_bit_route_t how)
{
    unsigned price, steps;
    switch (how) {
    case ANVIL_BIT_ROUTE_PRICED:
        price = bit_form_price(ctx, op, bits);
        return price ? price : UINT_MAX;
    case ANVIL_BIT_ROUTE_WIDER:
        return op == ANVIL_OP_CTLZ && bits == 32 ? bit_cost_sum(bit_route_cost(ctx, op, 64, ANVIL_BIT_ROUTE_PRICED), BIT_WIDER_LEADING_STEPS) : UINT_MAX;
    case ANVIL_BIT_ROUTE_POPULATION:
        return op == ANVIL_OP_CTTZ ? bit_cost_sum(bit_word_cost(ctx, ANVIL_OP_CTPOP, bits), BIT_TRAILING_BELOW_STEPS) : UINT_MAX;
    case ANVIL_BIT_ROUTE_LEADING:
        return op == ANVIL_OP_CTTZ ? bit_cost_sum(bit_word_cost(ctx, ANVIL_OP_CTLZ, bits), BIT_TRAILING_LEADING_STEPS) : UINT_MAX;
    case ANVIL_BIT_ROUTE_TABLE:
        return op == ANVIL_OP_CTTZ ? BIT_TRAILING_TABLE_STEPS : UINT_MAX;
    case ANVIL_BIT_ROUTE_HALVES:
        if (op != ANVIL_OP_BSWAP || bits != 64)
            return UINT_MAX;
        price = bit_word_cost(ctx, ANVIL_OP_BSWAP, 32);
        return bit_cost_sum(bit_cost_sum(price, price), BIT_HALVES_STEPS);
    case ANVIL_BIT_ROUTE_GENERIC:
        switch (op) {
        case ANVIL_OP_CTPOP:
            return BIT_SWAR_POPULATION_STEPS;
        case ANVIL_OP_CTLZ:
            steps = BIT_COMPLEMENT_STEPS;
            for (unsigned shift = 1; shift < bits; shift *= 2)
                steps += BIT_SMEAR_STEPS;
            return bit_cost_sum(steps, bit_word_cost(ctx, ANVIL_OP_CTPOP, bits));
        case ANVIL_OP_BSWAP:
            price = bit_form_price(ctx, ANVIL_OP_ROTL, bits);
            steps = price ? price : BIT_ROTATE_STEPS;
            for (unsigned width = bits / 4; width >= 8; width /= 2)
                steps = bit_cost_sum(steps, BIT_EXCHANGE_STEPS);
            return steps;
        default:
            return UINT_MAX;
        }
    }
    return UINT_MAX;
}

/* The cheapest route of `op` on a `bits`-wide word, the first of them on
 * a tie: the target's own form, then the routes through other counts, then
 * the generic sequence. */
anvil_bit_route_t anvil_bit_route(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    static const anvil_bit_route_t routes[] = {
        ANVIL_BIT_ROUTE_PRICED, ANVIL_BIT_ROUTE_WIDER, ANVIL_BIT_ROUTE_POPULATION, ANVIL_BIT_ROUTE_LEADING,
        ANVIL_BIT_ROUTE_HALVES, ANVIL_BIT_ROUTE_TABLE, ANVIL_BIT_ROUTE_GENERIC,
    };
    if (op != ANVIL_OP_CTPOP && op != ANVIL_OP_CTLZ && op != ANVIL_OP_CTTZ && op != ANVIL_OP_BSWAP)
        return ANVIL_BIT_ROUTE_GENERIC;
    anvil_bit_route_t best = ANVIL_BIT_ROUTE_GENERIC;
    unsigned cheapest = UINT_MAX;
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        unsigned cost = bit_route_cost(ctx, op, bits, routes[i]);
        if (cost < cheapest) {
            cheapest = cost;
            best = routes[i];
        }
    }
    return best;
}

static unsigned bit_word_cost(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    return bit_route_cost(ctx, op, bits, anvil_bit_route(ctx, op, bits));
}

/* The word a `bits`-wide integer's bit operation runs on (a narrow value
 * its 32-bit extension, a value of two words each word), 0 past 64 bits. */
static unsigned bit_word(anvil_ctx_t *ctx, unsigned bits)
{
    const anvil_arch_info_t *arch = ctx ? anvil_ctx_get_arch_info(ctx) : NULL;
    if (!arch || bits == 0 || bits > 64)
        return 0;
    return bits <= 32 || arch->word_size < 8 ? 32 : 64;
}

bool anvil_bit_operation_native(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    unsigned word = bit_word(ctx, bits);
    return word && anvil_bit_route(ctx, op, word) != ANVIL_BIT_ROUTE_GENERIC;
}

unsigned anvil_bit_operation_cost(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits)
{
    unsigned word = bit_word(ctx, bits);
    unsigned cost = word ? bit_word_cost(ctx, op, word) : 0;
    if (cost == UINT_MAX)
        return 0;
    return bits > word ? bit_cost_sum(cost, cost) : cost;
}

uint64_t anvil_repeated_pattern(uint64_t pattern, unsigned period, unsigned bits)
{
    uint64_t value = 0;
    for (unsigned at = 0; at < bits; at += period)
        value |= pattern << at;
    return value;
}

anvil_cc_t anvil_ctx_local_call_convention(anvil_ctx_t *ctx)
{
    anvil_cc_t local = ANVIL_CC_DEFAULT, resolved;
    if (ctx && ctx->backend && ctx->backend->ops->local_call_convention)
        local = ctx->backend->ops->local_call_convention(ctx->backend);
    return local != ANVIL_CC_DEFAULT && anvil_cc_resolve(ctx, local, &resolved) && resolved == local ? local : ANVIL_CC_DEFAULT;
}

/* Without the target's answer, the largest natural alignment, which every
 * target gives any object. */
static size_t natural_object_alignment(const anvil_ctx_t *ctx)
{
    const anvil_data_layout_t *dl = &ctx->data_layout;
    size_t largest = dl->aggregate_abi_align;
    const anvil_layout_entry_t *entries[] = {&dl->pointer, &dl->i64, &dl->f64};
    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++)
        if (entries[i]->abi_align > largest)
            largest = entries[i]->abi_align;
    return largest;
}

size_t anvil_ctx_max_stack_alignment(anvil_ctx_t *ctx)
{
    if (!ctx)
        return 0;
    size_t limit = ctx->backend && ctx->backend->ops->max_stack_alignment ? ctx->backend->ops->max_stack_alignment(ctx->backend) : 0;
    return limit ? limit : natural_object_alignment(ctx);
}

size_t anvil_ctx_max_global_alignment(anvil_ctx_t *ctx)
{
    if (!ctx)
        return 0;
    size_t limit = ctx->backend && ctx->backend->ops->max_global_alignment ? ctx->backend->ops->max_global_alignment(ctx->backend) : 0;
    return limit ? limit : natural_object_alignment(ctx);
}

bool anvil_ctx_indexed_displacement(anvil_ctx_t *ctx, int64_t displacement, size_t access_bytes)
{
    return ctx && ctx->backend && ctx->backend->ops->indexed_displacement &&
           ctx->backend->ops->indexed_displacement(ctx->backend, displacement, access_bytes);
}

bool anvil_ctx_shift_subtract_multiplies(anvil_ctx_t *ctx)
{
    return ctx && ctx->backend && ctx->backend->ops->shift_subtract_multiplies && ctx->backend->ops->shift_subtract_multiplies(ctx->backend);
}

unsigned anvil_ctx_division_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type)
{
    if (!ctx || !ctx->backend || !ctx->backend->ops->division_cost || !type)
        return 0;
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    if (arch && anvil_type_bit_width(type) > (unsigned)arch->word_size * 8)
        return ANVIL_RUNTIME_DIVISION_COST;
    return ctx->backend->ops->division_cost(ctx->backend, operation, type);
}

unsigned anvil_division_cost_multiplying_back(anvil_op_t operation, unsigned quotient)
{
    return operation == ANVIL_OP_SMOD || operation == ANVIL_OP_UMOD ? quotient + ANVIL_MULTIPLY_BACK_COST : quotient;
}

bool anvil_ctx_select_spreads_constant_adds(anvil_ctx_t *ctx)
{
    return ctx && ctx->backend && ctx->backend->ops->select_spreads_constant_adds &&
           ctx->backend->ops->select_spreads_constant_adds(ctx->backend);
}

bool anvil_ctx_select_branchless(anvil_ctx_t *ctx, anvil_type_t *type, const anvil_func_t *func, const anvil_select_query_t *query)
{
    if (!type || !query)
        return false;
    anvil_select_query_t typed = *query;
    typed.kind = anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_PTR            ? ANVIL_SELECT_INTEGER
                 : type->kind == ANVIL_TYPE_F32 || type->kind == ANVIL_TYPE_F64 ? ANVIL_SELECT_FLOATING
                                                                                : ANVIL_SELECT_OTHER;
    if (typed.kind == ANVIL_SELECT_OTHER)
        return false;
    typed.fp_environment_kept = func ? !anvil_func_fp_environment_free(func) : !ctx || ctx->fp_environment_accessed || ctx->fp_format == ANVIL_FP_HFP;
    if (!ctx || !ctx->backend || !ctx->backend->ops->select_branchless)
        return true;
    return ctx->backend->ops->select_branchless(ctx->backend, &typed);
}

bool anvil_ctx_compare_immediate(anvil_ctx_t *ctx, int64_t value, unsigned bits, bool is_unsigned)
{
    return ctx && ctx->backend && ctx->backend->ops->compare_immediate && ctx->backend->ops->compare_immediate(ctx->backend, value, bits, is_unsigned);
}

size_t anvil_ctx_aggregate_register_parts(anvil_ctx_t *ctx, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    if (!ctx || !ctx->backend || !ctx->backend->ops->aggregate_register_parts || !type || !type->size)
        return 0;
    size_t count = ctx->backend->ops->aggregate_register_parts(ctx->backend, cc, type, is_return, parts);
    size_t end = 0;
    for (size_t index = 0; index < count && count <= ANVIL_ABI_MAX_PARTS; index++) {
        size_t size = parts[index].size;
        bool sized = parts[index].fp ? size == 4 || size == 8 : size == 1 || size == 2 || size == 4 || size == 8;
        if (!sized || parts[index].offset != end)
            return 0;
        end += size;
    }
    return count <= ANVIL_ABI_MAX_PARTS && end == type->size ? count : 0;
}

bool anvil_ctx_operation_immediate(anvil_ctx_t *ctx, anvil_op_t op, int64_t value, unsigned bits)
{
    return ctx && ctx->backend && ctx->backend->ops->operation_immediate && ctx->backend->ops->operation_immediate(ctx->backend, op, value, bits);
}

bool anvil_cc_resolve(const anvil_ctx_t *ctx, anvil_cc_t requested,
                      anvil_cc_t *effective)
{
    if (effective) *effective = ANVIL_CC_DEFAULT;
    if (!ctx || !ctx->target_configured || !effective ||
        (unsigned)requested > (unsigned)ANVIL_CC_MVS) {
        return false;
    }

    const anvil_arch_info_t *info = anvil_arch_get_info(ctx->arch);
    for (size_t r = 0; info && r < sizeof(info->cc_rules) / sizeof(info->cc_rules[0]); r++) {
        if (!(info->cc_rules[r].abis & ANVIL_ABI_BIT(ctx->abi)))
            continue;
        if (requested == ANVIL_CC_DEFAULT || (info->cc_rules[r].synonyms & ANVIL_CC_BIT(requested)))
            *effective = info->cc_rules[r].cc;
        else if (info->cc_rules[r].own & ANVIL_CC_BIT(requested))
            *effective = requested;
        else
            return false;
        return true;
    }
    return false;
}

anvil_type_t *anvil_type_func_cc(anvil_ctx_t *ctx, anvil_type_t *ret,
                                  anvil_type_t **params, size_t num_params,
                                  bool variadic, anvil_cc_t cc)
{
    return anvil_type_func_attrs(ctx, ret, params, NULL, num_params, variadic, cc);
}

static bool param_is_aggregate_pointer(const anvil_type_t *type)
{
    const anvil_type_t *pointee = type && type->kind == ANVIL_TYPE_PTR
        ? type->data.pointee : NULL;
    return pointee && anvil_sem_type_is_sized(pointee) && pointee->size > 0 &&
           (pointee->kind == ANVIL_TYPE_STRUCT || pointee->kind == ANVIL_TYPE_ARRAY);
}

anvil_param_attr_t anvil_type_func_param_attr(const anvil_type_t *type,
                                              size_t index)
{
    if (!type || type->kind != ANVIL_TYPE_FUNC ||
        index >= type->data.func.num_params || !type->data.func.param_attrs)
        return ANVIL_PARAM_PLAIN;
    return (anvil_param_attr_t)type->data.func.param_attrs[index];
}

anvil_type_t *anvil_type_func_attrs(anvil_ctx_t *ctx, anvil_type_t *ret,
                                    anvil_type_t **params,
                                    const anvil_param_attr_t *attrs,
                                    size_t num_params, bool variadic,
                                    anvil_cc_t cc)
{
    anvil_cc_t effective_cc = ANVIL_CC_DEFAULT;
    if (!ctx) return NULL;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before creating types");
        return NULL;
    }
    if ((ret && (ret->owner_ctx != ctx || ret->kind == ANVIL_TYPE_FUNC ||
                 (ret->kind != ANVIL_TYPE_VOID &&
                  !anvil_sem_type_is_sized(ret))))) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                        "Function return type must be void or a sized type from its context");
        return NULL;
    }
    if ((num_params > 0 && !params)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Function parameter array is missing");
        return NULL;
    }
    if (num_params > SIZE_MAX / sizeof(anvil_type_t *)) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Function parameter array size overflows size_t");
        return NULL;
    }
    if (!anvil_cc_resolve(ctx, cc, &effective_cc)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Calling convention is incompatible with the selected target/ABI");
        return NULL;
    }
    if (variadic && (effective_cc == ANVIL_CC_STDCALL ||
                     effective_cc == ANVIL_CC_FASTCALL)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Variadic x86 functions require the caller-cleanup CDECL convention");
        return NULL;
    }
    for (size_t i = 0; i < num_params; i++) {
        if (!params[i] || params[i]->owner_ctx != ctx ||
            params[i]->kind == ANVIL_TYPE_VOID ||
            params[i]->kind == ANVIL_TYPE_FUNC ||
            !anvil_sem_type_is_sized(params[i])) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "Function parameter must be a sized non-function type from its context");
            return NULL;
        }
    }

    bool any_attr = false;
    for (size_t i = 0; attrs && i < num_params; i++) {
        if (attrs[i] == ANVIL_PARAM_PLAIN) continue;
        any_attr = true;
        bool valid = (attrs[i] == ANVIL_PARAM_BYVAL ||
                      (attrs[i] == ANVIL_PARAM_SRET && i == 0 &&
                       (!ret || ret->kind == ANVIL_TYPE_VOID))) &&
                     param_is_aggregate_pointer(params[i]);
        if (!valid) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE,
                            "BYVAL/SRET parameters must point to a sized struct or array; "
                            "SRET is only the first parameter of a void function");
            return NULL;
        }
    }

    anvil_type_t *type = anvil_type_create(ctx, ANVIL_TYPE_FUNC);
    if (!type) return NULL;

    if (any_attr) {
        type->data.func.param_attrs = anvil_ctx_calloc(ctx, num_params, 1);
        if (!type->data.func.param_attrs) {
            anvil_type_free(type);
            return NULL;
        }
        for (size_t i = 0; i < num_params; i++)
            type->data.func.param_attrs[i] = (unsigned char)attrs[i];
    }
    type->data.func.ret = ret ? ret : ctx->type_void;
    type->data.func.num_params = num_params;
    type->data.func.variadic = variadic;
    type->data.func.cc = effective_cc;
    
    if (num_params > 0) {
        type->data.func.params = anvil_ctx_calloc(ctx, num_params,
                                                  sizeof(anvil_type_t *));
        if (!type->data.func.params) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Out of memory creating function type");
            anvil_type_free(type);
            return NULL;
        }
        memcpy(type->data.func.params, params, num_params * sizeof(anvil_type_t *));
    }
    
    /* Function types don't have a meaningful size */
    type->size = 0;
    type->align = 1;
    type->preferred_align = 1;
    
    type_register(ctx, type);
    anvil_ctx_freeze_target(ctx);
    return type;
}

anvil_type_t *anvil_type_func(anvil_ctx_t *ctx, anvil_type_t *ret,
                               anvil_type_t **params, size_t num_params,
                               bool variadic)
{
    return anvil_type_func_cc(ctx, ret, params, num_params, variadic,
                              ANVIL_CC_DEFAULT);
}

anvil_cc_t anvil_type_func_cc_value(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_FUNC
               ? type->data.func.cc : ANVIL_CC_DEFAULT;
}

typedef struct type_pair {
    const anvil_type_t *lhs;
    const anvil_type_t *rhs;
    const struct type_pair *parent;
} type_pair_t;

static bool types_equal_graph(const anvil_type_t *lhs,
                              const anvil_type_t *rhs,
                              const type_pair_t *parents)
{
    if (lhs == rhs) return true;
    if (!lhs || !rhs || lhs->owner_ctx != rhs->owner_ctx ||
        lhs->kind != rhs->kind) {
        return false;
    }
    for (const type_pair_t *p = parents; p; p = p->parent) {
        if (p->lhs == lhs && p->rhs == rhs) return true;
    }
    type_pair_t pair = { lhs, rhs, parents };

    switch (lhs->kind) {
        case ANVIL_TYPE_VOID:
        case ANVIL_TYPE_I1:
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U8:
        case ANVIL_TYPE_U16:
        case ANVIL_TYPE_U32:
        case ANVIL_TYPE_U64:
        case ANVIL_TYPE_F32:
        case ANVIL_TYPE_F64:
            return true;
        case ANVIL_TYPE_DECIMAL:
            return lhs->data.decimal.encoding == rhs->data.decimal.encoding &&
                   lhs->data.decimal.precision == rhs->data.decimal.precision &&
                   lhs->data.decimal.scale == rhs->data.decimal.scale &&
                   lhs->data.decimal.is_signed == rhs->data.decimal.is_signed;
        case ANVIL_TYPE_PTR:
            return types_equal_graph(lhs->data.pointee, rhs->data.pointee,
                                     &pair);
        case ANVIL_TYPE_ARRAY:
            return lhs->data.array.count == rhs->data.array.count &&
                   types_equal_graph(lhs->data.array.elem, rhs->data.array.elem,
                                     &pair);
        case ANVIL_TYPE_VECTOR:
            return lhs->data.vector.lanes == rhs->data.vector.lanes &&
                   types_equal_graph(lhs->data.vector.element, rhs->data.vector.element, &pair);
        case ANVIL_TYPE_STRUCT:
            if (lhs->data.struc.identified || rhs->data.struc.identified)
                return false; /* distinct identified types are nominal */
            if (!lhs->data.struc.complete || !rhs->data.struc.complete)
                return false;
            if (lhs->data.struc.num_fields != rhs->data.struc.num_fields ||
                lhs->data.struc.packed != rhs->data.struc.packed ||
                lhs->data.struc.is_union != rhs->data.struc.is_union) {
                return false;
            }
            for (size_t i = 0; i < lhs->data.struc.num_fields; i++) {
                if (!types_equal_graph(lhs->data.struc.fields[i],
                                       rhs->data.struc.fields[i], &pair)) {
                    return false;
                }
            }
            return true;
        case ANVIL_TYPE_FUNC:
            if (lhs->data.func.num_params != rhs->data.func.num_params ||
                lhs->data.func.variadic != rhs->data.func.variadic ||
                lhs->data.func.cc != rhs->data.func.cc ||
                !types_equal_graph(lhs->data.func.ret, rhs->data.func.ret,
                                   &pair)) {
                return false;
            }
            for (size_t i = 0; i < lhs->data.func.num_params; i++) {
                if (!types_equal_graph(lhs->data.func.params[i],
                                       rhs->data.func.params[i], &pair) ||
                    anvil_type_func_param_attr(lhs, i) !=
                        anvil_type_func_param_attr(rhs, i)) {
                    return false;
                }
            }
            return true;
    }
    return false;
}

bool anvil_types_equal(const anvil_type_t *lhs, const anvil_type_t *rhs)
{
    return types_equal_graph(lhs, rhs, NULL);
}

bool anvil_gep_analyze_step(anvil_type_t **current,
                            const anvil_value_t *index,
                            size_t index_ordinal,
                            anvil_gep_step_t *step)
{
    if (!current || !*current || !index || !step ||
        !anvil_type_is_integer(index->type) ||
        index->type->kind == ANVIL_TYPE_I1) return false;
    anvil_type_t *type = *current;
    if (index_ordinal == 0) {
        step->kind = ANVIL_GEP_STEP_SCALE;
        step->amount = type->size;
        step->result_type = type;
        return true;
    }
    if (type->kind == ANVIL_TYPE_ARRAY) {
        type = type->data.array.elem;
        step->kind = ANVIL_GEP_STEP_SCALE;
        step->amount = type->size;
        step->result_type = type;
        *current = type;
        return true;
    }
    if (type->kind == ANVIL_TYPE_STRUCT && type->data.struc.complete &&
        index->kind == ANVIL_VAL_CONST_INT && index->data.i >= 0 &&
        (size_t)index->data.i < type->data.struc.num_fields) {
        size_t field = (size_t)index->data.i;
        step->kind = ANVIL_GEP_STEP_FIELD_OFFSET;
        step->amount = type->data.struc.offsets[field];
        type = type->data.struc.fields[field];
        step->result_type = type;
        *current = type;
        return true;
    }
    return false;
}

bool anvil_gep_const_step_offset(const anvil_gep_step_t *step,
                                 const anvil_value_t *index,
                                 int64_t *offset)
{
    if (!step || !index || !offset || step->amount > (size_t)INT64_MAX)
        return false;
    if (step->kind == ANVIL_GEP_STEP_FIELD_OFFSET) {
        *offset = (int64_t)step->amount;
        return true;
    }
    if (index->kind != ANVIL_VAL_CONST_INT) return false;
    unsigned ptr_bits = index->owner_ctx
        ? (unsigned)(index->owner_ctx->data_layout.pointer.size * 8) : 64;
    if (ptr_bits == 0 || ptr_bits > 64) return false;
    uint64_t bits = index->data.u & anvil_opt_width_mask(ptr_bits);
    bool is_unsigned = index->type && !index->type->is_signed;
    if (is_unsigned && bits > (uint64_t)INT64_MAX) return false;
    int64_t signed_index = anvil_opt_extend(bits, ptr_bits, !is_unsigned);
    return !__builtin_mul_overflow(signed_index, (int64_t)step->amount,
                                   offset);
}

bool anvil_gep_accumulate_offset(int64_t *total, int64_t step_offset)
{
    if (!total) return false;
    int64_t result;
    if (__builtin_add_overflow(*total, step_offset, &result)) return false;
    *total = result;
    return true;
}

size_t anvil_type_size(anvil_type_t *type)
{
    return type ? type->size : 0;
}

unsigned anvil_type_bit_width(const anvil_type_t *type)
{
    if (!type) return 0;
    switch (type->kind) {
        case ANVIL_TYPE_I1: return 1;
        case ANVIL_TYPE_I8: case ANVIL_TYPE_U8: return 8;
        case ANVIL_TYPE_I16: case ANVIL_TYPE_U16: return 16;
        case ANVIL_TYPE_I32: case ANVIL_TYPE_U32:
        case ANVIL_TYPE_F32: return 32;
        case ANVIL_TYPE_I64: case ANVIL_TYPE_U64:
        case ANVIL_TYPE_F64: return 64;
        case ANVIL_TYPE_PTR:
            return type->size <= UINT_MAX / 8 ? (unsigned)(type->size * 8) : 0;
        default:
            return 0;
    }
}

size_t anvil_type_align(anvil_type_t *type)
{
    return type ? type->align : 1;
}

size_t anvil_type_preferred_align(anvil_type_t *type)
{
    return type ? type->preferred_align : 1;
}

bool anvil_type_struct_is_identified(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           type->data.struc.identified;
}

bool anvil_type_struct_is_opaque(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           !type->data.struc.complete;
}

bool anvil_type_struct_is_packed(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           type->data.struc.complete && type->data.struc.packed;
}

const char *anvil_type_struct_name(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT
               ? type->data.struc.name : NULL;
}

size_t anvil_type_struct_field_count(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           type->data.struc.complete ? type->data.struc.num_fields : 0;
}

anvil_type_t *anvil_type_struct_field_type(const anvil_type_t *type,
                                            size_t field_idx)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           type->data.struc.complete &&
           field_idx < type->data.struc.num_fields
               ? type->data.struc.fields[field_idx] : NULL;
}

size_t anvil_type_struct_field_offset(const anvil_type_t *type,
                                      size_t field_idx)
{
    return type && type->kind == ANVIL_TYPE_STRUCT &&
           type->data.struc.complete &&
           field_idx < type->data.struc.num_fields
               ? type->data.struc.offsets[field_idx] : SIZE_MAX;
}

anvil_decimal_encoding_t anvil_type_decimal_encoding(anvil_type_t *type)
{
    if (!type || type->kind != ANVIL_TYPE_DECIMAL) {
        return ANVIL_DECIMAL_PACKED;
    }
    return type->data.decimal.encoding;
}

unsigned anvil_type_decimal_precision(anvil_type_t *type)
{
    if (!type || type->kind != ANVIL_TYPE_DECIMAL) return 0;
    return type->data.decimal.precision;
}

unsigned anvil_type_decimal_scale(anvil_type_t *type)
{
    if (!type || type->kind != ANVIL_TYPE_DECIMAL) return 0;
    return type->data.decimal.scale;
}

bool anvil_type_decimal_is_signed(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_DECIMAL && type->data.decimal.is_signed;
}

bool anvil_type_is_void(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_VOID;
}

bool anvil_type_is_bool(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_I1;
}

bool anvil_type_is_integer(anvil_type_t *type)
{
    if (!type) return false;
    switch (type->kind) {
        case ANVIL_TYPE_I1:
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U8:
        case ANVIL_TYPE_U16:
        case ANVIL_TYPE_U32:
        case ANVIL_TYPE_U64:
            return true;
        default:
            return false;
    }
}

bool anvil_type_is_floating(anvil_type_t *type)
{
    return type && (type->kind == ANVIL_TYPE_F32 ||
                    type->kind == ANVIL_TYPE_F64);
}

bool anvil_type_is_signed(anvil_type_t *type)
{
    return type ? type->is_signed : false;
}

bool anvil_type_is_pointer(anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_PTR;
}

bool anvil_sem_bool_type(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_I1;
}

bool anvil_sem_byte_pointer(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_PTR && type->data.pointee && type->data.pointee->kind == ANVIL_TYPE_I8;
}

bool anvil_sem_type_is_sized(const anvil_type_t *type)
{
    if (!type || type->kind == ANVIL_TYPE_VOID ||
        type->kind == ANVIL_TYPE_FUNC) return false;
    if (type->kind == ANVIL_TYPE_STRUCT)
        return type->data.struc.complete;
    if (type->kind == ANVIL_TYPE_ARRAY)
        return anvil_sem_type_is_sized(type->data.array.elem);
    return true;
}

/* The lane type of a vector; any other type is its own single lane. */
static const anvil_type_t *sem_lane_type(const anvil_type_t *type)
{
    return type->kind == ANVIL_TYPE_VECTOR ? type->data.vector.element : type;
}

/* An integer type (or vector of them) that arithmetic accepts: not i1. */
static bool sem_arithmetic_integer(const anvil_type_t *type)
{
    const anvil_type_t *lane = sem_lane_type(type);
    return anvil_type_is_integer((anvil_type_t *)lane) && lane->kind != ANVIL_TYPE_I1;
}

bool anvil_sem_shift_types(const anvil_type_t *value, const anvil_type_t *amount, const anvil_type_t *result)
{
    /* The amount may have any integer width.  A vector shifts each lane by
     * the matching lane of a vector amount, or every lane by one scalar. */
    if (!value || !amount || !result || !anvil_types_equal(value, result) || !sem_arithmetic_integer(value) ||
        !sem_arithmetic_integer(amount))
        return false;
    return amount->kind != ANVIL_TYPE_VECTOR || anvil_types_equal(amount, value);
}

bool anvil_sem_binary_types(anvil_op_t op, const anvil_type_t *lhs,
                            const anvil_type_t *rhs,
                            const anvil_type_t *result)
{
    if (!lhs || !rhs || !result || !anvil_types_equal(lhs, rhs) ||
        !anvil_types_equal(lhs, result)) return false;
    switch (op) {
        case ANVIL_OP_ADD: case ANVIL_OP_SUB: case ANVIL_OP_MUL:
        case ANVIL_OP_UMULH: case ANVIL_OP_SMULH:
        case ANVIL_OP_ADD_SAT_U: case ANVIL_OP_ADD_SAT_S:
        case ANVIL_OP_SUB_SAT_U: case ANVIL_OP_SUB_SAT_S:
        case ANVIL_OP_SMIN: case ANVIL_OP_SMAX:
        case ANVIL_OP_UMIN: case ANVIL_OP_UMAX:
            return sem_arithmetic_integer(lhs);
        case ANVIL_OP_AND: case ANVIL_OP_OR: case ANVIL_OP_XOR:
            return anvil_type_is_integer((anvil_type_t *)sem_lane_type(lhs));
        case ANVIL_OP_SDIV: case ANVIL_OP_SMOD:
            return anvil_type_is_integer((anvil_type_t *)lhs) &&
                   lhs->kind != ANVIL_TYPE_I1 && lhs->is_signed;
        case ANVIL_OP_UDIV: case ANVIL_OP_UMOD:
            return anvil_type_is_integer((anvil_type_t *)lhs) &&
                   lhs->kind != ANVIL_TYPE_I1 && !lhs->is_signed;
        case ANVIL_OP_SHL: case ANVIL_OP_SHR: case ANVIL_OP_SAR:
            /* Shift amount may have any integer width, so it is handled by
             * the builder/verifier separately. */
            return false;
        case ANVIL_OP_FADD: case ANVIL_OP_FSUB:
        case ANVIL_OP_FMUL: case ANVIL_OP_FDIV:
            return anvil_type_is_floating((anvil_type_t *)lhs) ||
                   (lhs->kind == ANVIL_TYPE_VECTOR && anvil_type_is_floating(lhs->data.vector.element));
        default:
            return false;
    }
}

bool anvil_sem_unary_types(anvil_op_t op, const anvil_type_t *operand,
                           const anvil_type_t *result)
{
    if (!operand || !result || !anvil_types_equal(operand, result)) return false;
    if (op == ANVIL_OP_NEG || op == ANVIL_OP_ABS)
        return sem_arithmetic_integer(operand);
    if (op == ANVIL_OP_NOT)
        return anvil_type_is_integer((anvil_type_t *)sem_lane_type(operand));
    if (op == ANVIL_OP_FNEG || op == ANVIL_OP_FABS || op == ANVIL_OP_FSQRT)
        return anvil_type_is_floating((anvil_type_t *)sem_lane_type(operand));
    if (op == ANVIL_OP_CTPOP || op == ANVIL_OP_CTLZ || op == ANVIL_OP_CTTZ)
        return sem_arithmetic_integer(operand);
    if (op == ANVIL_OP_BSWAP) {
        unsigned bits = sem_arithmetic_integer(operand) ? anvil_type_bit_width((anvil_type_t *)sem_lane_type(operand)) : 0;
        return bits == 16 || bits == 32 || bits == 64;
    }
    return false;
}

bool anvil_sem_mask_of(const anvil_type_t *mask, const anvil_type_t *vector)
{
    return mask && vector && mask->kind == ANVIL_TYPE_VECTOR && vector->kind == ANVIL_TYPE_VECTOR &&
           mask->data.vector.lanes == vector->data.vector.lanes && anvil_type_is_integer(mask->data.vector.element) &&
           mask->data.vector.element->size == vector->data.vector.element->size;
}

bool anvil_sem_cmp_types(anvil_op_t op, const anvil_type_t *lhs,
                         const anvil_type_t *rhs,
                         const anvil_type_t *result)
{
    /* Scalars compare to i1; vectors lane by lane to a lane mask. */
    if (!lhs || !rhs || !result || !anvil_types_equal(lhs, rhs) ||
        !(lhs->kind == ANVIL_TYPE_VECTOR ? anvil_sem_mask_of(result, lhs) : anvil_sem_bool_type(result))) return false;
    const anvil_type_t *lane = sem_lane_type(lhs);
    if (op == ANVIL_OP_FCMP)
        return anvil_type_is_floating((anvil_type_t *)lane);
    if (!anvil_op_is_compare(op)) return false;
    if (op == ANVIL_OP_CMP_EQ || op == ANVIL_OP_CMP_NE)
        return anvil_type_is_integer((anvil_type_t *)lane) ||
               lane->kind == ANVIL_TYPE_PTR;
    if (!anvil_type_is_integer((anvil_type_t *)lane)) return false;
    if (lane->kind == ANVIL_TYPE_I1) return false;
    if (anvil_op_is_unsigned_compare(op)) return !lane->is_signed;
    return lane->is_signed;
}

unsigned anvil_vector_widening(const anvil_type_t *wide, const anvil_type_t *narrow)
{
    if (!wide || !narrow || wide->kind != ANVIL_TYPE_VECTOR || narrow->kind != ANVIL_TYPE_VECTOR || wide->size != narrow->size ||
        !anvil_type_is_integer(wide->data.vector.element) || !anvil_type_is_integer(narrow->data.vector.element))
        return 0;
    size_t lanes = wide->data.vector.lanes, ratio = lanes ? narrow->data.vector.lanes / lanes : 0;
    return ratio * lanes == narrow->data.vector.lanes && (ratio == 2 || ratio == 4 || ratio == 8) ? (unsigned)ratio : 0;
}

anvil_vector_shape_t anvil_vector_widen_shape(unsigned ratio)
{
    return ratio == 8 ? ANVIL_VECTOR_SHAPE_WIDEN8 : ratio == 4 ? ANVIL_VECTOR_SHAPE_WIDEN4 : ANVIL_VECTOR_SHAPE_WIDEN2;
}

bool anvil_sem_accumulate_types(anvil_op_t op, const anvil_type_t *acc, const anvil_type_t *lanes, const anvil_type_t *result)
{
    return anvil_op_is_accumulate(op) && acc && result && anvil_types_equal(acc, result) && anvil_vector_widening(acc, lanes) != 0;
}

bool anvil_op_is_accumulate(anvil_op_t op)
{
    return op == ANVIL_OP_ACCUM_ZEXT || op == ANVIL_OP_ACCUM_SEXT;
}

bool anvil_op_is_dot(anvil_op_t op)
{
    return op == ANVIL_OP_DOT_ZEXT || op == ANVIL_OP_DOT_SEXT || op == ANVIL_OP_DOT_ZEXT_SEXT;
}

bool anvil_op_accumulates_lanes(anvil_op_t op)
{
    return anvil_op_is_accumulate(op) || anvil_op_is_dot(op);
}

bool anvil_sem_dot_types(anvil_op_t op, const anvil_type_t *acc, const anvil_type_t *a, const anvil_type_t *b, const anvil_type_t *result)
{
    unsigned ratio = anvil_vector_widening(acc, a);
    return anvil_op_is_dot(op) && acc && result && anvil_types_equal(acc, result) && a && b && anvil_types_equal(a, b) && (ratio == 2 || ratio == 4);
}

bool anvil_sem_masked_access_types(const anvil_value_t *pointer, const anvil_type_t *vector, const anvil_type_t *control)
{
    if (!vector || vector->kind != ANVIL_TYPE_VECTOR || !control || !anvil_types_equal(anvil_sem_memory_object_type(pointer), vector))
        return false;
    if (control->kind == ANVIL_TYPE_VECTOR)
        return anvil_sem_mask_of(control, vector);
    /* A count fills its register: an ABI may leave the bits above a
     * narrower one unspecified, and a count form reads the whole register. */
    return control->kind == ANVIL_TYPE_I32 || control->kind == ANVIL_TYPE_U32 || control->kind == ANVIL_TYPE_I64 || control->kind == ANVIL_TYPE_U64;
}

bool anvil_sem_fma_types(const anvil_type_t *a, const anvil_type_t *b, const anvil_type_t *c, const anvil_type_t *result)
{
    if (!a || !anvil_types_equal(a, b) || !anvil_types_equal(a, c) || !anvil_types_equal(a, result))
        return false;
    return anvil_type_is_floating((anvil_type_t *)sem_lane_type(a));
}

bool anvil_op_is_reduction(anvil_op_t op)
{
    return op >= ANVIL_OP_REDUCE_OR && op <= ANVIL_OP_REDUCE_FADD;
}

bool anvil_sem_reduce_types(anvil_op_t op, const anvil_type_t *vector, const anvil_type_t *result)
{
    if (!anvil_op_is_reduction(op) || !vector || !result || vector->kind != ANVIL_TYPE_VECTOR ||
        !anvil_types_equal(result, vector->data.vector.element))
        return false;
    anvil_type_t *lane = vector->data.vector.element;
    return op == ANVIL_OP_REDUCE_FADD ? anvil_type_is_floating(lane) : anvil_type_is_integer(lane);
}

bool anvil_sem_select_types(const anvil_type_t *cond, const anvil_type_t *then_type, const anvil_type_t *else_type,
                            const anvil_type_t *result)
{
    /* An i1 picks one whole value; a lane mask picks lane by lane. */
    return cond && then_type && anvil_types_equal(then_type, else_type) && anvil_types_equal(result, then_type) &&
           (anvil_sem_bool_type(cond) || anvil_sem_mask_of(cond, then_type));
}

/* Whether `op` converts one lane of `source` to one of `result`: the
 * scalar cast, for the widening and narrowing lane operations. */
static bool sem_lane_cast(anvil_op_t op, const anvil_type_t *source, const anvil_type_t *result)
{
    return op != ANVIL_OP_BITCAST && op != ANVIL_OP_PTRTOINT && op != ANVIL_OP_INTTOPTR && source->kind != ANVIL_TYPE_I1 &&
           result->kind != ANVIL_TYPE_I1 && anvil_sem_cast_types(op, source, result);
}

bool anvil_sem_widen_types(anvil_op_t cast, const anvil_type_t *source, const anvil_type_t *result)
{
    if (!source || !result || source->kind != ANVIL_TYPE_VECTOR || result->kind != ANVIL_TYPE_VECTOR || source->size != result->size)
        return false;
    const anvil_type_t *from = source->data.vector.element, *to = result->data.vector.element;
    return source->data.vector.lanes == 2 * result->data.vector.lanes && to->size == 2 * from->size && sem_lane_cast(cast, from, to);
}

bool anvil_sem_narrow_types(anvil_op_t cast, const anvil_type_t *low, const anvil_type_t *high, const anvil_type_t *result)
{
    if (!low || !result || !anvil_types_equal(low, high) || low->kind != ANVIL_TYPE_VECTOR || result->kind != ANVIL_TYPE_VECTOR ||
        low->size != result->size)
        return false;
    const anvil_type_t *from = low->data.vector.element, *to = result->data.vector.element;
    return result->data.vector.lanes == 2 * low->data.vector.lanes && from->size == 2 * to->size && sem_lane_cast(cast, from, to);
}

bool anvil_sem_cast_types(anvil_op_t op, const anvil_type_t *source,
                          const anvil_type_t *result)
{
    if (!source || !result) return false;
    /* Vectors: lane by lane between equal lane counts; a bitcast between
     * vectors of one size. */
    if (source->kind == ANVIL_TYPE_VECTOR || result->kind == ANVIL_TYPE_VECTOR) {
        if (source->kind != ANVIL_TYPE_VECTOR || result->kind != ANVIL_TYPE_VECTOR)
            return false;
        if (op == ANVIL_OP_BITCAST)
            return source->size == result->size;
        return source->data.vector.lanes == result->data.vector.lanes &&
               sem_lane_cast(op, source->data.vector.element, result->data.vector.element);
    }
    bool src_int = anvil_type_is_integer((anvil_type_t *)source);
    bool dst_int = anvil_type_is_integer((anvil_type_t *)result);
    bool src_fp = anvil_type_is_floating((anvil_type_t *)source);
    bool dst_fp = anvil_type_is_floating((anvil_type_t *)result);
    unsigned src_bits = anvil_type_bit_width(source);
    unsigned dst_bits = anvil_type_bit_width(result);
    switch (op) {
        case ANVIL_OP_TRUNC:
            return src_int && dst_int && src_bits > dst_bits;
        case ANVIL_OP_ZEXT: case ANVIL_OP_SEXT:
            return src_int && dst_int && src_bits < dst_bits;
        case ANVIL_OP_FPTRUNC:
            return src_fp && dst_fp && source->size > result->size;
        case ANVIL_OP_FPEXT:
            return src_fp && dst_fp && source->size < result->size;
        case ANVIL_OP_FPTOSI: case ANVIL_OP_FPTOUI:
            return src_fp && dst_int &&
                   (op == ANVIL_OP_FPTOSI ? result->is_signed
                                          : !result->is_signed);
        case ANVIL_OP_SITOFP: case ANVIL_OP_UITOFP:
            return src_int && dst_fp &&
                   (op == ANVIL_OP_SITOFP ? source->is_signed
                                          : !source->is_signed);
        case ANVIL_OP_PTRTOINT:
            return source->kind == ANVIL_TYPE_PTR && dst_int;
        case ANVIL_OP_INTTOPTR:
            return src_int && result->kind == ANVIL_TYPE_PTR;
        case ANVIL_OP_BITCAST:
        {
            bool src_scalar = src_int || src_fp ||
                              source->kind == ANVIL_TYPE_PTR;
            bool dst_scalar = dst_int || dst_fp ||
                              result->kind == ANVIL_TYPE_PTR;
            return src_scalar && dst_scalar && src_bits != 0 &&
                   src_bits == dst_bits;
        }
        default:
            return false;
    }
}

anvil_type_t *anvil_sem_memory_object_type(const anvil_value_t *value)
{
    if (!value || !value->type) return NULL;
    if (value->kind == ANVIL_VAL_GLOBAL &&
        value->type->kind != ANVIL_TYPE_FUNC) return value->type;
    return value->type->kind == ANVIL_TYPE_PTR
               ? value->type->data.pointee : NULL;
}

bool anvil_sem_operand_is_address(anvil_op_t op, size_t index)
{
    switch (op) {
    case ANVIL_OP_LOAD:
    case ANVIL_OP_MASKED_LOAD:
    case ANVIL_OP_GEP:
    case ANVIL_OP_STRUCT_GEP:
    case ANVIL_OP_ATOMIC_LOAD:
    case ANVIL_OP_ATOMIC_STORE:
    case ANVIL_OP_ATOMIC_RMW:
    case ANVIL_OP_ATOMIC_CMPXCHG:
        return index == 0;
    case ANVIL_OP_STORE:
    case ANVIL_OP_MASKED_STORE:
        return index == 1;
    case ANVIL_OP_MEM_COPY:
    case ANVIL_OP_MEM_MOVE:
    case ANVIL_OP_MEM_COMPARE:
        return index == ANVIL_MEM_OPERAND_DST || index == ANVIL_MEM_OPERAND_SRC;
    case ANVIL_OP_MEM_FILL:
        return index == ANVIL_MEM_OPERAND_DST;
    default:
        return false;
    }
}

static bool mem_op_pointer(const anvil_value_t *value)
{
    if (!value || !value->type)
        return false;
    if (value->kind == ANVIL_VAL_GLOBAL)
        return value->type->kind != ANVIL_TYPE_FUNC;
    return value->type->kind == ANVIL_TYPE_PTR;
}

bool anvil_sem_mem_op_valid(anvil_op_t op, const anvil_value_t *dst, const anvil_value_t *src, const anvil_value_t *size, size_t dst_align,
                            size_t src_align)
{
    if (!anvil_op_is_mem(op) || !mem_op_pointer(dst) || !src || !src->type || !size || !size->type ||
        !anvil_type_is_integer(size->type) || size->type->kind == ANVIL_TYPE_I1 || !anvil_alignment_valid(dst_align) || !anvil_alignment_valid(src_align))
        return false;
    if (op == ANVIL_OP_MEM_FILL)
        return (src->type->kind == ANVIL_TYPE_I8 || src->type->kind == ANVIL_TYPE_U8) && src->kind != ANVIL_VAL_GLOBAL && !src_align;
    return mem_op_pointer(src);
}

bool anvil_sem_global_operand_allowed(const anvil_value_t *value, anvil_op_t op, size_t index)
{
    if (!value || value->kind != ANVIL_VAL_GLOBAL || (value->type && value->type->kind == ANVIL_TYPE_FUNC))
        return true;
    return anvil_sem_operand_is_address(op, index);
}

anvil_type_t *anvil_sem_callee_func_type(const anvil_value_t *callee)
{
    if (!callee || !callee->type) return NULL;
    if (callee->type->kind == ANVIL_TYPE_FUNC) return callee->type;
    if (callee->type->kind == ANVIL_TYPE_PTR &&
        callee->type->data.pointee &&
        callee->type->data.pointee->kind == ANVIL_TYPE_FUNC)
        return callee->type->data.pointee;
    return NULL;
}
