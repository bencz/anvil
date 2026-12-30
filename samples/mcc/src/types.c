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
    anvil_abi_t abi = mcc_target_abi(ctx);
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
    tctx->ms_bitfields = model->ms_bitfields;
    tctx->unnamed_bitfields_align = model->unnamed_bitfields_align;
    tctx->bitfield_type_ignored = model->bitfield_type_ignored;
    tctx->empty_bitfield_align = model->empty_bitfield_align;
    tctx->volatile_bitfield_containers = model->volatile_bitfield_containers;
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
    /* An array of unknown size has an alignment but no size. */
    if (!element->align || mcc_type_is_void(element) || mcc_type_is_function(element) || mcc_type_is_unsized_array(element)) {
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
    if (!element->align || mcc_type_is_void(element) || mcc_type_is_function(element) || mcc_type_is_unsized_array(element)) {
        mcc_error(tctx->ctx, "array element must be a complete object type");
        return NULL;
    }
    mcc_type_t *type = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!type) return NULL;
    type->kind = TYPE_ARRAY;
    type->data.array.element = element;
    type->data.array.length = 0;
    type->data.array.is_unsized = true;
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

/* A member's alignment in its record: its type's or a stricter _Alignas,
 * at most the #pragma pack value in effect (which caps _Alignas too, as
 * GCC and Clang do; 0: none). */
static size_t field_alignment(const mcc_struct_field_t *field, size_t max_field_align)
{
    size_t align = mcc_object_alignment(field->type, field->alignment);
    return max_field_align && align > max_field_align ? max_field_align : align;
}

uint64_t mcc_align_up(uint64_t value, uint64_t align)
{
    return (value + align - 1) / align * align;
}

bool mcc_field_is_member(const mcc_struct_field_t *field)
{
    return field->name || (!field->is_bitfield && field->type && mcc_type_is_record(field->type));
}

/* A record's layout while its fields are placed, in bits. */
typedef struct {
    uint64_t data_bits;     /* the end of the bytes placed so far */
    uint64_t unfilled_bits; /* the bits after the last bit-field a following one may take */
    uint64_t unit_bits;     /* Microsoft: the storage unit of the bit-field before (0: none) */
    size_t align;           /* the record's alignment so far, in bytes */
} record_layout_t;

static bool check_field_layout(mcc_type_context_t *tctx, const mcc_struct_field_t *field)
{
    if (!field->type || !field->type->align || mcc_type_is_void(field->type) || mcc_type_is_function(field->type)) {
        mcc_error(tctx->ctx, "record field has incomplete layout");
        return false;
    }
    return true;
}

/* Places a bit-field, at bit 0 in a union, and returns its first bit.
 * GCC's rules (those of the System V psABIs and AAPCS64): a bit-field
 * starts where the one before ended unless it would cross a boundary of
 * its declared type's alignment, which a #pragma pack lifts; a zero-width
 * one moves to that boundary.  Microsoft's (those of its C compiler, cl):
 * consecutive bit-fields share a unit of their declared type's size while
 * the size stays the same and the unit has room; a zero-width bit-field
 * moves the next member to a boundary of its type after a bit-field, is
 * ignored elsewhere, and #pragma pack caps its alignment too; in a union a
 * bit-field (and a zero-width one after a bit-field) takes its type's
 * size but not its alignment.  A named bit-field's declared type aligns the
 * record (an unnamed one's too, with `unnamed_bitfields_align` and in
 * Microsoft's rules out of a union), within the #pragma pack value; where
 * the target ignores the declared type (bitfield_type_ignored), a bit-field
 * starts where the member before ended, a zero-width one moves to the
 * empty_bitfield_align boundary and aligns the record, and one of an
 * integer type's width at a multiple of that type's alignment, named or
 * not, aligns the record as that integer would. */
/* The alignment, in bits, of the integer type `width` bits wide (char,
 * short, int, long long); 0 for any other width. */
static uint64_t whole_integer_align(mcc_type_context_t *tctx, uint64_t width)
{
    mcc_type_t *integer = width == 8 ? mcc_type_char(tctx) : width == 16 ? mcc_type_short(tctx) : width == 32 ? mcc_type_int(tctx)
                          : width == 64 ? mcc_type_llong(tctx) : NULL;
    return integer && integer->size * CHAR_BIT == width ? (uint64_t)mcc_type_alignof(integer) * CHAR_BIT : 0;
}

