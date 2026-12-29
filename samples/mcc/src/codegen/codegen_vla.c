/*
 * MCC - Micro C Compiler
 * Code Generator - Variable-Length Arrays
 *
 * An object whose array type has a runtime dimension at any depth is one
 * contiguous run of its innermost elements.  Its lvalue is a pointer to the
 * innermost element type; subscripting scales the index by the runtime
 * element count of the subarray.  Each dimension length is evaluated once,
 * where the declarator is reached (C11 6.7.6.2p5), and reused afterwards.
 */

#include "codegen_internal.h"

mcc_type_t *codegen_vla_innermost(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    while (type && type->kind == TYPE_ARRAY)
        type = mcc_type_through_typedefs(type->data.array.element);
    return type;
}

/* Element counts and offsets are signed and pointer-sized (ptrdiff_t):
 * GEP indices are signed, so a backward step must stay negative. */
static anvil_type_t *index_type(mcc_codegen_t *cg)
{
    return codegen_type(cg, mcc_type_ptrdiff_t(cg->types));
}

/* Converts an integer value to ptrdiff_t from its IR type, so it does not
 * depend on the C type recorded for the expression. */
static anvil_value_t *to_index(mcc_codegen_t *cg, anvil_value_t *value,
                               const char *name)
{
    anvil_type_t *integer = index_type(cg);
    anvil_type_t *source = value ? anvil_value_get_type(value) : NULL;
    if (!source || !anvil_type_is_integer(source)) return NULL;
    unsigned from = anvil_type_bit_width(source);
    unsigned to = anvil_type_bit_width(integer);
    if (from < to)
        return anvil_type_is_signed(source)
            ? anvil_build_sext(cg->anvil_ctx, value, integer, name)
            : anvil_build_zext(cg->anvil_ctx, value, integer, name);
    if (from > to)
        return anvil_build_trunc(cg->anvil_ctx, value, integer, name);
    if (anvil_type_is_signed(source) != anvil_type_is_signed(integer))
        return anvil_build_bitcast(cg->anvil_ctx, value, integer, name);
    return value;
}

static anvil_value_t *find_length(mcc_codegen_t *cg, mcc_type_t *type)
{
    const mcc_ast_node_t *bound = type->data.array.length_expr;
    for (size_t i = cg->num_vla_lengths; bound && i-- > 0;)
        if (cg->vla_lengths[i].bound == bound) return cg->vla_lengths[i].length;
    return NULL;
}

bool codegen_vla_bind(mcc_codegen_t *cg, mcc_type_t *type)
{
    /* Every runtime bound the derivations hold, through pointers (adjusted
     * parameters, int (*)[n]), arrays (int (*a[2])[n]) and function return
     * types (int (*(*f)(void))[n]) alike. */
    for (type = mcc_type_through_typedefs(type); type; type = mcc_type_through_typedefs(mcc_type_derived_from(type))) {
        /* Bound already: a typedef's dimension, evaluated at the typedef. */
        if (type->kind != TYPE_ARRAY || !type->data.array.is_vla || find_length(cg, type)) continue;
        mcc_ast_node_t *expr = type->data.array.length_expr;
        if (!expr) {
            mcc_error(cg->mcc_ctx,
                      "variable-length array dimension has no length");
            return false;
        }
        anvil_value_t *length = to_index(cg, codegen_expr(cg, expr),
                                        "vla.length");
        if (!length) {
            mcc_error_at(cg->mcc_ctx, expr->location,
                         "cannot evaluate variable-length array dimension");
            return false;
        }
        if (cg->num_vla_lengths == cg->cap_vla_lengths) {
            size_t capacity = cg->cap_vla_lengths ? cg->cap_vla_lengths * 2 : 8;
            void *grown = mcc_realloc_array(cg->mcc_ctx, cg->vla_lengths,
                cg->cap_vla_lengths, capacity, sizeof(cg->vla_lengths[0]));
            if (!grown) return false;
            cg->vla_lengths = grown;
            cg->cap_vla_lengths = capacity;
        }
        cg->vla_lengths[cg->num_vla_lengths].bound = expr;
        cg->vla_lengths[cg->num_vla_lengths].length = length;
        cg->num_vla_lengths++;
    }
    return true;
}

anvil_value_t *codegen_vla_element_count(mcc_codegen_t *cg, mcc_type_t *type)
{
    anvil_type_t *integer = index_type(cg);
    type = mcc_type_through_typedefs(type);
    if (!type || type->kind != TYPE_ARRAY)
        return codegen_const_int_for_type(cg, integer, 1);

    anvil_value_t *inner = codegen_vla_element_count(cg, type->data.array.element);
    anvil_value_t *length = type->data.array.is_vla
        ? find_length(cg, type)
        : codegen_const_int_for_type(cg, integer,
                                     (int64_t)type->data.array.length);
    if (!length) {
        mcc_error(cg->mcc_ctx,
                  "variable-length array dimension used before its declaration");
        return NULL;
    }
    if (!inner) return NULL;
    return anvil_build_mul(cg->anvil_ctx, length, inner, "vla.count");
}

