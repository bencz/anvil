/*
 * MCC - Micro C Compiler
 * Type system implementation
 */

#include "anvil/anvil.h"
#include "mcc.h"
#include "target.h"
#include <limits.h>

static const char *type_kind_names[] = {
    [TYPE_VOID]        = "void",
    [TYPE_CHAR]        = "char",
    [TYPE_SHORT]       = "short",
    [TYPE_INT]         = "int",
    [TYPE_LONG]        = "long",
    [TYPE_FLOAT]       = "float",
    [TYPE_DOUBLE]      = "double",
    [TYPE_LONG_DOUBLE] = "long double",
    [TYPE_POINTER]     = "pointer",
    [TYPE_ARRAY]       = "array",
    [TYPE_FUNCTION]    = "function",
    [TYPE_STRUCT]      = "struct",
    [TYPE_UNION]       = "union",
    [TYPE_ENUM]        = "enum",
    [TYPE_TYPEDEF]     = "typedef",
};

static mcc_type_t *type_new(mcc_type_context_t *tctx,
                            mcc_type_kind_t kind,
                            const anvil_layout_entry_t *entry)
{
    if (!tctx) return NULL;
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(*type));
    if (!type) return NULL;
    type->kind = kind;
    if (entry) {
        type->size = entry->size;
        type->align = entry->abi_align;
    }
    return type;
}

static bool type_context_has_primitives(const mcc_type_context_t *tctx)
{
    return tctx && tctx->type_void && tctx->type_char && tctx->type_schar &&
        tctx->type_uchar && tctx->type_short && tctx->type_ushort &&
        tctx->type_int && tctx->type_uint && tctx->type_long &&
        tctx->type_ulong && tctx->type_llong && tctx->type_ullong &&
        tctx->type_float && tctx->type_double && tctx->type_ldouble &&
        tctx->type_bool && tctx->type_cfloat && tctx->type_cdouble &&
        tctx->type_cldouble;
}

