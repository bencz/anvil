/*
 * MCC - Micro C Compiler
 * Code Generator - Object Initialization
 *
 * Sema flattens brace initializers into typed leaves (sema_init.c).  Objects
 * with automatic storage are zeroed and then receive each leaf through an
 * explicit subobject path; objects with static storage get one constant
 * built from the same leaves, with every unlisted subobject zero.
 */

#include "codegen_internal.h"
#include <limits.h>
#include <math.h>
#include <string.h>

static bool is_char_array(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type || type->kind != TYPE_ARRAY) return false;
    mcc_type_t *element = mcc_type_through_typedefs(type->data.array.element);
    return element && element->kind == TYPE_CHAR;
}

/* ============================================================
 * Automatic storage
 * ============================================================ */

/* The subobject `path` reaches from the object at `pointer`. */
static bool subobject_place(mcc_codegen_t *cg, mcc_type_t *type, anvil_value_t *pointer, const mcc_init_step_t *path, size_t path_len,
                            codegen_place_t *place)
{
    *place = (codegen_place_t){ 0 };
    for (size_t i = 0; pointer && i < path_len; i++) {
        mcc_type_t *current = mcc_type_through_typedefs(type);
        const mcc_init_step_t *step = &path[i];
        if (step->kind == MCC_INIT_STEP_ELEMENT) {
            anvil_value_t *indices[] = {
                anvil_const_i64(cg->anvil_ctx, 0),
                anvil_const_i64(cg->anvil_ctx, (int64_t)step->index)
            };
            pointer = anvil_build_gep(cg->anvil_ctx, codegen_type(cg, current), pointer, indices, 2, "init.elem");
        } else if (step->field->is_bitfield) {
            place->bitfield = step->field;
            place->record = current;
        } else {
            pointer = codegen_member_pointer(cg, current, pointer, step->field);
        }
        type = step->type;
    }
    place->pointer = pointer;
    return pointer != NULL;
}

/* Stores one leaf. With `zeroed`, bytes not written stay as already zero;
 * otherwise a string initializer zeroes its array first. */
static bool store_leaf(mcc_codegen_t *cg, mcc_type_t *type,
                       const codegen_place_t *place, mcc_ast_node_t *value,
                       bool zeroed)
{
    mcc_type_t *object = mcc_type_through_typedefs(type);
    anvil_value_t *destination = place->pointer;
    if (!destination || !object) return false;

    if (is_char_array(object) && value->kind == AST_STRING_LIT) {
        const char *bytes = value->data.string_lit.value;
        size_t length = strlen(bytes);
        size_t capacity = object->data.array.length;
        if (!zeroed && !codegen_zero_object(cg, object, destination))
            return false;
        anvil_type_t *array = codegen_type(cg, object);
        anvil_type_t *element = codegen_type(cg, object->data.array.element);
        /* The terminating NUL is already stored by the zero fill. */
        for (size_t i = 0; i < length && i < capacity; i++) {
            anvil_value_t *indices[] = {
                anvil_const_i64(cg->anvil_ctx, 0),
                anvil_const_i64(cg->anvil_ctx, (int64_t)i)
            };
            anvil_value_t *slot = anvil_build_gep(cg->anvil_ctx, array,
                                                  destination, indices, 2,
                                                  "init.char");
            anvil_value_t *byte = codegen_const_int_for_type(
                cg, element, (int64_t)(unsigned char)bytes[i]);
            if (!slot || !byte ||
                !anvil_build_store(cg->anvil_ctx, byte, slot))
                return false;
        }
        return true;
    }

    anvil_value_t *result = codegen_expr(cg, value);
    if (!codegen_type_is_record(object))
        result = codegen_convert_value(cg, result, value->type, type,
                                       "init.cast");
    if (!result) {
        mcc_error_at(cg->mcc_ctx, value->location,
                     "cannot generate code for this initializer");
        return false;
    }
    return codegen_place_store(cg, type, result, place) != NULL;
}