anvil_value_t *codegen_vla_decay(mcc_codegen_t *cg, mcc_type_t *array,
                                 anvil_value_t *object)
{
    mcc_type_t *element = mcc_type_through_typedefs(array)->data.array.element;
    return anvil_build_bitcast(cg->anvil_ctx, object,
        anvil_type_ptr(cg->anvil_ctx, codegen_type(cg, element)),
        "vla.decay");
}

anvil_value_t *codegen_vla_subscript(mcc_codegen_t *cg, mcc_type_t *element,
                                     anvil_value_t *base, mcc_ast_node_t *index)
{
    anvil_type_t *innermost = codegen_type(cg, codegen_vla_innermost(element));
    anvil_value_t *position = to_index(cg, codegen_expr(cg, index), "vla.index");
    anvil_value_t *count = codegen_vla_element_count(cg, element);
    if (!innermost || !position || !count || !base) return NULL;

    base = anvil_build_bitcast(cg->anvil_ctx, base,
                               anvil_type_ptr(cg->anvil_ctx, innermost),
                               "vla.base");
    anvil_value_t *offset = anvil_build_mul(cg->anvil_ctx, position, count,
                                            "vla.offset");
    anvil_value_t *address = anvil_build_gep(cg->anvil_ctx, innermost, base,
                                             &offset, 1, "vla.elem");
    /* A subarray that still has a runtime dimension stays an innermost
     * pointer; any other element gets its ordinary object pointer. */
    if (mcc_type_has_vla(element)) return address;
    return anvil_build_bitcast(cg->anvil_ctx, address,
        anvil_type_ptr(cg->anvil_ctx, codegen_type(cg, element)), "vla.object");
}

anvil_value_t *codegen_pointer_offset(mcc_codegen_t *cg, mcc_type_t *pointer_type,
                                      anvil_value_t *pointer, anvil_value_t *delta,
                                      bool subtract)
{
    mcc_type_t *pointee = mcc_type_through_typedefs(mcc_type_through_typedefs(pointer_type)->data.pointer.pointee);
    if (!pointer || !delta) return NULL;

    if (!mcc_type_has_vla(pointee)) {
        /* A step back negates the integer's value as ptrdiff_t: negated
         * in its own type, an unsigned or a narrower one would wrap. The
         * result stays inside the object (C11 6.5.6p8), so the negation
         * does not overflow. */
        anvil_value_t *index = delta;
        if (subtract) {
            anvil_value_t *steps = to_index(cg, delta, "ptr.back");
            index = steps ? anvil_build_neg(cg->anvil_ctx, steps, "ptr.negidx") : NULL;
            if (!index) return NULL;
            anvil_set_no_wrap(index, true);
        }
        /* Arithmetic on void * steps by bytes (GNU C). */
        anvil_type_t *element = pointee && pointee->kind != TYPE_VOID
            ? codegen_type(cg, pointee) : anvil_type_u8(cg->anvil_ctx);
        return anvil_build_gep(cg->anvil_ctx, element, pointer, &index, 1,
                               "ptr.gep");
    }

    /* Pointer to a runtime-sized object: step whole runtime elements. */
    anvil_type_t *innermost = codegen_type(cg, codegen_vla_innermost(pointee));
    anvil_value_t *count = codegen_vla_element_count(cg, pointee);
    anvil_value_t *steps = to_index(cg, delta, "ptr.steps");
    if (!innermost || !count || !steps) return NULL;
    /* The offset in elements stays inside the object (C11 6.5.6p8). */
    anvil_value_t *offset = anvil_build_mul(cg->anvil_ctx, steps, count,
                                            "ptr.units");
    anvil_set_no_wrap(offset, true);
    if (subtract) {
        offset = anvil_build_neg(cg->anvil_ctx, offset, "ptr.negunits");
        anvil_set_no_wrap(offset, true);
    }
    anvil_value_t *base = anvil_build_bitcast(
        cg->anvil_ctx, pointer, anvil_type_ptr(cg->anvil_ctx, innermost),
        "ptr.units.base");
    anvil_value_t *moved = anvil_build_gep(cg->anvil_ctx, innermost, base,
                                           &offset, 1, "ptr.vla.gep");
    return anvil_build_bitcast(cg->anvil_ctx, moved,
                               anvil_value_get_type(pointer), "ptr.vla");
}