mcc_type_context_t *mcc_type_context_create(mcc_context_t *ctx)
{
    if (!ctx) return NULL;
    mcc_type_context_t *tctx = mcc_alloc(ctx, sizeof(mcc_type_context_t));
    if (!tctx) return NULL;
    tctx->ctx = ctx;
    
    /* ANVIL's target DataLayout is the single source of truth. */
    anvil_ctx_t *layout_ctx = mcc_target_context(ctx);
    if (!layout_ctx)
        return NULL;
    const mcc_target_model_t *model = mcc_target_model(ctx->options.arch);
    anvil_arch_t anvil_arch = mcc_arch_to_anvil(ctx->options.arch);
    anvil_abi_t abi = model->abi;
    const anvil_data_layout_t *layout = anvil_ctx_get_data_layout(layout_ctx);
    if (!layout || layout->pointer.size > INT_MAX) {
        mcc_fatal(ctx, "Target DataLayout is invalid for MCC");
        anvil_ctx_destroy(layout_ctx);
        return NULL;
    }
    tctx->arch = anvil_arch;
    tctx->abi = abi;
    tctx->layout = *layout;
    int ptr_size = (int)tctx->layout.pointer.size;

    /* Determine long size based on data model:
     * - ILP32 (32-bit): long = 4 bytes (x86, S/370, S/370-XA, S/390, PPC32)
     * - LP64 (64-bit Unix): long = 8 bytes (x86_64, z/Architecture, PPC64, ARM64)
     * - LLP64 (64-bit Windows): long = 4 bytes
     *
     * Note: IBM mainframes (S/370, S/390) use ILP32 even with 24/31-bit addressing.
     * z/Architecture uses LP64 with 64-bit addressing.
     */
    int long_size = (ptr_size == 8 && model->long_matches_pointer) ? 8 : 4;

    /* Create primitive types */
    anvil_layout_entry_t void_layout = { 0, 1, 1 };
    const anvil_layout_entry_t *long_layout = long_size == 8
        ? &tctx->layout.i64 : &tctx->layout.i32;
    tctx->type_void = type_new(tctx, TYPE_VOID, &void_layout);
    tctx->type_char = type_new(tctx, TYPE_CHAR, &tctx->layout.i8);
    tctx->type_schar = type_new(tctx, TYPE_CHAR, &tctx->layout.i8);
    tctx->type_uchar = type_new(tctx, TYPE_CHAR, &tctx->layout.i8);
    tctx->type_short = type_new(tctx, TYPE_SHORT, &tctx->layout.i16);
    tctx->type_ushort = type_new(tctx, TYPE_SHORT, &tctx->layout.i16);
    tctx->type_int = type_new(tctx, TYPE_INT, &tctx->layout.i32);
    tctx->type_uint = type_new(tctx, TYPE_INT, &tctx->layout.i32);
    tctx->type_long = type_new(tctx, TYPE_LONG, long_layout);
    tctx->type_ulong = type_new(tctx, TYPE_LONG, long_layout);
    tctx->type_llong = type_new(tctx, TYPE_LONG_LONG, &tctx->layout.i64);
    tctx->type_ullong = type_new(tctx, TYPE_LONG_LONG, &tctx->layout.i64);
    tctx->type_float = type_new(tctx, TYPE_FLOAT, &tctx->layout.f32);
    tctx->type_double = type_new(tctx, TYPE_DOUBLE, &tctx->layout.f64);
    /* These nodes exist so parser recovery remains well-formed, but have no
     * object layout: their capability is rejected before semantic success. */
    tctx->type_ldouble = type_new(tctx, TYPE_LONG_DOUBLE, NULL);
    tctx->type_bool = type_new(tctx, TYPE_BOOL, &tctx->layout.i1);
    tctx->type_cfloat = type_new(tctx, TYPE_COMPLEX_FLOAT, NULL);
    tctx->type_cdouble = type_new(tctx, TYPE_COMPLEX_DOUBLE, NULL);
    tctx->type_cldouble = type_new(tctx, TYPE_COMPLEX_LDOUBLE, NULL);
    if (!type_context_has_primitives(tctx)) {
        anvil_ctx_destroy(layout_ctx);
        return NULL;
    }
    tctx->type_char->is_plain_char = true;
    tctx->type_char->is_unsigned = model->char_is_unsigned;
    tctx->type_uchar->is_unsigned = true;
    tctx->type_ushort->is_unsigned = true;
    tctx->type_uint->is_unsigned = true;
    tctx->type_ulong->is_unsigned = true;
    tctx->type_ullong->is_unsigned = true;
    
    /* Store pointer size for use in mcc_type_pointer */
    tctx->ptr_size = ptr_size;
    tctx->ptr_align = tctx->layout.pointer.abi_align;
    tctx->max_stack_align = anvil_ctx_max_stack_alignment(layout_ctx);
    tctx->max_static_align = anvil_ctx_max_global_alignment(layout_ctx);
    anvil_ctx_destroy(layout_ctx);
    
    return tctx;
}

void mcc_type_context_destroy(mcc_type_context_t *tctx)
{
    (void)tctx; /* Arena allocated */
}

mcc_type_t *mcc_type_size_t(mcc_type_context_t *tctx)
{
    return tctx->type_ulong->size == (size_t)tctx->ptr_size ? tctx->type_ulong : tctx->type_ullong;
}

mcc_type_t *mcc_type_ptrdiff_t(mcc_type_context_t *tctx)
{
    return tctx->type_long->size == (size_t)tctx->ptr_size ? tctx->type_long : tctx->type_llong;
}

