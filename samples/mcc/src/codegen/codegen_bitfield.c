/*
 * MCC - Micro C Compiler
 * Code Generator - Bit-fields and assignable places
 *
 * A bit-field lives in a byte array of its record (codegen_record_type).  It
 * is read and written through integer loads and stores of one to eight bytes
 * of that array ("pieces"), never outside it: the bytes beside it may belong
 * to other members another thread writes (C11 3.14).  A field at record bit
 * `b` of width `w` read through a piece of `s` bytes at byte `S` has its bit
 * i at bit i + d of the piece's value, d = b - 8S on a little-endian target
 * and 8(S + s) - b - w on a big-endian one, whose bit-fields are allocated
 * from the most significant bit.
 */

#include "codegen_internal.h"
#include <limits.h>

#define BITFIELD_MAX_PIECES 3   /* at most 9 bytes, split as 8 + 1 or 4 + 2 + 1 */
#define BITFIELD_MAX_PIECE_BYTES 8

typedef struct {
    size_t offset;      /* the first byte, in the record */
    unsigned bytes;     /* 1, 2, 4 or 8 */
    int shift;          /* d: the piece bit holding the field's bit 0 */
} bitfield_piece_t;

static unsigned power_of_two_at_least(size_t value)
{
    unsigned result = 1;
    while (result < value)
        result *= 2;
    return result;
}

static bool piece_fits(const mcc_struct_field_t *field, size_t start, unsigned bytes, size_t first, size_t last)
{
    return start >= field->storage_offset && start <= first && start + bytes > last &&
           start + bytes <= field->storage_offset + field->storage_size;
}

/* The pieces covering a bit-field: one when an aligned or unaligned run of
 * 1, 2, 4 or 8 bytes holding it fits in its storage, else the fewest runs
 * of those sizes covering exactly its bytes.  A volatile one, on a target
 * whose ABI says so (AAPCS64 8.1.8.5), is accessed through the naturally
 * aligned unit of its declared type holding it, where that unit lies in
 * its storage (no other member shares it). */
static size_t bitfield_pieces(mcc_codegen_t *cg, const mcc_struct_field_t *field, bool is_volatile, bitfield_piece_t pieces[BITFIELD_MAX_PIECES])
{
    uint64_t width = (uint64_t)field->bitfield_width;
    size_t first = (size_t)(field->bit_offset / CHAR_BIT);
    size_t last = (size_t)((field->bit_offset + width - 1) / CHAR_BIT);
    unsigned bytes = power_of_two_at_least(last - first + 1);
    size_t count = 0;
    size_t container = field->type->size;
    if (is_volatile && cg->types->volatile_bitfield_containers && container <= BITFIELD_MAX_PIECE_BYTES &&
        piece_fits(field, first / container * container, (unsigned)container, first, last)) {
        pieces[0].offset = first / container * container;
        pieces[0].bytes = (unsigned)container;
        count = 1;
    }
    if (!count && bytes <= BITFIELD_MAX_PIECE_BYTES) {
        size_t aligned = first / bytes * bytes;
        size_t ending = field->storage_offset + field->storage_size >= bytes ? field->storage_offset + field->storage_size - bytes : 0;
        size_t starts[] = { aligned, first, ending };
        for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]) && !count; i++) {
            if (piece_fits(field, starts[i], bytes, first, last)) {
                pieces[0].offset = starts[i];
                pieces[0].bytes = bytes;
                count = 1;
            }
        }
    }
    if (!count) {
        for (size_t start = first; start <= last && count < BITFIELD_MAX_PIECES; count++) {
            unsigned size = BITFIELD_MAX_PIECE_BYTES;
            while (size > last + 1 - start)
                size /= 2;
            pieces[count].offset = start;
            pieces[count].bytes = size;
            start += size;
        }
    }
    bool little = codegen_little_endian(cg);
    for (size_t i = 0; i < count; i++) {
        int64_t start_bit = (int64_t)pieces[i].offset * CHAR_BIT;
        int64_t field_bit = (int64_t)field->bit_offset;
        pieces[i].shift = (int)(little ? field_bit - start_bit : start_bit + (int64_t)pieces[i].bytes * CHAR_BIT - field_bit - (int64_t)width);
    }
    return count;
}

