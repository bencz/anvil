/*
 * ANVIL - Function and basic block implementation
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include <stdlib.h>
#include <string.h>

static void free_unlinked_func(anvil_func_t *func)
{
    if (!func) return;
    free(func->block_names);
    free(func->params);
    free(func->name);
    free(func);
}

static void register_owned_func(anvil_ctx_t *ctx, anvil_func_t *func)
{
    func->owner_ctx = ctx;
    func->ctx_next_owned = ctx->owned_funcs;
    ctx->owned_funcs = func;
}

anvil_error_t anvil_func_set_effects(anvil_func_t *func, unsigned effects)
{
    if (!func || !func->parent || (effects & ~ANVIL_EFFECT_ALL))
    {
        if (func && func->owner_ctx)
            anvil_set_error(func->owner_ctx, ANVIL_ERR_INVALID_ARG, "Invalid function effect mask");

        return ANVIL_ERR_INVALID_ARG;
    }

    func->effects = effects;
    func->effects_explicit = true;
    return ANVIL_OK;
}

anvil_error_t anvil_func_set_argument_memory_only(anvil_func_t *func, bool only)
{
    if (!func || !func->parent)
    {
        if (func && func->owner_ctx)
            anvil_set_error(func->owner_ctx, ANVIL_ERR_INVALID_ARG, "Invalid function");

        return ANVIL_ERR_INVALID_ARG;
    }

    func->argument_memory_only = only;
    return ANVIL_OK;
}

bool anvil_func_get_argument_memory_only(const anvil_func_t *func)
{
    return func && func->argument_memory_only;
}

anvil_func_t *anvil_instr_direct_callee(const anvil_instr_t *instr)
{
    if (!instr || instr->op != ANVIL_OP_CALL || !instr->num_operands)
        return NULL;

    const anvil_value_t *value = instr->operands[0];
    if (value && value->kind == ANVIL_VAL_CONST_SYMBOL_ADDR)
        value = value->data.reloc.symbol;

    return value && value->kind == ANVIL_VAL_FUNC ? value->data.func : NULL;
}

unsigned anvil_instr_call_effects(const anvil_instr_t *instr)
{
    const anvil_func_t *callee = anvil_instr_direct_callee(instr);
    if (!callee)
        return ANVIL_CALL_EFFECTS_ALL;
    unsigned contract = anvil_func_get_effects(callee);
    if ((contract & (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY)) && !callee->argument_memory_only)
        contract |= ANVIL_EFFECT_OTHER_MEMORY;
    unsigned effects = contract & ~callee->effects_ruled_out;
    /* The call itself may copy a by-value argument, whatever the callee
     * reads of it. */
    for (size_t operand = 1; operand < instr->num_operands; operand++) {
        const anvil_value_t *object = instr->operands[operand];
        if (anvil_call_arg_attr(instr, callee->type, operand - 1) != ANVIL_PARAM_BYVAL)
            continue;
        effects |= ANVIL_EFFECT_READ_MEMORY;
        if (!anvil_memory_cannot_fault(object, object->type->data.pointee->size))
            effects |= ANVIL_EFFECT_MAY_TRAP;
    }
    return effects;
}

unsigned anvil_func_get_effects(const anvil_func_t *func)
{
    unsigned effects = func && func->effects_explicit ? func->effects : ANVIL_EFFECT_ALL;
    return func && func->noreturn ? effects | ANVIL_EFFECT_MAY_NOT_RETURN : effects;
}

void anvil_func_set_cold(anvil_func_t *func, bool cold)
{
    if (func)
        func->cold = cold;
}

bool anvil_func_is_cold(const anvil_func_t *func)
{
    return func && func->cold;
}

void anvil_func_set_noreturn(anvil_func_t *func, bool noreturn)
{
    if (func)
        func->noreturn = noreturn;
}

bool anvil_func_is_noreturn(const anvil_func_t *func)
{
    return func && func->noreturn;
}

void anvil_func_free_all(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    anvil_func_t *func = ctx->owned_funcs;
    ctx->owned_funcs = NULL;
    while (func) {
        anvil_func_t *next = func->ctx_next_owned;
        anvil_func_invalidate_cfg(func);
        free(func->block_names);
        free(func->params);
        free(func->name);
        free(func);
        func = next;
    }
}