bool codegen_init_object(mcc_codegen_t *cg, mcc_type_t *type,
                         anvil_value_t *destination, mcc_ast_node_t *init)
{
    if (!init) return true;
    if (init->kind != AST_INIT_LIST) {
        codegen_place_t whole = { .pointer = destination };
        return store_leaf(cg, type, &whole, init, false);
    }

    if (!init->data.init_list.resolved) {
        mcc_error_at(cg->mcc_ctx, init->location,
                     "initializer was not resolved by semantic analysis");
        return false;
    }
    if (!codegen_zero_object(cg, type, destination))
        return false;
    for (size_t i = 0; i < init->data.init_list.num_entries; i++) {
        const mcc_init_entry_t *entry = &init->data.init_list.entries[i];
        codegen_place_t slot;
        if (!subobject_place(cg, type, destination, entry->path, entry->path_len, &slot))
            return false;
        if (!entry->value) {
            /* A later braced list re-initializes this whole subobject (an
             * aggregate: never a bit-field). */
            if (slot.bitfield || !codegen_zero_object(cg, entry->type, slot.pointer))
                return false;
            continue;
        }
        if (!store_leaf(cg, entry->type, &slot, entry->value, true))
            return false;
    }
    return true;
}

/* ============================================================
 * Static storage
 * ============================================================ */

/* A constant tree under construction. `value` is set for a leaf (with the
 * expression it came from); otherwise children are created on demand and
 * missing ones are zero.  A record's children are its members in
 * declaration order (mcc_field_is_member). */
typedef struct const_node {
    anvil_value_t *value;
    mcc_ast_node_t *expr;
    struct const_node *children;
    size_t count;
    size_t union_member;        /* chosen member for unions */
    bool has_union_member;
} const_node_t;

static size_t member_count(mcc_type_t *type)
{
    size_t count = 0;
    for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next)
        if (mcc_field_is_member(f)) count++;
    return count;
}

static mcc_struct_field_t *member_at(mcc_type_t *type, size_t index)
{
    size_t ordinal = 0;
    for (mcc_struct_field_t *f = type->data.record.fields; f; f = f->next) {
        if (!mcc_field_is_member(f)) continue;
        if (ordinal++ == index) return f;
    }
    return NULL;
}

static anvil_value_t *zero_constant(mcc_codegen_t *cg, mcc_type_t *type)
{
    anvil_type_t *anvil_type = codegen_type(cg, mcc_type_through_typedefs(type));
    return anvil_type ? anvil_const_zero(cg->anvil_ctx, anvil_type) : NULL;
}

static anvil_value_t *materialize(mcc_codegen_t *cg, mcc_type_t *type,
                                  const const_node_t *node);

/* A member's constant for the ANVIL field holding it: a bit-field's value
 * goes into `*storage`, the bytes of its storage (allocated here) and NULL
 * is returned; any other is its value, in the wrapper of a member placed
 * below its alignment.  `*failed` tells an error. */
static anvil_value_t *member_constant(mcc_codegen_t *cg, const mcc_struct_field_t *field, const const_node_t *node, uint8_t **storage,
                                      bool *failed)
{
    *failed = false;
    if (field->is_bitfield) {
        if (!node || !node->value)
            return NULL;
        if (!*storage)
            *storage = mcc_alloc(cg->mcc_ctx, field->storage_size);
        if (!*storage || !anvil_value_is_const_int(node->value)) {
            *failed = true;
            return NULL;
        }
        codegen_bitfield_bytes(cg, field, anvil_const_int_unsigned_value(node->value), *storage);
        return NULL;
    }
    anvil_value_t *value = materialize(cg, field->type, node);
    if (value && field->anvil_wrapped)
        value = anvil_const_struct(cg->anvil_ctx, codegen_member_wrapper(cg, field), &value, 1);
    *failed = value == NULL;
    return value;
}

static anvil_value_t *storage_constant(mcc_codegen_t *cg, const uint8_t *bytes, size_t size)
{
    anvil_type_t *byte = anvil_type_u8(cg->anvil_ctx);
    anvil_value_t **elements = mcc_alloc_array(cg->mcc_ctx, size, sizeof(*elements));
    if (!elements) return NULL;
    for (size_t i = 0; i < size; i++)
        elements[i] = codegen_const_int_for_type(cg, byte, bytes[i]);
    return anvil_const_array(cg->anvil_ctx, byte, elements, size);
}

/* A union constant holds its initialized member (zero bytes when the whole
 * union is zero); the remaining bytes are zero. */