/* Primitive type getters */
mcc_type_t *mcc_type_void(mcc_type_context_t *tctx) { return tctx->type_void; }
mcc_type_t *mcc_type_char(mcc_type_context_t *tctx) { return tctx->type_char; }
mcc_type_t *mcc_type_schar(mcc_type_context_t *tctx) { return tctx->type_schar; }
mcc_type_t *mcc_type_uchar(mcc_type_context_t *tctx) { return tctx->type_uchar; }
mcc_type_t *mcc_type_short(mcc_type_context_t *tctx) { return tctx->type_short; }
mcc_type_t *mcc_type_ushort(mcc_type_context_t *tctx) { return tctx->type_ushort; }
mcc_type_t *mcc_type_int(mcc_type_context_t *tctx) { return tctx->type_int; }
mcc_type_t *mcc_type_uint(mcc_type_context_t *tctx) { return tctx->type_uint; }
mcc_type_t *mcc_type_long(mcc_type_context_t *tctx) { return tctx->type_long; }
mcc_type_t *mcc_type_ulong(mcc_type_context_t *tctx) { return tctx->type_ulong; }
mcc_type_t *mcc_type_llong(mcc_type_context_t *tctx) { return tctx->type_llong; }
mcc_type_t *mcc_type_ullong(mcc_type_context_t *tctx) { return tctx->type_ullong; }
mcc_type_t *mcc_type_float(mcc_type_context_t *tctx) { return tctx->type_float; }
mcc_type_t *mcc_type_double(mcc_type_context_t *tctx) { return tctx->type_double; }
mcc_type_t *mcc_type_long_double(mcc_type_context_t *tctx) { return tctx->type_ldouble; }
mcc_type_t *mcc_type_bool(mcc_type_context_t *tctx) { return tctx->type_bool; }
mcc_type_t *mcc_type_complex_float(mcc_type_context_t *tctx) { return tctx->type_cfloat; }
mcc_type_t *mcc_type_complex_double(mcc_type_context_t *tctx) { return tctx->type_cdouble; }
mcc_type_t *mcc_type_complex_ldouble(mcc_type_context_t *tctx) { return tctx->type_cldouble; }

/* Derived type constructors */
mcc_type_t *mcc_type_pointer(mcc_type_context_t *tctx, mcc_type_t *pointee)
{
    if (!tctx || !pointee) return NULL;
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_POINTER;
    type->data.pointer.pointee = pointee;
    type->size = tctx->ptr_size;  /* Use architecture-specific pointer size */
    type->align = tctx->ptr_align;
    return type;
}

mcc_type_t *mcc_type_array(mcc_type_context_t *tctx, mcc_type_t *element, size_t length)
{
    if (!tctx || !element) return NULL;
    if (!element->align || mcc_type_is_void(element) ||
        mcc_type_is_function(element)) {
        mcc_error(tctx->ctx, "array element must be a complete object type");
        return NULL;
    }
    if (element->size != 0 && length > SIZE_MAX / element->size) {
        mcc_error(tctx->ctx, "array type size overflow");
        return NULL;
    }
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_ARRAY;
    type->data.array.element = element;
    type->data.array.length = length;
    type->size = element->size * length;
    type->align = element->align;
    return type;
}

mcc_type_t *mcc_type_incomplete_array(mcc_type_context_t *tctx, mcc_type_t *element)
{
    if (!tctx || !element) return NULL;
    if (!element->align || mcc_type_is_void(element) ||
        mcc_type_is_function(element)) {
        mcc_error(tctx->ctx, "array element must be a complete object type");
        return NULL;
    }
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_ARRAY;
    type->data.array.element = element;
    type->data.array.length = 0;
    type->size = 0;
    type->align = element->align;
    return type;
}

mcc_type_t *mcc_type_through_typedefs(mcc_type_t *type)
{
    while (type && type->kind == TYPE_TYPEDEF)
        type = type->data.typedef_ref.underlying;
    return type;
}

mcc_type_t *mcc_type_function(mcc_type_context_t *tctx, mcc_type_t *return_type,
                               mcc_func_param_t *params, int num_params, bool variadic)
{
    if (!tctx || !return_type || num_params < 0) return NULL;
    int actual_params = 0;
    for (mcc_func_param_t *param = params; param; param = param->next) {
        mcc_type_t *adjusted = mcc_type_through_typedefs(param->type);

        /* Parameter adjustment applies through typedefs too, including the
         * one-element array used by the SysV x64 va_list definition. */
        if (adjusted && (adjusted->kind == TYPE_ARRAY || adjusted->kind == TYPE_FUNCTION))
        {
            param->type = mcc_type_decay(tctx, adjusted);
            if (!param->type)
                return NULL;
        }

        if (actual_params == INT_MAX) {
            mcc_error(tctx->ctx, "too many function parameters");
            return NULL;
        }
        actual_params++;
    }
    if (actual_params != num_params) {
        mcc_error(tctx->ctx,
                  "function parameter count does not match parameter list");
        return NULL;
    }
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_FUNCTION;
    type->data.function.return_type = return_type;
    type->data.function.params = params;
    type->data.function.num_params = num_params;
    type->data.function.is_variadic = variadic;
    type->size = 0;
    type->align = 1;
    return type;
}