static bool materialize_decl_body(anvil_func_t *func,
                                  anvil_linkage_t linkage)
{
    if (!func || !func->is_declaration || !func->parent) return false;
    anvil_ctx_t *ctx = func->parent->ctx;
    size_t num_params = func->type->data.func.num_params;
    anvil_value_t **params = NULL;
    if (num_params) {
        if (num_params > SIZE_MAX / sizeof(*params)) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Function parameter array overflows size_t");
            return false;
        }
        params = anvil_ctx_calloc(ctx, num_params, sizeof(*params));
        if (!params) return false;
        for (size_t i = 0; i < num_params; i++) {
            char param_name[32];
            snprintf(param_name, sizeof(param_name), "arg%zu", i);
            params[i] = anvil_value_create(ctx, ANVIL_VAL_PARAM,
                                            func->type->data.func.params[i],
                                            param_name);
            if (!params[i]) { free(params); return false; }
            params[i]->data.param.index = i;
            params[i]->data.param.func = func;
        }
    }

    anvil_block_t *entry = anvil_block_create(func, "entry");
    if (!entry) { free(params); return false; }
    for (size_t i = 0; i < num_params; i++)
        params[i]->owner_module = func->parent;
    func->params = params;
    func->num_params = num_params;
    func->entry = entry;
    func->linkage = linkage;
    func->is_declaration = false;
    return true;
}

anvil_func_t *anvil_func_create(anvil_module_t *mod, const char *name,
                                 anvil_type_t *type, anvil_linkage_t linkage)
{
    if (!mod) return NULL;
    if (!name || !*name || !type ||
        (unsigned)linkage > (unsigned)ANVIL_LINK_WEAK) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_ARG,
                        "Function definition has invalid arguments");
        return NULL;
    }
    if (!anvil_symbol_name_check(mod->ctx, "Function", name))
        return NULL;
    if (type->owner_ctx != mod->ctx || type->kind != ANVIL_TYPE_FUNC) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                        "Function definition requires a function type from its module context");
        return NULL;
    }
    anvil_cc_t effective_cc = ANVIL_CC_DEFAULT;
    if (!anvil_cc_resolve(mod->ctx, type->data.func.cc, &effective_cc) ||
        effective_cc != type->data.func.cc) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                        "Function definition has a non-canonical or incompatible calling convention");
        return NULL;
    }
    anvil_value_t *existing_value = anvil_module_lookup_symbol(mod, name);
    if (existing_value) {
        if (existing_value->kind != ANVIL_VAL_FUNC ||
            !existing_value->data.func ||
            !anvil_types_equal(existing_value->data.func->type, type)) {
            anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                            "Symbol '%s' redeclared with a different kind or type",
                            name);
            return NULL;
        }
        anvil_func_t *existing = existing_value->data.func;
        if (!anvil_symbol_linkage_compatible(existing->linkage,
                                              existing->is_declaration,
                                              linkage, false, true)) {
            anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_OP,
                            "Function '%s' redeclared with incompatible linkage", name);
            return NULL;
        }
        if (!existing->is_declaration) {
            anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_OP,
                            "Function '%s' is already defined", name);
            return NULL;
        }
        return materialize_decl_body(existing, linkage) ? existing : NULL;
    }
    if (mod->ctx->next_func_id == UINT32_MAX) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_OP,
                        "IR function ID space is exhausted");
        return NULL;
    }
    if (!anvil_module_symbol_prepare(mod, 1)) {
        anvil_set_error(mod->ctx, ANVIL_ERR_NOMEM,
                        "Out of memory growing module symbol table");
        return NULL;
    }
    
    anvil_func_t *func = anvil_ctx_calloc(mod->ctx, 1, sizeof(*func));
    if (!func) return NULL;
    
    func->name = anvil_ctx_strdup(mod->ctx, name);
    if (!func->name) {
        free(func);
        return NULL;
    }
    func->type = type;
    func->linkage = linkage;
    func->parent = mod;
    func->id = mod->ctx->next_func_id++;
    func->is_declaration = false;
    
    /* Create parameters */
    size_t num_params = type->data.func.num_params;
    func->num_params = num_params;
    
    if (num_params > 0) {
        func->params = anvil_ctx_calloc(mod->ctx, num_params,
                                        sizeof(*func->params));
        if (!func->params) {
            free(func->name);
            free(func);
            return NULL;
        }
        
        for (size_t i = 0; i < num_params; i++) {
            char param_name[32];
            snprintf(param_name, sizeof(param_name), "arg%zu", i);
            
            anvil_value_t *param = anvil_value_create(mod->ctx, ANVIL_VAL_PARAM,
                                                       type->data.func.params[i], param_name);
            if (!param) {
                /* Cleanup on failure */
                free_unlinked_func(func);
                return NULL;
            }
            
            param->data.param.index = i;
            param->data.param.func = func;
            param->owner_module = mod;
            func->params[i] = param;
        }
    }
    
    /* Create entry block */
    func->entry = anvil_block_create(func, "entry");
    if (!func->entry) {
        free_unlinked_func(func);
        return NULL;
    }
    
    /* Function values are callable addresses, so their SSA type is ptr<func>. */
    anvil_type_t *func_ptr_type = anvil_type_ptr(mod->ctx, type);
    if (!func_ptr_type) {
        free_unlinked_func(func);
        return NULL;
    }
    func->value = anvil_value_create(mod->ctx, ANVIL_VAL_FUNC, func_ptr_type, name);
    if (!func->value) {
        free_unlinked_func(func);
        return NULL;
    }
    func->value->data.func = func;
    func->value->owner_module = mod;
    /* Lane-wise FP vectors compute what the scalar code does (see
     * anvil_func_set_fp_vectorization). */
    func->fp_vectorization = true;
    func->fp_environment_accessed = mod->ctx->fp_environment_accessed;
    func->tail_calls = true;
    func->loop_idioms = true;
    
    /* Add to module's function list */
    func->next = mod->funcs;
    mod->funcs = func;
    mod->num_funcs++;
    anvil_module_symbol_register(mod, func->value);
    register_owned_func(mod->ctx, func);
    
    return func;
}