static anvil_value_t *union_constant(mcc_codegen_t *cg, mcc_type_t *type,
                                     const const_node_t *node)
{
    mcc_type_t *object = mcc_type_through_typedefs(type);
    if (!node || !node->children)
        return zero_constant(cg, object);
    const mcc_struct_field_t *field = member_at(object, node->union_member);
    if (!field) return NULL;
    uint8_t *storage = NULL;
    bool failed = false;
    anvil_value_t *value = member_constant(cg, field, &node->children[0], &storage, &failed);
    if (failed) return NULL;
    if (!value && storage)
        value = storage_constant(cg, storage, field->storage_size);
    if (!value)
        return zero_constant(cg, object);
    return anvil_const_union(cg->anvil_ctx, codegen_type(cg, object), field->anvil_index, value);
}

/* A structure constant: each member's value in the ANVIL field holding
 * it, the bit-fields' in the bytes holding them, zero elsewhere. */
static anvil_value_t *struct_constant(mcc_codegen_t *cg, mcc_type_t *object, const const_node_t *node)
{
    anvil_type_t *type = codegen_type(cg, object);
    size_t count = type ? anvil_type_struct_field_count(type) : 0;
    anvil_value_t **values = count ? mcc_alloc_array(cg->mcc_ctx, count, sizeof(*values)) : NULL;
    uint8_t **storage = count ? mcc_alloc_array(cg->mcc_ctx, count, sizeof(*storage)) : NULL;
    if (!type || (count && (!values || !storage))) return NULL;
    size_t ordinal = 0;
    for (mcc_struct_field_t *f = object->data.record.fields; f; f = f->next) {
        if (!mcc_field_is_member(f)) continue;
        const const_node_t *child = ordinal < node->count ? &node->children[ordinal] : NULL;
        ordinal++;
        bool failed;
        anvil_value_t *value = member_constant(cg, f, child, &storage[f->anvil_index], &failed);
        if (failed) return NULL;
        if (value) values[f->anvil_index] = value;
    }
    for (size_t i = 0; i < count; i++) {
        anvil_type_t *field_type = anvil_type_struct_field_type(type, i);
        if (storage[i])
            values[i] = storage_constant(cg, storage[i], anvil_type_size(field_type));
        else if (!values[i])
            values[i] = anvil_const_zero(cg->anvil_ctx, field_type);
        if (!values[i]) return NULL;
    }
    return anvil_const_struct(cg->anvil_ctx, type, values, count);
}

static anvil_value_t *materialize(mcc_codegen_t *cg, mcc_type_t *type,
                                  const const_node_t *node)
{
    if (!node || (!node->value && !node->children))
        return zero_constant(cg, type);
    if (node->value) return node->value;

    mcc_type_t *object = mcc_type_through_typedefs(type);
    if (object->kind == TYPE_UNION)
        return union_constant(cg, object, node);
    if (object->kind == TYPE_STRUCT)
        return struct_constant(cg, object, node);

    anvil_value_t **values = node->count
        ? mcc_alloc_array(cg->mcc_ctx, node->count, sizeof(*values)) : NULL;
    if (node->count && !values) return NULL;
    for (size_t i = 0; i < node->count; i++) {
        values[i] = materialize(cg, object->data.array.element, &node->children[i]);
        if (!values[i]) return NULL;
    }
    return anvil_const_array(cg->anvil_ctx,
                             codegen_type(cg, object->data.array.element),
                             values, node->count);
}

/* ------------------------------------------------------------
 * Address constants (C11 6.6p9): &object, functions, decayed arrays,
 * member and element designators, pointer +/- integer constant and casts,
 * all relative to an object or function with static storage.
 * ------------------------------------------------------------ */

/* Integer constant expression `e` as a 64-bit value of its type: an
 * unsigned one is zero-extended. */
bool codegen_integer_constant(mcc_codegen_t *cg, mcc_ast_node_t *e, int64_t *out)
{
    mcc_const_env_t env = {cg->mcc_ctx, cg->types, mcc_symtab_enumerator, cg->symtab, false};
    if (!mcc_eval_int_constant(&env, e, out)) return false;
    mcc_type_t *type = mcc_type_through_typedefs(e->type);
    size_t size = type ? mcc_type_sizeof(type) : 0;
    if (type && type->is_unsigned && size && size < sizeof(uint64_t))
        *out = (int64_t)((uint64_t)*out & ((UINT64_C(1) << (size * CHAR_BIT)) - 1));
    return true;
}