static mcc_type_t *unsigned_of_bytes(mcc_codegen_t *cg, unsigned bytes)
{
    switch (bytes) {
    case 1:
        return mcc_type_uchar(cg->types);
    case 2:
        return mcc_type_ushort(cg->types);
    case 4:
        return mcc_type_uint(cg->types);
    default:
        return mcc_type_ullong(cg->types);
    }
}

/* The integer a bit-field's value is assembled in: 32 bits, or 64 for a
 * field or a piece wider than 32. */
static unsigned working_bytes(const mcc_struct_field_t *field, const bitfield_piece_t *pieces, size_t count)
{
    unsigned bytes = field->bitfield_width > 32 ? 8 : 4;
    for (size_t i = 0; i < count; i++)
        if (pieces[i].bytes > bytes)
            bytes = pieces[i].bytes;
    return bytes;
}

static anvil_value_t *piece_pointer(mcc_codegen_t *cg, mcc_type_t *record, anvil_value_t *pointer, const mcc_struct_field_t *field,
                                    const bitfield_piece_t *piece)
{
    anvil_type_t *record_type = codegen_type(cg, record);
    anvil_value_t *storage = anvil_build_struct_gep(cg->anvil_ctx, record_type, pointer, field->anvil_index, "bitfield.storage");
    anvil_value_t *indices[] = { anvil_const_i64(cg->anvil_ctx, 0), anvil_const_i64(cg->anvil_ctx, (int64_t)(piece->offset - field->storage_offset)) };
    anvil_value_t *byte = anvil_build_gep(cg->anvil_ctx, anvil_type_struct_field_type(record_type, field->anvil_index), storage, indices, 2, "bitfield.byte");
    anvil_type_t *unit = codegen_type(cg, unsigned_of_bytes(cg, piece->bytes));
    return byte && unit ? anvil_build_bitcast(cg->anvil_ctx, byte, anvil_type_ptr(cg->anvil_ctx, unit), "bitfield.piece") : NULL;
}

static anvil_value_t *shift_value(mcc_codegen_t *cg, anvil_value_t *value, int shift)
{
    if (!value || shift == 0)
        return value;
    anvil_type_t *type = anvil_value_get_type(value);
    anvil_value_t *amount = codegen_const_int_for_type(cg, type, shift > 0 ? shift : -shift);
    return shift > 0 ? anvil_build_shl(cg->anvil_ctx, value, amount, "bitfield.shl") : anvil_build_shr(cg->anvil_ctx, value, amount, "bitfield.shr");
}

/* The low `width` bits of `value` (an unsigned working integer of `bytes`)
 * as the field's declared type: sign-extended from bit width - 1 when the
 * field is signed. */
static anvil_value_t *field_value(mcc_codegen_t *cg, mcc_type_t *declared, anvil_value_t *value, unsigned bytes, unsigned width)
{
    mcc_type_t *working = unsigned_of_bytes(cg, bytes);
    unsigned bits = bytes * CHAR_BIT;
    if (mcc_type_bitfield_signed(declared)) {
        mcc_type_t *signed_working = bytes == 8 ? mcc_type_llong(cg->types) : mcc_type_int(cg->types);
        value = codegen_convert_value(cg, value, working, signed_working, "bitfield.signed");
        if (value && width < bits) {
            anvil_value_t *amount = codegen_const_int_for_type(cg, codegen_type(cg, signed_working), bits - width);
            value = anvil_build_sar(cg->anvil_ctx, anvil_build_shl(cg->anvil_ctx, value, amount, "bitfield.top"), amount, "bitfield.extend");
        }
        working = signed_working;
    } else if (width < bits) {
        anvil_type_t *type = codegen_type(cg, working);
        value = anvil_build_and(cg->anvil_ctx, value, codegen_const_int_for_type(cg, type, (int64_t)((UINT64_C(1) << width) - 1)), "bitfield.low");
    }
    return codegen_convert_value(cg, value, working, declared, "bitfield.value");
}