anvil_value_t *codegen_pointer_diff(mcc_codegen_t *cg, mcc_type_t *pointer_type,
                                    anvil_value_t *lhs, anvil_value_t *rhs)
{
    mcc_type_t *pointee = mcc_type_through_typedefs(mcc_type_through_typedefs(pointer_type)->data.pointer.pointee);
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(cg->anvil_ctx);
    anvil_type_t *integer = arch && arch->ptr_size == 4
        ? anvil_type_i32(cg->anvil_ctx) : anvil_type_i64(cg->anvil_ctx);
    if (!lhs || !rhs) return NULL;

    anvil_value_t *bytes = anvil_build_sub(
        cg->anvil_ctx,
        anvil_build_ptrtoint(cg->anvil_ctx, lhs, integer, "ptr.lhs"),
        anvil_build_ptrtoint(cg->anvil_ctx, rhs, integer, "ptr.rhs"),
        "ptr.diff");
    anvil_value_t *size;
    if (mcc_type_has_vla(pointee)) {
        anvil_value_t *count = codegen_vla_element_count(cg, pointee);
        if (!count) return NULL;
        size_t unit = mcc_type_sizeof(codegen_vla_innermost(pointee));
        /* The bytes of one element of an object that exists. */
        anvil_value_t *units = anvil_build_mul(
            cg->anvil_ctx, count,
            codegen_const_int_for_type(cg, anvil_value_get_type(count),
                                       (int64_t)unit),
            "ptr.vla.size");
        anvil_set_no_wrap(units, true);
        size = to_index(cg, units, "ptr.size");
    } else {
        size_t unit = pointee && pointee->kind != TYPE_VOID
            ? mcc_type_sizeof(pointee) : 1;
        if (unit <= 1) return bytes;
        size = codegen_const_int_for_type(cg, integer, (int64_t)unit);
    }
    /* Both pointers address the same array: the byte distance is a
     * whole number of elements (an exact division). */
    anvil_value_t *elements = anvil_build_sdiv(cg->anvil_ctx, bytes, size, "ptr.diff.elem");
    anvil_set_no_wrap(elements, true);
    return elements;
}

/* Stack lifetimes.  An array's storage is released where control leaves
 * its scope, as clang does: the end of the block, a break or continue out
 * of it, a goto to a label outside it or before its declaration.  A return
 * needs nothing (the epilogue resets the stack).  Restoring the extent
 * saved before the outermost array left releases every later one.  A jump
 * into the scope of a variable-length array is an error (C11 6.8.4.2p2,
 * 6.8.6.1p1), so the saved extent dominates every exit that restores it. */

bool codegen_vla_enter(mcc_codegen_t *cg, const mcc_ast_node_t *decl)
{
    if (cg->num_vla_saves == cg->cap_vla_saves) {
        size_t capacity;
        if (!codegen_next_capacity(cg, cg->cap_vla_saves, 8, &capacity)) return false;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->vla_saves, cg->cap_vla_saves, capacity, sizeof(cg->vla_saves[0]));
        if (!grown) return false;
        cg->vla_saves = grown;
        cg->cap_vla_saves = capacity;
    }
    anvil_value_t *saved = anvil_build_stack_save(cg->anvil_ctx, "vla.stack");
    if (!saved) return false;
    cg->vla_saves[cg->num_vla_saves].decl = decl;
    cg->vla_saves[cg->num_vla_saves].saved = saved;
    cg->num_vla_saves++;
    return true;
}

void codegen_vla_unwind(mcc_codegen_t *cg, size_t depth)
{
    if (depth < cg->num_vla_saves && !codegen_block_has_terminator(cg))
        anvil_build_stack_restore(cg->anvil_ctx, cg->vla_saves[depth].saved);
}

void codegen_vla_leave(mcc_codegen_t *cg, size_t depth)
{
    if (depth >= cg->num_vla_saves) return;
    codegen_vla_unwind(cg, depth);
    cg->num_vla_saves = depth;
}

/* How many arrays at the front of `saves` are the declarations `decls`
 * starts with: those a jump between the two places keeps. */
static size_t kept_saves(const struct mcc_vla_save *saves, size_t num_saves, const mcc_ast_node_t *const *decls, size_t num_decls)
{
    size_t kept = 0;
    while (kept < num_saves && kept < num_decls && saves[kept].decl == decls[kept])
        kept++;
    return kept;
}

void codegen_vla_jump_error(mcc_codegen_t *cg, mcc_location_t location, const mcc_ast_node_t *decl)
{
    mcc_error_at(cg->mcc_ctx, location, "jump into the scope of variable-length array '%s'", decl->data.var_decl.name);
}

