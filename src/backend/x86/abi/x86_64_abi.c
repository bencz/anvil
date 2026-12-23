#include "../x86_64_internal.h"
#include "../../common/abi_layout.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The vector registers a call may overwrite: all of them on SysV and
 * Darwin, all but xmm6 to xmm15 on Win64.  Neither ABI's register table
 * names xmm16 to xmm31; both leave them to the callee, as clang's saved
 * register lists (CSR_64, CSR_Win64) do. */
#define X64_VOLATILE_VECTORS UINT64_C(0xffffffff)
#define X64_WIN64_VOLATILE_VECTORS UINT64_C(0xffff003f)

static const int x64_sysv_int_args[] = {7, 6, 2, 1, 8, 9};
static const int x64_sysv_fp_args[] = {0, 1, 2, 3, 4, 5, 6, 7};
/* Pools list volatile registers first, those the printer takes as
 * per-instruction scratch (RCX, RDX:RAX) after the others; spill reloads
 * use the scratch lists, part of the pools (anvil_regalloc_allocate). */
static const int x64_sysv_alloc_gpr[] = {8, 9, 6, 7, 10, 11, 2, 1, X64_RAX, 3, 12, 13, 14, 15};
static const int x64_sysv_alloc_fpr[] = {0, 1, 2, 3, 4, 5, 6, 7, 11, 12, 13, 8, 9, 10};
static const int x64_sysv_scratch_gpr[] = {11, 10, X64_RAX};
static const int x64_sysv_scratch_fpr[] = {8, 9, 10};

