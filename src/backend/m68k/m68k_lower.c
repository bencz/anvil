/* IR to MachineIR for the m68k family: the shared lowering (ir_lower.h)
 * with the Linux m68k SysV convention's parameters, calls and returns
 * (abi/sysv.c), 64-bit integers in word pairs (wide_mir.h).  Without an
 * FPU, floating values are their bits in general registers, a double in a
 * pair like a 64-bit integer, passed and returned like one (the
 * soft-float convention), and the operations call libgcc
 * (ir_lower_soft_float.c). */

#include "m68k_internal.h"
#include "../common/ir_lower.h"
#include "../common/mir_isel.h"
#include "../common/narrow_mir.h"
#include "../common/wide_mir.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    anvil_ir_lower_t base;
    const anvil_m68k_abi_t *abi;
    anvil_cpu_features_t features;
    unsigned aligned_access_bytes; /* anvil_arch_info_t.aligned_access_bytes for the CPU */
    /* SRET result: in registers (RET loads it from sret_object) or written
     * through the hidden pointer, which RET returns. */
    bool sret_in_regs;
    m68k_agg_plan_t sret_plan;
    anvil_mir_vreg_t sret_object;
    anvil_mir_vreg_t sret_pointer;
} m68k_lower_t;

/* 64-bit integers, and doubles without an FPU. */
static bool m68k_needs_pair(const m68k_lower_t *lower, const anvil_type_t *type)
{
    return type && (type->kind == ANVIL_TYPE_I64 || type->kind == ANVIL_TYPE_U64 || (type->kind == ANVIL_TYPE_F64 && lower->base.soft_float));
}

static bool m68k_pair_unsigned(const anvil_type_t *type)
{
    return type->kind == ANVIL_TYPE_U64;
}

static uint16_t m68k_bits_for_type(anvil_type_t *type)
{
    if (!type || type->kind == ANVIL_TYPE_PTR)
        return 32;
    if (anvil_type_is_floating(type))
        return type->kind == ANVIL_TYPE_F64 ? 64 : 32;
    size_t size = anvil_type_size(type);
    return size == 0 || size >= 4 ? 32 : (uint16_t)(size * 8);
}

static anvil_mir_vreg_t m68k_add_vreg_for_type(m68k_lower_t *lower, anvil_type_t *type)
{
    if (type && type->kind == ANVIL_TYPE_VECTOR)
        return ANVIL_MIR_NO_VREG;
    bool floating = anvil_type_is_floating(type) && !lower->base.soft_float;
    anvil_mir_reg_class_t reg_class = floating ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR;
    return anvil_mir_add_vreg_typed(lower->base.mir, reg_class, m68k_bits_for_type(type), type && type->is_signed && !floating);
}

static anvil_mir_vreg_t m68k_add_word(m68k_lower_t *lower, bool is_signed)
{
    return anvil_mir_add_vreg_typed(lower->base.mir, ANVIL_MIR_REG_GPR, 32, is_signed);
}

static bool m68k_copy(anvil_mir_func_t *mir, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    anvil_mir_vreg_t uses[] = {src};
    return anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, dst, uses, 1);
}

/* A copy of `value` in a new vreg of its shape fixed to `reg`. */
static anvil_mir_vreg_t m68k_in_reg(m68k_lower_t *lower, anvil_mir_vreg_t value, int reg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->base.mir, value);
    if (!info)
        return ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_typed(lower->base.mir, info->reg_class, info->size_bits, info->is_signed);
    return fixed != ANVIL_MIR_NO_VREG && anvil_mir_set_fixed_reg(lower->base.mir, fixed, reg) && m68k_copy(lower->base.mir, fixed, value) ? fixed
                                                                                                                                         : ANVIL_MIR_NO_VREG;
}

/* A new vreg like `like` fixed to `reg` (a call's result register). */
static anvil_mir_vreg_t m68k_fixed_vreg(m68k_lower_t *lower, anvil_mir_reg_class_t reg_class, uint16_t bits, bool is_signed, int reg)
{
    anvil_mir_vreg_t vreg = anvil_mir_add_vreg_typed(lower->base.mir, reg_class, bits, is_signed);
    return vreg != ANVIL_MIR_NO_VREG && anvil_mir_set_fixed_reg(lower->base.mir, vreg, reg) ? vreg : ANVIL_MIR_NO_VREG;
}

/* A floating value as its image in words (hi: the first 4 bytes, lo the
 * next 4 of a double), and back, through a frame object: no instruction
 * moves bits between the register files of a ColdFire FPU. */