anvil_func_t *anvil_func_declare_linkage(anvil_module_t *mod,
                                          const char *name,
                                          anvil_type_t *type,
                                          anvil_linkage_t linkage)
{
    if (!mod) return NULL;
    if (!name || !*name || !type ||
        (unsigned)linkage > (unsigned)ANVIL_LINK_WEAK) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_ARG,
                        "Function declaration has invalid arguments");
        return NULL;
    }
    if (!anvil_symbol_name_check(mod->ctx, "Function", name))
        return NULL;
    if (type->owner_ctx != mod->ctx || type->kind != ANVIL_TYPE_FUNC) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                        "Function declaration requires a function type from its module context");
        return NULL;
    }
    anvil_cc_t effective_cc = ANVIL_CC_DEFAULT;
    if (!anvil_cc_resolve(mod->ctx, type->data.func.cc, &effective_cc) ||
        effective_cc != type->data.func.cc) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                        "Function declaration has a non-canonical or incompatible calling convention");
        return NULL;
    }
    anvil_value_t *existing_value = anvil_module_lookup_symbol(mod, name);
    if (existing_value) {
        if (existing_value->kind != ANVIL_VAL_FUNC ||
            !existing_value->data.func ||
            !anvil_types_equal(existing_value->data.func->type, type) ||
            !anvil_symbol_linkage_compatible(
                existing_value->data.func->linkage,
                existing_value->data.func->is_declaration,
                linkage, true, true)) {
            anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_TYPE,
                            "Function declaration '%s' conflicts with an existing symbol",
                            name);
            return NULL;
        }
        return existing_value->data.func;
    }
    if (mod->ctx->next_func_id == UINT32_MAX) {
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_OP,
                        "IR function ID space is exhausted");
        return NULL;
    }
    if (!anvil_module_symbol_prepare(mod, 1)) {
        anvil_set_error(mod->ctx, ANVIL_ERR_NOMEM,
                        "Out of memory growing module symbol table");
        return NULL;
    }
    
    anvil_func_t *func = anvil_ctx_calloc(mod->ctx, 1, sizeof(*func));
    if (!func) return NULL;
    
    func->name = anvil_ctx_strdup(mod->ctx, name);
    if (!func->name) {
        free(func);
        return NULL;
    }
    func->type = type;
    func->linkage = linkage;
    func->parent = mod;
    func->id = mod->ctx->next_func_id++;
    func->is_declaration = true;
    
    /* No parameters, entry block, or body for declarations */
    func->num_params = type->data.func.num_params;
    func->params = NULL;
    func->entry = NULL;
    func->blocks = NULL;
    
    /* Function values are callable addresses, so their SSA type is ptr<func>. */
    anvil_type_t *func_ptr_type = anvil_type_ptr(mod->ctx, type);
    if (!func_ptr_type) {
        free_unlinked_func(func);
        return NULL;
    }
    func->value = anvil_value_create(mod->ctx, ANVIL_VAL_FUNC, func_ptr_type, name);
    if (!func->value) {
        free_unlinked_func(func);
        return NULL;
    }
    func->value->data.func = func;
    func->value->owner_module = mod;
    /* Lane-wise FP vectors compute what the scalar code does (see
     * anvil_func_set_fp_vectorization). */
    func->fp_vectorization = true;
    func->fp_environment_accessed = mod->ctx->fp_environment_accessed;
    func->tail_calls = true;
    func->loop_idioms = true;
    
    /* Add to module's function list */
    func->next = mod->funcs;
    mod->funcs = func;
    mod->num_funcs++;
    anvil_module_symbol_register(mod, func->value);
    register_owned_func(mod->ctx, func);
    
    return func;
}