mcc_type_t *mcc_type_struct(mcc_type_context_t *tctx, const char *tag)
{
    if (!tctx) return NULL;
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_STRUCT;
    type->data.record.tag = tag ? mcc_strdup(tctx->ctx, tag) : NULL;
    if (tag && !type->data.record.tag) return NULL;
    type->data.record.is_complete = false;
    return type;
}

mcc_type_t *mcc_type_union(mcc_type_context_t *tctx, const char *tag)
{
    if (!tctx) return NULL;
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_UNION;
    type->data.record.tag = tag ? mcc_strdup(tctx->ctx, tag) : NULL;
    if (tag && !type->data.record.tag) return NULL;
    type->data.record.is_complete = false;
    return type;
}

mcc_type_t *mcc_type_enum(mcc_type_context_t *tctx, const char *tag)
{
    if (!tctx) return NULL;
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_ENUM;
    type->data.enumeration.tag = tag ? mcc_strdup(tctx->ctx, tag) : NULL;
    if (tag && !type->data.enumeration.tag) return NULL;
    type->data.enumeration.is_complete = false;
    type->size = tctx->layout.i32.size; /* MCC enum ABI is int-sized. */
    type->align = tctx->layout.i32.abi_align;
    return type;
}

/* Type completion */
static bool checked_type_align_up(mcc_type_context_t *tctx, size_t value,
                                  size_t align, size_t *result)
{
    if (!align || (align & (align - 1)) != 0 ||
        value > SIZE_MAX - (align - 1)) {
        mcc_error(tctx->ctx, "record layout overflow or invalid alignment");
        return false;
    }
    *result = (value + align - 1) & ~(align - 1);
    return true;
}

/* A member's alignment: its type's, or a stricter _Alignas. */
size_t mcc_object_alignment(mcc_type_t *type, size_t align)
{
    size_t natural = type ? mcc_type_alignof(type) : 0;
    return align > natural ? align : natural;
}

static size_t field_alignment(const mcc_struct_field_t *field)
{
    return mcc_object_alignment(field->type, field->alignment);
}

bool mcc_type_complete_struct(mcc_type_context_t *tctx, mcc_type_t *type,
                              mcc_struct_field_t *fields, int num_fields)
{
    if (!tctx || !type || type->kind != TYPE_STRUCT ||
        type->data.record.is_complete || num_fields < 0) return false;

    /* Calculate size and alignment from the selected ANVIL DataLayout.
     * Bit-fields are rejected: assigning them whole storage units would be
     * observable, ABI-incompatible partial semantics. */
    size_t offset = 0;
    size_t max_align = tctx->layout.aggregate_abi_align;
    if (!max_align) {
        mcc_error(tctx->ctx, "target has invalid aggregate ABI alignment");
        return false;
    }

    size_t field_count = 0;
    for (mcc_struct_field_t *f = fields; f; f = f->next) {
        if (field_count == (size_t)INT_MAX) {
            mcc_error(tctx->ctx, "too many record fields");
            return false;
        }
        field_count++;
        if (f->bitfield_width != 0) {
            mcc_error(tctx->ctx,
                      "bit-field layout is not implemented by MCC");
            return false;
        }
        if (!f->type || !f->type->align || mcc_type_is_void(f->type) ||
            mcc_type_is_function(f->type)) {
            mcc_error(tctx->ctx, "record field has incomplete layout");
            return false;
        }
        size_t align = field_alignment(f);
        if (align > max_align) max_align = align;

        if (!checked_type_align_up(tctx, offset, align, &offset) ||
            f->type->size > SIZE_MAX - offset) return false;
        offset += f->type->size;
    }
    if (field_count != (size_t)num_fields) {
        mcc_error(tctx->ctx, "record field count does not match field list");
        return false;
    }

    size_t total;
    if (!checked_type_align_up(tctx, offset, max_align, &total)) return false;
    offset = 0;
    for (mcc_struct_field_t *f = fields; f; f = f->next) {
        if (!checked_type_align_up(tctx, offset, field_alignment(f), &offset))
            return false;
        f->offset = offset;
        offset += f->type->size;
    }
    type->data.record.fields = fields;
    type->data.record.num_fields = num_fields;
    type->data.record.is_complete = true;
    type->size = total;
    type->align = max_align;
    mcc_type_sync_variants(type);
    return true;
}