static anvil_value_t *load_bitfield(mcc_codegen_t *cg, mcc_type_t *type, const codegen_place_t *place, const char *name)
{
    const mcc_struct_field_t *field = place->bitfield;
    anvil_memory_access_t access = codegen_memory_access(type);
    bitfield_piece_t pieces[BITFIELD_MAX_PIECES];
    size_t count = codegen_type(cg, place->record) ? bitfield_pieces(cg, field, access.is_volatile, pieces) : 0;
    if (!count)
        return NULL;
    unsigned bytes = working_bytes(field, pieces, count);
    mcc_type_t *working = unsigned_of_bytes(cg, bytes);
    anvil_value_t *value = NULL;
    for (size_t i = 0; i < count; i++) {
        mcc_type_t *unit = unsigned_of_bytes(cg, pieces[i].bytes);
        anvil_value_t *pointer = piece_pointer(cg, place->record, place->pointer, field, &pieces[i]);
        anvil_value_t *piece = pointer ? anvil_build_load_ex(cg->anvil_ctx, codegen_type(cg, unit), pointer, &access, name) : NULL;
        piece = shift_value(cg, codegen_convert_value(cg, piece, unit, working, "bitfield.widen"), -pieces[i].shift);
        if (!piece)
            return NULL;
        value = value ? anvil_build_or(cg->anvil_ctx, value, piece, "bitfield.join") : piece;
    }
    return value ? field_value(cg, mcc_type_unbitfield(cg->types, mcc_type_through_typedefs(type)), value, bytes, (unsigned)field->bitfield_width) : NULL;
}

/* Stores the low bits of `value` (of the field's declared type) and returns
 * what the field then holds. */
static anvil_value_t *store_bitfield(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, const codegen_place_t *place)
{
    const mcc_struct_field_t *field = place->bitfield;
    mcc_type_t *declared = mcc_type_unbitfield(cg->types, mcc_type_through_typedefs(type));
    anvil_memory_access_t access = codegen_memory_access(type);
    bitfield_piece_t pieces[BITFIELD_MAX_PIECES];
    size_t count = codegen_type(cg, place->record) ? bitfield_pieces(cg, field, access.is_volatile, pieces) : 0;
    if (!count)
        return NULL;
    unsigned bytes = working_bytes(field, pieces, count);
    unsigned width = (unsigned)field->bitfield_width;
    mcc_type_t *working = unsigned_of_bytes(cg, bytes);
    anvil_type_t *working_type = codegen_type(cg, working);
    value = codegen_convert_value(cg, value, declared, working, "bitfield.bits");
    if (value && width < bytes * CHAR_BIT)
        value = anvil_build_and(cg->anvil_ctx, value, codegen_const_int_for_type(cg, working_type, (int64_t)((UINT64_C(1) << width) - 1)), "bitfield.low");
    if (!value)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        mcc_type_t *unit = unsigned_of_bytes(cg, pieces[i].bytes);
        anvil_type_t *unit_type = codegen_type(cg, unit);
        unsigned piece_bits = pieces[i].bytes * CHAR_BIT;
        anvil_value_t *pointer = piece_pointer(cg, place->record, place->pointer, field, &pieces[i]);
        anvil_value_t *bits = codegen_convert_value(cg, shift_value(cg, value, pieces[i].shift), working, unit, "bitfield.narrow");
        if (!pointer || !bits)
            return NULL;
        /* The piece bits k with 0 <= k - shift < width. */
        int low = pieces[i].shift > 0 ? pieces[i].shift : 0;
        int high = pieces[i].shift + (int)width < (int)piece_bits ? pieces[i].shift + (int)width : (int)piece_bits;
        uint64_t mask = (high - low == 64 ? UINT64_MAX : ((UINT64_C(1) << (high - low)) - 1)) << low;
        uint64_t all = piece_bits == 64 ? UINT64_MAX : (UINT64_C(1) << piece_bits) - 1;
        if (mask != all) {
            anvil_value_t *old = anvil_build_load_ex(cg->anvil_ctx, unit_type, pointer, &access, "bitfield.old");
            anvil_value_t *kept = old ? anvil_build_and(cg->anvil_ctx, old, codegen_const_int_for_type(cg, unit_type, (int64_t)(all & ~mask)), "bitfield.kept") : NULL;
            bits = kept ? anvil_build_or(cg->anvil_ctx, kept, bits, "bitfield.new") : NULL;
        }
        if (!bits || !anvil_build_store_ex(cg->anvil_ctx, bits, pointer, &access))
            return NULL;
    }
    return field_value(cg, declared, value, bytes, width);
}