static const int x64_win64_int_args[] = {1, 2, 8, 9};
static const int x64_win64_fp_args[] = {0, 1, 2, 3};
static const int x64_win64_alloc_gpr[] = {8, 9, 10, 11, 2, 1, X64_RAX, 3, 7, 6, 12, 13, 14, 15};
static const int x64_win64_alloc_fpr[] = {0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
static const int x64_win64_scratch_gpr[] = {11, 10, X64_RAX};
static const int x64_win64_scratch_fpr[] = {13, 14, 15};

static const anvil_x64_abi_desc_t x64_abi_descs[] = {
    {
        .abi = ANVIL_ABI_SYSV,
        .name = "sysv",
        .sym_prefix = "",
        .positional_args = false,
        .is_darwin = false,
        .is_win64 = false,
        .reloc_models = (1u << ANVIL_RELOC_STATIC) | (1u << ANVIL_RELOC_PIE) | (1u << ANVIL_RELOC_PIC),
        .default_reloc = ANVIL_RELOC_STATIC,
        .plt_suffix = "@PLT",
        .sibling_calls = true,
        .tail_jump_prefix = "",
        .format = &anvil_obj_format_elf,
        .caller_extends_narrow_args = true,
        .stack_alignment = 16,
        .shadow_space = 0,
        .int_arg_regs = x64_sysv_int_args,
        .num_int_arg_regs = (int)(sizeof(x64_sysv_int_args) / sizeof(int)),
        .fp_arg_regs = x64_sysv_fp_args,
        .num_fp_arg_regs = (int)(sizeof(x64_sysv_fp_args) / sizeof(int)),
        .int_ret_reg = X64_RAX,
        .int_ret_hi_reg = X64_RDX,
        .fp_ret_reg = 0,
        .indirect_call_reg = X64_R11,
        .call_gpr_clobbers = UINT64_C(0x0fc7),
        .call_fpr_clobbers = X64_VOLATILE_VECTORS,
        .alloc_gpr_regs = x64_sysv_alloc_gpr,
        .num_alloc_gpr_regs = (int)(sizeof(x64_sysv_alloc_gpr) / sizeof(int)),
        .alloc_fpr_regs = x64_sysv_alloc_fpr,
        .num_alloc_fpr_regs = (int)(sizeof(x64_sysv_alloc_fpr) / sizeof(int)),
        .scratch_gpr_regs = x64_sysv_scratch_gpr,
        .num_scratch_gpr_regs = (int)(sizeof(x64_sysv_scratch_gpr) / sizeof(int)),
        .scratch_fpr_regs = x64_sysv_scratch_fpr,
        .num_scratch_fpr_regs = (int)(sizeof(x64_sysv_scratch_fpr) / sizeof(int)),
        .sse_temps = {15, 14},
    },
    {
        .abi = ANVIL_ABI_DARWIN,
        .name = "darwin",
        .sym_prefix = "_",
        .positional_args = false,
        .is_darwin = true,
        .is_win64 = false,
        .reloc_models = (1u << ANVIL_RELOC_PIE) | (1u << ANVIL_RELOC_PIC),
        .default_reloc = ANVIL_RELOC_PIE,
        .plt_suffix = "",
        .sibling_calls = true,
        .tail_jump_prefix = "",
        .format = &anvil_obj_format_macho,
        .caller_extends_narrow_args = true,
        .stack_alignment = 16,
        .shadow_space = 0,
        .int_arg_regs = x64_sysv_int_args,
        .num_int_arg_regs = (int)(sizeof(x64_sysv_int_args) / sizeof(int)),
        .fp_arg_regs = x64_sysv_fp_args,
        .num_fp_arg_regs = (int)(sizeof(x64_sysv_fp_args) / sizeof(int)),
        .int_ret_reg = X64_RAX,
        .int_ret_hi_reg = X64_RDX,
        .fp_ret_reg = 0,
        .indirect_call_reg = X64_R11,
        .call_gpr_clobbers = UINT64_C(0x0fc7),
        .call_fpr_clobbers = X64_VOLATILE_VECTORS,
        .alloc_gpr_regs = x64_sysv_alloc_gpr,
        .num_alloc_gpr_regs = (int)(sizeof(x64_sysv_alloc_gpr) / sizeof(int)),
        .alloc_fpr_regs = x64_sysv_alloc_fpr,
        .num_alloc_fpr_regs = (int)(sizeof(x64_sysv_alloc_fpr) / sizeof(int)),
        .scratch_gpr_regs = x64_sysv_scratch_gpr,
        .num_scratch_gpr_regs = (int)(sizeof(x64_sysv_scratch_gpr) / sizeof(int)),
        .scratch_fpr_regs = x64_sysv_scratch_fpr,
        .num_scratch_fpr_regs = (int)(sizeof(x64_sysv_scratch_fpr) / sizeof(int)),
        .sse_temps = {15, 14},
    },
    {
        .abi = ANVIL_ABI_WIN64,
        .name = "win64",
        .sym_prefix = "",
        .positional_args = true,
        .is_darwin = false,
        .is_win64 = true,
        .reloc_models = 1u << ANVIL_RELOC_STATIC,
        .default_reloc = ANVIL_RELOC_STATIC,
        .plt_suffix = NULL,
        .sibling_calls = true,
        .tail_jump_prefix = "rex64 ",
        .format = &anvil_obj_format_coff,
        .caller_extends_narrow_args = true,
        .stack_alignment = 16,
        .shadow_space = 32,
        .int_arg_regs = x64_win64_int_args,
        .num_int_arg_regs = (int)(sizeof(x64_win64_int_args) / sizeof(int)),
        .fp_arg_regs = x64_win64_fp_args,
        .num_fp_arg_regs = (int)(sizeof(x64_win64_fp_args) / sizeof(int)),
        .int_ret_reg = X64_RAX,
        .int_ret_hi_reg = -1,
        .fp_ret_reg = 0,
        .indirect_call_reg = X64_R11,
        .call_gpr_clobbers = UINT64_C(0x0f07),
        .call_fpr_clobbers = X64_WIN64_VOLATILE_VECTORS,
        .fpr_partially_preserved = UINT64_C(0xffc0),
        .fpr_preserved_bits = 128,
        .alloc_gpr_regs = x64_win64_alloc_gpr,
        .num_alloc_gpr_regs = (int)(sizeof(x64_win64_alloc_gpr) / sizeof(int)),
        .alloc_fpr_regs = x64_win64_alloc_fpr,
        .num_alloc_fpr_regs = (int)(sizeof(x64_win64_alloc_fpr) / sizeof(int)),
        .scratch_gpr_regs = x64_win64_scratch_gpr,
        .num_scratch_gpr_regs = (int)(sizeof(x64_win64_scratch_gpr) / sizeof(int)),
        .scratch_fpr_regs = x64_win64_scratch_fpr,
        .num_scratch_fpr_regs = (int)(sizeof(x64_win64_scratch_fpr) / sizeof(int)),
        .sse_temps = {5, 4},
    },
};

const anvil_x64_abi_desc_t *anvil_x64_get_abi_desc(anvil_abi_t abi)
{
    if (abi == ANVIL_ABI_DEFAULT)
        abi = ANVIL_ABI_SYSV;
    for (size_t i = 0; i < sizeof(x64_abi_descs) / sizeof(x64_abi_descs[0]); i++) {
        if (x64_abi_descs[i].abi == abi)
            return &x64_abi_descs[i];
    }
    return NULL;
}

const anvil_agg_target_t x64_agg_target = {8, false, 0};

anvil_abi_t anvil_x64_cc_abi(anvil_abi_t context_abi, anvil_cc_t cc)
{
    anvil_abi_t abi = context_abi;
    if (cc == ANVIL_CC_WIN64)
        abi = ANVIL_ABI_WIN64;
    else if (cc == ANVIL_CC_SYSV && abi != ANVIL_ABI_DARWIN)
        abi = ANVIL_ABI_SYSV;
    return abi == ANVIL_ABI_DEFAULT ? ANVIL_ABI_SYSV : abi;
}

anvil_abi_t anvil_x64_function_abi(anvil_abi_t context_abi, const anvil_func_t *func)
{
    bool typed = func && func->type && func->type->kind == ANVIL_TYPE_FUNC;
    return anvil_x64_cc_abi(context_abi, typed ? func->type->data.func.cc : ANVIL_CC_DEFAULT);
}

size_t x64_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    const anvil_x64_abi_desc_t *desc = be && be->ctx ? anvil_x64_get_abi_desc(anvil_x64_cc_abi(be->ctx->abi, cc)) : NULL;
    x64_agg_plan_t plan;
    if (!desc || !x64_classify_aggregate(desc, type, is_return, &plan) || plan.placement != X64_AGG_REGS)
        return 0;
    return anvil_agg_register_parts(plan.parts, plan.num_parts, x64_agg_target, parts);
}