static bool m68k_fpr_to_words(m68k_lower_t *lower, anvil_mir_vreg_t value, anvil_mir_vreg_t *hi, anvil_mir_vreg_t *lo)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->base.mir, value);
    if (!info)
        return false;
    bool wide = info->size_bits > 32;
    anvil_mir_vreg_t object = anvil_agg_frame_object(lower->base.mir, wide ? 2 * M68K_WORD_BYTES : M68K_WORD_BYTES, M68K_WORD_BYTES, anvil_m68k_agg_target);
    anvil_mir_vreg_t store[] = {value, object};
    if (object == ANVIL_MIR_NO_VREG || !anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store, 2, 0))
        return false;
    *hi = m68k_add_word(lower, false);
    *lo = wide ? m68k_add_word(lower, false) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t load[] = {object};
    return *hi != ANVIL_MIR_NO_VREG && anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_LOAD, *hi, load, 1, 0) &&
           (!wide || (*lo != ANVIL_MIR_NO_VREG && anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_LOAD, *lo, load, 1, M68K_WORD_BYTES)));
}

static bool m68k_words_to_fpr(m68k_lower_t *lower, anvil_mir_vreg_t hi, anvil_mir_vreg_t lo, anvil_mir_vreg_t value)
{
    bool wide = lo != ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t object = anvil_agg_frame_object(lower->base.mir, wide ? 2 * M68K_WORD_BYTES : M68K_WORD_BYTES, M68K_WORD_BYTES, anvil_m68k_agg_target);
    anvil_mir_vreg_t store_hi[] = {hi, object}, store_lo[] = {lo, object}, load[] = {object};
    return object != ANVIL_MIR_NO_VREG && anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_hi, 2, 0) &&
           (!wide || anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_lo, 2, M68K_WORD_BYTES)) &&
           anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_LOAD, value, load, 1, 0);
}

static bool m68k_incoming(m68k_lower_t *lower, anvil_mir_vreg_t value, int64_t offset)
{
    return anvil_mir_add_instr_imm(lower->base.mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, offset);
}

static bool lower_params(m68k_lower_t *lower)
{
    anvil_mir_func_t *mir = lower->base.mir;
    int64_t stack_offset = 0;
    for (size_t i = 0; i < lower->base.func->num_params; i++) {
        anvil_value_t *param = lower->base.func->params[i];
        if (!param)
            return false;
        anvil_param_attr_t attr = anvil_type_func_param_attr(lower->base.func->type, i);
        if (attr != ANVIL_PARAM_PLAIN) {
            m68k_agg_plan_t plan;
            if (!anvil_m68k_classify_aggregate(param->type->data.pointee, attr == ANVIL_PARAM_SRET, lower->features, &plan))
                return false;
            if (attr == ANVIL_PARAM_SRET && plan.placement == M68K_AGG_INDIRECT) {
                /* The hidden result pointer arrives in a1. */
                anvil_mir_vreg_t incoming = m68k_fixed_vreg(lower, ANVIL_MIR_REG_GPR, 32, false, M68K_A1);
                anvil_mir_vreg_t local = m68k_add_word(lower, false);
                if (incoming == ANVIL_MIR_NO_VREG || local == ANVIL_MIR_NO_VREG || !anvil_mir_set_live_in(mir, incoming, true) ||
                    !m68k_copy(mir, local, incoming) || !anvil_lower_vreg_put(&lower->base.values, param, local))
                    return false;
                lower->sret_pointer = local;
                continue;
            }
            /* The callee's own copy of a stack argument, or the local
             * result object RET loads into the result registers. */
            anvil_mir_vreg_t object = anvil_agg_frame_object(mir, plan.size, plan.align, anvil_m68k_agg_target);
            if (object == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, object))
                return false;
            if (attr == ANVIL_PARAM_SRET) {
                lower->sret_in_regs = true;
                lower->sret_plan = plan;
                lower->sret_object = object;
                continue;
            }
            for (size_t offset = 0; offset < plan.size; offset += M68K_WORD_BYTES) {
                anvil_agg_part_t chunk = anvil_m68k_image_word(plan.size, offset);
                anvil_mir_vreg_t value = m68k_add_word(lower, false);
                if (value == ANVIL_MIR_NO_VREG || !m68k_incoming(lower, value, stack_offset + (int64_t)offset) ||
                    !anvil_agg_store_part(mir, &chunk, value, object, anvil_m68k_agg_target))
                    return false;
            }
            stack_offset += anvil_m68k_stack_bytes(plan.size);
            continue;
        }

        if (m68k_needs_pair(lower, param->type)) {
            bool is_unsigned = m68k_pair_unsigned(param->type);
            anvil_mir_vreg_t hi = m68k_add_word(lower, !is_unsigned), lo = m68k_add_word(lower, false);
            if (hi == ANVIL_MIR_NO_VREG || lo == ANVIL_MIR_NO_VREG || !m68k_incoming(lower, hi, stack_offset) || !m68k_incoming(lower, lo, stack_offset + M68K_WORD_BYTES) ||
                !anvil_lower_pair_put(&lower->base.pairs, param, hi, lo, is_unsigned))
                return false;
            stack_offset += 2 * M68K_WORD_BYTES;
            continue;
        }

        anvil_mir_vreg_t local = m68k_add_vreg_for_type(lower, param->type);
        if (local == ANVIL_MIR_NO_VREG)
            return false;
        /* A value narrower than its word sits at the word's end. */
        int64_t size = (int64_t)anvil_type_size(param->type);
        int64_t at = !anvil_type_is_floating(param->type) && size > 0 && size < M68K_WORD_BYTES ? stack_offset + M68K_WORD_BYTES - size : stack_offset;
        if (!m68k_incoming(lower, local, at) || !anvil_lower_vreg_put(&lower->base.values, param, local))
            return false;
        stack_offset += anvil_m68k_stack_slot_size(param->type);
    }
    lower->base.incoming_stack_bytes = stack_offset;
    return true;
}

