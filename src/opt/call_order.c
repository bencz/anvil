#include "opt_utils.h"

#include <stdlib.h>

typedef struct {
    anvil_func_t *func;
    unsigned char state;
} call_node;

/* A function being walked: its next call is at `instruction` of `block`;
 * `node` is its entry in anvil_opt_call_order's table (a reach walk keeps no
 * table). */
typedef struct {
    size_t node;
    anvil_block_t *block;
    anvil_instr_t *instruction;
} call_frame;

static int compare_nodes(const void *left, const void *right)
{
    const call_node *a = left;
    const call_node *b = right;
    return (a->func->id > b->func->id) - (a->func->id < b->func->id);
}

static size_t find_node(const call_node *nodes, size_t count, const anvil_func_t *func)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        size_t middle = low + (high - low) / 2;
        if (nodes[middle].func->id < func->id)
            low = middle + 1;
        else
            high = middle;
    }

    return low < count && nodes[low].func == func ? low : SIZE_MAX;
}

static anvil_func_t *next_callee(call_frame *frame)
{
    while (frame->block)
    {
        while (frame->instruction)
        {
            anvil_instr_t *instruction = frame->instruction;
            frame->instruction = instruction->next;
            if (instruction->op != ANVIL_OP_CALL || !instruction->num_operands)
                continue;

            anvil_value_t *value = instruction->operands[0];
            if (value->kind == ANVIL_VAL_CONST_SYMBOL_ADDR)
                value = value->data.reloc.symbol;

            if (value && value->kind == ANVIL_VAL_FUNC)
                return value->data.func;
        }

        frame->block = frame->block->next;
        frame->instruction = frame->block ? frame->block->first : NULL;
    }

    return NULL;
}

/* Build a callee-first order without using the host stack for deep call graphs.
 * Back edges stay within their recursive component; the inliner excludes
 * recursive bodies (anvil_opt_calls_reach). No function or module list is
 * changed by this analysis. */
anvil_func_t **anvil_opt_call_order(anvil_module_t *module)
{
    size_t count = module->num_funcs;
    anvil_ctx_t *ctx = module->ctx;
    call_node *nodes = anvil_ctx_calloc(ctx, count, sizeof(*nodes));
    call_frame *frames = anvil_ctx_calloc(ctx, count, sizeof(*frames));
    anvil_func_t **order = anvil_ctx_calloc(ctx, count, sizeof(*order));
    if (!nodes || !frames || !order)
    {
        free(nodes);
        free(frames);
        free(order);
        return NULL;
    }

    size_t index = 0;
    for (anvil_func_t *func = module->funcs; func; func = func->next)
        nodes[index++].func = func;

    qsort(nodes, count, sizeof(*nodes), compare_nodes);
    size_t written = 0;
    for (size_t root = 0; root < count; root++)
    {
        if (nodes[root].state)
            continue;

        size_t depth = 1;
        nodes[root].state = 1;
        frames[0] = (call_frame){ root, nodes[root].func->blocks, NULL };
        frames[0].instruction = frames[0].block ? frames[0].block->first : NULL;
        while (depth)
        {
            call_frame *frame = &frames[depth - 1];
            anvil_func_t *callee = next_callee(frame);
            if (!callee)
            {
                nodes[frame->node].state = 2;
                order[written++] = nodes[frame->node].func;
                depth--;
                continue;
            }

            size_t child = find_node(nodes, count, callee);
            if (child == SIZE_MAX || nodes[child].state)
                continue;

            nodes[child].state = 1;
            frames[depth] = (call_frame){ child, callee->blocks, callee->blocks ? callee->blocks->first : NULL };
            depth++;
        }
    }

    free(nodes);
    free(frames);
    return order;
}

/* Tarjan's algorithm without the host stack: `frames` is the walk,
 * `stack` the functions of components not yet closed. */