static anvil_value_t *address_value(mcc_codegen_t *cg, mcc_ast_node_t *e);

/* The ANVIL type a floating type's constant takes (long double's folds as a double). */
static anvil_type_t *float_kind_type(mcc_codegen_t *cg, mcc_type_kind_t kind)
{
    return kind == TYPE_FLOAT ? anvil_type_f32(cg->anvil_ctx) : anvil_type_f64(cg->anvil_ctx);
}

/* `value` in the target's format of the floating type `kind`, rounded once. */
static double round_to_kind(mcc_codegen_t *cg, double value, mcc_type_kind_t kind)
{
    return anvil_ctx_round_float(cg->anvil_ctx, value, anvil_type_size(float_kind_type(cg, kind)));
}

/* A warning at `where` when the floating type `kind` cannot hold `value` on the target (C11 6.4.4p2 and 6.6p4 require
 * a diagnostic; clang and GCC warn): past its format's largest magnitude, or an infinity or NaN under a format without
 * them. */
static void check_float_range(mcc_codegen_t *cg, double value, mcc_type_kind_t kind, mcc_location_t where)
{
    if (!anvil_ctx_float_fits(cg->anvil_ctx, value, anvil_type_size(float_kind_type(cg, kind))))
        mcc_warning_at(cg->mcc_ctx, where, "floating constant exceeds the range of '%s' on this target", mcc_type_kind_name(kind));
}

static mcc_type_kind_t float_literal_kind(const mcc_ast_node_t *literal)
{
    switch (literal->data.float_lit.suffix) {
        case FLOAT_SUFFIX_F: return TYPE_FLOAT;
        case FLOAT_SUFFIX_L: return TYPE_LONG_DOUBLE;
        default: return TYPE_DOUBLE;
    }
}

double codegen_float_literal(mcc_codegen_t *cg, mcc_ast_node_t *literal)
{
    double value = literal->data.float_lit.value;
    mcc_type_kind_t kind = float_literal_kind(literal);
    if (isinf(value))
        mcc_warning_at(cg->mcc_ctx, literal->location, "floating constant exceeds the range of '%s' on this target", mcc_type_kind_name(kind));
    else
        check_float_range(cg, value, kind, literal->location);
    return round_to_kind(cg, value, kind);
}

/* Arithmetic constant expression of floating type (C11 6.6p8). */
static bool floating_constant(mcc_codegen_t *cg, mcc_ast_node_t *e, double *out)
{
    double a, b;
    if (!e) return false;
    /* An integer operand is folded at its own type's width first. */
    mcc_type_t *type = mcc_type_through_typedefs(e->type);
    if (type && mcc_type_is_integer(type)) {
        int64_t i;
        if (!codegen_integer_constant(cg, e, &i)) return false;
        *out = type->is_unsigned ? (double)(uint64_t)i : (double)i;
        return true;
    }
    switch (e->kind) {
        case AST_FLOAT_LIT: *out = codegen_float_literal(cg, e); return true;
        case AST_UNARY_EXPR:
            if (!floating_constant(cg, e->data.unary_expr.operand, &a)) return false;
            if (e->data.unary_expr.op == UNOP_NEG) { *out = -a; return true; }
            if (e->data.unary_expr.op == UNOP_POS) { *out = a; return true; }
            return false;
        case AST_BINARY_EXPR: {
            int warnings = cg->mcc_ctx->warning_count;
            if (!floating_constant(cg, e->data.binary_expr.lhs, &a) ||
                !floating_constant(cg, e->data.binary_expr.rhs, &b)) return false;
            /* An operation converts both operands to its type first (an integer one included) and gives its type
             * (FLT_EVAL_METHOD 0), each in the target's format. */
            mcc_type_kind_t kind = type && mcc_type_is_floating(type) ? type->kind : TYPE_DOUBLE;
            a = round_to_kind(cg, a, kind);
            b = round_to_kind(cg, b, kind);
            switch (e->data.binary_expr.op) {
                case BINOP_ADD: *out = a + b; break;
                case BINOP_SUB: *out = a - b; break;
                case BINOP_MUL: *out = a * b; break;
                case BINOP_DIV: *out = a / b; break;
                default: return false;
            }
            /* A result the format cannot hold, not even as an infinity, is its largest magnitude, with a warning unless
             * an operand had one. */
            double exact = *out;
            *out = round_to_kind(cg, exact, kind);
            if (!isinf(*out) && cg->mcc_ctx->warning_count == warnings)
                check_float_range(cg, exact, kind, e->location);
            return true;
        }
        case AST_CAST_EXPR: {
            if (!floating_constant(cg, e->data.cast_expr.expr, &a)) return false;
            mcc_type_t *target = mcc_type_through_typedefs(e->data.cast_expr.target_type);
            if (!target || !mcc_type_is_floating(target)) return false;
            *out = round_to_kind(cg, a, target->kind);
            return true;
        }
        default:
            return false;
    }
}