anvil_type_t *codegen_member_wrapper(mcc_codegen_t *cg, const mcc_struct_field_t *field)
{
    anvil_type_t *type = codegen_type(cg, field->type);
    return type ? anvil_type_literal_struct(cg->anvil_ctx, &type, 1, true) : NULL;
}

anvil_value_t *codegen_member_pointer(mcc_codegen_t *cg, mcc_type_t *record, anvil_value_t *pointer, const mcc_struct_field_t *field)
{
    mcc_type_t *object = mcc_type_canonical(mcc_type_through_typedefs(record));
    anvil_type_t *object_type = codegen_type(cg, object);
    if (!object_type)
        return NULL;
    pointer = anvil_build_struct_gep(cg->anvil_ctx, object_type, pointer, field->anvil_index, object->kind == TYPE_UNION ? "union.member" : "field");
    if (pointer && field->anvil_wrapped)
        pointer = anvil_build_struct_gep(cg->anvil_ctx, codegen_member_wrapper(cg, field), pointer, 0, "field.unaligned");
    return pointer;
}

/* A member access: the member's address, or for a bit-field the address
 * of the record holding it. */
static bool member_place(mcc_codegen_t *cg, mcc_ast_node_t *expr, codegen_place_t *place)
{
    mcc_ast_node_t *object = expr->data.member_expr.object;
    anvil_value_t *pointer = expr->data.member_expr.is_arrow ? codegen_expr(cg, object) : codegen_record_address(cg, object);
    mcc_type_t *record = mcc_type_through_typedefs(object->type);
    if (expr->data.member_expr.is_arrow && record && mcc_type_is_pointer(record))
        record = mcc_type_through_typedefs(record->data.pointer.pointee);
    const char *name = expr->data.member_expr.member;
    while (pointer && record && mcc_type_is_record(record)) {
        mcc_struct_field_t *step = mcc_type_member_step(record, name);
        if (!step)
            return false;
        if (step->name && step->is_bitfield) {
            place->pointer = pointer;
            place->bitfield = step;
            place->record = record;
            return true;
        }
        pointer = codegen_member_pointer(cg, record, pointer, step);
        if (step->name) {
            place->pointer = pointer;
            return pointer != NULL;
        }
        record = mcc_type_through_typedefs(step->type);
    }
    return false;
}

bool codegen_place(mcc_codegen_t *cg, mcc_ast_node_t *expr, codegen_place_t *place)
{
    *place = (codegen_place_t){ 0 };
    expr = mcc_ast_designated(expr);
    place->lvalue = expr;
    if (expr && expr->kind == AST_MEMBER_EXPR)
        return member_place(cg, expr, place);
    place->pointer = codegen_lvalue(cg, expr);
    return place->pointer != NULL;
}

anvil_value_t *codegen_place_load(mcc_codegen_t *cg, mcc_type_t *type, const codegen_place_t *place, const char *name)
{
    if (place->bitfield)
        return load_bitfield(cg, type, place, name);
    if (place->lvalue)
        return codegen_load_lvalue(cg, place->lvalue, type, place->pointer, name);
    return codegen_load_object(cg, type, place->pointer, name);
}

anvil_value_t *codegen_place_store(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *value, const codegen_place_t *place)
{
    if (place->bitfield)
        return store_bitfield(cg, type, value, place);
    bool stored = place->lvalue ? codegen_store_lvalue(cg, place->lvalue, type, value, place->pointer) : codegen_store_object(cg, type, value, place->pointer);
    return stored ? value : NULL;
}

void codegen_bitfield_bytes(mcc_codegen_t *cg, const mcc_struct_field_t *field, uint64_t value, uint8_t *storage)
{
    bool little = codegen_little_endian(cg);
    uint64_t width = (uint64_t)field->bitfield_width;
    for (uint64_t i = 0; i < width; i++) {
        uint64_t bit = little ? field->bit_offset + i : field->bit_offset + width - 1 - i;
        uint8_t mask = (uint8_t)(1u << (little ? bit % CHAR_BIT : CHAR_BIT - 1 - bit % CHAR_BIT));
        uint8_t *byte = &storage[bit / CHAR_BIT - field->storage_offset];
        *byte = (uint8_t)((value >> i) & 1 ? *byte | mask : *byte & ~mask);
    }
}
