/* The readers of each instruction result of a function, for passes that
 * replace many values one at a time (opt_utils.h, anvil_opt_uses_t).  A
 * value's readers are a list of nodes in the order the index met them; a
 * listed instruction may no longer read the value (replace checks its
 * operands), and one erased from its block is passed over.  A failed
 * allocation sets the context's error, as any other, and the index gives
 * way to the walk of the whole function: each replacement the pass still
 * makes is complete, and the pass reports the error. */
#include "opt_utils.h"

#include <stdlib.h>
#include <string.h>

#define USES_NONE SIZE_MAX
#define USES_FIRST_ENTRIES 64   /* a power of two: the probe masks with capacity - 1 */
#define USES_FIRST_NODES 64

struct anvil_opt_uses_entry {
    const anvil_value_t *value; /* NULL: a free slot */
    size_t head;                /* the first and last node of its readers */
    size_t tail;
};

struct anvil_opt_uses_node {
    anvil_instr_t *reader;
    size_t next;
};

/* The entry of `value`, or the free one its probe ends at. */
static struct anvil_opt_uses_entry *uses_slot(const anvil_opt_uses_t *uses, const anvil_value_t *value)
{
    size_t mask = uses->capacity - 1;
    size_t slot = (size_t)anvil_hash_mix64((uintptr_t)value) & mask;
    while (uses->entries[slot].value && uses->entries[slot].value != value)
        slot = (slot + 1) & mask;
    return &uses->entries[slot];
}

static const struct anvil_opt_uses_entry *uses_find(const anvil_opt_uses_t *uses, const anvil_value_t *value)
{
    const struct anvil_opt_uses_entry *entry = uses_slot(uses, value);
    return entry->value ? entry : NULL;
}

/* The entry of `value`, made empty if it has none; the table has room
 * (uses_grow). */
static struct anvil_opt_uses_entry *uses_entry(anvil_opt_uses_t *uses, const anvil_value_t *value)
{
    struct anvil_opt_uses_entry *entry = uses_slot(uses, value);
    if (!entry->value) {
        entry->value = value;
        entry->head = USES_NONE;
        entry->tail = USES_NONE;
        uses->used++;
    }
    return entry;
}

static bool uses_grow(anvil_opt_uses_t *uses)
{
    if (uses->used < uses->capacity / 2)
        return true;
    struct anvil_opt_uses_entry *old = uses->entries;
    size_t old_capacity = uses->capacity;
    struct anvil_opt_uses_entry *entries = anvil_ctx_calloc(uses->ctx, old_capacity * 2, sizeof(*entries));
    if (!entries)
        return false;
    uses->entries = entries;
    uses->capacity = old_capacity * 2;
    uses->used = 0;
    for (size_t slot = 0; slot < old_capacity; slot++) {
        if (!old[slot].value)
            continue;
        struct anvil_opt_uses_entry *entry = uses_entry(uses, old[slot].value);
        entry->head = old[slot].head;
        entry->tail = old[slot].tail;
    }
    free(old);
    return true;
}

static bool uses_link(anvil_opt_uses_t *uses, const anvil_value_t *value, anvil_instr_t *reader)
{
    if (!uses_grow(uses))
        return false;
    struct anvil_opt_uses_entry *entry = uses_entry(uses, value);
    if (entry->tail != USES_NONE && uses->nodes[entry->tail].reader == reader)
        return true;
    if (uses->count == uses->node_capacity) {
        if (uses->node_capacity > SIZE_MAX / 2 / sizeof(*uses->nodes)) {
            anvil_set_error(uses->ctx, ANVIL_ERR_NOMEM, "Use index size overflow");
            return false;
        }
        size_t capacity = uses->node_capacity ? uses->node_capacity * 2 : USES_FIRST_NODES;
        struct anvil_opt_uses_node *nodes = anvil_ctx_realloc(uses->ctx, uses->nodes, capacity * sizeof(*nodes));
        if (!nodes)
            return false;
        uses->nodes = nodes;
        uses->node_capacity = capacity;
    }
    size_t node = uses->count++;
    uses->nodes[node].reader = reader;
    uses->nodes[node].next = USES_NONE;
    if (entry->tail == USES_NONE)
        entry->head = node;
    else
        uses->nodes[entry->tail].next = node;
    entry->tail = node;
    return true;
}