static anvil_value_t *leaf_constant(mcc_codegen_t *cg, mcc_type_t *type,
                                    mcc_ast_node_t *init);

/* A string literal as a relocatable object: a private char array, so an
 * address such as "text" + 2 can carry an offset.  Returns the address of
 * its first character. */
static anvil_value_t *string_object(mcc_codegen_t *cg, mcc_ast_node_t *e)
{
    const char *text = e->data.string_lit.value;
    size_t count = strlen(text) + 1;
    mcc_type_t *array = mcc_type_array(cg->types, mcc_type_char(cg->types), count);
    anvil_type_t *lowered = array ? codegen_type(cg, array) : NULL;
    char name[48];
    snprintf(name, sizeof(name), "mcc.str.%d", cg->label_counter++);
    anvil_value_t *storage = lowered
        ? anvil_module_add_global(cg->anvil_mod, name, lowered, ANVIL_LINK_INTERNAL)
        : NULL;
    anvil_value_t *bytes = storage ? leaf_constant(cg, array, e) : NULL;
    /* Modifying a string literal is undefined (C11 6.4.5p7). */
    if (!bytes || !anvil_global_set_initializer(storage, bytes) || !anvil_global_set_constant(storage, true)) return NULL;
    anvil_value_t *indices[2] = {
        anvil_const_i64(cg->anvil_ctx, 0), anvil_const_i64(cg->anvil_ctx, 0)
    };
    anvil_value_t *object = anvil_const_symbol_addr(storage);
    return object ? anvil_const_gep(object, lowered, indices, 2) : NULL;
}

/* Relocatable address of the object designated by lvalue `e`, typed as a
 * pointer to the object's lowered type. */
static anvil_value_t *object_address(mcc_codegen_t *cg, mcc_ast_node_t *e)
{
    if (!e) return NULL;
    switch (e->kind) {
        case AST_IDENT_EXPR: {
            mcc_symbol_t *sym = e->data.ident_expr.symbol;
            const char *name = e->data.ident_expr.name;
            /* A static local is a module global known by its source name;
             * an automatic object has no constant address. */
            anvil_value_t *local = cg->current_func ? codegen_find_local_object(cg, sym, name) : NULL;
            if (local)
                return anvil_value_is_global(local) ? anvil_const_symbol_addr(local) : NULL;
            return sym && sym->kind == SYM_VAR ? codegen_global_address(cg, sym, name, true) : NULL;
        }
        case AST_SUBSCRIPT_EXPR: {
            mcc_ast_node_t *base = e->data.subscript_expr.array;
            mcc_type_t *base_type = mcc_type_through_typedefs(codegen_expr_object_type(cg, base));
            int64_t index;
            if (!codegen_integer_constant(cg, e->data.subscript_expr.index, &index)) return NULL;
            anvil_value_t *indices[2] = {
                anvil_const_i64(cg->anvil_ctx, 0),
                anvil_const_i64(cg->anvil_ctx, index)
            };
            if (base_type && base_type->kind == TYPE_ARRAY) {
                anvil_value_t *array = object_address(cg, base);
                return array ? anvil_const_gep(array, codegen_type(cg, base_type),
                                               indices, 2) : NULL;
            }
            if (base_type && base_type->kind == TYPE_POINTER) {
                anvil_value_t *pointer = address_value(cg, base);
                return pointer ? anvil_const_gep(pointer,
                    codegen_type(cg, base_type->data.pointer.pointee),
                    &indices[1], 1) : NULL;
            }
            return NULL;
        }
        case AST_MEMBER_EXPR: {
            mcc_ast_node_t *object = e->data.member_expr.object;
            mcc_type_t *record = mcc_type_through_typedefs(object->type);
            anvil_value_t *address;
            if (e->data.member_expr.is_arrow) {
                address = address_value(cg, object);
                record = record && record->kind == TYPE_POINTER
                    ? mcc_type_through_typedefs(record->data.pointer.pointee) : NULL;
            } else {
                address = object_address(cg, object);
            }
            const char *member = e->data.member_expr.member;
            /* Through anonymous members to the named one, as codegen_place. */
            while (address && record && mcc_type_is_record(record)) {
                mcc_struct_field_t *step = mcc_type_member_step(record, member);
                if (!step || step->is_bitfield) return NULL;
                anvil_value_t *indices[2] = {
                    anvil_const_i64(cg->anvil_ctx, 0),
                    anvil_const_i32(cg->anvil_ctx, (int32_t)step->anvil_index)
                };
                address = anvil_const_gep(address, codegen_type(cg, record), indices, 2);
                if (address && step->anvil_wrapped) {
                    indices[1] = anvil_const_i32(cg->anvil_ctx, 0);
                    address = anvil_const_gep(address, codegen_member_wrapper(cg, step), indices, 2);
                }
                if (step->name) return address;
                record = mcc_type_through_typedefs(step->type);
            }
            return NULL;
        }
        case AST_UNARY_EXPR:
            return e->data.unary_expr.op == UNOP_DEREF
                ? address_value(cg, e->data.unary_expr.operand) : NULL;
        default:
            return NULL;
    }
}