bool anvil_opt_call_cycles(anvil_module_t *module)
{
    size_t count = module->num_funcs;
    anvil_ctx_t *ctx = module->ctx;
    call_node *nodes = anvil_ctx_calloc(ctx, count, sizeof(*nodes));
    call_frame *frames = anvil_ctx_calloc(ctx, count, sizeof(*frames));
    size_t *index = anvil_ctx_calloc(ctx, count, sizeof(*index));
    size_t *low = anvil_ctx_calloc(ctx, count, sizeof(*low));
    size_t *stack = anvil_ctx_calloc(ctx, count, sizeof(*stack));
    bool ok = nodes && frames && index && low && stack;
    if (ok)
    {
        size_t position = 0;
        for (anvil_func_t *func = module->funcs; func; func = func->next)
            nodes[position++].func = func;
        qsort(nodes, count, sizeof(*nodes), compare_nodes);
        /* state: 0 unvisited, 1 on the stack, 2 in a closed component. */
        size_t next_index = 1, stacked = 0;
        for (size_t root = 0; root < count; root++)
        {
            if (index[root])
                continue;
            size_t depth = 0, enter = root;
            while (enter != SIZE_MAX)
            {
                index[enter] = low[enter] = next_index++;
                nodes[enter].state = 1;
                stack[stacked++] = enter;
                anvil_func_t *func = nodes[enter].func;
                frames[depth++] = (call_frame){ enter, func->blocks, func->blocks ? func->blocks->first : NULL };
                enter = SIZE_MAX;
                while (depth && enter == SIZE_MAX)
                {
                    call_frame *frame = &frames[depth - 1];
                    anvil_func_t *callee = next_callee(frame);
                    if (callee)
                    {
                        if (callee == nodes[frame->node].func)
                            callee->call_cycle = ANVIL_CALL_CYCLE_MEMBER;
                        size_t child = find_node(nodes, count, callee);
                        if (child == SIZE_MAX)
                            continue;
                        if (!index[child])
                            enter = child;
                        else if (nodes[child].state == 1 && index[child] < low[frame->node])
                            low[frame->node] = index[child];
                        continue;
                    }
                    size_t node = frame->node;
                    depth--;
                    if (low[node] == index[node])
                    {
                        bool cycle = stack[stacked - 1] != node || nodes[node].func->call_cycle == ANVIL_CALL_CYCLE_MEMBER;
                        size_t member;
                        do
                        {
                            member = stack[--stacked];
                            nodes[member].state = 2;
                            nodes[member].func->call_cycle = cycle ? ANVIL_CALL_CYCLE_MEMBER : ANVIL_CALL_CYCLE_NONE;
                        } while (member != node);
                    }
                    if (depth && low[node] < low[frames[depth - 1].node])
                        low[frames[depth - 1].node] = low[node];
                }
            }
        }
    }
    free(nodes);
    free(frames);
    free(index);
    free(low);
    free(stack);
    return ok;
}

void anvil_opt_call_cycles_clear(anvil_module_t *module)
{
    for (anvil_func_t *func = module->funcs; func; func = func->next)
        func->call_cycle = ANVIL_CALL_CYCLE_UNKNOWN;
}

/* The functions a walk has reached: open addressing on the function id, at
 * most half full, so a walk costs what it visits and not the module's size. */
typedef struct {
    const anvil_func_t **slots;
    size_t capacity;
    size_t count;
} reached_set;

static void reached_place(const anvil_func_t **slots, size_t capacity, const anvil_func_t *func)
{
    size_t slot = func->id & (capacity - 1);
    while (slots[slot])
        slot = (slot + 1) & (capacity - 1);
    slots[slot] = func;
}

/* Adds `func`, setting `*added` when it was not there; false when the set
 * cannot grow. */