bool mcc_type_complete_union(mcc_type_context_t *tctx, mcc_type_t *type,
                             mcc_struct_field_t *fields, int num_fields)
{
    if (!tctx || !type || type->kind != TYPE_UNION ||
        type->data.record.is_complete || num_fields < 0) return false;
    
    /* Calculate size and alignment (max of all fields) */
    size_t max_size = 0;
    size_t max_align = tctx->layout.aggregate_abi_align;
    if (!max_align) {
        mcc_error(tctx->ctx, "target has invalid aggregate ABI alignment");
        return false;
    }
    
    size_t field_count = 0;
    for (mcc_struct_field_t *f = fields; f; f = f->next) {
        if (field_count == (size_t)INT_MAX) {
            mcc_error(tctx->ctx, "too many union fields");
            return false;
        }
        field_count++;
        if (f->bitfield_width != 0) {
            mcc_error(tctx->ctx,
                      "bit-field layout is not implemented by MCC");
            return false;
        }
        if (!f->type || !f->type->align || mcc_type_is_void(f->type) ||
            mcc_type_is_function(f->type)) {
            mcc_error(tctx->ctx, "union field has incomplete layout");
            return false;
        }
        if (f->type->size > max_size) max_size = f->type->size;
        if (field_alignment(f) > max_align) max_align = field_alignment(f);
    }
    if (field_count != (size_t)num_fields) {
        mcc_error(tctx->ctx, "union field count does not match field list");
        return false;
    }
    
    size_t total;
    if (!checked_type_align_up(tctx, max_size, max_align, &total)) return false;
    for (mcc_struct_field_t *f = fields; f; f = f->next) f->offset = 0;
    type->data.record.fields = fields;
    type->data.record.num_fields = num_fields;
    type->data.record.is_complete = true;
    type->size = total;
    type->align = max_align;
    mcc_type_sync_variants(type);
    return true;
}

void mcc_type_complete_enum(mcc_type_t *type)
{
    type->data.enumeration.is_complete = true;
    mcc_type_sync_variants(type);
}

static bool type_has_identity(const mcc_type_t *type)
{
    return type->kind == TYPE_STRUCT || type->kind == TYPE_UNION || type->kind == TYPE_ENUM;
}

mcc_type_t *mcc_type_canonical(mcc_type_t *type)
{
    return type && type->canonical ? type->canonical : type;
}

/* A variant takes the type's state but keeps its own qualifiers and links;
 * the codegen lowers the type itself, never a variant (its cache stays
 * empty). */
static void copy_into_variant(mcc_type_t *variant, const mcc_type_t *type)
{
    mcc_type_qual_t quals = variant->qualifiers;
    mcc_type_t *next = variant->next_variant;
    *variant = *type;
    variant->qualifiers = quals;
    variant->canonical = (mcc_type_t *)type;
    variant->variants = NULL;
    variant->next_variant = next;
    variant->anvil_cached = NULL;
    variant->anvil_body_lowered = false;
    variant->anvil_lowering = false;
    variant->anvil_lower_failed = false;
    variant->debug_cached = NULL;
    variant->debug_completed = false;
}

void mcc_type_sync_variants(mcc_type_t *type)
{
    for (mcc_type_t *variant = type ? type->variants : NULL; variant; variant = variant->next_variant)
        copy_into_variant(variant, type);
}

/* Type qualifiers */
mcc_type_t *mcc_type_qualified(mcc_type_context_t *tctx, mcc_type_t *type, mcc_type_qual_t quals)
{
    if (!tctx || !type) return NULL;
    if (type->qualifiers == quals) return type;
    if (type_has_identity(type)) {
        mcc_type_t *base = mcc_type_canonical(type);
        if (base->qualifiers == quals) return base;
        for (mcc_type_t *variant = base->variants; variant; variant = variant->next_variant)
            if (variant->qualifiers == quals) return variant;
        mcc_type_t *variant = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
        if (!variant) return NULL;
        variant->qualifiers = quals;
        variant->next_variant = base->variants;
        copy_into_variant(variant, base);
        base->variants = variant;
        return variant;
    }
    
    mcc_type_t *qtype = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!qtype) return NULL;
    *qtype = *type;
    qtype->qualifiers = quals;
    return qtype;
}