/* Relocatable value of a pointer-typed constant expression. */
static anvil_value_t *address_value(mcc_codegen_t *cg, mcc_ast_node_t *e)
{
    if (!e) return NULL;
    mcc_type_t *type = mcc_type_through_typedefs(codegen_expr_object_type(cg, e));
    switch (e->kind) {
        case AST_UNARY_EXPR:
            /* *f designates the function f designates. */
            if (e->data.unary_expr.op == UNOP_DEREF)
                return type && type->kind == TYPE_FUNCTION ? address_value(cg, e->data.unary_expr.operand) : NULL;
            if (e->data.unary_expr.op != UNOP_ADDR) return NULL;
            {
                mcc_ast_node_t *operand = e->data.unary_expr.operand;
                mcc_type_t *operand_type = mcc_type_through_typedefs(operand->type);
                if (operand_type && operand_type->kind == TYPE_FUNCTION)
                    return address_value(cg, operand);
                return object_address(cg, operand);
            }
        case AST_IDENT_EXPR: {
            mcc_symbol_t *sym = e->data.ident_expr.symbol;
            if (sym && sym->kind == SYM_FUNC) {
                anvil_func_t *func = codegen_get_or_declare_func(cg, sym, NULL, NULL);
                return func ? anvil_const_symbol_addr(anvil_func_get_value(func)) : NULL;
            }
            if (type && type->kind == TYPE_ARRAY) {
                anvil_value_t *array = object_address(cg, e);
                anvil_value_t *indices[2] = {
                    anvil_const_i64(cg->anvil_ctx, 0), anvil_const_i64(cg->anvil_ctx, 0)
                };
                return array ? anvil_const_gep(array, codegen_type(cg, type),
                                               indices, 2) : NULL;
            }
            return NULL;
        }
        case AST_MEMBER_EXPR:
        case AST_SUBSCRIPT_EXPR:
            /* An array-typed designator decays to its first element. */
            if (type && type->kind == TYPE_ARRAY) {
                anvil_value_t *array = object_address(cg, e);
                anvil_value_t *indices[2] = {
                    anvil_const_i64(cg->anvil_ctx, 0), anvil_const_i64(cg->anvil_ctx, 0)
                };
                return array ? anvil_const_gep(array, codegen_type(cg, type),
                                               indices, 2) : NULL;
            }
            return NULL;
        case AST_BINARY_EXPR: {
            mcc_binop_t op = e->data.binary_expr.op;
            mcc_ast_node_t *pointer = e->data.binary_expr.lhs;
            mcc_ast_node_t *offset = e->data.binary_expr.rhs;
            if (op != BINOP_ADD && op != BINOP_SUB) return NULL;
            if (op == BINOP_ADD && mcc_type_is_integer(mcc_type_through_typedefs(pointer->type))) {
                pointer = e->data.binary_expr.rhs;
                offset = e->data.binary_expr.lhs;
            }
            int64_t steps;
            if (!codegen_integer_constant(cg, offset, &steps)) return NULL;
            if (op == BINOP_SUB) steps = (int64_t)(0 - (uint64_t)steps);
            anvil_value_t *base = address_value(cg, pointer);
            mcc_type_t *base_type = mcc_type_through_typedefs(pointer->type);
            mcc_type_t *pointee = base_type && base_type->kind == TYPE_POINTER
                ? mcc_type_through_typedefs(base_type->data.pointer.pointee)
                : base_type && base_type->kind == TYPE_ARRAY
                ? mcc_type_through_typedefs(base_type->data.array.element) : NULL;
            if (!base || !pointee || mcc_type_has_vla(pointee)) return NULL;
            anvil_value_t *index = anvil_const_i64(cg->anvil_ctx, steps);
            anvil_type_t *element = pointee->kind == TYPE_VOID
                ? anvil_type_u8(cg->anvil_ctx) : codegen_type(cg, pointee);
            if (pointee->kind == TYPE_VOID)
                base = anvil_const_ptr_cast(base, anvil_type_ptr(cg->anvil_ctx, element));
            return base ? anvil_const_gep(base, element, &index, 1) : NULL;
        }
        case AST_STRING_LIT:
            return string_object(cg, e);
        case AST_CAST_EXPR: {
            mcc_type_t *target = mcc_type_through_typedefs(e->data.cast_expr.target_type);
            if (!target || target->kind != TYPE_POINTER) return NULL;
            anvil_value_t *inner = address_value(cg, e->data.cast_expr.expr);
            return inner ? anvil_const_ptr_cast(inner, codegen_type(cg, target)) : NULL;
        }
        default:
            return NULL;
    }
}