anvil_func_t *anvil_func_declare(anvil_module_t *mod, const char *name,
                                  anvil_type_t *type)
{
    return anvil_func_declare_linkage(mod, name, type, ANVIL_LINK_EXTERNAL);
}

anvil_value_t *anvil_func_get_value(anvil_func_t *func)
{
    return func ? func->value : NULL;
}

void anvil_func_set_fp_vectorization(anvil_func_t *func, bool enabled)
{
    if (func)
        func->fp_vectorization = enabled;
}

void anvil_func_set_fp_reassociation(anvil_func_t *func, bool enabled)
{
    if (func)
        func->fp_reassociation = enabled;
}

void anvil_func_set_fp_contraction(anvil_func_t *func, bool enabled)
{
    if (func)
        func->fp_contraction = enabled;
}

void anvil_func_set_fp_environment_access(anvil_func_t *func, bool accessed)
{
    if (func)
        func->fp_environment_accessed = accessed;
}

bool anvil_func_fp_hexadecimal(const anvil_func_t *func)
{
    return func && func->owner_ctx && func->owner_ctx->fp_format == ANVIL_FP_HFP;
}

bool anvil_func_fp_environment_free(const anvil_func_t *func)
{
    return func && !func->fp_environment_accessed && func->owner_ctx && !anvil_func_fp_hexadecimal(func);
}

void anvil_func_set_tail_calls(anvil_func_t *func, bool enabled)
{
    if (func)
        func->tail_calls = enabled;
}

void anvil_func_set_loop_idioms(anvil_func_t *func, bool enabled)
{
    if (func)
        func->loop_idioms = enabled;
}

bool anvil_func_frame_reusable(const anvil_func_t *func)
{
    if (!func || !func->tail_calls || func->is_declaration || !func->type || func->type->data.func.variadic || func->type->data.func.param_attrs)
        return false;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_ALLOCA || instr->op == ANVIL_OP_VA_START || instr->op == ANVIL_OP_STACK_RESTORE)
                return false;
        }
    }
    return true;
}

bool anvil_func_makes_sibling_calls(const anvil_func_t *func)
{
    anvil_ctx_t *ctx = func ? func->owner_ctx : NULL;
    anvil_backend_t *backend = ctx ? ctx->backend : NULL;
    return backend && backend->ops->sibling_calls && backend->ops->sibling_calls(backend) && anvil_ctx_get_opt_level(ctx) >= ANVIL_OPT_BASIC &&
           anvil_func_frame_reusable(func);
}

anvil_value_t *anvil_func_get_param(anvil_func_t *func, size_t index)
{
    if (!func || !func->params || index >= func->num_params) return NULL;
    return func->params[index];
}

anvil_block_t *anvil_func_get_entry(anvil_func_t *func)
{
    return func ? func->entry : NULL;
}

static size_t block_name_slot(const char *name, size_t capacity)
{
    return (size_t)anvil_hash_bytes(name, strlen(name)) & (capacity - 1);
}