/* An argument word (or a double) at `offset` in the outgoing area. */
static bool m68k_stack_arg(m68k_lower_t *lower, anvil_mir_vreg_t value, int64_t offset)
{
    anvil_mir_vreg_t uses[] = {value};
    return anvil_mir_add_instr_imm_uses(lower->base.mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, uses, 1, offset);
}

/* The call's results: `result` (pair hi:lo, one value in lo, or a
 * floating value in lo) from d0[:d1], a0 (`pointer`) or fp0. */
static bool m68k_call_results(m68k_lower_t *lower, anvil_mir_vreg_t *call_def, bool pointer, anvil_wide_pair_t result)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, result.lo);
    if (!info)
        return false;
    if (info->reg_class == ANVIL_MIR_REG_FPR && anvil_m68k_fp_result_in_fpr(lower->features)) {
        *call_def = m68k_fixed_vreg(lower, ANVIL_MIR_REG_FPR, info->size_bits, false, 0);
        return *call_def != ANVIL_MIR_NO_VREG;
    }
    int reg = pointer ? M68K_A0 : M68K_D0;
    uint16_t bits = info->reg_class == ANVIL_MIR_REG_FPR ? 32 : info->size_bits;
    *call_def = m68k_fixed_vreg(lower, ANVIL_MIR_REG_GPR, result.hi != ANVIL_MIR_NO_VREG ? 32 : bits, info->is_signed, reg);
    return *call_def != ANVIL_MIR_NO_VREG;
}

/* After the call: the result registers into `result`. */
static bool m68k_take_results(m68k_lower_t *lower, anvil_mir_vreg_t call_def, anvil_wide_pair_t result)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, result.lo);
    if (!info)
        return false;
    bool fp_in_words = info->reg_class == ANVIL_MIR_REG_FPR && !anvil_m68k_fp_result_in_fpr(lower->features);
    bool two_words = result.hi != ANVIL_MIR_NO_VREG || (fp_in_words && info->size_bits > 32);
    anvil_mir_vreg_t second = ANVIL_MIR_NO_VREG;
    if (two_words) {
        second = m68k_fixed_vreg(lower, ANVIL_MIR_REG_GPR, 32, false, M68K_D1);
        if (second == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr(mir, ANVIL_MIR_OP_CALL_RESULT, second, NULL, 0))
            return false;
    }
    if (fp_in_words) {
        anvil_mir_vreg_t hi = m68k_add_word(lower, false), lo = two_words ? m68k_add_word(lower, false) : ANVIL_MIR_NO_VREG;
        return hi != ANVIL_MIR_NO_VREG && m68k_copy(mir, hi, call_def) && (!two_words || (lo != ANVIL_MIR_NO_VREG && m68k_copy(mir, lo, second))) &&
               m68k_words_to_fpr(lower, hi, lo, result.lo);
    }
    if (result.hi != ANVIL_MIR_NO_VREG)
        return m68k_copy(mir, result.hi, call_def) && m68k_copy(mir, result.lo, second);
    return m68k_copy(mir, result.lo, call_def);
}

/* Run-time helpers (64-bit arithmetic, conversions), called by the C
 * convention: arguments in the outgoing area, 64-bit ones high word
 * first. */