/* A null pointer constant, or one cast to any pointer type such as (int *)(void *)0:
 * both initialize a pointer to null. */
static bool null_pointer_value(mcc_codegen_t *cg, mcc_ast_node_t *e)
{
    int64_t value;
    while (e && e->kind == AST_CAST_EXPR && mcc_type_is_pointer(mcc_type_through_typedefs(e->data.cast_expr.target_type)))
        e = e->data.cast_expr.expr;
    if (!e) return false;
    return e->kind == AST_NULL_PTR || (codegen_integer_constant(cg, e, &value) && value == 0);
}

/* Constant for one leaf: arithmetic literals, null pointers, string
 * literals (as char arrays or as pointers to the string) and address
 * constants. */
static anvil_value_t *leaf_constant(mcc_codegen_t *cg, mcc_type_t *type,
                                    mcc_ast_node_t *init)
{
    mcc_type_t *object = mcc_type_through_typedefs(type);
    anvil_type_t *anvil_type = codegen_type(cg, object);
    if (!object || !init || !anvil_type) return NULL;

    if (is_char_array(object) && init->kind == AST_STRING_LIT) {
        const char *bytes = init->data.string_lit.value;
        size_t length = strlen(bytes);
        size_t count = object->data.array.length;
        anvil_type_t *element = codegen_type(cg, object->data.array.element);
        anvil_value_t **elements = count
            ? mcc_alloc_array(cg->mcc_ctx, count, sizeof(*elements)) : NULL;
        if (count && !elements) return NULL;
        for (size_t i = 0; i < count; i++) {
            elements[i] = codegen_const_int_for_type(
                cg, element, i < length ? (int64_t)(unsigned char)bytes[i] : 0);
            if (!elements[i]) return NULL;
        }
        return anvil_const_array(cg->anvil_ctx, element, elements, count);
    }

    if (mcc_type_is_integer(object)) {
        if (init->kind == AST_INT_LIT)
            return codegen_const_int_for_type(cg, anvil_type,
                                              (int64_t)init->data.int_lit.value);
        if (init->kind == AST_CHAR_LIT)
            return codegen_const_int_for_type(cg, anvil_type,
                                              (int64_t)init->data.char_lit.value);
        if (init->kind == AST_FLOAT_LIT) {
            double value = codegen_float_literal(cg, init);
            if (!isfinite(value)) return NULL;
            return codegen_const_int_for_type(cg, anvil_type, (int64_t)value);
        }
        if (init->kind == AST_SIZEOF_EXPR || init->kind == AST_ALIGNOF_EXPR) {
            bool size = init->kind == AST_SIZEOF_EXPR;
            mcc_type_t *arg = size ? init->data.sizeof_expr.type_arg
                                   : init->data.alignof_expr.type_arg;
            mcc_ast_node_t *expr = size ? init->data.sizeof_expr.expr_arg
                                        : init->data.alignof_expr.expr_arg;
            if (!arg && expr) arg = expr->type;
            if (arg)
                return codegen_const_int_for_type(cg, anvil_type, (int64_t)
                    (size ? mcc_type_sizeof(arg) : mcc_type_alignof(arg)));
        }
        return NULL;
    }
    if (mcc_type_is_floating(object)) {
        double value;
        /* The folded value at its expression's type (C11 6.6p4); its conversion to the object's type, undefined past
         * that type's range (6.3.1.5), has no diagnostic, as with clang and GCC. */
        if (!floating_constant(cg, init, &value)) return NULL;
        return anvil_const_float_rounded(cg->anvil_ctx, anvil_type, value);
    }
    if (mcc_type_is_pointer(object)) {
        if (null_pointer_value(cg, init))
            return anvil_const_null(cg->anvil_ctx, anvil_type);
        if (init->kind == AST_STRING_LIT)
            return codegen_get_string_literal(cg, init->data.string_lit.value);
        anvil_value_t *address = address_value(cg, init);
        if (address && anvil_value_get_type(address) != anvil_type)
            address = anvil_const_ptr_cast(address, anvil_type);
        return address;
    }
    return NULL;
}