/* Type queries */
bool mcc_type_is_void(mcc_type_t *type)
{
    return type->kind == TYPE_VOID;
}

bool mcc_type_is_integer(mcc_type_t *type)
{
    switch (type->kind) {
        case TYPE_CHAR:
        case TYPE_SHORT:
        case TYPE_INT:
        case TYPE_LONG:
        case TYPE_LONG_LONG:
        case TYPE_BOOL:
        case TYPE_ENUM:
            return true;
        default:
            return false;
    }
}

bool mcc_type_is_floating(mcc_type_t *type)
{
    switch (type->kind) {
        case TYPE_FLOAT:
        case TYPE_DOUBLE:
        case TYPE_LONG_DOUBLE:
            return true;
        default:
            return false;
    }
}

bool mcc_type_is_arithmetic(mcc_type_t *type)
{
    return mcc_type_is_integer(type) || mcc_type_is_floating(type);
}

bool mcc_type_is_scalar(mcc_type_t *type)
{
    return mcc_type_is_arithmetic(type) || type->kind == TYPE_POINTER;
}

bool mcc_type_is_pointer(mcc_type_t *type)
{
    return type->kind == TYPE_POINTER;
}

bool mcc_type_is_array(mcc_type_t *type)
{
    return type->kind == TYPE_ARRAY;
}

bool mcc_type_is_unsized_array(mcc_type_t *type)
{
    type = type ? mcc_type_through_typedefs(type) : NULL;
    return type && type->kind == TYPE_ARRAY && type->data.array.length == 0 && !type->data.array.is_vla;
}

bool mcc_type_has_vla(mcc_type_t *type)
{
    for (type = mcc_type_through_typedefs(type); type && type->kind == TYPE_ARRAY; type = mcc_type_through_typedefs(type->data.array.element))
        if (type->data.array.is_vla)
            return true;
    return false;
}

bool mcc_type_is_function(mcc_type_t *type)
{
    return type->kind == TYPE_FUNCTION;
}

bool mcc_type_is_struct(mcc_type_t *type)
{
    return type->kind == TYPE_STRUCT;
}

bool mcc_type_is_union(mcc_type_t *type)
{
    return type->kind == TYPE_UNION;
}

bool mcc_type_is_record(mcc_type_t *type)
{
    return type->kind == TYPE_STRUCT || type->kind == TYPE_UNION;
}

bool mcc_type_is_enum(mcc_type_t *type)
{
    return type->kind == TYPE_ENUM;
}

bool mcc_type_is_aggregate(mcc_type_t *type)
{
    return mcc_type_is_array(type) || mcc_type_is_record(type);
}

bool mcc_type_is_complete(mcc_type_t *type)
{
    switch (type->kind) {
        case TYPE_VOID:
            return false;
        case TYPE_ARRAY:
            return type->data.array.length > 0;
        case TYPE_STRUCT:
        case TYPE_UNION:
            return type->data.record.is_complete;
        case TYPE_ENUM:
            return type->data.enumeration.is_complete;
        default:
            return true;
    }
}

bool mcc_type_is_compatible(mcc_type_t *a, mcc_type_t *b)
{
    if (a->kind != b->kind) return false;
    
    switch (a->kind) {
        case TYPE_POINTER:
            return mcc_type_is_compatible(a->data.pointer.pointee,
                                          b->data.pointer.pointee);
        case TYPE_ARRAY:
            if (a->data.array.length != 0 && b->data.array.length != 0 &&
                a->data.array.length != b->data.array.length) {
                return false;
            }
            return mcc_type_is_compatible(a->data.array.element,
                                          b->data.array.element);
        case TYPE_FUNCTION: {
            /* Return type must match. */
            if (!mcc_type_is_compatible(a->data.function.return_type,
                                        b->data.function.return_type)) {
                return false;
            }
            /* If either side is a K&R-style declaration (unspecified params
             * marked via is_variadic=false and num_params==0 AND an explicit
             * flag would be needed), we accept as compatible. Real C89 K&R
             * compatibility would need more plumbing; for now, an empty
             * parameter list is treated as "unknown" so it composes with a
             * prototype. */
            if (a->data.function.num_params == 0 ||
                b->data.function.num_params == 0) {
                /* Both empty or one empty and the other has params ⇒
                 * considered compatible so forward declarations without
                 * prototypes match definitions with prototypes. */
                return true;
            }
            if (a->data.function.num_params != b->data.function.num_params) {
                return false;
            }
            if (a->data.function.is_variadic != b->data.function.is_variadic) {
                return false;
            }
            mcc_func_param_t *pa = a->data.function.params;
            mcc_func_param_t *pb = b->data.function.params;
            while (pa && pb) {
                if (!mcc_type_is_compatible(pa->type, pb->type)) return false;
                pa = pa->next;
                pb = pb->next;
            }
            /* Both must have terminated together. */
            return pa == NULL && pb == NULL;
        }
        case TYPE_STRUCT:
        case TYPE_UNION:
            return mcc_type_canonical(a) == mcc_type_canonical(b); /* Must be same type */
        default:
            return a->is_unsigned == b->is_unsigned && a->is_plain_char == b->is_plain_char;
    }
}

