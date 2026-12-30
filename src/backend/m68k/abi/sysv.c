/*
 * ANVIL - the Linux m68k SysV calling convention (GCC's m68k-linux-gnu).
 *
 * Every argument goes on the stack in 4-byte words, from 4(%sp) at the
 * call: an integer narrower than a word and an aggregate smaller than one
 * sit at the word's end, a larger aggregate is its image padded to whole
 * words.  Integer results come back in d0 (64-bit ones in d0:d1, the high
 * word in d0), pointers in a0 (copied to d0 as well), floating ones in fp0
 * with a 68881-family FPU and otherwise as their image in d0 (d0:d1).
 * Aggregates of 1, 2, 4 or 8 bytes come back as their image in d0 (d0:d1),
 * one floating member in fp0 where floating results go there, others
 * through the hidden pointer in a1, which the callee returns in a0.
 * d2-d7, a2-a6 and fp2-fp7 survive calls.
 */

#include "../m68k_internal.h"
#include "../../common/abi_layout.h"
#include "../../common/va_cursor.h"

#include <string.h>

/* Caller-saved registers first: a value crossing no call takes one before
 * the callee-saved ones, which cost a save and a restore.  a0 stays out:
 * the printer's address register for a base held in a data register.  The
 * spill reserve is the pool's caller-saved part. */
static const int m68k_alloc_gpr[] = {M68K_D0, M68K_D1, M68K_A1, M68K_D2, M68K_D3, M68K_D4, M68K_D5,
                                      M68K_D6, M68K_D7, M68K_A2, M68K_A3, M68K_A4, M68K_A5};
static const int m68k_scratch_gpr[] = {M68K_D0, M68K_D1, M68K_A1};
static const int m68k_alloc_fpr[] = {0, 1, 2, 3, 4, 5, 6, 7};
static const int m68k_scratch_fpr[] = {0, 1};

const anvil_m68k_abi_t anvil_m68k_sysv_abi = {
    .alloc_gpr = m68k_alloc_gpr,
    .num_alloc_gpr = sizeof(m68k_alloc_gpr) / sizeof(m68k_alloc_gpr[0]),
    .alloc_fpr = m68k_alloc_fpr,
    .num_alloc_fpr = sizeof(m68k_alloc_fpr) / sizeof(m68k_alloc_fpr[0]),
    .scratch_gpr = m68k_scratch_gpr,
    .num_scratch_gpr = sizeof(m68k_scratch_gpr) / sizeof(m68k_scratch_gpr[0]),
    .scratch_fpr = m68k_scratch_fpr,
    .num_scratch_fpr = sizeof(m68k_scratch_fpr) / sizeof(m68k_scratch_fpr[0]),
    .call_gpr_clobbers = (UINT64_C(1) << M68K_D0) | (UINT64_C(1) << M68K_D1) | (UINT64_C(1) << M68K_A0) | (UINT64_C(1) << M68K_A1),
    .call_fpr_clobbers = UINT64_C(0x3),
    .stack_alignment = M68K_STACK_ALIGNMENT,
    .realign_base_reg = M68K_A5,
    .sibling_calls = true,
    .format = &anvil_obj_format_elf,
    .runtime_helpers = &anvil_libgcc_helpers,
};

const anvil_agg_target_t anvil_m68k_agg_target = {M68K_WORD_BYTES, true, M68K_STACK_ALIGNMENT};

int64_t anvil_m68k_stack_bytes(size_t size)
{
    return (int64_t)((size + M68K_WORD_BYTES - 1) & ~(size_t)(M68K_WORD_BYTES - 1));
}

int64_t anvil_m68k_stack_slot_size(anvil_type_t *type)
{
    size_t size = anvil_type_size(type);
    return anvil_m68k_stack_bytes(size ? size : M68K_WORD_BYTES);
}

anvil_agg_part_t anvil_m68k_image_word(size_t size, size_t offset)
{
    anvil_agg_part_t chunk = anvil_agg_chunk(size, offset, anvil_m68k_agg_target);
    if (size < M68K_WORD_BYTES)
        chunk.pad = M68K_WORD_BYTES - (unsigned)size;
    return chunk;
}

bool anvil_m68k_classify_aggregate(anvil_type_t *type, bool is_return, anvil_cpu_features_t features, m68k_agg_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    if (!type || (type->kind != ANVIL_TYPE_STRUCT && type->kind != ANVIL_TYPE_ARRAY) || !type->size)
        return false;
    plan->size = type->size;
    plan->align = type->align ? type->align : 1;
    if (!is_return) {
        plan->placement = M68K_AGG_STACK;
        return true;
    }
    plan->placement = M68K_AGG_INDIRECT;
    size_t count = 0;
    /* One floating member returns in fp0 as the scalar would, not through
     * a union (GCC: d0, or d0:d1 for a double), at any depth. */
    anvil_type_t *base = anvil_abi_homogeneous_float(type, &count);
    if (base && count == 1 && anvil_m68k_fp_result_in_fpr(features) && !anvil_abi_contains_union(type)) {
        plan->placement = M68K_AGG_REGS;
        plan->parts[0] = (anvil_agg_part_t){true, (unsigned)base->size, 0, 0};
        plan->num_parts = 1;
        return true;
    }
    if (type->size == 1 || type->size == 2 || type->size == 4 || type->size == 8) {
        plan->placement = M68K_AGG_REGS;
        plan->num_parts = type->size > M68K_WORD_BYTES ? 2 : 1;
        /* A 1- or 2-byte image is an integer of that size in d0. */
        for (unsigned i = 0; i < plan->num_parts; i++)
            plan->parts[i] = anvil_m68k_image_word(type->size, M68K_WORD_BYTES * i);
    }
    return true;
}

static bool cursor_type_ok(anvil_ctx_t *ctx, anvil_value_t *cursor)
{
    return anvil_types_equal(cursor->type, anvil_type_ptr(ctx, anvil_type_i8(ctx)));
}

/* Word slots, a smaller value at the slot's end; aggregates are their
 * stack images. */
anvil_value_t *anvil_m68k_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    static const anvil_va_cursor_rules_t rules = {M68K_WORD_BYTES, true, NULL, NULL, NULL};
    return anvil_va_cursor_arg(be->ctx, &rules, storage, type, "m68k", name);
}

anvil_value_t *anvil_m68k_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    anvil_ctx_t *ctx = be->ctx;
    if (!cursor_type_ok(ctx, cursor)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "m68k va_copy requires an i8* cursor");
        return NULL;
    }
    return anvil_build_bitcast(ctx, cursor, cursor->type, name);
}

bool anvil_m68k_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    anvil_ctx_t *ctx = be->ctx;
    if (!cursor_type_ok(ctx, cursor)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "m68k va_copy_into requires an i8* cursor");
        return false;
    }
    anvil_value_t *slot = anvil_build_bitcast(ctx, destination, anvil_type_ptr(ctx, cursor->type), "va.copy.destination");
    return slot && anvil_build_store(ctx, cursor, slot);
}