static uint64_t place_bitfield(mcc_type_context_t *tctx, record_layout_t *layout, const mcc_struct_field_t *field, size_t max_field_align, bool in_union)
{
    uint64_t width = (uint64_t)field->bitfield_width;
    uint64_t unit = (uint64_t)field->type->size * CHAR_BIT;
    uint64_t align = (uint64_t)mcc_type_alignof(field->type) * CHAR_BIT;
    if (tctx->bitfield_type_ignored && !width)
        align = (uint64_t)tctx->empty_bitfield_align * CHAR_BIT;
    if (max_field_align && (width || tctx->ms_bitfields) && align > max_field_align * CHAR_BIT)
        align = max_field_align * CHAR_BIT;
    bool aligns_record = tctx->bitfield_type_ignored ? !width : field->name || tctx->unnamed_bitfields_align || tctx->ms_bitfields;
    /* Microsoft: whether a bit-field of nonzero width came last. */
    bool after_bitfield = layout->unit_bits != 0;
    uint64_t offset = 0;
    if (in_union) {
        uint64_t bits = mcc_align_up(width, CHAR_BIT);
        if (tctx->ms_bitfields) {
            bits = width || after_bitfield ? unit : 0;
            layout->unit_bits = width ? unit : 0;
            aligns_record = false;
        }
        if (bits > layout->data_bits)
            layout->data_bits = bits;
    } else if (tctx->ms_bitfields && !width) {
        /* Ignored unless it follows a bit-field of nonzero width; then the
         * next member starts at a boundary of its declared type. */
        offset = after_bitfield ? mcc_align_up(layout->data_bits, align) : layout->data_bits;
        aligns_record = aligns_record && after_bitfield;
        layout->data_bits = offset;
        layout->unfilled_bits = 0;
        layout->unit_bits = 0;
    } else if (tctx->ms_bitfields) {
        if (layout->unit_bits != unit || layout->unfilled_bits < width) {
            layout->unfilled_bits = 0;
            layout->unit_bits = 0;
        }
        offset = layout->data_bits - layout->unfilled_bits;
        if (!layout->unfilled_bits) {
            offset = mcc_align_up(offset, align);
            layout->data_bits = offset + unit;
            layout->unfilled_bits = unit;
        }
        layout->unfilled_bits -= width;
        layout->unit_bits = unit;
    } else {
        offset = layout->data_bits - layout->unfilled_bits;
        if (!width || (!max_field_align && !tctx->bitfield_type_ignored && offset % align + width > unit))
            offset = mcc_align_up(offset, align);
        layout->data_bits = mcc_align_up(offset + width, CHAR_BIT);
        layout->unfilled_bits = layout->data_bits - offset - width;
    }
    if (tctx->bitfield_type_ignored && width) {
        uint64_t whole = whole_integer_align(tctx, width);
        if (max_field_align && whole > max_field_align * CHAR_BIT)
            whole = max_field_align * CHAR_BIT;
        if (whole && offset % whole == 0) {
            aligns_record = true;
            align = whole;
        }
    }
    if (aligns_record && align / CHAR_BIT > layout->align)
        layout->align = (size_t)(align / CHAR_BIT);
    return offset;
}

static bool complete_record(mcc_type_context_t *tctx, mcc_type_t *type, mcc_struct_field_t *fields, int num_fields, size_t max_field_align)
{
    bool in_union = type->kind == TYPE_UNION;
    record_layout_t layout = { 0, 0, 0, tctx->layout.aggregate_abi_align };
    if (!layout.align) {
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
        if (!check_field_layout(tctx, f))
            return false;
        if (f->is_bitfield) {
            f->bit_offset = place_bitfield(tctx, &layout, f, max_field_align, in_union);
            f->offset = (size_t)(f->bit_offset / CHAR_BIT);
            continue;
        }
        size_t align = field_alignment(f, max_field_align);
        if (align > layout.align)
            layout.align = align;
        size_t offset = 0;
        if (!in_union && !checked_type_align_up(tctx, (size_t)(layout.data_bits / CHAR_BIT), align, &offset))
            return false;
        if (f->type->size > (SIZE_MAX - offset) / CHAR_BIT) {
            mcc_error(tctx->ctx, "record layout overflow or invalid alignment");
            return false;
        }
        f->offset = offset;
        f->bit_offset = (uint64_t)offset * CHAR_BIT;
        uint64_t end = (uint64_t)(offset + f->type->size) * CHAR_BIT;
        if (!in_union || end > layout.data_bits)
            layout.data_bits = end;
        layout.unfilled_bits = 0;
        layout.unit_bits = 0;
    }
    if (field_count != (size_t)num_fields) {
        mcc_error(tctx->ctx, "record field count does not match field list");
        return false;
    }
    size_t total;
    if (!checked_type_align_up(tctx, (size_t)(layout.data_bits / CHAR_BIT), layout.align, &total))
        return false;
    type->data.record.fields = fields;
    type->data.record.num_fields = num_fields;
    type->data.record.is_complete = true;
    type->size = total;
    type->align = layout.align;
    mcc_type_sync_variants(type);
    return true;
}