void codegen_vla_goto(mcc_codegen_t *cg, const char *label, mcc_location_t location)
{
    size_t index = codegen_label_index(cg, label);
    if (index == SIZE_MAX) return;
    anvil_block_t *target = cg->labels[index].block;
    if (cg->labels[index].reached) {
        size_t kept = kept_saves(cg->vla_saves, cg->num_vla_saves, cg->labels[index].vla_decls, cg->labels[index].num_vla_decls);
        if (kept < cg->labels[index].num_vla_decls)
            codegen_vla_jump_error(cg, location, cg->labels[index].vla_decls[kept]);
        codegen_vla_unwind(cg, kept);
        anvil_build_br(cg->anvil_ctx, target);
        return;
    }
    if (cg->num_vla_jumps == cg->cap_vla_jumps) {
        size_t capacity;
        if (!codegen_next_capacity(cg, cg->cap_vla_jumps, 8, &capacity)) return;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->vla_jumps, cg->cap_vla_jumps, capacity, sizeof(cg->vla_jumps[0]));
        if (!grown) return;
        cg->vla_jumps = grown;
        cg->cap_vla_jumps = capacity;
    }
    anvil_block_t *block = NULL;
    struct mcc_vla_save *saves = NULL;
    if (cg->num_vla_saves) {
        char name[32];
        snprintf(name, sizeof(name), "goto%d.vla", cg->label_counter++);
        block = anvil_block_create(cg->current_func, name);
        saves = mcc_alloc_array(cg->mcc_ctx, cg->num_vla_saves, sizeof(*saves));
        if (!block || !saves) return;
        memcpy(saves, cg->vla_saves, cg->num_vla_saves * sizeof(*saves));
    }
    cg->vla_jumps[cg->num_vla_jumps].label = label;
    cg->vla_jumps[cg->num_vla_jumps].location = location;
    cg->vla_jumps[cg->num_vla_jumps].block = block;
    cg->vla_jumps[cg->num_vla_jumps].saves = saves;
    cg->vla_jumps[cg->num_vla_jumps].num_saves = cg->num_vla_saves;
    cg->num_vla_jumps++;
    anvil_build_br(cg->anvil_ctx, block ? block : target);
}

/* Completes the forward jumps to `label`, whose block `target` is, where
 * the arrays `decls` are in scope. */
static void complete_jumps(mcc_codegen_t *cg, const char *label, anvil_block_t *target, const mcc_ast_node_t *const *decls, size_t num_decls)
{
    anvil_block_t *resume = cg->current_block;
    for (size_t i = 0; i < cg->num_vla_jumps; i++) {
        if (!cg->vla_jumps[i].label || strcmp(cg->vla_jumps[i].label, label) != 0) continue;
        cg->vla_jumps[i].label = NULL;
        size_t kept = kept_saves(cg->vla_jumps[i].saves, cg->vla_jumps[i].num_saves, decls, num_decls);
        if (kept < num_decls)
            codegen_vla_jump_error(cg, cg->vla_jumps[i].location, decls[kept]);
        if (!cg->vla_jumps[i].block) continue;
        codegen_set_current_block(cg, cg->vla_jumps[i].block);
        if (kept < cg->vla_jumps[i].num_saves)
            anvil_build_stack_restore(cg->anvil_ctx, cg->vla_jumps[i].saves[kept].saved);
        anvil_build_br(cg->anvil_ctx, target);
    }
    if (resume) codegen_set_current_block(cg, resume);
}

void codegen_vla_label(mcc_codegen_t *cg, const char *label)
{
    size_t index = codegen_label_index(cg, label);
    if (index == SIZE_MAX) return;
    const mcc_ast_node_t **decls = cg->num_vla_saves ? mcc_alloc_array(cg->mcc_ctx, cg->num_vla_saves, sizeof(*decls)) : NULL;
    if (cg->num_vla_saves && !decls) return;
    for (size_t i = 0; i < cg->num_vla_saves; i++)
        decls[i] = cg->vla_saves[i].decl;
    cg->labels[index].reached = true;
    cg->labels[index].vla_decls = decls;
    cg->labels[index].num_vla_decls = cg->num_vla_saves;
    complete_jumps(cg, label, cg->labels[index].block, decls, cg->num_vla_saves);
}

void codegen_vla_finish(mcc_codegen_t *cg)
{
    /* A jump to a label the function never defines: the parser reports it;
     * the block still branches so the IR stays well formed. */
    for (size_t i = 0; i < cg->num_vla_jumps; i++)
        if (cg->vla_jumps[i].label)
            complete_jumps(cg, cg->vla_jumps[i].label, codegen_get_label_block(cg, cg->vla_jumps[i].label), NULL, 0);
}