static bool m68k_wide_call_helper(void *ctx, const char *name, const anvil_wide_pair_t *args, size_t num_args, anvil_wide_pair_t result)
{
    m68k_lower_t *lower = ctx;
    int64_t offset = 0;
    for (size_t i = 0; i < num_args; i++) {
        anvil_mir_vreg_t words[2] = {args[i].hi, args[i].lo};
        for (size_t w = 0; w < 2; w++) {
            if (words[w] == ANVIL_MIR_NO_VREG)
                continue;
            const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->base.mir, words[w]);
            if (!info || !m68k_stack_arg(lower, words[w], offset))
                return false;
            offset += info->reg_class == ANVIL_MIR_REG_FPR && info->size_bits > 32 ? 2 * M68K_WORD_BYTES : M68K_WORD_BYTES;
        }
    }
    if (result.lo == ANVIL_MIR_NO_VREG)
        return anvil_mir_add_call(lower->base.mir, ANVIL_MIR_NO_VREG, NULL, 0, name, ANVIL_CC_SYSV, false, 0) && anvil_ir_mark_helper_call(&lower->base);
    anvil_mir_vreg_t call_def;
    return m68k_call_results(lower, &call_def, false, result) && anvil_mir_add_call(lower->base.mir, call_def, NULL, 0, name, ANVIL_CC_SYSV, false, 0) &&
           anvil_ir_mark_helper_call(&lower->base) && m68k_take_results(lower, call_def, result);
}

/* RET of `first` (d0 or fp0) after RET_VALUE_PART of `second` (d1) when
 * given; both copies come before the pair, which stays adjacent. */
static bool m68k_add_ret_values(m68k_lower_t *lower, anvil_mir_vreg_t first, anvil_mir_vreg_t second)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, first);
    if (!info)
        return false;
    if (info->reg_class == ANVIL_MIR_REG_FPR && !anvil_m68k_fp_result_in_fpr(lower->features)) {
        anvil_mir_vreg_t hi, lo;
        if (!m68k_fpr_to_words(lower, first, &hi, &lo))
            return false;
        first = hi;
        second = lo;
    }
    const anvil_mir_vreg_info_t *first_info = anvil_mir_get_vreg_info(mir, first);
    int reg = first_info && first_info->reg_class == ANVIL_MIR_REG_FPR ? 0 : M68K_D0;
    anvil_mir_vreg_t first_ret = m68k_in_reg(lower, first, reg);
    anvil_mir_vreg_t second_ret = second != ANVIL_MIR_NO_VREG ? m68k_in_reg(lower, second, M68K_D1) : ANVIL_MIR_NO_VREG;
    if (first_ret == ANVIL_MIR_NO_VREG || (second != ANVIL_MIR_NO_VREG && second_ret == ANVIL_MIR_NO_VREG))
        return false;
    if (second_ret != ANVIL_MIR_NO_VREG && !anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET_VALUE_PART, ANVIL_MIR_NO_VREG, &second_ret, 1))
        return false;
    return anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &first_ret, 1);
}

/* An object of the caller's that a by-value transfer reads or writes in
 * words: itself, or where the CPU faults on a word access at an odd address
 * (68000, 68010, CPU32) and the object may sit at one, a frame object (at
 * least 4-aligned, anvil_agg_frame_object) the bytes are copied through. */
static bool m68k_needs_aligned_copy(const m68k_lower_t *lower, const m68k_agg_plan_t *plan)
{
    return plan->align < lower->aligned_access_bytes;
}

static anvil_mir_vreg_t m68k_aligned_copy(m68k_lower_t *lower, const m68k_agg_plan_t *plan)
{
    return anvil_agg_frame_object(lower->base.mir, plan->size, plan->align, anvil_m68k_agg_target);
}

static bool add_return(m68k_lower_t *lower, anvil_value_t *value)
{
    if (!value && lower->sret_in_regs) {
        const m68k_agg_plan_t *plan = &lower->sret_plan;
        anvil_mir_vreg_t parts[2] = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG};
        for (unsigned part = 0; part < plan->num_parts; part++) {
            parts[part] = anvil_agg_load_part(lower->base.mir, &plan->parts[part], lower->sret_object, anvil_m68k_agg_target);
            if (parts[part] == ANVIL_MIR_NO_VREG)
                return false;
        }
        return m68k_add_ret_values(lower, parts[0], parts[1]);
    }
    if (!value) {
        /* The hidden result pointer comes back (in a0 and d0). */
        if (lower->sret_pointer != ANVIL_MIR_NO_VREG)
            return m68k_add_ret_values(lower, lower->sret_pointer, ANVIL_MIR_NO_VREG);
        return anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    }
    if (m68k_needs_pair(lower, value->type)) {
        anvil_wide_pair_t pair;
        return anvil_ir_value_pair(&lower->base, value, &pair) && m68k_add_ret_values(lower, pair.hi, pair.lo);
    }
    anvil_mir_vreg_t lowered = anvil_ir_lower_value(&lower->base, value);
    return lowered != ANVIL_MIR_NO_VREG && m68k_add_ret_values(lower, lowered, ANVIL_MIR_NO_VREG);
}