bool mcc_type_complete_struct(mcc_type_context_t *tctx, mcc_type_t *type, mcc_struct_field_t *fields, int num_fields, size_t max_field_align)
{
    if (!tctx || !type || type->kind != TYPE_STRUCT || type->data.record.is_complete || num_fields < 0)
        return false;
    return complete_record(tctx, type, fields, num_fields, max_field_align);
}

bool mcc_type_complete_union(mcc_type_context_t *tctx, mcc_type_t *type, mcc_struct_field_t *fields, int num_fields, size_t max_field_align)
{
    if (!tctx || !type || type->kind != TYPE_UNION || type->data.record.is_complete || num_fields < 0)
        return false;
    return complete_record(tctx, type, fields, num_fields, max_field_align);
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
    int width = variant->bitfield_width;
    mcc_type_t *next = variant->next_variant;
    *variant = *type;
    variant->qualifiers = quals;
    variant->bitfield_width = width;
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

static mcc_type_t *type_variant(mcc_type_context_t *tctx, mcc_type_t *type, mcc_type_qual_t quals, int width);

/* Type qualifiers */
mcc_type_t *mcc_type_qualified(mcc_type_context_t *tctx, mcc_type_t *type, mcc_type_qual_t quals)
{
    if (!tctx || !type) return NULL;
    if (type->qualifiers == quals) return type;
    return type_variant(tctx, type, quals, type->bitfield_width);
}

/* A type with other qualifiers or bit-field width: a variant of a struct,
 * union or enum type (one per combination), a copy of any other type. */
static mcc_type_t *type_variant(mcc_type_context_t *tctx, mcc_type_t *type, mcc_type_qual_t quals, int width)
{
    if (type_has_identity(type)) {
        mcc_type_t *base = mcc_type_canonical(type);
        if (base->qualifiers == quals && base->bitfield_width == width) return base;
        for (mcc_type_t *variant = base->variants; variant; variant = variant->next_variant)
            if (variant->qualifiers == quals && variant->bitfield_width == width) return variant;
        mcc_type_t *variant = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
        if (!variant) return NULL;
        variant->qualifiers = quals;
        variant->bitfield_width = width;
        variant->next_variant = base->variants;
        copy_into_variant(variant, base);
        base->variants = variant;
        return variant;
    }
    
    mcc_type_t *qtype = mcc_alloc(tctx->ctx, sizeof(mcc_type_t));
    if (!qtype) return NULL;
    *qtype = *type;
    qtype->qualifiers = quals;
    qtype->bitfield_width = width;
    return qtype;
}

mcc_type_t *mcc_type_bitfield(mcc_type_context_t *tctx, mcc_type_t *type, int width)
{
    type = mcc_type_through_typedefs(type);
    return type && type->bitfield_width != width ? type_variant(tctx, type, type->qualifiers, width) : type;
}

mcc_type_t *mcc_type_unbitfield(mcc_type_context_t *tctx, mcc_type_t *type)
{
    return type && type->bitfield_width ? type_variant(tctx, type, type->qualifiers, 0) : type;
}

bool mcc_type_bitfield_signed(const mcc_type_t *type)
{
    if (type->kind != TYPE_ENUM)
        return type->kind != TYPE_BOOL && !type->is_unsigned;
    for (const mcc_enum_const_t *c = type->data.enumeration.constants; c; c = c->next)
        if (c->value < 0)
            return true;
    return false;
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
    return type && type->kind == TYPE_ARRAY && type->data.array.is_unsized && !type->data.array.is_vla;
}

bool mcc_type_has_vla(mcc_type_t *type)
{
    for (type = mcc_type_through_typedefs(type); type && type->kind == TYPE_ARRAY; type = mcc_type_through_typedefs(type->data.array.element))
        if (type->data.array.is_vla)
            return true;
    return false;
}

mcc_type_t *mcc_type_derived_from(mcc_type_t *type)
{
    switch (type ? type->kind : TYPE_VOID) {
        case TYPE_POINTER:
            return type->data.pointer.pointee;
        case TYPE_ARRAY:
            return type->data.array.element;
        case TYPE_FUNCTION:
            return type->data.function.return_type;
        default:
            return NULL;
    }
}

bool mcc_type_is_variably_modified(mcc_type_t *type)
{
    for (type = mcc_type_through_typedefs(type); type; type = mcc_type_through_typedefs(mcc_type_derived_from(type)))
        if (type->kind == TYPE_ARRAY && type->data.array.is_vla)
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

/* Two record types of different units being compared: a member that
 * names them again (struct node *next) takes them as compatible, as the
 * comparison under way decides (C11 6.2.7p1). */
typedef struct record_pair {
    const mcc_type_t *a;
    const mcc_type_t *b;
    const struct record_pair *outer;
} record_pair_t;

static bool types_compatible(mcc_type_t *a, mcc_type_t *b, bool qualified, const record_pair_t *visiting);

/* The qualifiers of `type` and of the typedefs it names on the way to its
 * type, which is *resolved. */
static mcc_type_qual_t qualifiers_through_typedefs(mcc_type_t *type, mcc_type_t **resolved)
{
    mcc_type_qual_t quals = QUAL_NONE;
    while (type && type->kind == TYPE_TYPEDEF) {
        quals |= type->qualifiers;
        type = type->data.typedef_ref.underlying;
    }
    *resolved = type;
    return type ? quals | type->qualifiers : quals;
}

/* Whether `a` and `b` have one shape (kinds, element, pointee, return and
 * parameter types), their own qualifiers aside; `qualified`: the types
 * inside them compared with their qualifiers (types_compatible). */
static bool shapes_compatible(mcc_type_t *a, mcc_type_t *b, bool qualified, const record_pair_t *visiting);

/* Whether the record types `a` and `b` (canonical, distinct) of two
 * translation units are compatible (C11 6.2.7p1): one tag, or none in
 * either, and, when both are complete, members of one name, compatible
 * type and width in one order. */
static bool records_compatible(mcc_type_t *a, mcc_type_t *b, bool qualified, const record_pair_t *visiting)
{
    const char *tag_a = a->data.record.tag, *tag_b = b->data.record.tag;
    if (a->data.record.unit == b->data.record.unit || (!tag_a) != (!tag_b) || (tag_a && strcmp(tag_a, tag_b) != 0))
        return false;
    if (!a->data.record.is_complete || !b->data.record.is_complete)
        return true;
    for (const record_pair_t *pair = visiting; pair; pair = pair->outer)
        if ((pair->a == a && pair->b == b) || (pair->a == b && pair->b == a))
            return true;
    record_pair_t pair = { a, b, visiting };
    const mcc_struct_field_t *fa = a->data.record.fields, *fb = b->data.record.fields;
    for (; fa && fb; fa = fa->next, fb = fb->next) {
        if ((!fa->name) != (!fb->name) || (fa->name && strcmp(fa->name, fb->name) != 0) || fa->is_bitfield != fb->is_bitfield ||
            fa->bitfield_width != fb->bitfield_width || !types_compatible(fa->type, fb->type, qualified, &pair))
            return false;
    }
    return !fa && !fb;
}

static bool shapes_compatible(mcc_type_t *a, mcc_type_t *b, bool qualified, const record_pair_t *visiting)
{
    if (a->kind != b->kind) return false;
    
    switch (a->kind) {
        case TYPE_POINTER:
            return types_compatible(a->data.pointer.pointee, b->data.pointer.pointee, qualified, visiting);
        case TYPE_ARRAY:
            if (a->data.array.length != 0 && b->data.array.length != 0 &&
                a->data.array.length != b->data.array.length) {
                return false;
            }
            return types_compatible(a->data.array.element, b->data.array.element, qualified, visiting);
        case TYPE_FUNCTION: {
            /* Return type must match. */
            if (!types_compatible(a->data.function.return_type, b->data.function.return_type, qualified, visiting)) {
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
                /* A parameter's own qualifiers are not part of the
                 * function's type (C11 6.7.6.3p15). */
                mcc_type_t *ta = pa->type, *tb = pb->type;
                if (qualified) {
                    qualifiers_through_typedefs(pa->type, &ta);
                    qualifiers_through_typedefs(pb->type, &tb);
                }
                if (!ta || !tb || !shapes_compatible(ta, tb, qualified, visiting)) return false;
                pa = pa->next;
                pb = pb->next;
            }
            /* Both must have terminated together. */
            return pa == NULL && pb == NULL;
        }
        case TYPE_STRUCT:
        case TYPE_UNION:
            return mcc_type_canonical(a) == mcc_type_canonical(b) || records_compatible(mcc_type_canonical(a), mcc_type_canonical(b), qualified, visiting);
        default:
            return a->is_unsigned == b->is_unsigned && a->is_plain_char == b->is_plain_char;
    }
}

/* Without `qualified`, MCC's loose agreement (mcc_type_is_compatible);
 * with it, C11 6.2.7 compatibility, whose qualified types agree only
 * qualified alike (6.7.3p10), through typedefs. */
static bool types_compatible(mcc_type_t *a, mcc_type_t *b, bool qualified, const record_pair_t *visiting)
{
    if (!qualified)
        return shapes_compatible(a, b, false, visiting);
    mcc_type_t *ra = NULL, *rb = NULL;
    mcc_type_qual_t qa = qualifiers_through_typedefs(a, &ra), qb = qualifiers_through_typedefs(b, &rb);
    return ra && rb && qa == qb && shapes_compatible(ra, rb, true, visiting);
}

bool mcc_type_is_compatible(mcc_type_t *a, mcc_type_t *b)
{
    return types_compatible(a, b, false, NULL);
}

bool mcc_type_is_compatible_qualified(mcc_type_t *a, mcc_type_t *b)
{
    return types_compatible(a, b, true, NULL);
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
    /* A bit-field promotes by its width (C11 6.3.1.1p2, extended as GCC
     * and Clang do to its other integer types): to int below int's width,
     * to int or unsigned int at that width, and wider it stays its type. */
    int int_bits = (int)(tctx->type_int->size * CHAR_BIT);
    if (type->bitfield_width && type->bitfield_width < int_bits)
        return tctx->type_int;
    if (type->bitfield_width == int_bits)
        return mcc_type_bitfield_signed(type) ? tctx->type_int : tctx->type_uint;
    switch (type->kind) {
        case TYPE_BOOL:
        case TYPE_CHAR:
        case TYPE_SHORT:
        case TYPE_ENUM:
            return tctx->type_int;
        default:
            return mcc_type_unbitfield(tctx, type);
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
            /* int (char *, ...); int () declared without a prototype. */
            type_append(type->data.function.return_type, buf, cap, pos);
            APPEND(" (");
            for (mcc_func_param_t *param = type->data.function.params; param; param = param->next) {
                type_append(param->type, buf, cap, pos);
                if (param->next) APPEND(", ");
            }
            if (type->data.function.is_variadic) APPEND(type->data.function.params ? ", ..." : "...");
            else if (!type->data.function.params && !type->data.function.is_oldstyle) APPEND("void");
            APPEND(")");
            break;
        case TYPE_TYPEDEF:
            APPEND("%s", type->data.typedef_ref.name ? type->data.typedef_ref.name : "?");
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

int64_t mcc_type_wrap_value(mcc_type_t *type, int64_t value)
{
    type = mcc_type_through_typedefs(type);
    if (!type || type->size == 0 || type->size >= 8) return value;
    unsigned bits = (unsigned)type->size * 8;
    uint64_t mask = (UINT64_C(1) << bits) - 1;
    uint64_t raw = (uint64_t)value & mask;
    if (type->kind == TYPE_BOOL) return value != 0;
    if (!type->is_unsigned && (raw >> (bits - 1)))
        raw |= ~mask;
    return (int64_t)raw;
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

mcc_struct_field_t *mcc_type_member_step(mcc_type_t *record, const char *name)
{
    for (mcc_struct_field_t *f = record->data.record.fields; f; f = f->next) {
        if (!mcc_field_is_member(f))
            continue;
        if (f->name ? strcmp(f->name, name) == 0 : mcc_type_find_field(f->type, name) != NULL)
            return f;
    }
    return NULL;
}