anvil_error_t x64_classify_abi_value(anvil_backend_t *be, anvil_type_t *type, bool is_return, anvil_abi_value_plan_t *plan)
{
    (void)is_return;
    if (be->ctx->abi != ANVIL_ABI_WIN64 || type->kind != ANVIL_TYPE_STRUCT || !anvil_sem_type_is_sized(type))
        return ANVIL_ERR_INVALID_TYPE;

    size_t size = anvil_type_size(type);
    if (!size)
        return ANVIL_ERR_INVALID_TYPE;

    if (size == 1 || size == 2 || size == 4 || size == 8) {
        plan->kind = ANVIL_ABI_VALUE_INTEGER;
        plan->transport_type = anvil_type_int_of_width(be->ctx, (unsigned)size * 8, false);
        plan->temporary_alignment = anvil_type_align(type);
    } else {
        plan->kind = ANVIL_ABI_VALUE_INDIRECT;
        plan->transport_type = anvil_type_ptr(be->ctx, type);
        plan->temporary_alignment = 16;
    }

    return plan->transport_type ? ANVIL_OK : ANVIL_ERR_NOMEM;
}

/* SysV eightbyte classes; INTEGER dominates SSE when they share one. */
enum { X64_CLASS_NONE, X64_CLASS_SSE, X64_CLASS_INTEGER };

typedef struct {
    int classes[2];
} x64_class_state_t;

static bool x64_class_leaf(void *user, anvil_type_t *leaf, size_t offset)
{
    x64_class_state_t *state = user;
    size_t eightbyte = offset / 8;
    if (eightbyte > 1)
        return false;
    int cls = leaf->kind == ANVIL_TYPE_F32 || leaf->kind == ANVIL_TYPE_F64 ? X64_CLASS_SSE : X64_CLASS_INTEGER;
    if (cls > state->classes[eightbyte])
        state->classes[eightbyte] = cls;
    return true;
}