static bool lower_call(m68k_lower_t *lower, anvil_instr_t *instr)
{
    anvil_mir_func_t *mir = lower->base.mir;
    if (instr->num_operands == 0)
        return false;
    anvil_value_t *callee = instr->operands[0];
    anvil_type_t *fn_type = anvil_sem_callee_func_type(callee);
    if (!fn_type)
        return false;
    bool direct = anvil_ir_call_is_direct(callee);
    const char *symbol = direct ? anvil_ir_call_symbol(callee) : NULL;
    if (direct && !symbol)
        return false;
    const anvil_instr_t *sibling_exit = anvil_ir_sibling_exit(&lower->base, instr);
    size_t first_instr = anvil_mir_num_instrs(mir);

    /* At most the target and the hidden result pointer. */
    anvil_mir_vreg_t call_uses[2];
    size_t num_uses = 0;
    if (!direct) {
        anvil_mir_vreg_t target = anvil_ir_lower_value(&lower->base, callee);
        if (target == ANVIL_MIR_NO_VREG)
            return false;
        call_uses[num_uses++] = target;
    }

    size_t num_args = instr->num_operands - 1;
    int64_t offset = 0;
    bool sret_in_regs = false;
    m68k_agg_plan_t sret_plan;
    anvil_mir_vreg_t sret_object = ANVIL_MIR_NO_VREG, sret_pointer = ANVIL_MIR_NO_VREG;
    for (size_t i = 0; i < num_args; i++) {
        anvil_value_t *arg = instr->operands[i + 1];
        if (m68k_needs_pair(lower, arg->type)) {
            anvil_wide_pair_t pair;
            if (!anvil_ir_value_pair(&lower->base, arg, &pair) || !m68k_stack_arg(lower, pair.hi, offset) || !m68k_stack_arg(lower, pair.lo, offset + M68K_WORD_BYTES))
                return false;
            offset += 2 * M68K_WORD_BYTES;
            continue;
        }
        anvil_mir_vreg_t src = anvil_ir_lower_value(&lower->base, arg);
        if (src == ANVIL_MIR_NO_VREG)
            return false;
        anvil_param_attr_t attr = anvil_call_arg_attr(instr, fn_type, i);
        if (attr != ANVIL_PARAM_PLAIN) {
            m68k_agg_plan_t plan;
            if (!anvil_m68k_classify_aggregate(arg->type->data.pointee, attr == ANVIL_PARAM_SRET, lower->features, &plan))
                return false;
            if (plan.placement == M68K_AGG_REGS) {
                sret_in_regs = true;
                sret_plan = plan;
                sret_object = src;
                continue;
            }
            if (plan.placement == M68K_AGG_INDIRECT) {
                sret_pointer = src;
                continue;
            }
            if (m68k_needs_aligned_copy(lower, &plan)) {
                anvil_mir_vreg_t copy = m68k_aligned_copy(lower, &plan);
                if (copy == ANVIL_MIR_NO_VREG || !anvil_agg_copy_aligned(mir, src, copy, plan.size, plan.align, anvil_m68k_agg_target))
                    return false;
                src = copy;
            }
            for (size_t part = 0; part < plan.size; part += M68K_WORD_BYTES) {
                anvil_agg_part_t chunk = anvil_m68k_image_word(plan.size, part);
                anvil_mir_vreg_t value = anvil_agg_load_part(mir, &chunk, src, anvil_m68k_agg_target);
                if (value == ANVIL_MIR_NO_VREG || !m68k_stack_arg(lower, value, offset + (int64_t)part))
                    return false;
            }
            offset += anvil_m68k_stack_bytes(plan.size);
            continue;
        }
        /* A narrow integer travels extended to its word. */
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, src);
        if (info && info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits < 32) {
            src = anvil_mir_extend_gpr(mir, src, 32, arg->type->is_signed);
            if (src == ANVIL_MIR_NO_VREG)
                return false;
        }
        if (!m68k_stack_arg(lower, src, offset))
            return false;
        offset += anvil_m68k_stack_slot_size(arg->type);
    }
    if (sret_pointer != ANVIL_MIR_NO_VREG) {
        sret_pointer = m68k_in_reg(lower, sret_pointer, M68K_A1);
        if (sret_pointer == ANVIL_MIR_NO_VREG)
            return false;
        call_uses[num_uses++] = sret_pointer;
    }

    /* A sibling call: its stack arguments go where this function's own
     * arrived, and the callee leaves its result where this function
     * returns it; the printer moves an indirect target into a1, which the
     * epilogue keeps. */
    if (sibling_exit && anvil_ir_sibling_args_fit(&lower->base, first_instr, 0))
        return anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, call_uses, num_uses, symbol, instr->call_cc, false, 0) &&
               (!symbol || anvil_ir_mark_symbol(&lower->base, callee)) && anvil_ir_finish_sibling_call(&lower->base, sibling_exit, first_instr, false, 0);

    anvil_type_t *result_type = instr->result ? instr->result->type : NULL;
    anvil_wide_pair_t result = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG};
    bool has_result = false;
    if (sret_in_regs) {
        if (sret_plan.parts[0].fp) {
            result.lo = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_FPR, anvil_agg_part_bits(&sret_plan.parts[0], anvil_m68k_agg_target), false);
        } else {
            result.lo = m68k_add_word(lower, false);
            if (sret_plan.num_parts == 2) {
                result.hi = result.lo;
                result.lo = m68k_add_word(lower, false);
            }
        }
        has_result = result.lo != ANVIL_MIR_NO_VREG;
        if (!has_result)
            return false;
    } else if (result_type && !anvil_type_is_void(result_type)) {
        if (m68k_needs_pair(lower, result_type)) {
            bool is_unsigned = m68k_pair_unsigned(result_type);
            result.hi = m68k_add_word(lower, !is_unsigned);
            result.lo = m68k_add_word(lower, false);
        } else {
            result.lo = m68k_add_vreg_for_type(lower, result_type);
        }
        has_result = true;
        if (result.lo == ANVIL_MIR_NO_VREG || (m68k_needs_pair(lower, result_type) && result.hi == ANVIL_MIR_NO_VREG))
            return false;
    }

    anvil_mir_vreg_t call_def = ANVIL_MIR_NO_VREG;
    if (has_result && !m68k_call_results(lower, &call_def, !sret_in_regs && anvil_type_is_pointer(result_type), result))
        return false;
    if (!anvil_mir_add_call(mir, call_def, call_uses, num_uses, symbol, instr->call_cc, false, 0) || (symbol && !anvil_ir_mark_symbol(&lower->base, callee)))
        return false;
    if (has_result && !m68k_take_results(lower, call_def, result))
        return false;

    if (sret_in_regs) {
        anvil_mir_vreg_t parts[2] = {result.hi != ANVIL_MIR_NO_VREG ? result.hi : result.lo, result.hi != ANVIL_MIR_NO_VREG ? result.lo : ANVIL_MIR_NO_VREG};
        anvil_mir_vreg_t object = m68k_needs_aligned_copy(lower, &sret_plan) ? m68k_aligned_copy(lower, &sret_plan) : sret_object;
        if (object == ANVIL_MIR_NO_VREG)
            return false;
        for (unsigned part = 0; part < sret_plan.num_parts; part++)
            if (!anvil_agg_store_part(mir, &sret_plan.parts[part], parts[part], object, anvil_m68k_agg_target))
                return false;
        return object == sret_object || anvil_agg_copy_aligned(mir, object, sret_object, sret_plan.size, sret_plan.align, anvil_m68k_agg_target);
    }
    if (!has_result)
        return true;
    if (result.hi != ANVIL_MIR_NO_VREG)
        return anvil_lower_pair_put(&lower->base.pairs, instr->result, result.hi, result.lo, m68k_pair_unsigned(result_type));
    return anvil_lower_vreg_put(&lower->base.values, instr->result, result.lo);
}

