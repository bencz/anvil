#include "abi_layout.h"

static bool leaf_is_scalar(const anvil_type_t *type)
{
    switch (type->kind) {
        case ANVIL_TYPE_I1:
        case ANVIL_TYPE_I8: case ANVIL_TYPE_I16: case ANVIL_TYPE_I32: case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U8: case ANVIL_TYPE_U16: case ANVIL_TYPE_U32: case ANVIL_TYPE_U64:
        case ANVIL_TYPE_F32: case ANVIL_TYPE_F64:
        case ANVIL_TYPE_PTR:
            return true;
        default:
            return false;
    }
}

bool anvil_abi_visit_leaves(anvil_type_t *type, size_t base,
                            anvil_abi_leaf_fn visit, void *user)
{
    if (!type) return false;
    if (leaf_is_scalar(type)) return visit(user, type, base);
    if (type->kind == ANVIL_TYPE_ARRAY) {
        anvil_type_t *element = type->data.array.elem;
        for (size_t i = 0; i < type->data.array.count; i++)
            if (!anvil_abi_visit_leaves(element, base + i * element->size, visit, user))
                return false;
        return true;
    }
    if (type->kind == ANVIL_TYPE_STRUCT && type->data.struc.complete) {
        for (size_t i = 0; i < type->data.struc.num_fields; i++)
            if (!anvil_abi_visit_leaves(type->data.struc.fields[i],
                                        base + type->data.struc.offsets[i],
                                        visit, user))
                return false;
        return true;
    }
    return false;
}

/* The base elements a homogeneous aggregate is made of: one slot per base
 * element of the object, marked as a leaf covers it. */
#define HOMOGENEOUS_MAX_SLOTS 64

typedef struct {
    anvil_type_t *base;
    uint64_t covered;
} homogeneous_state_t;

static bool homogeneous_leaf(void *user, anvil_type_t *leaf, size_t offset)
{
    homogeneous_state_t *state = user;
    if ((leaf->kind != ANVIL_TYPE_F32 && leaf->kind != ANVIL_TYPE_F64) || (state->base && state->base->kind != leaf->kind) || offset % leaf->size != 0 ||
        offset / leaf->size >= HOMOGENEOUS_MAX_SLOTS)
        return false;
    state->base = leaf;
    state->covered |= (uint64_t)1 << (offset / leaf->size);
    return true;
}

anvil_type_t *anvil_abi_homogeneous_float(anvil_type_t *type, size_t *count)
{
    /* Every byte of the object is a base element: padding (an over-aligned
     * member's) makes it no homogeneous aggregate.  Union members overlap,
     * so the count is the slots the object holds, not the leaves visited. */
    homogeneous_state_t state = {NULL, 0};
    if (!anvil_abi_visit_leaves(type, 0, homogeneous_leaf, &state) || !state.base || type->size % state.base->size != 0)
        return NULL;
    size_t slots = type->size / state.base->size;
    if (slots > HOMOGENEOUS_MAX_SLOTS || state.covered != anvil_opt_width_mask((unsigned)slots))
        return NULL;
    if (count)
        *count = slots;
    return state.base;
}

bool anvil_abi_contains_union(const anvil_type_t *type)
{
    if (type && type->kind == ANVIL_TYPE_ARRAY)
        return anvil_abi_contains_union(type->data.array.elem);
    if (!type || type->kind != ANVIL_TYPE_STRUCT)
        return false;
    if (type->data.struc.is_union)
        return true;
    for (size_t i = 0; i < type->data.struc.num_fields; i++)
        if (anvil_abi_contains_union(type->data.struc.fields[i]))
            return true;
    return false;
}

static bool aligned_leaf(void *user, anvil_type_t *leaf, size_t offset)
{
    bool *unaligned = user;
    if (leaf->align && offset % leaf->align != 0) {
        *unaligned = true;
        return false;
    }
    return true;
}

bool anvil_abi_has_unaligned_leaf(anvil_type_t *type)
{
    bool unaligned = false;
    (void)anvil_abi_visit_leaves(type, 0, aligned_leaf, &unaligned);
    return unaligned;
}