anvil_value_t *codegen_const_initializer(mcc_codegen_t *cg, mcc_type_t *type,
                                         mcc_ast_node_t *init)
{
    if (!init) return zero_constant(cg, type);
    if (init->kind != AST_INIT_LIST) {
        anvil_value_t *value = leaf_constant(cg, type, init);
        if (!value)
            mcc_error_at(cg->mcc_ctx, init->location,
                         "initializer element is not a supported constant");
        return value;
    }
    if (!init->data.init_list.resolved) {
        mcc_error_at(cg->mcc_ctx, init->location,
                     "initializer was not resolved by semantic analysis");
        return NULL;
    }

    const_node_t root = {0};
    for (size_t i = 0; i < init->data.init_list.num_entries; i++) {
        const mcc_init_entry_t *entry = &init->data.init_list.entries[i];
        const_node_t *node = &root;
        mcc_type_t *current = type;
        for (size_t s = 0; s < entry->path_len; s++) {
            const mcc_init_step_t *step = &entry->path[s];
            mcc_type_t *object = mcc_type_through_typedefs(current);
            size_t count = object->kind == TYPE_ARRAY
                ? object->data.array.length
                : object->kind == TYPE_UNION ? 1
                : member_count(object);
            /* An earlier whole-object leaf is overridden member-wise. */
            node->value = NULL;
            if (object->kind == TYPE_UNION &&
                (!node->has_union_member || node->union_member != step->index)) {
                node->children = NULL;      /* another member replaces it */
                node->union_member = step->index;
                node->has_union_member = true;
            }
            if (!node->children) {
                node->children = count
                    ? mcc_alloc_array(cg->mcc_ctx, count,
                                      sizeof(*node->children))
                    : NULL;
                if (count && !node->children) return NULL;
                node->count = count;
            }
            size_t index = object->kind == TYPE_UNION ? 0 : step->index;
            if (index >= node->count) {
                mcc_error_at(cg->mcc_ctx, init->location,
                             "initializer path is outside its object");
                return NULL;
            }
            node = &node->children[index];
            current = step->type;
        }
        node->children = NULL;
        node->count = 0;
        node->has_union_member = false;
        node->value = NULL;
        node->expr = entry->value;
        if (!entry->value)
            continue;               /* the subobject is zero again */
        node->value = leaf_constant(cg, entry->type, entry->value);
        if (!node->value) {
            mcc_error_at(cg->mcc_ctx, entry->value->location,
                         "initializer element is not a supported constant");
            return NULL;
        }
    }
    return materialize(cg, type, &root);
}