static anvil_mir_vreg_t m68k_word_constant(m68k_lower_t *lower, int64_t value)
{
    anvil_mir_vreg_t word = m68k_add_word(lower, true);
    return word != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(lower->base.mir, ANVIL_MIR_OP_MOV, word, value) ? word : ANVIL_MIR_NO_VREG;
}

/* 64-bit atomics by libatomic's routines, as GCC calls them on every model
 * (cas2 would need the 68020 to 68040).  The compare-exchange leaves the
 * value it found in the expected one, a frame object: the IR's result. */
static bool lower_wide_atomic(m68k_lower_t *lower, anvil_instr_t *instr)
{
    const anvil_runtime_helpers_t *helpers = lower->abi->runtime_helpers;
    anvil_wide_pair_t args[6], result = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG};
    size_t count = 0;
    args[count++] = (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, anvil_ir_lower_value(&lower->base, instr->operands[0])};
    anvil_mir_vreg_t expected = ANVIL_MIR_NO_VREG;
    const char *name = NULL;
    switch (instr->op) {
    case ANVIL_OP_ATOMIC_LOAD:
        name = helpers->atomic_load8;
        break;
    case ANVIL_OP_ATOMIC_STORE:
        name = helpers->atomic_store8;
        break;
    case ANVIL_OP_ATOMIC_RMW:
        name = (unsigned)instr->atomic.rmw < ANVIL_ATOMIC_RMW_COUNT ? helpers->atomic_rmw8[instr->atomic.rmw] : NULL;
        break;
    case ANVIL_OP_ATOMIC_CMPXCHG: {
        anvil_wide_pair_t old;
        expected = anvil_agg_frame_object(lower->base.mir, 2 * M68K_WORD_BYTES, M68K_WORD_BYTES, anvil_m68k_agg_target);
        if (expected == ANVIL_MIR_NO_VREG || !anvil_ir_value_pair(&lower->base, instr->operands[1], &old))
            return false;
        anvil_mir_vreg_t store_hi[] = {old.hi, expected}, store_lo[] = {old.lo, expected};
        if (!anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_hi, 2, 0) ||
            !anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_lo, 2, M68K_WORD_BYTES))
            return false;
        args[count++] = (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, expected};
        name = helpers->atomic_cmpxchg8;
        break;
    }
    default:
        return false;
    }
    if (!name || args[0].lo == ANVIL_MIR_NO_VREG)
        return false;
    size_t value_operand = instr->op == ANVIL_OP_ATOMIC_CMPXCHG ? 2 : 1;
    if (instr->op != ANVIL_OP_ATOMIC_LOAD && !anvil_ir_value_pair(&lower->base, instr->operands[value_operand], &args[count++]))
        return false;
    args[count++] = (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, m68k_word_constant(lower, anvil_runtime_atomic_order(instr->atomic.order))};
    if (instr->op == ANVIL_OP_ATOMIC_CMPXCHG)
        args[count++] = (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, m68k_word_constant(lower, anvil_runtime_atomic_order(instr->atomic.failure_order))};
    for (size_t arg = 0; arg < count; arg++)
        if (args[arg].lo == ANVIL_MIR_NO_VREG)
            return false;
    /* A store's result is void. */
    bool has_result = instr->op != ANVIL_OP_ATOMIC_STORE && instr->result;
    bool is_unsigned = has_result && m68k_pair_unsigned(instr->result->type);
    if (instr->op == ANVIL_OP_ATOMIC_CMPXCHG)
        result.lo = m68k_add_word(lower, false);
    else if (has_result)
        result = (anvil_wide_pair_t){m68k_add_word(lower, !is_unsigned), m68k_add_word(lower, false)};
    if (has_result && result.lo == ANVIL_MIR_NO_VREG)
        return false;
    if (!m68k_wide_call_helper(lower, name, args, count, result))
        return false;
    if (instr->op == ANVIL_OP_ATOMIC_CMPXCHG) {
        anvil_mir_vreg_t load[] = {expected};
        result = (anvil_wide_pair_t){m68k_add_word(lower, !is_unsigned), m68k_add_word(lower, false)};
        if (result.hi == ANVIL_MIR_NO_VREG || result.lo == ANVIL_MIR_NO_VREG || !anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_LOAD, result.hi, load, 1, 0) ||
            !anvil_ir_add_access(&lower->base, ANVIL_MIR_OP_LOAD, result.lo, load, 1, M68K_WORD_BYTES))
            return false;
    }
    return !has_result || anvil_lower_pair_put(&lower->base.pairs, instr->result, result.hi, result.lo, is_unsigned);
}