static struct anvil_block_name *block_name_find(const anvil_func_t *func,
                                                const char *name)
{
    if (!func->block_name_capacity) return NULL;
    for (size_t slot = block_name_slot(name, func->block_name_capacity);
         func->block_names[slot].name;
         slot = (slot + 1) & (func->block_name_capacity - 1))
        if (strcmp(func->block_names[slot].name, name) == 0)
            return &func->block_names[slot];
    return NULL;
}

/* Records `name`, growing the table at half load. */
static bool block_name_insert(anvil_ctx_t *ctx, anvil_func_t *func,
                              const char *name)
{
    if ((func->block_name_count + 1) * 2 > func->block_name_capacity) {
        size_t capacity = func->block_name_capacity
            ? func->block_name_capacity * 2 : 16;
        if (capacity < func->block_name_capacity ||
            capacity > SIZE_MAX / sizeof(*func->block_names)) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "Block name table overflows size_t");
            return false;
        }
        struct anvil_block_name *slots =
            anvil_ctx_calloc(ctx, capacity, sizeof(*slots));
        if (!slots) return false;
        for (size_t i = 0; i < func->block_name_capacity; i++) {
            if (!func->block_names[i].name) continue;
            size_t slot = block_name_slot(func->block_names[i].name, capacity);
            while (slots[slot].name) slot = (slot + 1) & (capacity - 1);
            slots[slot] = func->block_names[i];
        }
        free(func->block_names);
        func->block_names = slots;
        func->block_name_capacity = capacity;
    }
    size_t slot = block_name_slot(name, func->block_name_capacity);
    while (func->block_names[slot].name)
        slot = (slot + 1) & (func->block_name_capacity - 1);
    func->block_names[slot].name = name;
    func->block_names[slot].next_suffix = 1;
    func->block_name_count++;
    return true;
}

/* A copy of `name` that no other block of `func` uses: "name", or
 * "name.N" with the smallest N not yet tried for this name. */
static char *unique_block_name(anvil_ctx_t *ctx, anvil_func_t *func,
                               const char *name)
{
    struct anvil_block_name *base = block_name_find(func, name);
    if (!base) return anvil_ctx_strdup(ctx, name);
    size_t length = strlen(name);
    if (length > SIZE_MAX - 24) return NULL;
    char *candidate = anvil_ctx_malloc(ctx, length + 24);
    if (!candidate) return NULL;
    for (;;) {
        snprintf(candidate, length + 24, "%s.%lu", name, base->next_suffix++);
        if (!block_name_find(func, candidate)) return candidate;
    }
}

anvil_block_t *anvil_block_prepare(anvil_func_t *func, const char *name)
{
    if (!func) return NULL;
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    if (!ctx) return NULL;
    if (ctx->next_block_id == UINT32_MAX) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "IR basic-block ID space is exhausted");
        return NULL;
    }
    
    anvil_block_t *block = anvil_ctx_calloc(ctx, 1, sizeof(*block));
    if (!block) return NULL;
    
    block->name = name ? unique_block_name(ctx, func, name) : NULL;
    if (name && (!block->name || !block_name_insert(ctx, func, block->name))) {
        free(block->name);
        free(block);
        return NULL;
    }
    block->parent = func;
    block->owner_module = func->parent;
    block->id = func->parent->ctx->next_block_id++;
    block->ctx_next_owned = func->parent->ctx->owned_blocks;
    func->parent->ctx->owned_blocks = block;
    return block;
}

void anvil_func_append_block(anvil_func_t *func, anvil_block_t *block)
{
    /* Append to function's block list in O(1) using the cached tail. */
    if (!func->blocks) {
        func->blocks = block;
    } else {
        func->last_block->next = block;
    }
    func->last_block = block;
    func->num_blocks++;
}