bool mcc_type_is_same(mcc_type_t *a, mcc_type_t *b)
{
    return a == b || (mcc_type_is_compatible(a, b) && 
                      a->qualifiers == b->qualifiers);
}

/* Type conversions */
mcc_type_t *mcc_type_promote(mcc_type_context_t *tctx, mcc_type_t *type)
{
    /* Integer promotion (C11 6.3.1.1): _Bool, char and short, signed or
     * not, become int, which represents all their values on every MCC
     * target (int is 32 bits). */
    switch (type->kind) {
        case TYPE_BOOL:
        case TYPE_CHAR:
        case TYPE_SHORT:
        case TYPE_ENUM:
            return tctx->type_int;
        default:
            return type;
    }
}

/* Integer conversion rank (C11 6.3.1.1) of a promoted integer type. */
static int integer_rank(const mcc_type_t *type)
{
    return type->kind == TYPE_LONG_LONG ? 3 : type->kind == TYPE_LONG ? 2 : 1;
}

mcc_type_t *mcc_type_common(mcc_type_context_t *tctx, mcc_type_t *a, mcc_type_t *b)
{
    /* Usual arithmetic conversions */
    a = mcc_type_promote(tctx, a);
    b = mcc_type_promote(tctx, b);
    
    /* If either is long double */
    if (a->kind == TYPE_LONG_DOUBLE || b->kind == TYPE_LONG_DOUBLE) {
        return tctx->type_ldouble;
    }
    
    /* If either is double */
    if (a->kind == TYPE_DOUBLE || b->kind == TYPE_DOUBLE) {
        return tctx->type_double;
    }
    
    /* If either is float */
    if (a->kind == TYPE_FLOAT || b->kind == TYPE_FLOAT) {
        return tctx->type_float;
    }
    
    /* Both are promoted integers (C11 6.3.1.8): the same signedness takes
     * the higher rank; otherwise the unsigned type when its rank is not
     * lower, else the signed type when it holds every value of the
     * unsigned one (it is wider: long long + unsigned, LP64 long +
     * unsigned), else the unsigned type of the signed one's rank. */
    if (a->is_unsigned == b->is_unsigned)
        return integer_rank(a) >= integer_rank(b) ? a : b;
    mcc_type_t *u = a->is_unsigned ? a : b, *signed_type = a->is_unsigned ? b : a;
    if (integer_rank(u) >= integer_rank(signed_type))
        return u;
    if (mcc_type_sizeof(signed_type) > mcc_type_sizeof(u))
        return signed_type;
    return signed_type->kind == TYPE_LONG_LONG ? tctx->type_ullong : tctx->type_ulong;
}

mcc_type_t *mcc_type_decay(mcc_type_context_t *tctx, mcc_type_t *type)
{
    /* Array decays to pointer */
    if (type->kind == TYPE_ARRAY) {
        return mcc_type_pointer(tctx, type->data.array.element);
    }
    
    /* Function decays to pointer to function */
    if (type->kind == TYPE_FUNCTION) {
        return mcc_type_pointer(tctx, type);
    }
    
    return type;
}

/* Type utilities */
const char *mcc_type_kind_name(mcc_type_kind_t kind)
{
    if (kind < TYPE_COUNT) {
        return type_kind_names[kind];
    }
    return "unknown";
}