/* Atomic operations: loads, stores and fences everywhere (one aligned
 * access; the family has no multiprocessor memory model to order), the
 * read-modify-writes and the compare-exchange in cas where the CPU has it,
 * else by the run-time library's routines; 64-bit ones by libatomic's. */
static bool lower_atomic(m68k_lower_t *lower, anvil_instr_t *instr)
{
    anvil_mir_vreg_t uses[3];
    if (instr->num_operands > 3)
        return false;
    bool wide = instr->result && m68k_needs_pair(lower, instr->result->type);
    for (size_t operand = 0; operand < instr->num_operands; operand++)
        wide |= m68k_needs_pair(lower, instr->operands[operand]->type);
    if (wide)
        return lower_wide_atomic(lower, instr);
    for (size_t operand = 0; operand < instr->num_operands; operand++) {
        uses[operand] = anvil_ir_lower_value(&lower->base, instr->operands[operand]);
        if (uses[operand] == ANVIL_MIR_NO_VREG)
            return false;
    }
    anvil_mir_vreg_t def = instr->result ? m68k_add_vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
    if (instr->result && def == ANVIL_MIR_NO_VREG)
        return false;
    bool calls = (instr->op == ANVIL_OP_ATOMIC_RMW || instr->op == ANVIL_OP_ATOMIC_CMPXCHG) && !(lower->features & ANVIL_FEATURE_M68K_CAS);
    if (!calls) {
        if (!anvil_mir_add_atomic(lower->base.mir, instr->op, def, uses, instr->num_operands, &instr->atomic))
            return false;
    } else {
        /* The routine takes the pointer and the values extended to words; its width is the value's. */
        if (instr->num_operands < 2)
            return false;
        size_t bytes = anvil_type_size(instr->operands[1]->type);
        size_t width = bytes <= 1 ? 0 : bytes <= 2 ? 1 : 2;
        const anvil_runtime_helpers_t *helpers = lower->abi->runtime_helpers;
        if (instr->op == ANVIL_OP_ATOMIC_RMW && (unsigned)instr->atomic.rmw >= ANVIL_ATOMIC_RMW_COUNT)
            return false;
        const char *name = instr->op == ANVIL_OP_ATOMIC_CMPXCHG ? helpers->atomic_cmpxchg[width] : helpers->atomic_rmw[instr->atomic.rmw][width];
        anvil_wide_pair_t args[3];
        for (size_t operand = 0; operand < instr->num_operands; operand++) {
            anvil_mir_vreg_t word = uses[operand];
            const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->base.mir, word);
            if (info && info->size_bits < 32)
                word = anvil_mir_extend_gpr(lower->base.mir, word, 32, info->is_signed);
            if (word == ANVIL_MIR_NO_VREG)
                return false;
            args[operand] = (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, word};
        }
        if (!m68k_wide_call_helper(lower, name, args, instr->num_operands, (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, def}))
            return false;
    }
    return !instr->result || anvil_lower_vreg_put(&lower->base.values, instr->result, def);
}