bool x64_classify_aggregate(const anvil_x64_abi_desc_t *desc, anvil_type_t *type, bool is_return, x64_agg_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    if (!desc || !type || (type->kind != ANVIL_TYPE_STRUCT && type->kind != ANVIL_TYPE_ARRAY) || !type->size)
        return false;
    plan->size = type->size;
    plan->align = type->align ? type->align : 1;

    if (desc->is_win64) {
        /* Objects of 1, 2, 4 or 8 bytes travel as an integer of that size;
         * everything else by reference (arguments) or hidden pointer. */
        if (type->size == 1 || type->size == 2 || type->size == 4 || type->size == 8) {
            plan->placement = X64_AGG_REGS;
            plan->parts[0] = (x64_agg_part_t){false, (unsigned)type->size, 0, 0};
            plan->num_parts = 1;
            plan->num_gpr = 1;
        } else {
            plan->placement = is_return ? X64_AGG_HIDDEN_POINTER : X64_AGG_REFERENCE;
        }
        return true;
    }

    /* SysV / Darwin: MEMORY for objects over two eightbytes or with
     * unaligned fields; otherwise one class per eightbyte. */
    x64_class_state_t state = {{X64_CLASS_NONE, X64_CLASS_NONE}};
    if (type->size > 16 || anvil_abi_has_unaligned_leaf(type) || !anvil_abi_visit_leaves(type, 0, x64_class_leaf, &state)) {
        plan->placement = is_return ? X64_AGG_HIDDEN_POINTER : X64_AGG_STACK;
        return true;
    }
    /* An eightbyte of padding alone (NO_CLASS: an over-aligned member's) takes
     * no register, unless no eightbyte holds anything. */
    plan->placement = X64_AGG_REGS;
    unsigned eightbytes = type->size > 8 ? 2 : 1;
    bool any_class = state.classes[0] != X64_CLASS_NONE || state.classes[1] != X64_CLASS_NONE;
    for (unsigned i = 0; i < eightbytes; i++) {
        if (any_class && state.classes[i] == X64_CLASS_NONE)
            continue;
        bool fp = state.classes[i] == X64_CLASS_SSE;
        size_t remaining = type->size - 8 * i;
        plan->parts[plan->num_parts++] = (x64_agg_part_t){fp, (unsigned)(remaining < 8 ? remaining : 8), 8 * i, 0};
        if (fp)
            plan->num_fpr++;
        else
            plan->num_gpr++;
    }
    return true;
}

x64_arg_loc_t x64_assign_scalar(const anvil_x64_abi_desc_t *desc, x64_arg_state_t *state, bool fp)
{
    x64_arg_loc_t loc = {-1, -1, 0};
    size_t index = desc->positional_args ? state->position : fp ? state->fpr : state->gpr;
    if (fp && (int)index < desc->num_fp_arg_regs)
        loc.reg = desc->fp_arg_regs[index];
    else if (!fp && (int)index < desc->num_int_arg_regs)
        loc.reg = desc->int_arg_regs[index];
    if (fp && desc->positional_args && (int)index < desc->num_int_arg_regs)
        loc.shadow_reg = desc->int_arg_regs[index];

    if (fp)
        state->fpr++;
    else
        state->gpr++;
    state->position++;
    if (loc.reg < 0) {
        loc.offset = state->stack;
        state->stack += 8;
    }
    return loc;
}

size_t x64_aggregate_stack_align(const x64_agg_plan_t *plan)
{
    return plan->align >= 16 ? 16 : 8;
}

x64_arg_loc_t x64_assign_aggregate(const anvil_x64_abi_desc_t *desc, x64_arg_state_t *state,
                                   const x64_agg_plan_t *plan, int regs[2])
{
    x64_arg_loc_t loc = {-1, -1, 0};
    /* A class the aggregate does not use may be exhausted (by scalars gone
     * to the stack, which count too): only the classes it uses must fit. */
    bool fits = plan->placement == X64_AGG_REGS &&
        (desc->positional_args ? state->position + plan->num_parts <= (size_t)desc->num_int_arg_regs
                               : (plan->num_gpr == 0 || state->gpr + plan->num_gpr <= (size_t)desc->num_int_arg_regs) &&
                                 (plan->num_fpr == 0 || state->fpr + plan->num_fpr <= (size_t)desc->num_fp_arg_regs));
    if (fits) {
        /* SysV takes all eightbytes in registers or none of them. */
        for (unsigned part = 0; part < plan->num_parts; part++) {
            bool fp = plan->parts[part].fp;
            size_t index = desc->positional_args ? state->position : fp ? state->fpr : state->gpr;
            regs[part] = fp ? desc->fp_arg_regs[index] : desc->int_arg_regs[index];
            if (fp)
                state->fpr++;
            else
                state->gpr++;
            state->position++;
        }
        loc.reg = regs[0];
        return loc;
    }

    /* Memory image in eightbytes, 16-aligned for 16-byte aligned types;
     * later arguments may still use registers. */
    int64_t align = (int64_t)x64_aggregate_stack_align(plan);
    state->stack = (state->stack + align - 1) & ~(align - 1);
    loc.offset = state->stack;
    state->stack += (int64_t)((plan->size + 7) & ~(size_t)7);
    if (desc->positional_args)
        state->position++;
    return loc;
}