void anvil_opt_uses_add_reader(anvil_opt_uses_t *uses, anvil_instr_t *reader)
{
    if (!uses->entries || !reader)
        return;
    for (size_t operand = 0; operand < reader->num_operands; operand++) {
        anvil_value_t *value = reader->operands[operand];
        if (value && value->kind == ANVIL_VAL_INSTR && !uses_link(uses, value, reader)) {
            anvil_opt_uses_destroy(uses);
            return;
        }
    }
}

void anvil_opt_uses_build(anvil_opt_uses_t *uses, anvil_func_t *func)
{
    memset(uses, 0, sizeof(*uses));
    uses->func = func;
    uses->ctx = func ? func->owner_ctx : NULL;
    uses->capacity = USES_FIRST_ENTRIES;
    uses->entries = func ? anvil_ctx_calloc(uses->ctx, uses->capacity, sizeof(*uses->entries)) : NULL;
    for (anvil_block_t *block = func ? func->blocks : NULL; block && uses->entries; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && uses->entries; instr = instr->next)
            anvil_opt_uses_add_reader(uses, instr);
}

void anvil_opt_uses_destroy(anvil_opt_uses_t *uses)
{
    free(uses->entries);
    free(uses->nodes);
    uses->entries = NULL;
    uses->nodes = NULL;
    uses->capacity = 0;
    uses->used = 0;
    uses->count = 0;
    uses->node_capacity = 0;
}

/* A value the index does not hold (a parameter, a global): the walk of the
 * function finds its readers, which then read new_val and join its list. */
static int uses_replace_unindexed(anvil_opt_uses_t *uses, anvil_value_t *old_val, anvil_value_t *new_val)
{
    int count = 0;
    for (anvil_block_t *block = uses->func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_NOP)
                continue;
            bool reads = false;
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                if (instr->operands[operand] == old_val) {
                    instr->operands[operand] = new_val;
                    reads = true;
                    count++;
                }
            }
            if (reads && uses->entries && new_val && new_val->kind == ANVIL_VAL_INSTR && !uses_link(uses, new_val, instr))
                anvil_opt_uses_destroy(uses);
        }
    }
    return count;
}

int anvil_opt_uses_replace(anvil_opt_uses_t *uses, anvil_value_t *old_val, anvil_value_t *new_val)
{
    if (!uses->entries || !old_val)
        return anvil_opt_replace_uses_in_func(uses->func, old_val, new_val);
    if (old_val->kind != ANVIL_VAL_INSTR)
        return uses_replace_unindexed(uses, old_val, new_val);
    struct anvil_opt_uses_entry *entry = uses_slot(uses, old_val);
    if (!entry->value || entry->head == USES_NONE)
        return 0;
    int count = 0;
    for (size_t node = entry->head; node != USES_NONE; node = uses->nodes[node].next) {
        anvil_instr_t *reader = uses->nodes[node].reader;
        if (!reader->parent || reader->op == ANVIL_OP_NOP)
            continue;
        for (size_t operand = 0; operand < reader->num_operands; operand++) {
            if (reader->operands[operand] == old_val) {
                reader->operands[operand] = new_val;
                count++;
            }
        }
    }
    if (new_val == old_val)
        return count;
    size_t head = entry->head;
    size_t tail = entry->tail;
    entry->head = USES_NONE;
    entry->tail = USES_NONE;
    if (!new_val || new_val->kind != ANVIL_VAL_INSTR)
        return count;
    /* The readers of old_val now read new_val: its list takes them. */
    if (!uses_grow(uses)) {
        anvil_opt_uses_destroy(uses);
        return count;
    }
    struct anvil_opt_uses_entry *target = uses_entry(uses, new_val);
    if (target->tail == USES_NONE)
        target->head = head;
    else
        uses->nodes[target->tail].next = head;
    target->tail = tail;
    return count;
}

anvil_instr_t *anvil_opt_uses_next_reader(const anvil_opt_uses_t *uses, const anvil_value_t *value, size_t *cursor, bool *indexed)
{
    *indexed = uses->entries && value && value->kind == ANVIL_VAL_INSTR;
    if (!*indexed)
        return NULL;
    size_t node = USES_NONE;
    if (*cursor) {
        node = uses->nodes[*cursor - 1].next;
    } else {
        const struct anvil_opt_uses_entry *entry = uses_find(uses, value);
        node = entry ? entry->head : USES_NONE;
    }
    for (; node != USES_NONE; node = uses->nodes[node].next) {
        anvil_instr_t *reader = uses->nodes[node].reader;
        *cursor = node + 1;
        if (reader->parent && reader->op != ANVIL_OP_NOP)
            return reader;
    }
    return NULL;
}