static bool target_instr(anvil_ir_lower_t *base, anvil_instr_t *instr)
{
    m68k_lower_t *lower = (m68k_lower_t *)base;
    switch (instr->op) {
    case ANVIL_OP_VA_START: {
        /* The first unnamed argument follows the named ones. */
        anvil_mir_vreg_t def = instr->result ? m68k_add_vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
        return def != ANVIL_MIR_NO_VREG && lower->base.func->type->data.func.variadic &&
               anvil_mir_add_instr_imm(lower->base.mir, ANVIL_MIR_OP_VA_START, def, lower->base.incoming_stack_bytes) &&
               anvil_lower_vreg_put(&lower->base.values, instr->result, def);
    }
    case ANVIL_OP_CALL:
        return lower_call(lower, instr);
    case ANVIL_OP_RET:
        if (instr->num_operands == 0)
            return add_return(lower, NULL);
        return instr->num_operands == 1 && add_return(lower, instr->operands[0]);
    case ANVIL_OP_ATOMIC_LOAD:
    case ANVIL_OP_ATOMIC_STORE:
    case ANVIL_OP_ATOMIC_RMW:
    case ANVIL_OP_ATOMIC_CMPXCHG:
    case ANVIL_OP_ATOMIC_FENCE:
        return lower_atomic(lower, instr);
    default:
        return false;
    }
}

static anvil_mir_vreg_t ir_vreg_for_type(anvil_ir_lower_t *base, anvil_type_t *type)
{
    return m68k_add_vreg_for_type((m68k_lower_t *)base, type);
}

static bool ir_lower_params(anvil_ir_lower_t *base)
{
    return lower_params((m68k_lower_t *)base);
}

static bool ir_pair_type(const anvil_ir_lower_t *base, anvil_type_t *type)
{
    return m68k_needs_pair((const m68k_lower_t *)base, type);
}

/* (d16,An): a 16-bit signed displacement on every model. */
static bool ir_displacement_fits(const anvil_ir_lower_t *base, int64_t displacement, size_t access_bytes)
{
    (void)base;
    (void)access_bytes;
    return anvil_mir_isel_fits_int16(displacement);
}

anvil_mir_func_t *anvil_m68k_lower_func_to_mir(anvil_func_t *func)
{
    if (!func || func->is_declaration || !func->type || func->type->kind != ANVIL_TYPE_FUNC)
        return NULL;
    m68k_lower_t lower;
    memset(&lower, 0, sizeof(lower));
    lower.abi = &anvil_m68k_sysv_abi;
    lower.features = anvil_ctx_get_cpu_features(func->owner_ctx);
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(func->owner_ctx);
    if (!arch)
        arch = anvil_arch_get_info(ANVIL_ARCH_M68K);
    lower.aligned_access_bytes = arch->aligned_access_bytes;
    lower.base.func = func;
    lower.base.vreg_for_type = ir_vreg_for_type;
    lower.base.lower_params = ir_lower_params;
    lower.base.target_instr = target_instr;
    lower.base.displacement_fits = ir_displacement_fits;
    lower.base.pointer_bits = 32;
    lower.base.stack_alignment = lower.abi->stack_alignment;
    lower.base.narrowest_operation_bits = 32;
    lower.base.pair_type = ir_pair_type;
    lower.base.wide = (anvil_wide_target_t){m68k_wide_call_helper, &lower, lower.abi->runtime_helpers};
    lower.base.soft_float = !anvil_m68k_has_fpu(lower.features);
    lower.sret_pointer = ANVIL_MIR_NO_VREG;
    lower.sret_object = ANVIL_MIR_NO_VREG;
    return anvil_ir_lower_function(&lower.base);
}