static bool reached_add(anvil_ctx_t *ctx, reached_set *set, const anvil_func_t *func, bool *added)
{
    if ((set->count + 1) * 2 > set->capacity)
    {
        size_t capacity = set->capacity ? set->capacity * 2 : 16;
        const anvil_func_t **slots = anvil_ctx_calloc(ctx, capacity, sizeof(*slots));
        if (!slots)
            return false;
        for (size_t i = 0; i < set->capacity; i++)
            if (set->slots[i])
                reached_place(slots, capacity, set->slots[i]);
        free(set->slots);
        set->slots = slots;
        set->capacity = capacity;
    }
    size_t slot = func->id & (set->capacity - 1);
    while (set->slots[slot] && set->slots[slot] != func)
        slot = (slot + 1) & (set->capacity - 1);
    *added = !set->slots[slot];
    if (*added)
    {
        set->slots[slot] = func;
        set->count++;
    }
    return true;
}

bool anvil_opt_calls_reach(const anvil_func_t *from, const anvil_func_t *to, bool *reaches)
{
    anvil_ctx_t *ctx = from->parent->ctx;
    reached_set reached = { NULL, 0, 0 };
    call_frame *frames = NULL;
    size_t depth = 0, capacity = 0;
    bool added = false, ok = reached_add(ctx, &reached, from, &added);
    bool found = false;
    const anvil_func_t *enter = ok ? from : NULL;
    while (ok && !found && (enter || depth))
    {
        if (enter)
        {
            if (depth == capacity)
            {
                size_t grown = capacity ? capacity * 2 : 16;
                call_frame *frames_grown = anvil_ctx_realloc(ctx, frames, grown * sizeof(*frames));
                if (!frames_grown)
                {
                    ok = false;
                    break;
                }
                frames = frames_grown;
                capacity = grown;
            }
            frames[depth++] = (call_frame){ 0, enter->blocks, enter->blocks ? enter->blocks->first : NULL };
            enter = NULL;
        }
        anvil_func_t *callee = next_callee(&frames[depth - 1]);
        if (!callee)
        {
            depth--;
            continue;
        }
        found = callee == to;
        ok = reached_add(ctx, &reached, callee, &added);
        if (added)
            enter = callee;
    }

    free(reached.slots);
    free(frames);
    *reaches = found;
    return ok;
}

bool anvil_opt_initializer_names(const anvil_value_t *value, const anvil_value_t *target)
{
    for (unsigned depth = 0; value && depth <= 16; depth++) {
        if (value == target)
            return true;
        switch (value->kind) {
        case ANVIL_VAL_CONST_ARRAY:
        case ANVIL_VAL_CONST_STRUCT:
            for (size_t e = 0; e < value->data.aggregate.num_elements; e++)
                if (anvil_opt_initializer_names(value->data.aggregate.elements[e], target))
                    return true;
            return false;
        case ANVIL_VAL_CONST_SYMBOL_ADDR:
        case ANVIL_VAL_CONST_GEP:
            if (anvil_opt_initializer_names(value->data.reloc.base, target))
                return true;
            value = value->data.reloc.symbol;
            continue;
        default:
            return false;
        }
    }
    return false;
}

bool anvil_opt_direct_calls(const anvil_module_t *mod, const anvil_func_t *func, const anvil_cc_t *cc, size_t *calls)
{
    size_t count = 0;
    const anvil_value_t *value = func->value;
    for (const anvil_func_t *caller = mod->funcs; caller; caller = caller->next)
        for (const anvil_block_t *block = caller->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                for (size_t o = 0; o < instr->num_operands; o++) {
                    if (instr->operands[o] != value)
                        continue;
                    if (instr->op != ANVIL_OP_CALL || o != 0 || (cc && instr->call_cc != *cc))
                        return false;
                    count++;
                }
    for (const anvil_global_t *global = mod->globals; global; global = global->next)
        if (global->value && anvil_opt_initializer_names(global->value->data.global.init, value))
            return false;
    if (calls)
        *calls = count;
    return true;
}