void anvil_block_split_after(anvil_block_t *block, anvil_instr_t *at, anvil_block_t *rest)
{
    for (anvil_instr_t *instr = at->next, *following; instr; instr = following) {
        following = instr->next;
        anvil_block_append_prepared(rest, instr);
    }
    at->next = NULL;
    block->last = at;
    for (anvil_block_t *other = block->parent->blocks; other; other = other->next)
        for (anvil_instr_t *phi = other->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            for (size_t incoming = 0; incoming < phi->num_phi_incoming; incoming++)
                if (phi->phi_blocks[incoming] == block)
                    phi->phi_blocks[incoming] = rest;
}

void anvil_func_insert_block_after(anvil_func_t *func, anvil_block_t *anchor, anvil_block_t *block)
{
    block->next = anchor->next;
    anchor->next = block;
    if (func->last_block == anchor)
        func->last_block = block;
    func->num_blocks++;
}

anvil_block_t *anvil_block_create(anvil_func_t *func, const char *name)
{
    anvil_block_t *block = anvil_block_prepare(func, name);
    if (block)
        anvil_func_append_block(func, block);

    return block;
}

const char *anvil_block_get_name(anvil_block_t *block)
{
    return block ? block->name : NULL;
}

void anvil_block_copy_marks(anvil_block_t *copy, const anvil_block_t *original)
{
    copy->cold = original->cold;
    copy->vectorized = original->vectorized;
    copy->unrolled = original->unrolled;
    copy->remainder_bytes = original->remainder_bytes;
    copy->remainder_trips = original->remainder_trips;
}

void anvil_block_set_cold(anvil_block_t *block, bool cold)
{
    if (block)
        block->cold = cold;
}

static anvil_error_t branch_weights_refused(const anvil_block_t *block, const char *why)
{
    if (block && block->parent && block->parent->owner_ctx)
        anvil_set_error(block->parent->owner_ctx, ANVIL_ERR_INVALID_ARG, "Branch weights: %s", why);
    return ANVIL_ERR_INVALID_ARG;
}

anvil_error_t anvil_block_set_branch_weights(anvil_block_t *block, const uint32_t *weights, size_t count)
{
    anvil_instr_t *terminator = block ? block->last : NULL;
    if (!anvil_branch_weighable(terminator))
        return branch_weights_refused(block, "the block does not end in a conditional branch or a switch");
    if (!weights || count != anvil_terminator_successor_count(terminator))
        return branch_weights_refused(block, "one weight per successor is needed");
    bool any = false;
    for (size_t i = 0; i < count; i++)
        any |= weights[i] != 0;
    if (!any)
        return branch_weights_refused(block, "every weight is 0");
    if (!anvil_branch_set_weights(block->parent->owner_ctx, terminator, weights, count))
        return ANVIL_ERR_NOMEM;
    return ANVIL_OK;
}

size_t anvil_block_get_branch_weights(const anvil_block_t *block, uint32_t *weights, size_t capacity)
{
    const uint32_t *own = block ? anvil_branch_weights(block->last) : NULL;
    if (!own)
        return 0;
    size_t count = block->last->branch_weight_count;
    for (size_t i = 0; weights && i < count && i < capacity; i++)
        weights[i] = own[i];
    return count;
}

anvil_error_t anvil_block_set_branch_hint(anvil_block_t *block, size_t successor, anvil_branch_hint_t hint)
{
    anvil_instr_t *terminator = block ? block->last : NULL;
    size_t count = anvil_branch_weighable(terminator) ? anvil_terminator_successor_count(terminator) : 0;
    if (successor >= count || (hint != ANVIL_BRANCH_LIKELY && hint != ANVIL_BRANCH_UNLIKELY))
        return branch_weights_refused(block, "no such successor or hint");
    uint32_t *weights = anvil_ctx_calloc(block->parent->owner_ctx, count, sizeof(*weights));
    if (!weights)
        return ANVIL_ERR_NOMEM;
    for (size_t i = 0; i < count; i++)
        weights[i] = (i == successor) == (hint == ANVIL_BRANCH_LIKELY) ? ANVIL_BRANCH_HINT_WEIGHT : 1;
    anvil_error_t error = anvil_block_set_branch_weights(block, weights, count);
    free(weights);
    return error;
}

bool anvil_block_has_terminator(anvil_block_t *block)
{
    if (!block || !block->last) return false;
    
    return anvil_op_has(block->last->op, ANVIL_OPF_TERMINATOR);
}

void anvil_func_unlink_block(anvil_func_t *func, anvil_block_t *block)
{
    for (anvil_block_t **link = &func->blocks; *link; link = &(*link)->next) {
        if (*link != block)
            continue;
        *link = block->next;
        func->num_blocks--;
        if (func->last_block == block) {
            anvil_block_t *last = func->blocks;
            while (last && last->next)
                last = last->next;
            func->last_block = last;
        }
        return;
    }
}