/* Writes the printable form of `type` into `buf`, appending at `*pos`.
 * `cap` is the total capacity. Handles nested types safely by recursing on
 * `buf`+`*pos`. The public mcc_type_to_string wraps this with a per-call
 * buffer, so nested types such as `int**` print correctly. */
static void type_append(mcc_type_t *type, char *buf, size_t cap, size_t *pos)
{
    if (!type || *pos + 1 >= cap) return;

#define APPEND(...) do {                                               \
    int _n = snprintf(buf + *pos, cap - *pos, __VA_ARGS__);            \
    if (_n > 0) {                                                      \
        *pos += (size_t)_n;                                            \
        if (*pos >= cap) *pos = cap - 1;                               \
    }                                                                  \
} while (0)

    if (type->qualifiers & QUAL_CONST)    APPEND("const ");
    if (type->qualifiers & QUAL_VOLATILE) APPEND("volatile ");

    switch (type->kind) {
        case TYPE_VOID:        APPEND("void"); break;
        case TYPE_CHAR:
            if (!type->is_plain_char) APPEND(type->is_unsigned ? "unsigned " : "signed ");
            APPEND("char");
            break;
        case TYPE_SHORT:
            if (type->is_unsigned) APPEND("unsigned ");
            APPEND("short");
            break;
        case TYPE_INT:
            if (type->is_unsigned) APPEND("unsigned ");
            APPEND("int");
            break;
        case TYPE_LONG:
            if (type->is_unsigned) APPEND("unsigned ");
            APPEND("long");
            break;
        case TYPE_LONG_LONG:
            if (type->is_unsigned) APPEND("unsigned ");
            APPEND("long long");
            break;
        case TYPE_FLOAT:       APPEND("float"); break;
        case TYPE_DOUBLE:      APPEND("double"); break;
        case TYPE_LONG_DOUBLE: APPEND("long double"); break;
        case TYPE_POINTER:
            type_append(type->data.pointer.pointee, buf, cap, pos);
            APPEND(" *");
            break;
        case TYPE_ARRAY:
            type_append(type->data.array.element, buf, cap, pos);
            APPEND("[%zu]", type->data.array.length);
            break;
        case TYPE_STRUCT:
            APPEND("struct %s", type->data.record.tag ? type->data.record.tag : "(anonymous)");
            break;
        case TYPE_UNION:
            APPEND("union %s", type->data.record.tag ? type->data.record.tag : "(anonymous)");
            break;
        case TYPE_ENUM:
            APPEND("enum %s", type->data.enumeration.tag ? type->data.enumeration.tag : "(anonymous)");
            break;
        case TYPE_FUNCTION:
            type_append(type->data.function.return_type, buf, cap, pos);
            APPEND(" ()");
            break;
        default:
            APPEND("?");
            break;
    }
#undef APPEND
}

char *mcc_type_to_string(mcc_type_t *type)
{
    /* A few buffers in turn, so a diagnostic may print two types: each
     * string stays valid until the fourth call after it from the same
     * thread. */
    static __thread char bufs[4][256];
    static __thread unsigned next;
    char *buf = bufs[next++ % 4];
    size_t pos = 0;
    buf[0] = '\0';
    type_append(type, buf, sizeof(bufs[0]), &pos);
    buf[sizeof(bufs[0]) - 1] = '\0';
    return buf;
}

size_t mcc_type_sizeof(mcc_type_t *type)
{
    return type->size;
}

size_t mcc_type_alignof(mcc_type_t *type)
{
    return type->align;
}

mcc_struct_field_t *mcc_type_find_field(mcc_type_t *type, const char *name)
{
    if (type->kind != TYPE_STRUCT && type->kind != TYPE_UNION) {
        return NULL;
    }

    for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
        if (f->name) {
            if (strcmp(f->name, name) == 0) {
                return f;
            }
            continue;
        }
        /* Anonymous field: C11 anonymous struct/union; recurse into it so
         * `o.x` finds `x` declared inside `struct outer { struct { int x; }; }`.
         * Bitfield-padding unnamed fields have a non-record type and the
         * recursion bails out quickly. */
        if (f->type && (f->type->kind == TYPE_STRUCT || f->type->kind == TYPE_UNION)) {
            mcc_struct_field_t *inner = mcc_type_find_field(f->type, name);
            if (inner) {
                return inner;
            }
        }
    }

    return NULL;
}
