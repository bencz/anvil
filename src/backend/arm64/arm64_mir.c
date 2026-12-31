/*
 * ANVIL - ARM64 lowering to target-independent MachineIR.
 *
 * ARM64 is the current reference backend for the shared MachineIR/regalloc
 * path. This file lowers source IR into MachineIR, models ABI register and
 * stack constraints, runs allocation/spill materialization, and emits ARM64
 * assembly from the allocated machine instructions.
 */

#include "../common/lower_map.h"
#include "../common/switch_lower.h"
#include "../common/rotate_mask.h"
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "arm64_internal.h"
#include "../common/mir_cond.h"
#include "../common/mir_isel.h"
#include "../common/print_flags.h"
#include "../common/narrow_mir.h"
#include "../common/mir_legal.h"
#include "../common/branch_reach.h"
#include "../common/gnu_data.h"
#include "../common/asm_addend.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Every instruction is 4 bytes; tbz/tbnz reach +-32 KiB (imm14 words),
 * b.cond and cbz/cbnz +-1 MiB (imm19 words). */
enum { ARM64_INSTRUCTION_BYTES = 4, ARM64_BIT_BRANCH_RANGE = 32 * 1024, ARM64_CONDITIONAL_BRANCH_RANGE = 1024 * 1024 };
/* The frame pointer's DWARF number (AADWARF64: x0 to x30 are 0 to 30). */
enum { ARM64_DWARF_X29 = 29 };

typedef struct {
    anvil_ir_lower_t base;
    const arm64_abi_desc_t *abi;
    /* Argument state after the named parameters (va_start). */
    arm64_arg_state_t named_args;
    /* SRET result returned in registers: RET loads it from this object. */
    bool sret_in_regs;
    arm64_agg_plan_t sret_plan;
    anvil_mir_vreg_t sret_object;
    bool failed;
} arm64_mir_lower_t;

static bool arm64_type_is_fp(anvil_type_t *type)
{
    return type && (type->kind == ANVIL_TYPE_F32 || type->kind == ANVIL_TYPE_F64);
}

static bool arm64_type_is_signed(anvil_type_t *type)
{
    return type && type->is_signed && !arm64_type_is_fp(type);
}

static anvil_mir_reg_class_t arm64_reg_class_for_type(anvil_type_t *type)
{
    return arm64_type_is_fp(type) || (type && type->kind == ANVIL_TYPE_VECTOR) ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR;
}

static uint16_t arm64_bits_for_type(anvil_type_t *type)
{
    if (!type) return 64;
    if (type->kind == ANVIL_TYPE_PTR) return 64;

    size_t size = anvil_type_size(type);
    if (size == 0) return 64;
    if (size > UINT16_MAX / 8) return 64;
    return (uint16_t)(size * 8);
}

static anvil_mir_vreg_t arm64_add_vreg_for_type(arm64_mir_lower_t *lower,
                                                anvil_type_t *type)
{
    /* Vectors only where the CPU has the SIMD unit for them (NEON). */
    if (type && type->kind == ANVIL_TYPE_VECTOR && !anvil_vector_operation_cost(lower->base.func->owner_ctx, ANVIL_OP_LOAD, type))
        return ANVIL_MIR_NO_VREG;
    return anvil_mir_add_vreg_typed(lower->base.mir,
                                    arm64_reg_class_for_type(type),
                                    arm64_bits_for_type(type),
                                    arm64_type_is_signed(type));
}

/* ------------------------------------------------------------------
 * Argument passing.  Where each argument goes is the ABI descriptor's
 * decision (abi/aapcs64.c); this code only moves values there.
 * ------------------------------------------------------------------ */

static anvil_mir_vreg_t agg_part_vreg(arm64_mir_lower_t *lower, const anvil_agg_part_t *part)
{
    return anvil_mir_add_vreg_typed(lower->base.mir, part->fp ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR,
                                    anvil_agg_part_bits(part, arm64_agg_target), false);
}

/* An incoming argument as an ordinary virtual register; one in a register
 * arrives extended to `extended_bits` by its signedness (0: not). */
static anvil_mir_vreg_t lower_incoming_value(arm64_mir_lower_t *lower, arm64_arg_loc_t loc,
                                             anvil_mir_reg_class_t cls, uint16_t bits, bool is_signed, uint16_t extended_bits)
{
    anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(lower->base.mir, cls, bits, is_signed);
    if (value == ANVIL_MIR_NO_VREG)
        return ANVIL_MIR_NO_VREG;
    if (loc.reg < 0)
        return anvil_mir_add_instr_imm(lower->base.mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, loc.offset)
            ? value : ANVIL_MIR_NO_VREG;

    anvil_mir_vreg_t incoming = anvil_mir_add_vreg_typed(lower->base.mir, cls, bits, is_signed);
    anvil_mir_vreg_t uses[] = { incoming };
    if (incoming == ANVIL_MIR_NO_VREG ||
        !anvil_mir_set_fixed_reg(lower->base.mir, incoming, loc.reg) ||
        !anvil_mir_set_live_in(lower->base.mir, incoming, true) ||
        (extended_bits && !anvil_mir_set_vreg_extended(lower->base.mir, incoming, extended_bits, is_signed)) ||
        !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, value, uses, 1))
        return ANVIL_MIR_NO_VREG;
    return value;
}

/* Places one outgoing value in its argument register (appended to `uses`)
 * or stack slot. */
static bool lower_outgoing_value(arm64_mir_lower_t *lower, arm64_arg_loc_t loc, anvil_mir_vreg_t value,
                                 anvil_mir_vreg_t *uses, size_t *num_uses)
{
    if (loc.reg < 0) {
        anvil_mir_vreg_t stack_use[] = { value };
        return anvil_mir_add_instr_imm_uses(lower->base.mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG,
                                            stack_use, 1, loc.offset);
    }
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->base.mir, value);
    if (!info)
        return false;
    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_typed(lower->base.mir, info->reg_class, info->size_bits, info->is_signed);
    anvil_mir_vreg_t copy_uses[] = { value };
    if (fixed == ANVIL_MIR_NO_VREG ||
        !anvil_mir_set_fixed_reg(lower->base.mir, fixed, loc.reg) ||
        !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, fixed, copy_uses, 1))
        return false;
    uses[(*num_uses)++] = fixed;
    return true;
}

/* The object of BYVAL `param`: the callee's own copy, filled from the
 * argument registers or the caller's stack argument area, or the caller's
 * stack copy read in place. */
static anvil_mir_vreg_t lower_incoming_aggregate(arm64_mir_lower_t *lower, const arm64_agg_plan_t *plan, const anvil_value_t *param,
                                                 arm64_arg_state_t *state)
{
    arm64_arg_loc_t loc = lower->abi->assign_aggregate(lower->abi, state, plan, false);
    anvil_mir_vreg_t object = ANVIL_MIR_NO_VREG;
    if (loc.reg < 0 && !anvil_ir_byval_in_place(&lower->base, param, plan->size, plan->align, loc.offset, arm64_agg_target, &object))
        return ANVIL_MIR_NO_VREG;
    if (object != ANVIL_MIR_NO_VREG)
        return object;
    object = anvil_agg_frame_object(lower->base.mir, plan->size, plan->align, arm64_agg_target);
    if (object == ANVIL_MIR_NO_VREG)
        return ANVIL_MIR_NO_VREG;
    if (loc.reg >= 0) {
        for (unsigned part = 0; part < plan->num_parts; part++) {
            const anvil_agg_part_t *p = &plan->parts[part];
            arm64_arg_loc_t part_loc = { loc.reg + (int)part, 0 };
            anvil_mir_vreg_t value = lower_incoming_value(lower, part_loc, p->fp ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR,
                                                          anvil_agg_part_bits(p, arm64_agg_target), false, 0);
            if (value == ANVIL_MIR_NO_VREG || !anvil_agg_store_part(lower->base.mir, p, value, object, arm64_agg_target))
                return ANVIL_MIR_NO_VREG;
        }
        return object;
    }

    for (size_t offset = 0; offset < plan->size; offset += arm64_agg_target.word) {
        anvil_agg_part_t chunk = anvil_agg_chunk(plan->size, offset, arm64_agg_target);
        arm64_arg_loc_t chunk_loc = { -1, loc.offset + (int64_t)offset };
        anvil_mir_vreg_t value = lower_incoming_value(lower, chunk_loc, ANVIL_MIR_REG_GPR, 64, false, 0);
        if (value == ANVIL_MIR_NO_VREG || !anvil_agg_store_part(lower->base.mir, &chunk, value, object, arm64_agg_target))
            return ANVIL_MIR_NO_VREG;
    }
    return object;
}

/* Passes the object at `src` in argument registers or stack slots. */
static bool lower_outgoing_aggregate(arm64_mir_lower_t *lower, const arm64_agg_plan_t *plan,
                                     anvil_mir_vreg_t src, arm64_arg_state_t *state, bool unnamed,
                                     anvil_mir_vreg_t *uses, size_t *num_uses)
{
    arm64_arg_loc_t loc = lower->abi->assign_aggregate(lower->abi, state, plan, unnamed);
    if (loc.reg >= 0) {
        anvil_mir_vreg_t values[4];
        for (unsigned part = 0; part < plan->num_parts; part++) {
            values[part] = anvil_agg_load_part(lower->base.mir, &plan->parts[part], src, arm64_agg_target);
            if (values[part] == ANVIL_MIR_NO_VREG)
                return false;
        }
        for (unsigned part = 0; part < plan->num_parts; part++) {
            arm64_arg_loc_t part_loc = { loc.reg + (int)part, 0 };
            if (!lower_outgoing_value(lower, part_loc, values[part], uses, num_uses))
                return false;
        }
        return true;
    }

    for (size_t offset = 0; offset < plan->size; offset += arm64_agg_target.word) {
        anvil_agg_part_t chunk = anvil_agg_chunk(plan->size, offset, arm64_agg_target);
        anvil_mir_vreg_t value = anvil_agg_load_part(lower->base.mir, &chunk, src, arm64_agg_target);
        arm64_arg_loc_t chunk_loc = { -1, loc.offset + (int64_t)offset };
        if (value == ANVIL_MIR_NO_VREG || !lower_outgoing_value(lower, chunk_loc, value, uses, num_uses))
            return false;
    }
    return true;
}

static bool lower_params(arm64_mir_lower_t *lower)
{
    const arm64_abi_desc_t *abi = lower->abi;
    arm64_arg_state_t state = { 0, 0, 0 };


    for (size_t i = 0; i < lower->base.func->num_params; i++) {
        anvil_value_t *param = lower->base.func->params[i];
        if (!param) return false;

        anvil_param_attr_t attr = anvil_type_func_param_attr(lower->base.func->type, i);
        if (attr != ANVIL_PARAM_PLAIN) {
            arm64_agg_plan_t plan;
            if (!abi->classify_aggregate(param->type->data.pointee, attr == ANVIL_PARAM_SRET, &plan))
                return false;
            if (plan.placement == ARM64_AGG_REGS) {
                /* The argument's object, or the local result object RET
                 * loads into the return registers. */
                anvil_mir_vreg_t object = attr == ANVIL_PARAM_SRET ? anvil_agg_frame_object(lower->base.mir, plan.size, plan.align, arm64_agg_target)
                                                                   : lower_incoming_aggregate(lower, &plan, param, &state);
                if (object == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, object))
                    return false;
                if (attr == ANVIL_PARAM_SRET) {
                    lower->sret_in_regs = true;
                    lower->sret_plan = plan;
                    lower->sret_object = object;
                }
                continue;
            }
            if (attr == ANVIL_PARAM_SRET) {
                /* The result address has a register of its own. */
                arm64_arg_loc_t loc = { abi->indirect_result_reg, 0 };
                anvil_mir_vreg_t value = lower_incoming_value(lower, loc, ANVIL_MIR_REG_GPR, 64, false, 0);
                if (value == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, value))
                    return false;
                continue;
            }
            /* ARM64_AGG_REFERENCE is an ordinary pointer argument. */
        }

        arm64_arg_loc_t loc = abi->assign_scalar(abi, &state, arm64_type_is_fp(param->type),
                                                 (unsigned)anvil_type_size(param->type), false);
        /* The caller extended a narrower integer (as lower_call does). */
        unsigned extend_bits = lower->abi->arg_extend_bits;
        bool extended = !arm64_type_is_fp(param->type) && arm64_bits_for_type(param->type) < extend_bits;
        anvil_mir_vreg_t value = lower_incoming_value(lower, loc, arm64_reg_class_for_type(param->type), arm64_bits_for_type(param->type),
                                                      arm64_type_is_signed(param->type), extended ? (uint16_t)extend_bits : 0);
        if (value == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, value))
            return false;
    }

    lower->named_args = state;
    lower->base.incoming_stack_bytes = state.stack;
    return true;
}


static bool add_return_copy(arm64_mir_lower_t *lower, anvil_value_t *value)
{
    if (!value && lower->sret_in_regs) {
        const arm64_agg_plan_t *plan = &lower->sret_plan;
        anvil_mir_vreg_t loaded[4], fixed[4];
        for (unsigned part = 0; part < plan->num_parts; part++) {
            loaded[part] = anvil_agg_load_part(lower->base.mir, &plan->parts[part], lower->sret_object, arm64_agg_target);
            if (loaded[part] == ANVIL_MIR_NO_VREG)
                return false;
        }
        for (unsigned part = 0; part < plan->num_parts; part++) {
            anvil_mir_vreg_t uses[] = { loaded[part] };
            fixed[part] = agg_part_vreg(lower, &plan->parts[part]);
            if (fixed[part] == ANVIL_MIR_NO_VREG ||
                !anvil_mir_set_fixed_reg(lower->base.mir, fixed[part], (int)part) ||
                !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, fixed[part], uses, 1))
                return false;
        }
        /* RET names the first register; the others stay live up to it. */
        if (plan->num_parts > 1 &&
            !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG,
                                 &fixed[1], plan->num_parts - 1))
            return false;
        return anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, fixed, 1);
    }
    if (!value) {
        return anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_RET,
                                   ANVIL_MIR_NO_VREG, NULL, 0);
    }

    anvil_mir_vreg_t src = anvil_ir_lower_value(&lower->base, value);
    if (src == ANVIL_MIR_NO_VREG) return false;

    /* Some ABIs (Darwin) have the callee extend narrow integer results. */
    unsigned extend_bits = lower->abi->result_extend_bits;
    const anvil_mir_vreg_info_t *src_info = anvil_mir_get_vreg_info(lower->base.mir, src);
    bool extend = src_info && src_info->reg_class == ANVIL_MIR_REG_GPR && src_info->size_bits < extend_bits;
    if (extend) {
        src = anvil_mir_extend_gpr(lower->base.mir, src, (uint16_t)extend_bits, arm64_type_is_signed(value->type));
        if (src == ANVIL_MIR_NO_VREG) return false;
    }

    anvil_mir_vreg_t ret = extend ? anvil_mir_add_vreg_typed(lower->base.mir, ANVIL_MIR_REG_GPR, (uint16_t)extend_bits, false)
                                  : arm64_add_vreg_for_type(lower, value->type);
    if (ret == ANVIL_MIR_NO_VREG) return false;
    if (!anvil_mir_set_fixed_reg(lower->base.mir, ret, 0)) return false;

    anvil_mir_vreg_t uses[] = { src };
    if (!anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, ret, uses, 1)) {
        return false;
    }

    anvil_mir_vreg_t ret_uses[] = { ret };
    return anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_RET,
                               ANVIL_MIR_NO_VREG, ret_uses, 1);
}

static bool lower_call(arm64_mir_lower_t *lower, anvil_instr_t *instr)
{
    if (instr->num_operands == 0) return false;
    if (instr->call_cc != ANVIL_CC_SYSV) return false;

    anvil_value_t *callee = instr->operands[0];
    anvil_type_t *fn_type = anvil_sem_callee_func_type(callee);
    if (!fn_type) return false;

    bool direct_call = anvil_ir_call_is_direct(callee);
    const char *symbol = direct_call ? anvil_ir_call_symbol(callee) : NULL;
    if (direct_call && !symbol) return false;

    const arm64_abi_desc_t *abi = lower->abi;
    bool is_variadic = fn_type->data.func.variadic;
    size_t num_named = fn_type->data.func.num_params;
    const anvil_instr_t *sibling_exit = anvil_ir_sibling_exit(&lower->base, instr);
    size_t first_instr = anvil_mir_num_instrs(lower->base.mir);

    /* An aggregate argument takes up to four registers. */
    size_t num_args = instr->num_operands - 1;
    size_t max_call_uses = num_args * 4 + 2;
    anvil_mir_vreg_t *call_uses = calloc(max_call_uses, sizeof(*call_uses));
    if (!call_uses) return false;

    arm64_arg_state_t state = { 0, 0, 0 };
    size_t num_call_uses = direct_call ? 0 : 1;   /* [0]: call target */
    bool ok = true;
    bool sret_in_regs = false;
    arm64_agg_plan_t sret_plan;
    anvil_mir_vreg_t sret_object = ANVIL_MIR_NO_VREG;

    for (size_t i = 0; ok && i < num_args; i++) {
        anvil_value_t *arg = instr->operands[i + 1];
        anvil_mir_vreg_t src = anvil_ir_lower_value(&lower->base, arg);
        if (src == ANVIL_MIR_NO_VREG) {
            ok = false;
            break;
        }

        anvil_param_attr_t attr = anvil_call_arg_attr(instr, fn_type, i);
        if (attr != ANVIL_PARAM_PLAIN) {
            arm64_agg_plan_t plan;
            if (!abi->classify_aggregate(arg->type->data.pointee, attr == ANVIL_PARAM_SRET, &plan)) {
                ok = false;
                break;
            }
            if (attr == ANVIL_PARAM_SRET && plan.placement == ARM64_AGG_REGS) {
                /* Stored from the result registers after the call. */
                sret_in_regs = true;
                sret_plan = plan;
                sret_object = src;
                continue;
            }
            if (attr == ANVIL_PARAM_SRET) {
                arm64_arg_loc_t loc = { abi->indirect_result_reg, 0 };
                ok = lower_outgoing_value(lower, loc, src, call_uses, &num_call_uses);
                continue;
            }
            if (plan.placement == ARM64_AGG_REGS) {
                ok = lower_outgoing_aggregate(lower, &plan, src, &state, is_variadic && i >= num_named, call_uses, &num_call_uses);
                continue;
            }
            /* ARM64_AGG_REFERENCE: the callee may write its argument, so
             * it gets a pointer to a fresh copy. */
            anvil_mir_vreg_t copy = anvil_agg_frame_object(lower->base.mir, plan.size, 16, arm64_agg_target);
            if (copy == ANVIL_MIR_NO_VREG ||
                !anvil_agg_copy(lower->base.mir, src, copy, plan.size, arm64_agg_target)) {
                ok = false;
                break;
            }
            src = copy;
        }

        bool unnamed = is_variadic && i >= num_named;
        arm64_arg_loc_t loc = abi->assign_scalar(abi, &state, arm64_type_is_fp(arg->type),
                                                 (unsigned)anvil_type_size(arg->type), unnamed);
        if (loc.reg >= 0 && !arm64_type_is_fp(arg->type)) {
            /* Narrower integers arrive extended (arg_extend_bits). */
            src = anvil_mir_extend_gpr(lower->base.mir, src, (uint16_t)abi->arg_extend_bits, arm64_type_is_signed(arg->type));
            ok = src != ANVIL_MIR_NO_VREG;
        }
        ok = ok && lower_outgoing_value(lower, loc, src, call_uses, &num_call_uses);
    }

    /* The target is loaded last, after any argument code that might use
     * the target register as an address temporary. */
    if (ok && !direct_call) {
        anvil_mir_vreg_t target_src = anvil_ir_lower_value(&lower->base, callee);
        anvil_mir_vreg_t target_fixed = arm64_add_vreg_for_type(lower, callee->type);
        anvil_mir_vreg_t target_uses[] = { target_src };
        ok = target_src != ANVIL_MIR_NO_VREG && target_fixed != ANVIL_MIR_NO_VREG &&
             anvil_mir_set_fixed_reg(lower->base.mir, target_fixed, abi->indirect_call_reg) &&
             anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, target_fixed, target_uses, 1);
        call_uses[0] = target_fixed;
    }

    if (!ok) {
        free(call_uses);
        return false;
    }

    /* A sibling call: the callee's stack arguments go where this
     * function's own arrived; x16 keeps an indirect target through the
     * epilogue. */
    bool sibling = sibling_exit && anvil_ir_sibling_args_fit(&lower->base, first_instr, 0);
    anvil_mir_vreg_t call_def = ANVIL_MIR_NO_VREG;
    if (sret_in_regs) {
        call_def = agg_part_vreg(lower, &sret_plan.parts[0]);
        if (call_def == ANVIL_MIR_NO_VREG ||
            !anvil_mir_set_fixed_reg(lower->base.mir, call_def, 0)) {
            free(call_uses);
            return false;
        }
    } else if (!sibling && instr->result && instr->result->type && !anvil_type_is_void(instr->result->type)) {
        call_def = arm64_add_vreg_for_type(lower, instr->result->type);
        /* The callee extended a narrower integer result (Darwin). */
        const anvil_mir_vreg_info_t *result = call_def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(lower->base.mir, call_def);
        unsigned extend_bits = lower->abi->result_extend_bits;
        bool extended = result && result->reg_class == ANVIL_MIR_REG_GPR && result->size_bits < extend_bits;
        if (call_def == ANVIL_MIR_NO_VREG ||
            !anvil_mir_set_fixed_reg(lower->base.mir, call_def, 0) ||
            (extended && !anvil_mir_set_vreg_extended(lower->base.mir, call_def, (uint16_t)extend_bits,
                                                      arm64_type_is_signed(instr->result->type)))) {
            free(call_uses);
            return false;
        }
    }

    ok = anvil_mir_add_call(lower->base.mir, call_def, call_uses, num_call_uses,
                            symbol, instr->call_cc, false, 0);
    free(call_uses);
    if (!ok) return false;
    if (sibling)
        return anvil_ir_finish_sibling_call(&lower->base, sibling_exit, first_instr, false, 0);

    if (sret_in_regs) {
        /* The other result registers are defined by the call too. */
        anvil_mir_vreg_t results[4] = { call_def };
        for (unsigned part = 1; part < sret_plan.num_parts; part++) {
            results[part] = agg_part_vreg(lower, &sret_plan.parts[part]);
            if (results[part] == ANVIL_MIR_NO_VREG ||
                !anvil_mir_set_fixed_reg(lower->base.mir, results[part], (int)part) ||
                !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_CALL_RESULT, results[part], NULL, 0))
                return false;
        }
        for (unsigned part = 0; part < sret_plan.num_parts; part++) {
            anvil_mir_vreg_t value = agg_part_vreg(lower, &sret_plan.parts[part]);
            anvil_mir_vreg_t copy_uses[] = { results[part] };
            if (value == ANVIL_MIR_NO_VREG ||
                !anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY, value, copy_uses, 1) ||
                !anvil_agg_store_part(lower->base.mir, &sret_plan.parts[part], value, sret_object, arm64_agg_target))
                return false;
        }
        return true;
    }

    if (instr->result && call_def != ANVIL_MIR_NO_VREG) {
        anvil_mir_vreg_t local_result =
            arm64_add_vreg_for_type(lower, instr->result->type);
        if (local_result == ANVIL_MIR_NO_VREG) return false;

        anvil_mir_vreg_t copy_uses[] = { call_def };
        if (!anvil_mir_add_instr(lower->base.mir, ANVIL_MIR_OP_COPY,
                                 local_result, copy_uses, 1)) {
            return false;
        }
        return anvil_lower_vreg_put(&lower->base.values, instr->result, local_result);
    }
    return true;
}

static bool target_instr(anvil_ir_lower_t *base, anvil_instr_t *instr)
{
    arm64_mir_lower_t *lower = (arm64_mir_lower_t *)base;
    if (anvil_op_is_atomic(instr->op))
    {
        anvil_mir_vreg_t uses[3];
        for (size_t operand = 0; operand < instr->num_operands; operand++)
        {
            uses[operand] = anvil_ir_lower_value(&lower->base, instr->operands[operand]);
            if (uses[operand] == ANVIL_MIR_NO_VREG)
                return false;
        }

        anvil_mir_vreg_t def = instr->result ? arm64_add_vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
        if ((instr->result && def == ANVIL_MIR_NO_VREG) ||
            !anvil_mir_add_atomic(lower->base.mir, instr->op, def, uses, instr->num_operands, &instr->atomic))
            return false;

        return !instr->result || anvil_lower_vreg_put(&lower->base.values, instr->result, def);
    }

    switch (instr->op) {
        case ANVIL_OP_VA_START: {
            if (!instr->result || !lower->base.func->type->data.func.variadic)
                return false;

            /* The ABI's va_list from what the named parameters used. */
            anvil_mir_vreg_t def = arm64_add_vreg_for_type(lower, instr->result->type);
            return def != ANVIL_MIR_NO_VREG &&
                   lower->abi->add_va_start(lower->base.mir, def, &lower->named_args) &&
                   anvil_lower_vreg_put(&lower->base.values, instr->result, def);
        }

        case ANVIL_OP_CALL:
            return lower_call(lower, instr);
        case ANVIL_OP_RET:
            if (instr->num_operands == 0) return add_return_copy(lower, NULL);
            if (instr->num_operands == 1) return add_return_copy(lower, instr->operands[0]);
            return false;
        default:
            return false;
    }
}

/* anvil_ir_lower_t hooks: every value in one register. */
static anvil_mir_vreg_t ir_vreg_for_type(anvil_ir_lower_t *base, anvil_type_t *type)
{
    return arm64_add_vreg_for_type((arm64_mir_lower_t *)base, type);
}

static bool ir_lower_params(anvil_ir_lower_t *base)
{
    return lower_params((arm64_mir_lower_t *)base);
}

anvil_mir_func_t *anvil_arm64_lower_func_to_mir(anvil_func_t *func)
{
    if (!func || func->is_declaration || !func->type ||
        func->type->kind != ANVIL_TYPE_FUNC ||
        func->type->data.func.cc != ANVIL_CC_SYSV) return NULL;

    arm64_mir_lower_t lower;
    memset(&lower, 0, sizeof(lower));
    lower.base.func = func;
    lower.base.vreg_for_type = ir_vreg_for_type;
    lower.base.lower_params = ir_lower_params;
    lower.base.target_instr = target_instr;
    lower.base.narrowest_operation_bits = 32;
    lower.base.pointer_bits = 64;
    lower.base.select_classes = ANVIL_IR_SELECT_EVERY_CLASS;
    lower.abi = func->parent && func->parent->ctx ? arm64_get_abi_desc(func->parent->ctx->abi) : NULL;
    if (!lower.abi)
        return NULL;
    lower.base.stack_alignment = lower.abi->stack_alignment;
    return anvil_ir_lower_function(&lower.base);
}

/* AAPCS64: a call's result in x0/v0, further parts in x1 or v1-v3. */
static bool arm64_legal_result(const anvil_mir_legal_target_t *target, const anvil_mir_vreg_info_t *info)
{
    (void)target;
    return info->fixed_phys_reg == 0;
}

/* Arguments in x0-x7/v0-v7, and x8 for the address of a result returned in
 * memory. */
static bool arm64_legal_argument(const anvil_mir_legal_target_t *target, const anvil_mir_vreg_info_t *info)
{
    (void)target;
    return (info->fixed_phys_reg >= 0 && info->fixed_phys_reg < ARM64_NUM_ARG_REGS) ||
           (info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits == 64 && info->fixed_phys_reg == ARM64_X8);
}

static bool arm64_legal_hook(const anvil_mir_legal_target_t *target, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr,
                             char *error, size_t error_len, bool *decided)
{
    static const anvil_mir_legal_call_t call_rules = {.fixed_result = true, .result_ok = arm64_legal_result, .fixed_target = true,
                                                      .target_reg = ARM64_X16, .fixed_args = true, .arg_ok = arm64_legal_argument};
    *decided = true;
    switch (instr->op) {
    case ANVIL_MIR_OP_CALL:
        if (instr->call_cc != ANVIL_CC_SYSV)
            return anvil_format_failure(error, error_len, "ARM64 MIR call %zu uses an unsupported calling convention", index);
        return anvil_mir_legal_call(target, &call_rules, mir, index, instr, error, error_len);
    case ANVIL_MIR_OP_VA_START: {
        /* Register save area cursor (frame object) or plain pointer to
         * the first unnamed stack slot (immediate offset). */
        anvil_mir_frame_slot_info_t slot;
        if (!anvil_mir_legal_pointer(target, mir, instr->def, index, error, error_len))
            return false;
        int offset = 0;
        if (instr->frame_slot < 0)
            return instr->has_imm && anvil_mir_isel_stack_offset(instr->imm, ARM64_FRAME_RECORD_BYTES, &offset) && instr->imm % 8 == 0;
        return anvil_mir_get_frame_slot_info(mir, instr->frame_slot, &slot) && slot.size_bytes >= 224 && slot.align_bytes >= 16 && instr->named_gpr <= 8 &&
               instr->named_fpr <= 8 && anvil_mir_isel_stack_offset((int64_t)instr->named_stack_bytes, ARM64_FRAME_RECORD_BYTES, &offset) && instr->named_stack_bytes % 8 == 0;
    }
    case ANVIL_MIR_OP_CALL_RESULT: {
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, instr->def);
        if (def && def->has_fixed_reg && def->fixed_phys_reg >= 1 && def->fixed_phys_reg <= 3)
            return true;
        return anvil_format_failure(error, error_len, "ARM64 MIR call result %zu must be fixed to x1 or v1-v3", index);
    }
    case ANVIL_MIR_OP_ATOMIC:
        /* x9-x11 are the printer's temporaries for the exclusive loops. */
        *decided = false;
        for (size_t operand = 0; operand < instr->num_uses; operand++) {
            const anvil_mir_vreg_info_t *use = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, operand));
            if (use && use->has_fixed_reg && use->fixed_phys_reg >= 9 && use->fixed_phys_reg <= 11)
                return anvil_format_failure(error, error_len, "ARM64 atomic instruction %zu uses a reserved temporary", index);
        }
        return true;
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_STORE:
        /* A register index takes no displacement; no store reads memory. */
        *decided = false;
        if (instr->memory_update != ANVIL_MIR_OP_INVALID)
            return anvil_format_failure(error, error_len, "ARM64 MIR store %zu updates memory, a form ARM64 lacks", index);
        return !instr->index_scale || !instr->has_imm || instr->imm == 0 ||
               anvil_format_failure(error, error_len, "ARM64 MIR access %zu: indexed forms take no displacement", index);
    default:
        *decided = false;
        return true;
    }
}

bool anvil_arm64_verify_mir_legal(const anvil_mir_func_t *mir, char *error, size_t error_len)
{
    static const anvil_mir_legal_target_t target = {
        .name = "ARM64",
        .widths = {[ANVIL_MIR_REG_GPR] = ANVIL_MIR_WIDTH(8) | ANVIL_MIR_WIDTH(16) | ANVIL_MIR_WIDTH(32) | ANVIL_MIR_WIDTH(64),
                   [ANVIL_MIR_REG_FPR] = ANVIL_MIR_WIDTH(32) | ANVIL_MIR_WIDTH(64) | ANVIL_MIR_WIDTH(128)},
        .num_regs = {[ANVIL_MIR_REG_GPR] = ARM64_GENERAL_REGISTERS, [ANVIL_MIR_REG_FPR] = ARM64_NUMBERED_REGISTERS},
        .pointer_bits = 64,
        .fp_vector_widths = ANVIL_MIR_WIDTH(128),
        /* Naturally aligned for the value (ABIs may pack narrow arguments below a doubleword). */
        .stack_arg_align = 0,
        .select_classes = ANVIL_IR_SELECT_EVERY_CLASS,
        .vector_isa = arm64_vector_isa,
        .scalar_isa = arm64_vector_isa,
        .hook = arm64_legal_hook,
    };
    anvil_mir_legal_target_t sized = target;
    sized.scalar_isa_count = sized.vector_isa_count = arm64_vector_isa_count;
    return anvil_mir_verify_legal(&sized, mir, error, error_len);
}

static bool mir_offset_fits_scaled_address(int size, int64_t offset);

/* [base, index{, lsl|sxtw|uxtw #log2(size)}]: the scale is 1 or the
 * access size, the index 64 bits or a 32-bit register extended, and no
 * displacement.  Base + disp is the scaled unsigned 12-bit field or the
 * unscaled signed 9 bits (mir_emit_base_offset_access). */
static bool arm64_address_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    (void)user;
    if (scale == 0)
        return extend == ANVIL_MIR_INDEX_PLAIN && access_bits <= 128 &&
               (mir_offset_fits_scaled_address(access_bits / 8, disp) || (disp >= ARM64_UNSCALED_MIN && disp <= ARM64_UNSCALED_MAX));
    return disp == 0 && (scale == 1 || scale * 8 == access_bits) && access_bits <= 128;
}

/* The instructions arm64_emit_mov_imm takes for a `width`-bit register. */
static unsigned arm64_mov_imm_count(int64_t value, unsigned width);
/* Whether FMOV's 8-bit immediate encodes the FP value of `size_bits` bits
 * whose bits are `value`: +-(16..31)/16 * 2^(-3..4). */
static bool arm64_fp_immediate(int64_t value, uint16_t size_bits);

/* An integer takes more than one instruction when arm64_emit_mov_imm needs
 * them; a floating constant other than those one FMOV or MOVI builds takes
 * two or more (mir_emit_fp_constant). */
static bool arm64_expensive_constant(void *user, anvil_mir_reg_class_t reg_class, uint16_t size_bits, int64_t value)
{
    (void)user;
    /* +0.0 is one MOVI, as an encodable value is one FMOV. */
    if (reg_class != ANVIL_MIR_REG_GPR)
        return anvil_mir_isel_fp_bits(size_bits, value) != 0 && !arm64_fp_immediate(value, size_bits);
    return arm64_mov_imm_count(value, size_bits > 32 ? 64 : 32) > 1;
}

static bool mir_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value);
static bool mir_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                 const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info);

static bool arm64_allocation_verify(const anvil_mir_func_t *mir, const void *user)
{
    (void)user;
    return anvil_arm64_verify_mir_legal(mir, NULL, 0);
}

static bool arm64_allocation_clobbers(anvil_mir_func_t *mir, const void *user)
{
    const arm64_register_convention_t *registers = user;
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t instruction;
        if (!anvil_mir_get_instr_info(mir, index, &instruction))
            return false;

        /* The exclusive loop rereads its operands after writing x9-x11
         * (mir_emit_atomic), an LSE operation after writing x9 or x10:
         * printer scratch, not merely clobbers.  Loads, stores and fences
         * write no temporary. */
        bool read_modify_write = instruction.ir_op == ANVIL_OP_ATOMIC_RMW || instruction.ir_op == ANVIL_OP_ATOMIC_CMPXCHG;
        uint64_t atomic_scratch = (UINT64_C(1) << 9) | (UINT64_C(1) << 10);
        if (!(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_ARM64_ATOMICS))
            atomic_scratch |= UINT64_C(1) << 11;
        if (instruction.op == ANVIL_MIR_OP_ATOMIC && read_modify_write && !anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, atomic_scratch))
            return false;

        if (instruction.op == ANVIL_MIR_OP_VA_START &&
            !anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, instruction.clobbers[ANVIL_MIR_REG_GPR] | (UINT64_C(1) << 16) | (UINT64_C(1) << 17)))
            return false;

        /* Caller-saved registers are allocatable: a call ends their values. */
        if (instruction.op == ANVIL_MIR_OP_CALL &&
            (!anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, instruction.clobbers[ANVIL_MIR_REG_GPR] | registers->call_gpr_clobbers) ||
             !anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_FPR, instruction.clobbers[ANVIL_MIR_REG_FPR] | registers->call_fpr_clobbers)))
            return false;
    }
    return true;
}

/* anvil_mir_isel_load_zero_extends_fn (`ctx` the MIR function): ldrb,
 * ldrh and a w register's ldr zero-extend, and a reload is one of them or
 * ldr x of its slot's size (mir_emit_spill_load). */
static bool mir_load_zero_extends(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    return anvil_mir_isel_unsigned_loads_zero_extend(ctx, info, def);
}

/* anvil_mir_keeps_flags_fn: only compares and tests, selects, branches on
 * a register, atomics, a carry chain's add or subtract (adds, subs) and
 * the S forms a compare with zero takes over (adds, subs, ands, through
 * anvil_print_flags_take: the flags then are that compare's) set NZCV, so
 * the explicit-flags rule holds for the rest.
 * After allocation (`user`: the printer's isel facts) an add or subtract
 * a carry chain can start at (anvil_mir_isel_carry_chain) does not keep
 * them; before it, none sits between a compare and its flag readers, its
 * carry's compare being next to it and changing the flags. */
static bool mir_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);

/* anvil_mir_tests_result_fn: adds, subs and ands set NZCV from their
 * result (an and with a mask prints as tst or a bit test). */
static bool mir_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)mir;
    (void)index;
    return info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB || info->op == ANVIL_MIR_OP_AND;
}

static bool mir_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_isel_facts_t *facts = user;
    anvil_mir_isel_carry_t chain;
    if (facts && (info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB) && anvil_mir_isel_carry_chain(mir, facts, index, &chain))
        return false;
    return anvil_mir_isel_leaves_explicit_flags(mir, info);
}

static bool arm64_allocation_registerless(anvil_mir_func_t *mir, const void *user)
{
    (void)user;
    if (!anvil_mir_gather_flag_readers(mir, mir_keeps_flags, NULL))
        return false;
    anvil_mir_isel_facts_t facts;
    return anvil_mir_isel_mark_registerless(mir, &facts, mir_takes_immediate, anvil_mir_isel_takes_frame_base, mir_load_zero_extends, mir_extension_copies, mir);
}

bool anvil_arm64_regalloc_mir(anvil_mir_func_t *mir)
{
    const arm64_register_convention_t *registers = &arm64_aapcs64_registers;
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = registers->num_gprs, .phys_regs = registers->gprs},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = registers->num_fprs, .phys_regs = registers->fprs,
         .partially_preserved = registers->fpr_partially_preserved, .preserved_bits = registers->fpr_preserved_bits},
    };
    /* The printer writes pool registers only as results, declared scratch
     * (atomics) or clobbers (calls); its own temporaries are outside. */
    anvil_regalloc_class_config_t scratch_configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = registers->num_scratch_gprs, .phys_regs = registers->scratch_gprs, .printer_declares_writes = true},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = registers->num_scratch_fprs, .phys_regs = registers->scratch_fprs, .printer_declares_writes = true},
    };
    anvil_mir_allocation_t allocation = {
        .verify = arm64_allocation_verify,
        .annotate_clobbers = arm64_allocation_clobbers,
        .address_mode = arm64_address_mode,
        .expensive_constant = arm64_expensive_constant,
        .mark_registerless = arm64_allocation_registerless,
        .configs = configs,
        .num_configs = sizeof(configs) / sizeof(configs[0]),
        .scratch_configs = scratch_configs,
        .num_scratch_configs = sizeof(scratch_configs) / sizeof(scratch_configs[0]),
        /* Read through the frame record (x29), or sp in a function without
         * a frame (which never moves sp), anywhere in the body. */
        .incoming_args_reloadable = true,
        /* adrp + add (or adrp + ldr through the GOT). */
        .symbol_addresses_expensive = true,
        /* add or sub of an unshifted field (arm64_emit_add_offset). */
        .frame_reach = ARM64_ARITH_IMM_MAX,
        .keeps_flags = mir_keeps_flags,
        .tests_result = mir_tests_result,
        .unsaved_registers = {[ANVIL_MIR_REG_GPR] = registers->call_gpr_clobbers, [ANVIL_MIR_REG_FPR] = registers->call_fpr_clobbers},
        .schedule_folds = ANVIL_MIR_GLUE_EXTENDING_LOAD | ANVIL_MIR_GLUE_SHIFTED_OPERAND | ANVIL_MIR_GLUE_MULTIPLY_ADD | ANVIL_MIR_GLUE_ROTATE_MASK |
                          ANVIL_MIR_GLUE_SELECT_ARM | ANVIL_MIR_GLUE_PAIRS | ANVIL_MIR_GLUE_WRITEBACK,
        .user = registers,
    };
    return anvil_mir_allocate(mir, &allocation);
}

/* The operation a conditional select applies to one arm
 * (anvil_mir_isel_select_arm): x + 1, ~x or -x. */
typedef enum { MIR_ARM_INCREMENT, MIR_ARM_INVERT, MIR_ARM_NEGATE } mir_arm_op_t;

typedef struct {
    const anvil_mir_func_t *mir;
    anvil_strbuf_t code;
    anvil_dwarf_lines_t lines;
    int *spill_offsets;
    size_t num_spill_offsets;
    int *frame_slot_offsets;
    size_t num_frame_slot_offsets;
    int gpr_save_offsets[ARM64_NUMBERED_REGISTERS];
    int fpr_save_offsets[ARM64_NUMBERED_REGISTERS];
    int outgoing_size;
    int frame_size;
    bool has_frame;
    /* The prologue at the MIR's frame block: the blocks before it return
     * without the frame (anvil_mir_isel_frameless_prefix). */
    bool wrapped;
    /* The frame holds only callee-saved pairs: pushed and popped with
     * writeback (no sub/mov of sp). */
    bool push_saves;
    bool moves_sp;   /* dynamic allocation or a stack restore moves sp in the body */
    const arm64_abi_desc_t *abi;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout;    /* blocks printed, and where branches land */
    anvil_branch_reach_t reach;   /* conditional branches and the labels they reach */
    anvil_mir_block_t block;  /* being emitted (blocks print in order) */
    /* A compare whose flags the BR_COND and SELECT instructions after it
     * read (anvil_mir_isel_flag_readers): its condition, until the reader
     * at fused_last. */
    bool fused;
    anvil_mir_cond_t fused_cond;
    size_t fused_last;
    anvil_print_flags_t flags;    /* what NZCV tells (adds, subs, ands) */
    /* A compare of a register with zero folded into the next BR_COND:
     * cbz (eq) or cbnz (ne) on that register. */
    const char *fused_zero_reg;
    bool fused_zero_eq;
    /* An AND with one bit read only by an == / != 0 test feeding the branch:
     * the test (at bit_test_at) branches on the bit of bit_source (tbz). */
    size_t bit_test_at;
    /* An AND printed as tst (anvil_mir_isel_and_test): the compare at
     * test_at prints nothing. */
    size_t test_at;
    /* x + (a cmp b): the add at cinc_at prints cinc on the compare's flags. */
    size_t cinc_at;
    /* -(a cmp b): the negation at csetm_at prints csetm on them. */
    size_t csetm_at;
    const char *csetm_cond;
    /* x + 1, ~x or -x as an arm of the SELECT at arm_at
     * (anvil_mir_isel_select_arm): csinc, csinv or csneg there of x. */
    size_t arm_at;
    mir_arm_op_t arm_op;
    anvil_mir_vreg_t arm_source;
    unsigned arm;
    const char *cinc_cond;
    anvil_mir_vreg_t cinc_other;
    /* Carry chains (adds or subs, then adc or sbc) and steps (cmp, then
     * sbc): anvil_mir_isel_carry_next. */
    anvil_mir_isel_carry_state_t carry;
    anvil_mir_vreg_t bit_source;
    unsigned bit;
    const char *fused_bit_reg;
    unsigned fused_bit;
    /* Adds a post-indexed access did already (printed as nothing), one
     * flag per instruction. */
    bool *skip;
    /* A shift by a constant folded into its reader as a shifted register
     * operand (`add d, a, s, lsl #k`), or an extension as an extended one
     * (`add d, a, s, sxtw`, amount 0): the reader, the folded result and
     * its source register. */
    size_t shift_target;
    anvil_mir_vreg_t shift_def, shift_source;
    /* A product folded into the add or subtract at madd_target (`madd d,
     * a, b, c`, `msub`): its factors and the other operand. */
    size_t madd_target;
    anvil_mir_vreg_t madd_factors[2], madd_addend;
    bool madd_subtract;
    /* A product of two extended words (anvil_mir_isel_widening_multiply)
     * printed at widening_at (SIZE_MAX: none) from the words, the
     * extensions skipped: smull or umull, or with a multiply-add after it
     * smaddl, smsubl, umaddl or umsubl (madd_widening: 's' or 'u', else 0). */
    size_t widening_at;
    anvil_mir_vreg_t widening_sources[2];
    char widening_kind, madd_widening;
    /* In-place adds printed as the pre-index writeback of the access after
     * them (`ldr w0, [x1, #k]!`): k by access, 0 for none. */
    int16_t *pre_disp;
    /* FP constants the code loads PC-relative, emitted after it. */
    anvil_gnu_literal_pool_t literals;
    const char *shift_kind;
    unsigned shift_amount;
    bool shift_extends; /* an extended register operand: no amount printed */
    /* Two shifts or a shift and a mask printed as one bitfield move at
     * their reader (`ubfx d, s, #lsb, #width`): the reader, its source and
     * the move. */
    size_t field_target;
    anvil_mir_vreg_t field_source;
    const char *field_op;
    unsigned field_lsb, field_width, field_bits;
    /* A bit-field insert printed at its OR (insert.insert; SIZE_MAX: none
     * pending), its other members skipped. */
    anvil_bitfield_insert_t insert;
    /* A complement folded into the logic operation reading it (bic, orn,
     * eon), or an eor into its complement (eon): the one printing both
     * (SIZE_MAX: none), its form and operands. */
    size_t complement_at;
    const char *complement_form;
    anvil_mir_vreg_t complement_operands[2];
    bool failed;
} arm64_mir_emit_t;

/* Operand width in bits of a GPR vreg as the instruction sees it (W or X). */
static unsigned mir_gpr_width(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, vreg);
    return info && info->size_bits > 32 ? 64u : 32u;
}

static int64_t mir_imm_in_width(int64_t value, unsigned width)
{
    return width == 32 ? (int64_t)(int32_t)value : value;
}

bool arm64_arith_immediate(uint64_t magnitude)
{
    uint64_t shifted = magnitude >> ARM64_ARITH_IMM_SHIFT;
    return magnitude <= ARM64_ARITH_IMM_MAX || ((magnitude & ARM64_ARITH_IMM_MAX) == 0 && shifted <= ARM64_ARITH_IMM_MAX);
}

const char *arm64_arith_immediate_text(char buffer[ARM64_ARITH_IMM_TEXT], uint64_t magnitude)
{
    if (magnitude <= ARM64_ARITH_IMM_MAX)
        snprintf(buffer, ARM64_ARITH_IMM_TEXT, "#%llu", (unsigned long long)magnitude);
    else
        snprintf(buffer, ARM64_ARITH_IMM_TEXT, "#%llu, lsl #%d", (unsigned long long)(magnitude >> ARM64_ARITH_IMM_SHIFT), ARM64_ARITH_IMM_SHIFT);
    return buffer;
}

/* ADD/SUB/CMP immediate: the shifted 12-bit field (the sign picks the
 * opposite instruction). */
static bool mir_arith_imm(int64_t value)
{
    return value != INT64_MIN && arm64_arith_immediate(value < 0 ? (uint64_t)-value : (uint64_t)value);
}

/* The field's spelling of |value| for mir_arith_imm's `value`. */
static const char *mir_arith_imm_text(char buffer[ARM64_ARITH_IMM_TEXT], int64_t value)
{
    return arm64_arith_immediate_text(buffer, value < 0 ? (uint64_t)-value : (uint64_t)value);
}

bool arm64_compare_immediate(int64_t value, unsigned width)
{
    return mir_arith_imm(mir_imm_in_width(value, width));
}

/* AND/ORR/EOR bitmask immediate: a run of ones, wrapping or not
 * (anvil_rotate_mask_bit_range), replicated over 2..64-bit elements,
 * neither all zeros nor all ones. */
static bool mir_logical_imm(int64_t value, unsigned width)
{
    uint64_t bits = width == 32 ? (uint64_t)(uint32_t)value : (uint64_t)value;
    uint64_t all = width == 32 ? UINT64_C(0xffffffff) : ~UINT64_C(0);
    if (bits == 0 || bits == all)
        return false;
    unsigned size = width;
    while (size > 2) {
        unsigned half = size / 2;
        uint64_t mask = anvil_opt_width_mask(half);
        if ((bits & mask) != ((bits >> half) & mask))
            break;
        size = half;
    }
    unsigned begin, end;
    return anvil_rotate_mask_bit_range(bits, size, &begin, &end);
}

/* The right operand of binary `op` on `width`-bit registers as an
 * immediate (`value` in that width): an arithmetic one, a multiply by a
 * shift form, a bitmask one, any shift count. */
static bool mir_binary_immediate(anvil_mir_opcode_t op, int64_t value, unsigned width)
{
    unsigned shift;
    switch (op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
        return mir_arith_imm(value);
    case ANVIL_MIR_OP_MUL:
        return anvil_mir_isel_mul_form(value, width, &shift) != ANVIL_MIR_MUL_MULTIPLY;
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        return mir_logical_imm(value, width);
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return true;
    default:
        return false;
    }
}

bool arm64_operation_immediate(anvil_op_t op, int64_t value, unsigned width)
{
    anvil_mir_opcode_t mir_op;
    return anvil_ir_binary_op(op, &mir_op) && mir_binary_immediate(mir_op, mir_imm_in_width(value, width), width);
}

/* Mirrors the immediate forms chosen by mir_emit_binary and mir_emit_cmp. */
static bool mir_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const anvil_mir_func_t *mir = ctx;
    /* A stored zero: the zero register (mir_stored_name). */
    if (info->op == ANVIL_MIR_OP_STORE) {
        const anvil_mir_vreg_info_t *stored = use == 0 ? anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0)) : NULL;
        return stored && stored->reg_class == ANVIL_MIR_REG_GPR && value == 0;
    }
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    /* A select's arm of 0, 1, or -1 on 32 or 64 bits: the zero register,
     * or csinc or csinv of it (mir_emit_select). */
    if (info->op == ANVIL_MIR_OP_SELECT) {
        int64_t arm = def ? mir_imm_in_width(value, mir_gpr_width(mir, info->def)) : 0;
        return def && def->reg_class == ANVIL_MIR_REG_GPR && info->num_uses == 3 && (use == 1 || use == 2) &&
               (arm == 0 || arm == 1 || (arm == -1 && (def->size_bits == 32 || def->size_bits == 64)));
    }
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || info->num_uses != 2)
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(mir, index, 0);
    unsigned width = mir_gpr_width(mir, lhs);
    int64_t v = mir_imm_in_width(value, width);
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return use == 1 && mir_binary_immediate(info->op, v, width);
    case ANVIL_MIR_OP_SCALAR:
        return info->ir_op == ANVIL_OP_ROTL && use == 1;
    default: {
        const anvil_mir_vreg_info_t *lhs_info = anvil_mir_get_vreg_info(mir, lhs);
        return anvil_mir_op_is_compare(info->op) && use == 1 && lhs_info && lhs_info->reg_class == ANVIL_MIR_REG_GPR &&
               arm64_compare_immediate(value, width);
    }
    }
}

/* The immediate the selection uses for the right operand, if any. */
static bool mir_rhs_immediate(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, int64_t *out)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    anvil_mir_vreg_t rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    int64_t value;
    if (!anvil_mir_isel_constant(&emit->isel, rhs, &value) || !mir_takes_immediate((void *)emit->mir, index, info, 1, value))
        return false;
    *out = mir_imm_in_width(value, mir_gpr_width(emit->mir, lhs));
    return true;
}

static const anvil_mir_vreg_info_t *mir_vreg_info_checked(
    arm64_mir_emit_t *emit,
    anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    if (!info) emit->failed = true;
    return info;
}

static const anvil_regalloc_assignment_t *mir_assignment_checked(
    arm64_mir_emit_t *emit,
    anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment =
        anvil_mir_get_assignment(emit->mir, vreg);
    if (!assignment || assignment->spilled || assignment->phys_reg < 0) {
        emit->failed = true;
        return NULL;
    }
    return assignment;
}

static const char *mir_reg_name(arm64_mir_emit_t *emit,
                                anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = mir_vreg_info_checked(emit, vreg);
    const anvil_regalloc_assignment_t *assignment =
        mir_assignment_checked(emit, vreg);
    if (!info || !assignment) return "?";

    int size = anvil_mir_size_bytes(info->size_bits);
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        if (assignment->phys_reg < 0 || assignment->phys_reg >= ARM64_NUMBERED_REGISTERS) {
            emit->failed = true;
            return "?";
        }
        return size <= 4 ? arm64_sreg_names[assignment->phys_reg]
                         : size <= 8 ? arm64_dreg_names[assignment->phys_reg] : arm64_qreg_names[assignment->phys_reg];
    }

    if (assignment->phys_reg < 0 || assignment->phys_reg >= ARM64_GENERAL_REGISTERS) {
        emit->failed = true;
        return "?";
    }
    return size <= 4 ? arm64_wreg_names[assignment->phys_reg]
                     : arm64_xreg_names[assignment->phys_reg];
}

static const char *mir_gpr_scratch_name(uint16_t size_bits, int phys_reg)
{
    return anvil_mir_size_bytes(size_bits) <= 4 ? arm64_wreg_names[phys_reg] : arm64_xreg_names[phys_reg];
}

static const char *mir_gpr_name_for_size(int phys_reg, int size)
{
    return size <= 4 ? arm64_wreg_names[phys_reg] : arm64_xreg_names[phys_reg];
}

/* The shortest way to build `value` in a `width`-bit register (at most four
 * instructions): MOVZ (MOVN) of one 16-bit chunk then MOVK of every other
 * chunk that is not zero (all ones); ORR of the zero register with a
 * bitmask immediate; or a bitmask immediate equal to the value but for one
 * chunk, then MOVK of that chunk. */
typedef struct {
    enum { ARM64_IMM_ORR, ARM64_IMM_MOVZ, ARM64_IMM_MOVN, ARM64_IMM_MOVK } op;
    uint64_t imm;   /* ORR: the whole bitmask; otherwise the 16-bit field */
    unsigned shift;
} arm64_imm_step_t;

static uint64_t imm_chunk(uint64_t value, unsigned chunk)
{
    return (value >> (16 * chunk)) & 0xffffu;
}

static unsigned arm64_imm_steps(int64_t value, unsigned width, arm64_imm_step_t steps[4])
{
    uint64_t bits = (uint64_t)value & anvil_opt_width_mask(width);
    unsigned chunks = width / 16, count = 0, zeros = 0, ones = 0;
    for (unsigned c = 0; c < chunks; c++) {
        zeros += imm_chunk(bits, c) == 0;
        ones += imm_chunk(bits, c) == 0xffff;
    }
    /* MOVN when more chunks are all ones than zero: the others are MOVKs. */
    bool inverted = ones > zeros;
    uint64_t fill = inverted ? 0xffff : 0;
    unsigned wide = chunks - (inverted ? ones : zeros);
    if (wide > 1 && mir_logical_imm((int64_t)bits, width)) {
        steps[0] = (arm64_imm_step_t){ARM64_IMM_ORR, bits, 0};
        return 1;
    }
    if (wide > 2) {
        /* A bitmask immediate and one MOVK. */
        for (unsigned c = 0; c < chunks; c++)
            for (unsigned o = 0; o < chunks; o++) {
                uint64_t patched = (bits & ~(UINT64_C(0xffff) << (16 * c))) | (imm_chunk(bits, o) << (16 * c));
                if (o == c || !mir_logical_imm((int64_t)patched, width))
                    continue;
                steps[0] = (arm64_imm_step_t){ARM64_IMM_ORR, patched, 0};
                steps[1] = (arm64_imm_step_t){ARM64_IMM_MOVK, imm_chunk(bits, c), 16 * c};
                return 2;
            }
    }
    for (unsigned c = 0; c < chunks; c++) {
        uint64_t chunk = imm_chunk(bits, c);
        if (chunk == fill && !(count == 0 && wide == 0 && c == 0))
            continue;
        if (count == 0)
            steps[count++] = (arm64_imm_step_t){inverted ? ARM64_IMM_MOVN : ARM64_IMM_MOVZ, inverted ? ~chunk & 0xffff : chunk, 16 * c};
        else
            steps[count++] = (arm64_imm_step_t){ARM64_IMM_MOVK, chunk, 16 * c};
    }
    return count;
}

static unsigned arm64_mov_imm_count(int64_t value, unsigned width)
{
    arm64_imm_step_t steps[4];
    return arm64_imm_steps(value, width, steps);
}

void arm64_emit_mov_imm(anvil_strbuf_t *code,
                        const char *reg,
                        int64_t imm)
{
    unsigned width = reg[0] == 'w' ? 32 : 64;
    uint64_t all = anvil_opt_width_mask(width);
    arm64_imm_step_t steps[4];
    unsigned count = arm64_imm_steps(imm, width, steps);
    for (unsigned i = 0; i < count; i++) {
        /* MOVZ and MOVN as `mov` of the value they leave (the assembler
         * encodes it in one instruction). */
        uint64_t left = steps[i].op == ARM64_IMM_MOVN ? ~(steps[i].imm << steps[i].shift) & all : (steps[i].imm << steps[i].shift) & all;
        int64_t value = anvil_opt_sign_extend(left, width);
        if (steps[i].op == ARM64_IMM_ORR)
            anvil_strbuf_appendf(code, "\torr %s, %s, #0x%llx\n", reg, width == 32 ? "wzr" : "xzr", (unsigned long long)steps[i].imm);
        else if (steps[i].op != ARM64_IMM_MOVK)
            anvil_strbuf_appendf(code, "\tmov %s, #%lld\n", reg, (long long)value);
        else if (steps[i].shift)
            anvil_strbuf_appendf(code, "\tmovk %s, #%llu, lsl #%u\n", reg, (unsigned long long)steps[i].imm, steps[i].shift);
        else
            anvil_strbuf_appendf(code, "\tmovk %s, #%llu\n", reg, (unsigned long long)steps[i].imm);
    }
}

void arm64_emit_frame_access(anvil_strbuf_t *code,
                             const char *op,
                             const char *reg,
                             int offset)
{
    if (offset <= -ARM64_UNSCALED_MIN) {
        anvil_strbuf_appendf(code, "\t%s %s, [x29, #-%d]\n", op, reg, offset);
    } else {
        arm64_emit_add_offset(code, "x16", "x29", -(int64_t)offset);
        anvil_strbuf_appendf(code, "\t%s %s, [x16]\n", op, reg);
    }
}

static void mir_emit_sp_access(anvil_strbuf_t *code,
                               const char *op,
                               const char *reg,
                               int offset)
{
    if (offset < 0) return;

    if (offset <= ARM64_SCALED_OFFSET_MAX) {
        anvil_strbuf_appendf(code, "\t%s %s, [sp, #%d]\n", op, reg, offset);
    } else {
        arm64_emit_add_offset(code, "x16", "sp", offset);
        anvil_strbuf_appendf(code, "\t%s %s, [x16]\n", op, reg);
    }
}


static const char *mir_load_op(anvil_mir_reg_class_t reg_class,
                               int size,
                               bool is_signed)
{
    if (reg_class == ANVIL_MIR_REG_FPR) return "ldr";
    if (is_signed) {
        switch (size) {
            case 1: return "ldrsb";
            case 2: return "ldrsh";
            case 4: return "ldrsw";
            default: break;
        }
    }
    switch (size) {
        case 1: return "ldrb";
        case 2: return "ldrh";
        default: return "ldr";
    }
}

static const char *mir_store_op(anvil_mir_reg_class_t reg_class, int size)
{
    if (reg_class == ANVIL_MIR_REG_FPR) return "str";
    switch (size) {
        case 1: return "strb";
        case 2: return "strh";
        default: return "str";
    }
}

static bool mir_offset_fits_scaled_address(int size, int64_t offset)
{
    if (offset < 0) return false;
    if (size <= 0) size = 1;
    return (offset % size) == 0 && (offset / size) <= ARM64_SCALED_OFFSET_MAX;
}

static void mir_emit_base_offset_access(anvil_strbuf_t *code,
                                        const char *op,
                                        const char *reg,
                                        const char *base,
                                        int size,
                                        int64_t offset)
{
    if (offset == 0) {
        anvil_strbuf_appendf(code, "\t%s %s, [%s]\n", op, reg, base);
    } else if (mir_offset_fits_scaled_address(size, offset)) {
        anvil_strbuf_appendf(code, "\t%s %s, [%s, #%lld]\n",
                             op, reg, base, (long long)offset);
    } else if (offset >= ARM64_UNSCALED_MIN && offset <= ARM64_UNSCALED_MAX) {
        /* Unscaled form: ldr -> ldur, strb -> sturb, ldrsw -> ldursw. */
        anvil_strbuf_appendf(code, "\t%.2su%s %s, [%s, #%lld]\n",
                             op, op + 2, reg, base, (long long)offset);
    } else {
        arm64_emit_add_offset(code, "x16", base, offset);
        anvil_strbuf_appendf(code, "\t%s %s, [x16]\n", op, reg);
    }
}

static bool mir_emit_label(arm64_mir_emit_t *emit, anvil_mir_block_t block)
{
    anvil_branch_reach_add_label(&emit->reach, block, emit->code.len);
    if (!anvil_obj_emit_block_label(&emit->code, emit->abi->format->local_label_prefix, emit->mir, block))
        return false;
    anvil_strbuf_append(&emit->code, ":\n");
    return true;
}

static bool mir_emit_branch_target(arm64_mir_emit_t *emit,
                                   anvil_mir_block_t block)
{
    block = anvil_mir_layout_target(&emit->layout, block);
    return anvil_obj_emit_block_label(&emit->code, emit->abi->format->local_label_prefix, emit->mir, block);
}

static const char *mir_symbol_prefix(const arm64_mir_emit_t *emit)
{
    return emit->abi->symbol_prefix;
}

static bool mir_symbol_is_local(const char *symbol)
{
    return symbol && symbol[0] == '.';
}

static const char *mir_symbol_ref_prefix(const arm64_mir_emit_t *emit,
                                         const char *symbol)
{
    return mir_symbol_is_local(symbol) ? "" : mir_symbol_prefix(emit);
}

bool arm64_register_name(const char *name)
{
    static const char *const special[] = {"sp", "wsp", "xzr", "wzr", "fp", "lr", "ip0", "ip1", "za", "zt0", "ffr", "vg", "nzcv", "fpcr", "fpsr", "fpmr"};
    char lower[5];
    size_t length = 0;
    while (length < sizeof(lower) - 1 && name[length]) {
        lower[length] = (char)tolower((unsigned char)name[length]);
        length++;
    }
    lower[length] = '\0';
    for (size_t i = 0; !name[length] && i < sizeof(special) / sizeof(special[0]); i++)
        if (!strcmp(lower, special[i]))
            return true;
    /* b, h, s, d, q (FP and SIMD scalars), v (vectors), w, x (general),
     * z (scalable vectors) and p (predicates). */
    char kind = lower[0];
    if (!kind || !strchr("bhsdqvwxzp", kind) || !name[1] || (name[1] == '0' && name[2]))
        return false;
    unsigned number = 0;
    for (const char *digit = name + 1; *digit; digit++) {
        if (*digit < '0' || *digit > '9' || number >= ARM64_NUMBERED_REGISTERS)
            return false;
        number = number * 10 + (unsigned)(*digit - '0');
    }
    return number < (kind == 'p' ? ARM64_PREDICATE_REGISTERS : ARM64_NUMBERED_REGISTERS);
}

/* `symbol` as the assembler reads it: the ABI's prefix (not on a local
 * label), in quotes where it would read as a register. */
static bool mir_symbol_spelling(const arm64_mir_emit_t *emit, const char *symbol, char *buffer, size_t capacity)
{
    return anvil_gnu_symbol_spelling(buffer, capacity, mir_symbol_ref_prefix(emit, symbol), symbol, arm64_register_name);
}

/* After fcmp NZCV is 1000 less, 0110 equal, 0010 greater, 0011 unordered. */
static const anvil_mir_cond_code_t condition_codes[] = {
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 0},     {"ne", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_INTEGER, 0},
    {"lt", MIR_LT, ANVIL_MIR_ORDERS_SIGNED, 0},      {"ge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"le", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0}, {"gt", MIR_GT, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"lo", MIR_LT, ANVIL_MIR_ORDERS_UNSIGNED, 0},    {"hs", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"ls", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0}, {"hi", MIR_GT, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},          {"ne", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"mi", MIR_LT, ANVIL_MIR_ORDERS_FP, 0},          {"pl", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"vs", MIR_UN, ANVIL_MIR_ORDERS_FP, 0},          {"vc", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"hi", MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},     {"ls", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"ge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},     {"lt", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"gt", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},          {"le", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
};

static const anvil_mir_cond_table_t conditions = {condition_codes, sizeof(condition_codes) / sizeof(condition_codes[0])};

/* The code of an integer compare's condition. */
static const char *mir_cmp_cond(anvil_mir_opcode_t op)
{
    const anvil_mir_cond_code_t *code = anvil_mir_cond_code(&conditions, anvil_mir_cond_of_compare(op));
    return code ? code->name : "ne";
}

/* The register frame offsets count from: x29, or sp in a function without
 * a frame, which never moves sp and so would set x29 a frame record below
 * it; `*displacement` (from x29) becomes one from that register. */
static const char *mir_frame_register(const arm64_mir_emit_t *emit, int64_t *displacement)
{
    if (emit->has_frame)
        return "x29";
    *displacement -= ARM64_FRAME_RECORD_BYTES;
    return "sp";
}

/* An access of the caller's stack argument at byte `argument` of its area,
 * which starts above the frame record (x29, x30) that x29 addresses; false
 * when the offset does not fit.  A far offset goes through x16, the
 * indirect call register: a sibling call's stack arguments may be stored
 * so, since its lowering copies the target into x16 after them. */
static bool mir_emit_incoming_stack_access(arm64_mir_emit_t *emit, const char *op, const char *reg, int64_t argument)
{
    int record_offset = 0;
    if (!anvil_mir_isel_stack_offset(argument, ARM64_FRAME_RECORD_BYTES, &record_offset))
        return false;
    int64_t offset = record_offset;
    const char *base = mir_frame_register(emit, &offset);
    if (offset <= ARM64_SCALED_OFFSET_MAX) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, #%lld]\n", op, reg, base, (long long)offset);
    } else {
        arm64_emit_add_offset(&emit->code, "x16", base, offset);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [x16]\n", op, reg);
    }
    return true;
}

static bool mir_prepare_frame(arm64_mir_emit_t *emit)
{
    for (size_t i = 0; i < ARM64_NUMBERED_REGISTERS; i++) {
        emit->gpr_save_offsets[i] = -1;
        emit->fpr_save_offsets[i] = -1;
    }

    if (!anvil_mir_outgoing_area(emit->mir, 8, 0, emit->abi->stack_alignment, &emit->outgoing_size))
        return false;

    /* Callee-saved registers the function uses, given slots in register
     * order so that neighbours pair up (mir_emit_saves). */
    int offset = 0, saved[ARM64_NUMBERED_REGISTERS];
    const arm64_register_convention_t *registers = &arm64_aapcs64_registers;
    size_t count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_GPR, registers->gprs, (size_t)registers->num_gprs,
                                                  registers->call_gpr_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->gpr_save_offsets[saved[c]] = offset += 8;
    /* v8-v15: their preserved low halves. */
    count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_FPR, registers->fprs, (size_t)registers->num_fprs, registers->call_fpr_clobbers,
                                           saved);
    for (size_t c = 0; c < count; c++)
        emit->fpr_save_offsets[saved[c]] = offset += 8;

    /* Addressed downward from x29. */
    anvil_mir_slot_rules_t rules = {8, emit->abi->stack_alignment, 8, 8, true, 0, ARM64_FRAME_RECORD_BYTES};
    if (!anvil_mir_layout_slots(emit->mir, offset, &rules, &emit->frame_slot_offsets, &emit->num_frame_slot_offsets, &emit->spill_offsets,
                                &emit->num_spill_offsets, &offset))
        return false;

    if (!anvil_add_align_int(offset, emit->outgoing_size, 1, &offset) || !anvil_add_align_int(offset, 0, (int)emit->abi->stack_alignment, &emit->frame_size))
        return false;
    emit->has_frame = emit->frame_size > 0 || anvil_mir_needs_frame_record(emit->mir);
    /* Only saves, and sp never moves otherwise: each pair goes with a
     * pre-indexed stp, an odd one in the class pushed last (the FPRs, or
     * the GPRs without FPRs) with a pre-indexed str (mir_push_saves). */
    int gprs = 0, fprs = 0;
    for (int reg = 0; reg < ARM64_NUMBERED_REGISTERS; reg++) {
        gprs += emit->gpr_save_offsets[reg] >= 0;
        fprs += emit->fpr_save_offsets[reg] >= 0;
    }
    emit->push_saves = emit->frame_size > 0 && offset == (gprs + fprs) * 8 && (gprs % 2 == 0 || fprs == 0);
    emit->moves_sp = anvil_mir_moves_stack_pointer(emit->mir);
    for (size_t index = 0; emit->push_saves && index < anvil_mir_num_instrs(emit->mir); index++) {
        anvil_mir_instr_info_t info;
        emit->push_saves = anvil_mir_get_instr_info(emit->mir, index, &info) && !anvil_mir_op_moves_stack_pointer(info.op) && info.op != ANVIL_MIR_OP_VA_START;
    }
    return true;
}

/* Pushes (`store`) or pops the callee-saved registers of a push_saves
 * frame: pairs in slot order (the first lands at x29 - 16), then an odd
 * last one alone in a 16-byte step, at sp, 8 below its slot; popped in
 * reverse. */
static void mir_push_saves(arm64_mir_emit_t *emit, const int *offsets, const char *const *names, int first, int last, bool store, bool cfi)
{
    int regs[ARM64_NUMBERED_REGISTERS], count = 0;
    for (int reg = first; reg <= last; reg++)
        if (offsets[reg] >= 0)
            regs[count++] = reg;
    int pairs = count / 2;
    int alone = count % 2 ? regs[count - 1] : -1;
    if (!store) {
        if (alone >= 0)
            anvil_strbuf_appendf(&emit->code, "\tldr %s, [sp], #16\n", names[alone]);
        for (int pair = pairs - 1; pair >= 0; pair--)
            anvil_strbuf_appendf(&emit->code, "\tldp %s, %s, [sp], #16\n", names[regs[2 * pair + 1]], names[regs[2 * pair]]);
        return;
    }
    for (int pair = 0; pair < pairs; pair++) {
        int reg = regs[2 * pair], next = regs[2 * pair + 1];
        anvil_strbuf_appendf(&emit->code, "\tstp %s, %s, [sp, #-16]!\n", names[next], names[reg]);
        if (cfi)
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %s, %d\n\t.cfi_offset %s, %d\n", names[reg], -offsets[reg] - 16, names[next],
                                 -offsets[next] - 16);
    }
    if (alone >= 0) {
        anvil_strbuf_appendf(&emit->code, "\tstr %s, [sp, #-16]!\n", names[alone]);
        if (cfi)
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %s, %d\n", names[alone], -offsets[alone] - 8 - 16);
    }
}

/* The ABI's prologue part of va_start, for each va_start with a register
 * save area. */
static void mir_emit_variadic_register_save(arm64_mir_emit_t *emit)
{
    if (!emit->abi->emit_va_register_save)
        return;
    for (size_t index = 0; index < anvil_mir_num_instrs(emit->mir); index++)
    {
        anvil_mir_instr_info_t instruction;
        if (!anvil_mir_get_instr_info(emit->mir, index, &instruction))
        {
            emit->failed = true;
            return;
        }
        if (instruction.op == ANVIL_MIR_OP_VA_START && instruction.frame_slot >= 0)
            emit->abi->emit_va_register_save(&emit->code, emit->frame_slot_offsets[instruction.frame_slot], &instruction);
    }
}

/* Saves (`store`) or restores the callee-saved registers first..last that
 * have slots below x29: neighbouring slots as one stp/ldp, others singly. */
static void mir_emit_saves(arm64_mir_emit_t *emit, const int *offsets, const char *const *names, int first, int last, bool store, bool cfi)
{
    for (int reg = first; reg <= last; reg++) {
        if (offsets[reg] < 0)
            continue;
        int next = reg + 1;
        while (next <= last && offsets[next] < 0)
            next++;
        /* The pair's lower slot (the later register) is its address. */
        if (next <= last && offsets[next] == offsets[reg] + 8 && offsets[next] <= 512) {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, [x29, #-%d]\n", store ? "stp" : "ldp", names[next], names[reg], offsets[next]);
            if (cfi)
                anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %s, %d\n\t.cfi_offset %s, %d\n", names[reg], -offsets[reg] - 16, names[next],
                                     -offsets[next] - 16);
            reg = next;
            continue;
        }
        arm64_emit_frame_access(&emit->code, store ? "str" : "ldr", names[reg], offsets[reg]);
        if (cfi)
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %s, %d\n", names[reg], -offsets[reg] - 16);
    }
}

static void mir_emit_frame_entry(arm64_mir_emit_t *emit);

static void mir_emit_prologue(arm64_mir_emit_t *emit)
{
    char symbol[512];
    if (!mir_symbol_spelling(emit, anvil_mir_func_name(emit->mir), symbol, sizeof(symbol))) {
        emit->failed = true;
        return;
    }
    emit->abi->emit_function_header(&emit->code, symbol, anvil_mir_func_linkage(emit->mir));
    bool cfi = emit->abi->format->cfi;
    if (cfi)
        anvil_strbuf_append(&emit->code, "\t.cfi_startproc\n");
    anvil_dwarf_lines_begin(&emit->lines, &emit->code, emit->abi->format, emit->mir);
    if (!emit->has_frame || emit->wrapped) return;
    mir_emit_frame_entry(emit);
}

/* The frame: record, saves, locals (at the entry, or at the frame block). */
static void mir_emit_frame_entry(arm64_mir_emit_t *emit)
{
    bool cfi = emit->abi->format->cfi;
    anvil_strbuf_appendf(&emit->code, "\tstp x29, x30, [sp, #-%d]!\n", ARM64_FRAME_RECORD_BYTES);
    if (cfi)
        anvil_strbuf_appendf(&emit->code, "\t.cfi_def_cfa_offset %d\n\t.cfi_offset x29, -%d\n\t.cfi_offset x30, -%d\n", ARM64_FRAME_RECORD_BYTES,
                             ARM64_FRAME_RECORD_BYTES, ARM64_FRAME_RECORD_BYTES / 2);
    anvil_strbuf_append(&emit->code, "\tmov x29, sp\n");
    if (cfi)
        anvil_strbuf_append(&emit->code, "\t.cfi_def_cfa_register x29\n");
    if (emit->push_saves) {
        mir_push_saves(emit, emit->gpr_save_offsets, arm64_xreg_names, 19, 28, true, cfi);
        mir_push_saves(emit, emit->fpr_save_offsets, arm64_dreg_names, 8, 15, true, cfi);
        return;
    }
    arm64_emit_add_offset(&emit->code, "sp", "sp", -(int64_t)emit->frame_size);

    mir_emit_variadic_register_save(emit);
    mir_emit_saves(emit, emit->gpr_save_offsets, arm64_xreg_names, 19, 28, true, cfi);
    mir_emit_saves(emit, emit->fpr_save_offsets, arm64_dreg_names, 8, 15, true, cfi);
}

/* The epilogue, leaving through `exit`: a return, or a sibling call's
 * branch.  Before the frame block (nothing saved) only the exit. */
static void mir_emit_epilogue(arm64_mir_emit_t *emit, const char *exit)
{
    if (emit->wrapped && emit->block < anvil_mir_frame_block(emit->mir)) {
        anvil_strbuf_append(&emit->code, exit);
        return;
    }
    bool cfi = emit->abi->format->cfi && emit->has_frame;
    if (cfi)
        anvil_strbuf_append(&emit->code, "\t.cfi_remember_state\n");
    if (emit->has_frame) {
        if (emit->push_saves) {
            mir_push_saves(emit, emit->fpr_save_offsets, arm64_dreg_names, 8, 15, false, false);
            mir_push_saves(emit, emit->gpr_save_offsets, arm64_xreg_names, 19, 28, false, false);
        } else {
            mir_emit_saves(emit, emit->fpr_save_offsets, arm64_dreg_names, 8, 15, false, false);
            mir_emit_saves(emit, emit->gpr_save_offsets, arm64_xreg_names, 19, 28, false, false);
            /* sp is x29 already with nothing below the record and nothing
             * allocated on the way. */
            if (emit->frame_size > 0 || emit->moves_sp)
                anvil_strbuf_append(&emit->code, "\tmov sp, x29\n");
        }
        if (cfi)
            anvil_strbuf_appendf(&emit->code, "\t.cfi_def_cfa sp, %d\n", ARM64_FRAME_RECORD_BYTES);
        anvil_strbuf_appendf(&emit->code, "\tldp x29, x30, [sp], #%d\n", ARM64_FRAME_RECORD_BYTES);
        if (cfi)
            anvil_strbuf_append(&emit->code, "\t.cfi_def_cfa_offset 0\n\t.cfi_restore x29\n\t.cfi_restore x30\n");
    }
    anvil_strbuf_append(&emit->code, exit);
    if (cfi)
        anvil_strbuf_append(&emit->code, "\t.cfi_restore_state\n");
}

static void mir_emit_copy(arm64_mir_emit_t *emit,
                          anvil_mir_vreg_t dst,
                          anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = mir_vreg_info_checked(emit, dst);
    const anvil_mir_vreg_info_t *src_info = mir_vreg_info_checked(emit, src);
    const anvil_regalloc_assignment_t *dst_assignment =
        mir_assignment_checked(emit, dst);
    const anvil_regalloc_assignment_t *src_assignment =
        mir_assignment_checked(emit, src);
    if (!dst_info || !src_info || !dst_assignment || !src_assignment) return;

    const char *dst_reg = mir_reg_name(emit, dst);
    const char *src_reg = mir_reg_name(emit, src);
    if (emit->failed) return;
    if (dst_assignment->phys_reg == src_assignment->phys_reg &&
        dst_info->reg_class == src_info->reg_class) {
        return;
    }

    int size = anvil_mir_size_bytes(dst_info->size_bits);
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR && src_info->reg_class == ANVIL_MIR_REG_FPR && size == 16) {
        /* All 128 bits (fmov d would clear the upper half). */
        anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", dst_assignment->phys_reg, src_assignment->phys_reg);
    } else if (dst_info->reg_class == ANVIL_MIR_REG_FPR &&
        src_info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, %s\n", dst_reg, src_reg);
    } else if (dst_info->reg_class == ANVIL_MIR_REG_GPR &&
               src_info->reg_class == ANVIL_MIR_REG_GPR) {
        const char *source = mir_gpr_name_for_size(src_assignment->phys_reg, size);
        anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", dst_reg, source);
    } else if (dst_info->reg_class == ANVIL_MIR_REG_FPR &&
               src_info->reg_class == ANVIL_MIR_REG_GPR) {
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, %s\n", dst_reg, src_reg);
    } else if (dst_info->reg_class == ANVIL_MIR_REG_GPR &&
               src_info->reg_class == ANVIL_MIR_REG_FPR) {
        (void)size;
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, %s\n", dst_reg, src_reg);
    } else {
        emit->failed = true;
    }
}

static bool mir_get_uses2(const anvil_mir_func_t *mir,
                          size_t instr_index,
                          anvil_mir_vreg_t *lhs,
                          anvil_mir_vreg_t *rhs)
{
    *lhs = anvil_mir_get_instr_use(mir, instr_index, 0);
    *rhs = anvil_mir_get_instr_use(mir, instr_index, 1);
    return *lhs != ANVIL_MIR_NO_VREG && *rhs != ANVIL_MIR_NO_VREG;
}

static const char *neon_arrangement(int64_t lane_bits)
{
    return lane_bits == 8 ? "16b" : lane_bits == 16 ? "8h" : lane_bits == 32 ? "4s" : "2d";
}

/* The printer's vector temporary (not allocated, never a reloaded operand). */
#define NEON_TEMP (arm64_aapcs64_registers.vector_temps[0])

static void neon_not(arm64_mir_emit_t *emit, int reg)
{
    anvil_strbuf_appendf(&emit->code, "\tmvn v%d.16b, v%d.16b\n", reg, reg);
}

/* dst = op(a, b) on lanes `t`. */
static void neon_three(arm64_mir_emit_t *emit, const char *op, int dst, int a, int b, const char *t)
{
    anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n", op, dst, t, a, t, b, t);
}

/* Integer compares: the table's instruction with operands swapped for
 * the reversed relations, complemented for !=. */
static void neon_int_compare(arm64_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, int dst, int a, int b)
{
    const char *t = neon_arrangement(info->imm);
    bool swap = info->ir_op == ANVIL_OP_CMP_LT || info->ir_op == ANVIL_OP_CMP_LE || info->ir_op == ANVIL_OP_CMP_ULT ||
                info->ir_op == ANVIL_OP_CMP_ULE;
    neon_three(emit, isa->mnemonic, dst, swap ? b : a, swap ? a : b, t);
    if (info->ir_op == ANVIL_OP_CMP_NE)
        neon_not(emit, dst);
}

/* FP compares from the ordered fcmeq/fcmge/fcmgt (false on NaN), planned
 * by anvil_mir_vector_fcmp; value 1: operands swapped (b >= a is a <= b). */
static const anvil_mir_cond_code_t neon_fp_compares[] = {
    {"fcmeq", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},     {"fcmge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0}, {"fcmgt", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
    {"fcmge", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1}, {"fcmgt", MIR_LT, ANVIL_MIR_ORDERS_FP, 1},
};

typedef struct {
    arm64_mir_emit_t *emit;
    int dst, a, b;
    const char *t;
} neon_fcmp_t;

static void neon_fcmp_compare(void *user, const anvil_mir_cond_code_t *code, bool into_temp)
{
    neon_fcmp_t *f = user;
    neon_three(f->emit, code->name, into_temp ? NEON_TEMP : f->dst, code->value ? f->b : f->a, code->value ? f->a : f->b, f->t);
}

static void neon_fcmp_or_temp(void *user)
{
    neon_fcmp_t *f = user;
    neon_three(f->emit, "orr", f->dst, f->dst, NEON_TEMP, "16b");
}

static void neon_fcmp_invert(void *user)
{
    neon_fcmp_t *f = user;
    neon_not(f->emit, f->dst);
}

static void neon_fcmp_constant(void *user, bool ones)
{
    neon_fcmp_t *f = user;
    anvil_strbuf_appendf(&f->emit->code, "\tmovi v%d.2d, #%s\n", f->dst, ones ? "0xffffffffffffffff" : "0");
}

static void neon_fcmp(arm64_mir_emit_t *emit, const anvil_mir_instr_info_t *info, int dst, int a, int b)
{
    static const anvil_mir_cond_table_t compares = {neon_fp_compares, sizeof(neon_fp_compares) / sizeof(neon_fp_compares[0])};
    static const anvil_mir_vector_fcmp_ops_t ops = {neon_fcmp_compare, neon_fcmp_or_temp, neon_fcmp_invert, neon_fcmp_constant};
    neon_fcmp_t f = {emit, dst, a, b, neon_arrangement(info->imm)};
    if (!anvil_mir_vector_fcmp_emit(&compares, info->fcmp_pred, &ops, &f))
        emit->failed = true;
}

/* Lane select: dst = mask ? then : else, with the bitwise-select form
 * that leaves whichever input dst aliases (bsl takes the mask in dst, bit
 * the else value, bif the then value). */
static void neon_select(arm64_mir_emit_t *emit, int dst, int mask, int then_value, int else_value)
{
    if (dst == mask) {
        neon_three(emit, "bsl", dst, then_value, else_value, "16b");
    } else if (dst == else_value) {
        neon_three(emit, "bit", dst, then_value, mask, "16b");
    } else if (dst == then_value) {
        neon_three(emit, "bif", dst, else_value, mask, "16b");
    } else {
        anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", dst, else_value);
        neon_three(emit, "bit", dst, then_value, mask, "16b");
    }
}

static char neon_lane_letter(int64_t lane_bits)
{
    return lane_bits == 8 ? 'b' : lane_bits == 16 ? 'h' : lane_bits == 32 ? 's' : 'd';
}

/* A reduction into scalar register `dst` (a general register, or the FP
 * register of an FP result).  A lane mask ORs through its largest byte. */
static void neon_reduce(arm64_mir_emit_t *emit, size_t instr_index, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info,
                        anvil_mir_vreg_t source, int dst, int vector)
{
    int t1 = arm64_aapcs64_registers.vector_temps[0], t2 = arm64_aapcs64_registers.vector_temps[1];
    const char *t = neon_arrangement(info->imm);
    char lane = neon_lane_letter(info->imm);
    if (info->ir_op == ANVIL_OP_REDUCE_FADD) {
        if (info->imm == 32)
            anvil_strbuf_appendf(&emit->code, "\tfaddp v%d.4s, v%d.4s, v%d.4s\n\tfaddp s%d, v%d.2s\n", t1, vector, vector, dst, t1);
        else
            anvil_strbuf_appendf(&emit->code, "\tfaddp d%d, v%d.2d\n", dst, vector);
        return;
    }
    if (info->ir_op == ANVIL_OP_REDUCE_OR && anvil_vector_mir_is_mask(emit->mir, instr_index, source)) {
        /* The largest byte is 0xff exactly when a lane is set. */
        anvil_strbuf_appendf(&emit->code, "\tumaxv b%d, v%d.16b\n\tfmov %s, s%d\n\tsxtb %s, %s\n", t1, vector, arm64_wreg_names[dst], t1,
                             arm64_xreg_names[dst], arm64_wreg_names[dst]);
        return;
    }
    if (isa->form == ARM64_FORM_ACROSS) {
        anvil_strbuf_appendf(&emit->code, "\t%s %c%d, v%d.%s\n", isa->mnemonic, lane, t1, vector, t);
    } else if (isa->form == ARM64_FORM_HALVES) {
        /* Halves folded: 8 bytes, then 4, 2 and 1 down to the lane; a
         * multiply by lanes, the bitwise operations by bytes. */
        const char *c = info->ir_op == ANVIL_OP_REDUCE_MUL ? t : "16b";
        unsigned bytes[ANVIL_VECTOR_FOLD_STEPS_MAX];
        size_t steps = anvil_vector_fold_steps((unsigned)info->imm, false, bytes);
        for (size_t step = 0; step < steps; step++) {
            int from = step ? t1 : vector, rotated = step ? t2 : t1;
            anvil_strbuf_appendf(&emit->code, "\text v%d.16b, v%d.16b, v%d.16b, #%u\n\t%s v%d.%s, v%d.%s, v%d.%s\n", rotated, from, from, bytes[step],
                                 isa->mnemonic, t1, c, t1, c, step ? rotated : from, c);
        }
    } else {
        emit->failed = true;
        return;
    }
    if (info->imm == 64)
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, d%d\n", arm64_xreg_names[dst], t1);
    else
        anvil_strbuf_appendf(&emit->code, "\tumov %s, v%d.%c[0]\n", arm64_wreg_names[dst], t1, lane);
}

/* d = a + the narrow lanes of x summed into a's lanes (ACCUM_*): pairwise
 * widening adds into the temporary while more than one doubling remains,
 * then the table's accumulating form (uadalp/sadalp) on d. */
static void neon_accumulate(arm64_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, int d, int a, int x)
{
    const char *pairwise = info->ir_op == ANVIL_OP_ACCUM_SEXT ? "saddlp" : "uaddlp";
    unsigned acc_bits = (unsigned)info->imm, bits = acc_bits / info->widening;
    int source = x;
    for (; bits * 2 < acc_bits; bits *= 2) {
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", pairwise, NEON_TEMP, neon_arrangement(bits * 2), source, neon_arrangement(bits));
        source = NEON_TEMP;
    }
    if (d != a) {
        if (d == source) {
            anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", NEON_TEMP, source);
            source = NEON_TEMP;
        }
        anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", d, a);
    }
    anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", isa->mnemonic, d, neon_arrangement(acc_bits), source, neon_arrangement(bits));
}

/* A scalar operation the table prices: fmadd d, a, b, c; fsqrt d, a; the
 * bit counts and byte swaps. */
static void mir_emit_scalar(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(arm64_vector_isa, arm64_vector_isa_count, emit->mir, instr_index, info, anvil_mir_func_cpu_features(emit->mir));
    const char *names[4] = {NULL};
    for (size_t operand = 0; isa && operand <= info->num_uses && operand < 4; operand++) {
        anvil_mir_vreg_t vreg = operand ? anvil_mir_get_instr_use(emit->mir, instr_index, operand - 1) : info->def;
        names[operand] = vreg == ANVIL_MIR_NO_VREG ? NULL : mir_reg_name(emit, vreg);
    }
    if (!isa || info->num_uses > 3) {
        emit->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_ROTL) {
        /* A constant count is ror by width minus it; otherwise x16 (IP0,
         * never allocated) takes the negated count; only its low bits
         * count, so a word count serves a doubleword rotate. */
        bool wide = info->imm == 64;
        int64_t constant;
        if (names[0] && names[1] && anvil_mir_isel_constant(&emit->isel, anvil_mir_get_instr_use(emit->mir, instr_index, 1), &constant)) {
            int64_t width = wide ? 64 : 32;
            anvil_strbuf_appendf(&emit->code, "\tror %s, %s, #%d\n", names[0], names[1], (int)((width - (constant & (width - 1))) & (width - 1)));
            return;
        }
        const anvil_regalloc_assignment_t *count = mir_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, instr_index, 1));
        if (!count || !names[0] || !names[1]) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\tneg %s, %s\n\tror %s, %s, %s\n", wide ? "x16" : "w16",
                             wide ? arm64_xreg_names[count->phys_reg] : arm64_wreg_names[count->phys_reg], names[0], names[1], wide ? "x16" : "w16");
        return;
    }
    if (info->ir_op == ANVIL_OP_CTTZ && names[0] && names[1]) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n\tclz %s, %s\n", isa->mnemonic, names[0], names[1], names[0], names[0]);
        return;
    }
    if (info->ir_op == ANVIL_OP_CTPOP && names[1]) {
        /* The bytes' counts summed across the vector temporary; the sum
         * reaches the result zero-extended. */
        const anvil_regalloc_assignment_t *d = mir_assignment_checked(emit, info->def);
        if (!d) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\tfmov %c%d, %s\n\t%s v%d.8b, v%d.8b\n\taddv b%d, v%d.8b\n\tfmov %s, s%d\n", info->imm == 64 ? 'd' : 's',
                             NEON_TEMP, names[1], isa->mnemonic, NEON_TEMP, NEON_TEMP, NEON_TEMP, NEON_TEMP, arm64_wreg_names[d->phys_reg], NEON_TEMP);
        return;
    }
    if (info->ir_op == ANVIL_OP_ABS) {
        if (names[0] && names[1])
            anvil_strbuf_appendf(&emit->code, "\tcmp %s, #0\n\t%s %s, %s, mi\n", names[1], isa->mnemonic, names[0], names[1]);
        else
            emit->failed = true;
        return;
    }
    if ((info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH) && info->imm == 32) {
        /* The upper word of the 64-bit product, zero-extended like any
         * 32-bit result. */
        const anvil_regalloc_assignment_t *d = mir_assignment_checked(emit, info->def);
        if (d && names[1] && names[2])
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n\tlsr %s, %s, #32\n", isa->mnemonic, arm64_xreg_names[d->phys_reg], names[1],
                                 names[2], arm64_xreg_names[d->phys_reg], arm64_xreg_names[d->phys_reg]);
        else
            emit->failed = true;
        return;
    }
    if (!anvil_vector_isa_print(&emit->code, isa->mnemonic, names, info->num_uses + 1))
        emit->failed = true;
}

/* The arrangement of the low 64 bits holding lanes of `lane_bits`. */
static const char *neon_half_arrangement(int64_t lane_bits)
{
    return lane_bits == 8 ? "8b" : lane_bits == 16 ? "4h" : "2s";
}

/* The in-place conversion that follows a widening or precedes a
 * narrowing across lane kinds; NULL for none. */
static const char *neon_lane_convert(anvil_op_t operation)
{
    switch (operation) {
    case ANVIL_OP_SITOFP:
        return "scvtf";
    case ANVIL_OP_UITOFP:
        return "ucvtf";
    case ANVIL_OP_FPTOSI:
        return "fcvtzs";
    case ANVIL_OP_FPTOUI:
        return "fcvtzu";
    default:
        return NULL;
    }
}

/* WIDEN_LOW/HIGH of `a`, or NARROW of `a` and `b`, into d, lanes of the
 * result's width (info->imm).  The second narrowing step reads the high
 * input after d is written, so it moves to the temp first when d holds
 * it. */
static void neon_convert(arm64_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, int d, int a, int b)
{
    int64_t bits = info->imm;
    const char *wide = neon_arrangement(bits), *convert = neon_lane_convert(info->ir_op);
    if (info->vector_shape != ANVIL_VECTOR_SHAPE_NARROW) {
        bool high = info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH;
        anvil_strbuf_appendf(&emit->code, "\t%s%s v%d.%s, v%d.%s\n", isa->mnemonic, high ? "2" : "", d, wide, a,
                             high ? neon_arrangement(bits / 2) : neon_half_arrangement(bits / 2));
        if (convert)
            anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", convert, d, wide, d, wide);
        return;
    }
    const char *source = neon_arrangement(bits * 2);
    if (info->ir_op == ANVIL_OP_TRUNC) {
        neon_three(emit, isa->mnemonic, d, a, b, wide);
        return;
    }
    if (info->ir_op == ANVIL_OP_FPTRUNC) {
        int high = b;
        if (d == b && d != a) {
            anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", NEON_TEMP, b);
            high = NEON_TEMP;
        }
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n\t%s2 v%d.%s, v%d.%s\n", isa->mnemonic, d, neon_half_arrangement(bits), a, source,
                             isa->mnemonic, d, wide, high, source);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n\t%s v%d.%s, v%d.%s\n", isa->mnemonic, NEON_TEMP, source, b, source, isa->mnemonic, d,
                         source, a, source);
    neon_three(emit, "uzp1", d, d, NEON_TEMP, wide);
}

/* d = acc + the products of the lanes of x and y summed into acc's lanes
 * (DOT_*): one sdot/udot/usdot (the rows needing DOTPROD or I8MM); the
 * long multiply-add and its high-half form for lanes half as wide; for
 * lanes a quarter as wide, the long products of each half in the temporary
 * accumulated pairwise (sadalp/uadalp).  The accumulating forms write their
 * destination: acc goes there first, through the temporary when the
 * destination holds x or y (byte products: their sum in the temporary,
 * added to acc last). */
static void neon_dot(arm64_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, int d, int acc, int x, int y)
{
    unsigned acc_bits = (unsigned)info->imm, bits = acc_bits / info->widening;
    const char *wide = neon_arrangement(acc_bits), *lanes = neon_arrangement(bits), *half = neon_half_arrangement(bits);
    bool single = (isa->features & (ANVIL_FEATURE_ARM64_DOTPROD | ANVIL_FEATURE_ARM64_I8MM)) != 0;
    if (info->widening == 4 && !single) {
        bool sign = info->ir_op == ANVIL_OP_DOT_SEXT;
        const char *product = neon_arrangement(bits * 2), *pairwise = sign ? "sadalp" : "uadalp";
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, NEON_TEMP, product, x, half, y, half);
        if (d != x && d != y) {
            if (d != acc)
                anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", d, acc);
            anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", pairwise, d, wide, NEON_TEMP, product);
            anvil_strbuf_appendf(&emit->code, "\t%s2 v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, NEON_TEMP, product, x, lanes, y, lanes);
            anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", pairwise, d, wide, NEON_TEMP, product);
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", sign ? "saddlp" : "uaddlp", NEON_TEMP, wide, NEON_TEMP, product);
        anvil_strbuf_appendf(&emit->code, "\t%s2 v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, d, product, x, lanes, y, lanes);
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", pairwise, NEON_TEMP, wide, d, product);
        neon_three(emit, "add", d, NEON_TEMP, acc, wide);
        return;
    }
    int work = d == acc || (d != x && d != y) ? d : NEON_TEMP;
    if (work != acc)
        anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", work, acc);
    if (single)
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, work, wide, x, lanes, y, lanes);
    else
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n\t%s2 v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, work, wide, x, half, y,
                             half, isa->mnemonic, work, wide, x, lanes, y, lanes);
    if (work != d)
        anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", d, work);
}

/* A masked access by a count (SVE): whilelo sets p0 (never allocated) for
 * the first `count` lanes, then ld1 (lanes past them zero) or st1 of the
 * vector's SVE register, at its 128 bits or more. */
static void sve_masked_access(arm64_mir_emit_t *emit, const anvil_vector_isa_t *isa, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    bool store = info->ir_op == ANVIL_OP_MASKED_STORE;
    anvil_mir_vreg_t count = anvil_mir_get_instr_use(emit->mir, instr_index, store ? 2 : 1);
    const anvil_regalloc_assignment_t *address = mir_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, instr_index, store ? 1 : 0));
    const anvil_regalloc_assignment_t *lanes = mir_assignment_checked(emit, count);
    const anvil_regalloc_assignment_t *value = mir_assignment_checked(emit, store ? anvil_mir_get_instr_use(emit->mir, instr_index, 0) : info->def);
    const anvil_mir_vreg_info_t *count_info = mir_vreg_info_checked(emit, count);
    if (!address || !lanes || !value || !count_info) {
        emit->failed = true;
        return;
    }
    char element = neon_lane_letter(info->imm);
    char access = info->imm == 32 ? 'w' : element;
    bool wide = count_info->size_bits > 32;
    anvil_strbuf_appendf(&emit->code, "\twhilelo p0.%c, %s, %s\n", element, wide ? "xzr" : "wzr",
                         wide ? arm64_xreg_names[lanes->phys_reg] : arm64_wreg_names[lanes->phys_reg]);
    anvil_strbuf_appendf(&emit->code, "\t%s%c {z%d.%c}, p0%s, [%s]\n", isa->mnemonic, access, value->phys_reg, element, store ? "" : "/z",
                         arm64_xreg_names[address->phys_reg]);
}

/* A lane-wise operation, as the NEON table names it for this CPU. */
static void mir_emit_vector(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(arm64_vector_isa, arm64_vector_isa_count, emit->mir, instr_index, info, anvil_mir_func_cpu_features(emit->mir));
    if (isa && anvil_op_is_masked_access(info->ir_op)) {
        sve_masked_access(emit, isa, instr_index, info);
        return;
    }
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    const anvil_regalloc_assignment_t *d = mir_assignment_checked(emit, info->def);
    const anvil_regalloc_assignment_t *a = lhs == ANVIL_MIR_NO_VREG ? NULL : mir_assignment_checked(emit, lhs);
    const anvil_mir_vreg_info_t *a_info = lhs == ANVIL_MIR_NO_VREG ? NULL : mir_vreg_info_checked(emit, lhs);
    if (!isa || !d || !a || !a_info) {
        emit->failed = true;
        return;
    }
    const char *t = neon_arrangement(info->imm);
    if (anvil_op_is_reduction(info->ir_op)) {
        neon_reduce(emit, instr_index, isa, info, lhs, d->phys_reg, a->phys_reg);
        return;
    }
    if (info->ir_op == ANVIL_OP_SPLAT) {
        if (a_info->reg_class == ANVIL_MIR_REG_FPR)
            anvil_strbuf_appendf(&emit->code, "\tdup v%d.%s, v%d.%s[0]\n", d->phys_reg, t, a->phys_reg, info->imm == 32 ? "s" : "d");
        else
            anvil_strbuf_appendf(&emit->code, "\tdup v%d.%s, %s\n", d->phys_reg, t,
                                 info->imm == 64 ? arm64_xreg_names[a->phys_reg] : arm64_wreg_names[a->phys_reg]);
        return;
    }

    if (info->ir_op == ANVIL_OP_BSWAP || info->ir_op == ANVIL_OP_CTPOP) {
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.16b, v%d.16b\n", isa->mnemonic, d->phys_reg, a->phys_reg);
        for (int64_t bits = 16; info->ir_op == ANVIL_OP_CTPOP && bits <= info->imm; bits *= 2)
            anvil_strbuf_appendf(&emit->code, "\tuaddlp v%d.%s, v%d.%s\n", d->phys_reg, neon_arrangement(bits), d->phys_reg,
                                 neon_arrangement(bits / 2));
        return;
    }
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_LOW || info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH) {
        neon_convert(emit, isa, info, d->phys_reg, a->phys_reg, -1);
        return;
    }
    if (info->num_uses == 1) {
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s\n", isa->mnemonic, d->phys_reg, t, a->phys_reg, t);
        return;
    }

    anvil_mir_vreg_t rhs = info->num_uses > 1 ? anvil_mir_get_instr_use(emit->mir, instr_index, 1) : ANVIL_MIR_NO_VREG;
    const anvil_regalloc_assignment_t *b = rhs == ANVIL_MIR_NO_VREG ? NULL : mir_assignment_checked(emit, rhs);
    /* The third operand of a select, a dot product or a fused multiply-add. */
    anvil_mir_vreg_t third = info->num_uses > 2 ? anvil_mir_get_instr_use(emit->mir, instr_index, 2) : ANVIL_MIR_NO_VREG;
    const anvil_regalloc_assignment_t *c = third == ANVIL_MIR_NO_VREG ? NULL : mir_assignment_checked(emit, third);
    bool three = info->ir_op == ANVIL_OP_SELECT || info->ir_op == ANVIL_OP_FMA || anvil_op_is_dot(info->ir_op);
    if (!b || (three && !c) || (anvil_op_is_dot(info->ir_op) && !info->widening)) {
        emit->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_SELECT) {
        neon_select(emit, d->phys_reg, a->phys_reg, b->phys_reg, c->phys_reg);
        return;
    }
    if (anvil_op_is_dot(info->ir_op)) {
        neon_dot(emit, isa, info, d->phys_reg, a->phys_reg, b->phys_reg, c->phys_reg);
        return;
    }
    if (info->widening) {
        neon_accumulate(emit, isa, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_NARROW) {
        neon_convert(emit, isa, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (info->ir_op == ANVIL_OP_FCMP) {
        neon_fcmp(emit, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (info->ir_op == ANVIL_OP_FMA) {
        /* fmla accumulates into its destination: c goes there first,
         * through the temp when the destination holds a or b. */
        int work = d->phys_reg == c->phys_reg || (d->phys_reg != a->phys_reg && d->phys_reg != b->phys_reg) ? d->phys_reg : NEON_TEMP;
        if (work != c->phys_reg)
            anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", work, c->phys_reg);
        neon_three(emit, isa->mnemonic, work, a->phys_reg, b->phys_reg, t);
        if (work != d->phys_reg)
            anvil_strbuf_appendf(&emit->code, "\tmov v%d.16b, v%d.16b\n", d->phys_reg, work);
        return;
    }
    if (anvil_op_is_compare(info->ir_op)) {
        neon_int_compare(emit, isa, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    bool shift = anvil_op_is_shift(info->ir_op);
    if (!shift) {
        bool bitwise = info->ir_op == ANVIL_OP_AND || info->ir_op == ANVIL_OP_OR || info->ir_op == ANVIL_OP_XOR;
        const char *lanes = bitwise ? "16b" : t;
        anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, d->phys_reg, lanes, a->phys_reg, lanes, b->phys_reg,
                             lanes);
        return;
    }

    /* ushl/sshl shift left by a signed count per lane: a right shift is a
     * left shift by the negated count. */
    bool right = info->ir_op != ANVIL_OP_SHL;
    int count = b->phys_reg;
    if (isa->shape == ANVIL_VECTOR_SHAPE_UNIFORM) {
        const char *gpr = info->imm == 64 ? arm64_xreg_names[b->phys_reg] : arm64_wreg_names[b->phys_reg];
        anvil_strbuf_appendf(&emit->code, "\tdup v%d.%s, %s\n", NEON_TEMP, t, gpr);
        count = NEON_TEMP;
    }
    if (right) {
        anvil_strbuf_appendf(&emit->code, "\tneg v%d.%s, v%d.%s\n", NEON_TEMP, t, count, t);
        count = NEON_TEMP;
    }
    anvil_strbuf_appendf(&emit->code, "\t%s v%d.%s, v%d.%s, v%d.%s\n", isa->mnemonic, d->phys_reg, t, a->phys_reg, t, count, t);
}

static bool mir_pre_index(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info);

/* A pending fold: the instruction it prints at (SIZE_MAX: none pending)
 * and the values it then reads from registers. */
typedef struct {
    size_t at;
    anvil_mir_vreg_t reads[2];
} mir_pending_fold_t;

enum { MIR_PENDING_FOLDS = 11 };

/* Every fold that may be pending, with its reads (cinc reads its operands
 * where they were defined, csetm and an AND's test the flags: none
 * listed). */
static void mir_pending_folds(const arm64_mir_emit_t *emit, mir_pending_fold_t folds[MIR_PENDING_FOLDS])
{
    const mir_pending_fold_t pending[] = {
        {emit->shift_target, {emit->shift_source, ANVIL_MIR_NO_VREG}},
        {emit->madd_target, {emit->madd_factors[0], emit->madd_factors[1]}},
        {emit->field_target, {emit->field_source, ANVIL_MIR_NO_VREG}},
        {emit->cinc_at, {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG}},
        {emit->csetm_at, {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG}},
        {emit->arm_at, {emit->arm_source, ANVIL_MIR_NO_VREG}},
        {emit->test_at, {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG}},
        {emit->bit_test_at, {emit->bit_source, ANVIL_MIR_NO_VREG}},
        {emit->insert.insert, {emit->insert.base, emit->insert.field}},
        {emit->complement_at, {emit->complement_operands[0], emit->complement_operands[1]}},
        {emit->widening_at, {emit->widening_sources[0], emit->widening_sources[1]}},
    };
    _Static_assert(sizeof(pending) / sizeof(pending[0]) == MIR_PENDING_FOLDS, "every pending fold listed");
    memcpy(folds, pending, sizeof(pending));
}

/* Whether instruction `index` prints as part of another: a pending fold
 * printing there or taking it (a folded shift, extension, product,
 * bitfield, insert, complement or widening product, cinc, csetm, a
 * select's arm, an AND's test, a bit test), or skipped (a pair's second
 * access, a post-indexed access's add); or of a carry chain as well
 * (mir_claimed: every fold asks it before taking an instruction; the folds
 * taking an access also check its pre_disp and that its base is a whole
 * address, anvil_mir_isel_whole_address). */
static bool mir_folded(const arm64_mir_emit_t *emit, size_t index)
{
    if (index == SIZE_MAX)
        return false;
    mir_pending_fold_t pending[MIR_PENDING_FOLDS];
    mir_pending_folds(emit, pending);
    for (size_t p = 0; p < MIR_PENDING_FOLDS; p++)
        if (pending[p].at == index)
            return true;
    return emit->skip && emit->skip[index];
}

static bool mir_claimed(const arm64_mir_emit_t *emit, size_t index)
{
    return mir_folded(emit, index) || anvil_mir_isel_carry_claims(&emit->carry, index);
}

/* A shift of a register by a constant read only by an add, sub, and, orr
 * or eor shortly after, as its second operand (either, when the operation
 * commutes), with nothing writing the shifted register between: the
 * reader shifts the operand itself.  Prints nothing when it folds. */
static bool mir_fold_shift(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source, int64_t imm)
{
    unsigned width = mir_gpr_width(emit->mir, source);
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(emit->mir, info->def);
    const char *kind = info->op == ANVIL_MIR_OP_SHL || info->op == ANVIL_MIR_OP_MUL ? "lsl" : info->op == ANVIL_MIR_OP_SHR ? "lsr"
                     : info->op == ANVIL_MIR_OP_SAR                                 ? "asr"
                                                                                    : NULL;
    unsigned amount = (unsigned)(imm & (int64_t)(width - 1));
    if (info->op == ANVIL_MIR_OP_MUL && anvil_mir_isel_mul_form(imm, width, &amount) != ANVIL_MIR_MUL_SHIFT)
        return false;
    if (!kind || emit->shift_target != SIZE_MAX || !def_info || mir_gpr_width(emit->mir, info->def) != width)
        return false;
    size_t reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || mir_claimed(emit, reader) || !anvil_mir_get_instr_info(emit->mir, reader, &next) || next.num_uses != 2 ||
        next.def == ANVIL_MIR_NO_VREG)
        return false;
    bool commutes = next.op == ANVIL_MIR_OP_ADD || next.op == ANVIL_MIR_OP_AND || next.op == ANVIL_MIR_OP_OR || next.op == ANVIL_MIR_OP_XOR;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(emit->mir, next.def);
    if (!(commutes || next.op == ANVIL_MIR_OP_SUB) || !result || result->reg_class != ANVIL_MIR_REG_GPR || mir_gpr_width(emit->mir, next.def) != width)
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, reader, 0), rhs = anvil_mir_get_instr_use(emit->mir, reader, 1);
    int64_t other_imm;
    if (lhs == rhs || (rhs != info->def && !(commutes && lhs == info->def)) || mir_rhs_immediate(emit, reader, &next, &other_imm))
        return false;
    emit->shift_target = reader;
    emit->shift_def = info->def;
    emit->shift_source = source;
    emit->shift_kind = kind;
    emit->shift_amount = amount;
    emit->shift_extends = false;
    return true;
}

/* A rotate-and-mask as one bitfield move: the field the mask keeps comes
 * from one run of source bits, landing at bit 0 (ubfx, bfxil: `at_zero`)
 * or taken from bit 0 (ubfiz, bfi). */
static bool mir_field_shape(const anvil_rotate_mask_t *rm, bool *at_zero, unsigned *lsb, unsigned *width)
{
    unsigned begin, end;
    if (!anvil_rotate_mask_run(rm, &begin, &end))
        return false;
    unsigned w = rm->width, lo = w - 1 - end, hi = w - 1 - begin;
    unsigned from = (lo + w - rm->rotate) % w, to = (hi + w - rm->rotate) % w;
    if (from > to || (lo != 0 && from != 0))
        return false;
    *width = hi - lo + 1;
    *at_zero = lo == 0;
    *lsb = lo == 0 ? from : lo;
    return true;
}

static bool mir_unsigned_field(const anvil_rotate_mask_t *rm, const char **op, unsigned *lsb, unsigned *width)
{
    bool at_zero;
    if (!mir_field_shape(rm, &at_zero, lsb, width))
        return false;
    *op = at_zero ? "ubfx" : "ubfiz";
    return true;
}

static bool mir_spells_insert(void *ctx, const anvil_rotate_mask_t *rm)
{
    (void)ctx;
    bool at_zero;
    unsigned lsb, width;
    return mir_field_shape(rm, &at_zero, &lsb, &width);
}

/* The first instruction of a bit-field insert (anvil_mir_bitfield_insert)
 * no pending fold reads: the others print nothing, the OR bfi or bfxil. */
static bool mir_start_insert(arm64_mir_emit_t *emit, size_t instr_index)
{
    if (!emit->skip || emit->insert.insert != SIZE_MAX)
        return false;
    anvil_bitfield_insert_t found;
    if (!anvil_mir_bitfield_insert(emit->mir, &emit->isel, instr_index, 32, mir_spells_insert, NULL, &found))
        return false;
    if (mir_claimed(emit, found.insert))
        return false;
    for (size_t m = 0; m < found.count; m++) {
        if (mir_claimed(emit, found.members[m]))
            return false;
    }
    for (size_t m = 0; m < found.count; m++)
        emit->skip[found.members[m]] = found.members[m] != instr_index;
    emit->insert = found;
    return true;
}

/* The first extension of a product of two words extended alike
 * (anvil_mir_isel_widening_multiply): both print nothing, the product
 * smull or umull. */
static bool mir_start_widening(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if ((info->op != ANVIL_MIR_OP_SEXT && info->op != ANVIL_MIR_OP_ZEXT) || !emit->skip || emit->widening_at != SIZE_MAX)
        return false;
    anvil_mir_widening_t found;
    size_t other, at = anvil_mir_isel_widening_start(emit->mir, &emit->isel, instr_index, &found, &other);
    if (at == SIZE_MAX || found.is_signed[0] != found.is_signed[1] || mir_claimed(emit, instr_index) || mir_claimed(emit, other) || mir_claimed(emit, at))
        return false;
    emit->skip[other] = true;
    emit->widening_at = at;
    emit->widening_sources[0] = found.source[0];
    emit->widening_sources[1] = found.source[1];
    emit->widening_kind = found.is_signed[0] ? 's' : 'u';
    return true;
}

/* A complement fold (anvil_mir_isel_complement): bic, orn or eon at the
 * logic operation, eon at the complement of an XOR (no complemented AND
 * or OR). */
static bool mir_start_complement(arm64_mir_emit_t *emit, size_t instr_index)
{
    anvil_mir_isel_complement_t found;
    if (emit->complement_at != SIZE_MAX || !emit->skip || !anvil_mir_isel_complement(emit->mir, &emit->isel, instr_index, &found) ||
        (found.result && found.logic != ANVIL_MIR_OP_XOR) || mir_claimed(emit, instr_index) || mir_claimed(emit, found.at))
        return false;
    emit->complement_at = found.at;
    emit->complement_form = found.logic == ANVIL_MIR_OP_AND ? "bic" : found.logic == ANVIL_MIR_OP_OR ? "orn" : "eon";
    emit->complement_operands[0] = found.operands[0];
    emit->complement_operands[1] = found.operands[1];
    return true;
}

static void mir_emit_complement(arm64_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    emit->complement_at = SIZE_MAX;
    const char *dst = mir_reg_name(emit, info->def), *a = mir_reg_name(emit, emit->complement_operands[0]);
    const char *b = mir_reg_name(emit, emit->complement_operands[1]);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", emit->complement_form, dst, a, b);
}

/* The OR of a bit-field insert: base copied into the result unless there,
 * then the field moved in. */
static void mir_emit_insert(arm64_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    anvil_bitfield_insert_t insert = emit->insert;
    emit->insert.insert = SIZE_MAX;
    const anvil_regalloc_assignment_t *to = anvil_mir_get_assignment(emit->mir, info->def);
    const anvil_regalloc_assignment_t *base = anvil_mir_get_assignment(emit->mir, insert.base);
    const anvil_regalloc_assignment_t *field = anvil_mir_get_assignment(emit->mir, insert.field);
    bool at_zero;
    unsigned lsb, width;
    const anvil_regalloc_assignment_t *registers[] = {to, base, field};
    bool named = mir_field_shape(&insert.rm, &at_zero, &lsb, &width);
    for (size_t r = 0; r < sizeof(registers) / sizeof(registers[0]) && named; r++)
        named = registers[r] && registers[r]->phys_reg >= 0 && registers[r]->phys_reg < ARM64_GENERAL_REGISTERS;
    if (!named) {
        emit->failed = true;
        return;
    }
    int bytes = anvil_mir_size_bytes(insert.rm.width);
    const char *dst = mir_gpr_name_for_size(to->phys_reg, bytes);
    if (to->phys_reg != base->phys_reg)
        anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", dst, mir_gpr_name_for_size(base->phys_reg, bytes));
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, #%u, #%u\n", at_zero ? "bfxil" : "bfi", dst, mir_gpr_name_for_size(field->phys_reg, bytes), lsb,
                         width);
}

/* `op d, source, #lsb, #width` printed at `reader` in place of it. */
static void mir_claim_field(arm64_mir_emit_t *emit, size_t reader, anvil_mir_vreg_t source, unsigned bits, const char *op, unsigned lsb,
                            unsigned width)
{
    emit->field_bits = bits;
    emit->field_target = reader;
    emit->field_source = source;
    emit->field_op = op;
    emit->field_lsb = lsb;
    emit->field_width = width;
}

/* The shift or mask at `instr_index` composed with its only reader (a
 * shift or mask by a constant, or an arithmetic right shift after a left
 * one) into one bitfield move printed at the reader: ubfx/ubfiz, or
 * sbfx/sbfiz for (x << a) >> b with a sign. */
static bool mir_fold_field(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, int64_t imm)
{
    if (emit->field_target != SIZE_MAX || !emit->skip)
        return false;
    anvil_rotate_mask_t rm;
    size_t reader, between;
    anvil_mir_vreg_t source;
    const char *op;
    unsigned lsb, width, bits;
    if (anvil_mir_rotate_mask_pair(emit->mir, &emit->isel, instr_index, 32, &rm, &reader, &between, &source) && mir_unsigned_field(&rm, &op, &lsb, &width)) {
        bits = rm.width;
    } else {
        between = SIZE_MAX;
        bits = mir_gpr_width(emit->mir, info->def);
        anvil_mir_instr_info_t next;
        int64_t right;
        reader = info->op == ANVIL_MIR_OP_SHL ? anvil_mir_isel_fold_reader(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, false) : SIZE_MAX;
        if (reader == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, reader, &next) || next.op != ANVIL_MIR_OP_SAR ||
            anvil_mir_get_instr_use(emit->mir, reader, 0) != info->def || !mir_rhs_immediate(emit, reader, &next, &right) ||
            mir_gpr_width(emit->mir, next.def) != bits)
            return false;
        unsigned left = (unsigned)(imm & (int64_t)(bits - 1)), shift = (unsigned)(right & (int64_t)(bits - 1));
        source = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
        op = shift >= left ? "sbfx" : "sbfiz";
        lsb = shift >= left ? shift - left : left - shift;
        width = bits - (shift >= left ? shift : left);
    }
    if (mir_claimed(emit, reader) || (between != SIZE_MAX && mir_claimed(emit, between)))
        return false;
    if (between != SIZE_MAX)
        emit->skip[between] = true;
    mir_claim_field(emit, reader, source, bits, op, lsb, width);
    return true;
}

/* The add, sub or and just printed at code offset `at` writes `def`; its
 * S form (adds, subs, ands) would set the flags from the result. */
static void mir_offer_flags(arm64_mir_emit_t *emit, anvil_mir_vreg_t def, size_t at, const char *spelling)
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, def);
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, def);
    if (assignment && !assignment->spilled && info && info->reg_class == ANVIL_MIR_REG_GPR)
        anvil_print_flags_offer(&emit->flags, assignment->phys_reg, (int)mir_gpr_width(emit->mir, def) / 8, at, strlen(spelling) - 1, spelling);
}

/* x & c tested against zero (anvil_mir_isel_and_test): one bit read by the
 * branch right after branches on the bit itself (tbz, tbnz: the AND prints
 * nothing), another mask a bitmask immediate encodes sets the flags (tst). */
static bool mir_and_test(arm64_mir_emit_t *emit, size_t instr_index, anvil_mir_vreg_t source)
{
    int64_t mask;
    unsigned width = mir_gpr_width(emit->mir, source);
    anvil_mir_instr_info_t next;
    if (emit->bit_test_at != SIZE_MAX || emit->test_at != SIZE_MAX)
        return false;
    size_t reader = anvil_mir_isel_and_test(emit->mir, &emit->isel, instr_index, mir_keeps_flags, &emit->isel, &mask);
    if (reader == SIZE_MAX || mir_claimed(emit, reader) || !anvil_mir_get_instr_info(emit->mir, reader, &next))
        return false;
    uint64_t bits = width == 32 ? (uint64_t)(uint32_t)mask : (uint64_t)mask;
    if (bits && !(bits & (bits - 1)) && anvil_mir_isel_feeds_next_branch(&emit->isel, reader, &next)) {
        unsigned bit = 0;
        while ((UINT64_C(1) << bit) != bits)
            bit++;
        emit->bit_test_at = reader;
        emit->bit_source = source;
        emit->bit = bit;
        return true;
    }
    if (!mir_logical_imm(mask, width))
        return false;
    const char *reg = mir_reg_name(emit, source);
    if (emit->failed)
        return false;
    anvil_strbuf_appendf(&emit->code, "\ttst %s, #0x%llx\n", reg, (unsigned long long)bits);
    emit->test_at = reader;
    return true;
}

/* An arm operation's conditional select, and the instruction computing it
 * alone (then `operand`). */
static const struct {
    const char *select;
    const char *alone;
    const char *operand;
} mir_arm_forms[] = {
    [MIR_ARM_INCREMENT] = {"csinc", "add", ", #1"},
    [MIR_ARM_INVERT] = {"csinv", "mvn", ""},
    [MIR_ARM_NEGATE] = {"csneg", "neg", ""},
};

/* x + 1, ~x or -x (`op`) read only as an arm of a SELECT shortly after:
 * printed there (anvil_mir_isel_select_arm). */
static bool mir_select_arm(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source, mir_arm_op_t op)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(emit->mir, info->def);
    unsigned arm;
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || emit->arm_at != SIZE_MAX)
        return false;
    size_t reader = anvil_mir_isel_select_arm(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, &arm);
    if (reader == SIZE_MAX || mir_claimed(emit, reader))
        return false;
    emit->arm_at = reader;
    emit->arm_op = op;
    emit->arm_source = source;
    emit->arm = arm;
    return true;
}

static const char *mir_stored_name(arm64_mir_emit_t *emit, anvil_mir_vreg_t value, int size);

/* What prints a chain found at `source` (anvil_mir_isel_carry_next):
 * adds or subs on a 32- or 64-bit value, whose carry flag adc reads (after
 * subs: no borrow, what sbc reads), or for a subtract of the condition the
 * compare itself (cmp: no borrow when not below).  Neither it nor the step
 * prints as part of another instruction, and x, what the step adds the
 * carry to (subtracts the borrow from), is in a register.  An add of the
 * condition prints cinc instead (mir_emit_cmp): no compare leaves a carry
 * flag that is a u< b. */
static bool mir_carry_accept(void *printer, anvil_mir_isel_carry_kind_t kind, size_t source, const anvil_mir_isel_carry_t *carry)
{
    arm64_mir_emit_t *emit = printer;
    anvil_mir_instr_info_t info;
    if (!emit->skip || mir_claimed(emit, source) || mir_claimed(emit, carry->compare) || mir_claimed(emit, carry->extension) || mir_claimed(emit, carry->step) ||
        !anvil_mir_get_instr_info(emit->mir, source, &info))
        return false;
    anvil_mir_vreg_t operand = kind == ANVIL_MIR_CARRY_CHAIN ? info.def : anvil_mir_get_instr_use(emit->mir, source, 0);
    const anvil_mir_vreg_info_t *sized = anvil_mir_get_vreg_info(emit->mir, operand), *incoming = anvil_mir_get_vreg_info(emit->mir, carry->incoming);
    if (!sized || sized->reg_class != ANVIL_MIR_REG_GPR || (sized->size_bits != 32 && sized->size_bits != 64) || !incoming ||
        anvil_mir_isel_in_place(&emit->isel, carry->incoming))
        return false;
    int64_t imm;
    return kind == ANVIL_MIR_CARRY_CHAIN ||
           (carry->subtract && (info.op == ANVIL_MIR_OP_CMP_ULT || (info.op == ANVIL_MIR_OP_CMP_UGT && !mir_rhs_immediate(emit, source, &info, &imm))));
}

/* adds or subs at the chain's source.  A constant c added is subtracted as
 * -c and the other way round: a + -c carries exactly when a - c does not
 * borrow. */
static void mir_emit_carry_source(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs, rhs;
    if (!mir_get_uses2(emit->mir, index, &lhs, &rhs)) {
        emit->failed = true;
        return;
    }
    bool subtract = info->op == ANVIL_MIR_OP_SUB;
    const char *dst = mir_reg_name(emit, info->def), *a = mir_reg_name(emit, lhs);
    int64_t imm;
    if (mir_rhs_immediate(emit, index, info, &imm)) {
        bool add = !subtract == (imm >= 0);
        char field[ARM64_ARITH_IMM_TEXT];
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", add ? "adds" : "subs", dst, a, mir_arith_imm_text(field, imm));
        return;
    }
    const char *b = mir_reg_name(emit, rhs);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", subtract ? "subs" : "adds", dst, a, b);
}

/* The compare of a step (a u< b, b u> a): cmp a, b, its carry flag the
 * absence of the borrow sbc reads. */
static void mir_emit_carry_flags(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs, rhs;
    if (!mir_get_uses2(emit->mir, index, &lhs, &rhs)) {
        emit->failed = true;
        return;
    }
    anvil_mir_vreg_t below = info->op == ANVIL_MIR_OP_CMP_UGT ? rhs : lhs, above = below == lhs ? rhs : lhs;
    const char *a = mir_reg_name(emit, below);
    int64_t imm;
    if (below == lhs && mir_rhs_immediate(emit, index, info, &imm)) {
        char field[ARM64_ARITH_IMM_TEXT];
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", imm < 0 ? "cmn" : "cmp", a, mir_arith_imm_text(field, imm));
        return;
    }
    const char *b = mir_reg_name(emit, above);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\tcmp %s, %s\n", a, b);
}

/* x + carry and x - borrow, and y added (subtracted) as well when chained:
 * adc and sbc into the chained instruction's register; otherwise of the
 * zero register into the step's.  A constant y the selection keeps as an
 * immediate is added on its own, unless zero. */
static void mir_emit_carry_step(arm64_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    anvil_mir_isel_carry_t carry = emit->carry.carry;
    const char *op = carry.subtract ? "sbc" : "adc", *x = mir_reg_name(emit, carry.incoming);
    const anvil_mir_vreg_info_t *def = mir_vreg_info_checked(emit, info->def);
    if (!def || emit->failed)
        return;
    int size = anvil_mir_size_bytes(def->size_bits);
    anvil_mir_instr_info_t chained;
    int64_t y;
    if (carry.chained != SIZE_MAX && !mir_folded(emit, carry.chained) && anvil_mir_get_instr_info(emit->mir, carry.chained, &chained)) {
        const anvil_mir_vreg_info_t *addend = anvil_mir_get_vreg_info(emit->mir, carry.addend);
        bool in_register = addend && (!anvil_mir_isel_in_place(&emit->isel, carry.addend) ||
                                      (anvil_mir_isel_constant(&emit->isel, carry.addend, &y) && y == 0));
        if (in_register) {
            const char *to = mir_reg_name(emit, chained.def), *from = mir_stored_name(emit, carry.addend, size);
            if (!emit->failed)
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", op, to, x, from);
            anvil_mir_isel_carry_took_chained(&emit->carry);
            return;
        }
    }
    const char *to = mir_reg_name(emit, info->def);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", op, to, x, size <= 4 ? "wzr" : "xzr");
}

static void mir_emit_binary(arm64_mir_emit_t *emit,
                            size_t instr_index,
                            const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs;
    anvil_mir_vreg_t rhs;
    if (!mir_get_uses2(emit->mir, instr_index, &lhs, &rhs)) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    if (!def_info) return;

    if (instr_index == emit->cinc_at) {
        emit->cinc_at = SIZE_MAX;
        const char *to = mir_reg_name(emit, info->def), *from = mir_reg_name(emit, emit->cinc_other);
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\tcinc %s, %s, %s\n", to, from, emit->cinc_cond);
        return;
    }

    const char *dst = mir_reg_name(emit, info->def);
    const char *a = mir_reg_name(emit, lhs);
    const char *b = mir_reg_name(emit, rhs);
    if (emit->failed) return;

    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        const char *op = NULL;
        switch (info->op) {
            case ANVIL_MIR_OP_ADD: op = "fadd"; break;
            case ANVIL_MIR_OP_SUB: op = "fsub"; break;
            case ANVIL_MIR_OP_MUL: op = "fmul"; break;
            case ANVIL_MIR_OP_DIV:
            case ANVIL_MIR_OP_FDIV: op = "fdiv"; break;
            default: break;
        }
        if (!op) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", op, dst, a, b);
        return;
    }

    if (instr_index == emit->madd_target) {
        emit->madd_target = SIZE_MAX;
        const char *f0 = mir_reg_name(emit, emit->madd_factors[0]), *f1 = mir_reg_name(emit, emit->madd_factors[1]);
        const char *c = mir_reg_name(emit, emit->madd_addend);
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%s%s%s %s, %s, %s, %s\n", emit->madd_widening == 's' ? "s" : emit->madd_widening == 'u' ? "u" : "",
                                 emit->madd_subtract ? "msub" : "madd", emit->madd_widening ? "l" : "", dst, f0, f1, c);
        emit->madd_widening = 0;
        return;
    }

    if (instr_index == emit->widening_at) {
        /* The extensions printed nothing: the product of the words, added
         * to or subtracted from a register by the add after it when that
         * finds the words still there. */
        emit->widening_at = SIZE_MAX;
        bool subtract;
        anvil_mir_vreg_t addend;
        size_t reader = anvil_mir_isel_multiply_add(emit->mir, &emit->isel, instr_index, &subtract, &addend);
        if (reader != SIZE_MAX && emit->madd_target == SIZE_MAX && !mir_claimed(emit, reader) &&
            anvil_mir_isel_keeps(emit->mir, &emit->isel, instr_index, reader, emit->widening_sources[0]) &&
            anvil_mir_isel_keeps(emit->mir, &emit->isel, instr_index, reader, emit->widening_sources[1])) {
            emit->madd_target = reader;
            emit->madd_factors[0] = emit->widening_sources[0];
            emit->madd_factors[1] = emit->widening_sources[1];
            emit->madd_addend = addend;
            emit->madd_subtract = subtract;
            emit->madd_widening = emit->widening_kind;
            return;
        }
        const char *f0 = mir_reg_name(emit, emit->widening_sources[0]), *f1 = mir_reg_name(emit, emit->widening_sources[1]);
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%smull %s, %s, %s\n", emit->widening_kind == 's' ? "s" : "u", dst, f0, f1);
        return;
    }

    /* One pending product at a time: the add of two products reads the
     * second from its register. */
    if (info->op == ANVIL_MIR_OP_MUL && def_info->reg_class == ANVIL_MIR_REG_GPR && emit->madd_target == SIZE_MAX) {
        bool subtract;
        anvil_mir_vreg_t addend;
        size_t reader = anvil_mir_isel_multiply_add(emit->mir, &emit->isel, instr_index, &subtract, &addend);
        if (reader != SIZE_MAX && !mir_claimed(emit, reader)) {
            emit->madd_target = reader;
            emit->madd_factors[0] = lhs;
            emit->madd_factors[1] = rhs;
            emit->madd_addend = addend;
            emit->madd_subtract = subtract;
            return;
        }
    }

    if (instr_index == emit->field_target) {
        emit->field_target = SIZE_MAX;
        const anvil_regalloc_assignment_t *to = anvil_mir_get_assignment(emit->mir, info->def), *from = anvil_mir_get_assignment(emit->mir, emit->field_source);
        if (!to || !from || to->phys_reg < 0 || from->phys_reg < 0) {
            emit->failed = true;
            return;
        }
        int bytes = (int)emit->field_bits / 8;
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, #%u, #%u\n", emit->field_op, mir_gpr_name_for_size(to->phys_reg, bytes),
                             mir_gpr_name_for_size(from->phys_reg, bytes), emit->field_lsb, emit->field_width);
        return;
    }

    if (instr_index == emit->shift_target) {
        /* The folded shift's result is one operand: the other comes first. */
        emit->shift_target = SIZE_MAX;
        anvil_mir_vreg_t other = rhs == emit->shift_def ? lhs : rhs;
        const char *op = info->op == ANVIL_MIR_OP_ADD ? "add" : info->op == ANVIL_MIR_OP_SUB ? "sub" : info->op == ANVIL_MIR_OP_AND ? "and"
                       : info->op == ANVIL_MIR_OP_OR  ? "orr"
                                                      : "eor";
        const char *kept = mir_reg_name(emit, other);
        const char *shifted = mir_reg_name(emit, emit->shift_source);
        if (!emit->failed && emit->shift_extends)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n", op, dst, kept, shifted, emit->shift_kind);
        else if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s #%u\n", op, dst, kept, shifted, emit->shift_kind, emit->shift_amount);
        return;
    }

    int64_t imm;
    if (mir_rhs_immediate(emit, instr_index, info, &imm)) {
        unsigned width = mir_gpr_width(emit->mir, lhs);
        bool shift = info->op == ANVIL_MIR_OP_SHL || info->op == ANVIL_MIR_OP_SHR || info->op == ANVIL_MIR_OP_SAR || info->op == ANVIL_MIR_OP_MUL;
        if ((shift || info->op == ANVIL_MIR_OP_AND) && mir_fold_field(emit, instr_index, info, imm))
            return;
        if (shift && mir_fold_shift(emit, instr_index, info, lhs, imm))
            return;
        if (info->op == ANVIL_MIR_OP_AND && mir_and_test(emit, instr_index, lhs))
            return;
        if (info->op == ANVIL_MIR_OP_ADD && mir_pre_index(emit, instr_index, info))
            return;
        if (((info->op == ANVIL_MIR_OP_ADD && imm == 1) || (info->op == ANVIL_MIR_OP_SUB && imm == -1)) && mir_select_arm(emit, instr_index, info, lhs, MIR_ARM_INCREMENT))
            return;
        switch (info->op) {
            case ANVIL_MIR_OP_ADD:
            case ANVIL_MIR_OP_SUB: {
                bool add = (info->op == ANVIL_MIR_OP_ADD) == (imm >= 0);
                char field[ARM64_ARITH_IMM_TEXT];
                mir_offer_flags(emit, info->def, emit->code.len + 1, add ? "adds" : "subs");
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", add ? "add" : "sub", dst, a, mir_arith_imm_text(field, imm));
                return;
            }
            case ANVIL_MIR_OP_MUL: {
                unsigned amount;
                if (anvil_mir_isel_mul_form(imm, width, &amount) == ANVIL_MIR_MUL_SHIFT_ADD)
                    anvil_strbuf_appendf(&emit->code, "\tadd %s, %s, %s, lsl #%u\n", dst, a, a, amount);
                else
                    anvil_strbuf_appendf(&emit->code, "\tlsl %s, %s, #%u\n", dst, a, amount);
                return;
            }
            case ANVIL_MIR_OP_AND:
            case ANVIL_MIR_OP_OR:
            case ANVIL_MIR_OP_XOR:
                if (info->op == ANVIL_MIR_OP_AND)
                    mir_offer_flags(emit, info->def, emit->code.len + 1, "ands");
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, #0x%llx\n",
                                     info->op == ANVIL_MIR_OP_AND ? "and" : info->op == ANVIL_MIR_OP_OR ? "orr" : "eor", dst, a,
                                     (unsigned long long)(width == 32 ? (uint64_t)(uint32_t)imm : (uint64_t)imm));
                return;
            case ANVIL_MIR_OP_SHL:
            case ANVIL_MIR_OP_SHR:
            case ANVIL_MIR_OP_SAR:
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, #%u\n",
                                     info->op == ANVIL_MIR_OP_SHL ? "lsl" : info->op == ANVIL_MIR_OP_SHR ? "lsr" : "asr", dst, a,
                                     (unsigned)(imm & (int64_t)(width - 1)));
                return;
            default:
                break;
        }
    }

    switch (info->op) {
        case ANVIL_MIR_OP_ADD:
            mir_offer_flags(emit, info->def, emit->code.len + 1, "adds");
            anvil_strbuf_appendf(&emit->code, "\tadd %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_SUB:
            mir_offer_flags(emit, info->def, emit->code.len + 1, "subs");
            anvil_strbuf_appendf(&emit->code, "\tsub %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_MUL:
            anvil_strbuf_appendf(&emit->code, "\tmul %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_DIV:
        case ANVIL_MIR_OP_SDIV:
            anvil_strbuf_appendf(&emit->code, "\tsdiv %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_UDIV:
            anvil_strbuf_appendf(&emit->code, "\tudiv %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_SMOD: {
            const anvil_mir_vreg_info_t *dst_info = mir_vreg_info_checked(emit, info->def);
            const char *tmp = mir_gpr_scratch_name(dst_info ? dst_info->size_bits : 64, ARM64_X17);
            anvil_strbuf_appendf(&emit->code, "\tsdiv %s, %s, %s\n", tmp, a, b);
            anvil_strbuf_appendf(&emit->code, "\tmsub %s, %s, %s, %s\n",
                                 dst, tmp, b, a);
            break;
        }
        case ANVIL_MIR_OP_UMOD: {
            const anvil_mir_vreg_info_t *dst_info = mir_vreg_info_checked(emit, info->def);
            const char *tmp = mir_gpr_scratch_name(dst_info ? dst_info->size_bits : 64, ARM64_X17);
            anvil_strbuf_appendf(&emit->code, "\tudiv %s, %s, %s\n", tmp, a, b);
            anvil_strbuf_appendf(&emit->code, "\tmsub %s, %s, %s, %s\n",
                                 dst, tmp, b, a);
            break;
        }
        case ANVIL_MIR_OP_AND:
            mir_offer_flags(emit, info->def, emit->code.len + 1, "ands");
            anvil_strbuf_appendf(&emit->code, "\tand %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_OR:
            anvil_strbuf_appendf(&emit->code, "\torr %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_XOR:
            anvil_strbuf_appendf(&emit->code, "\teor %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_SHL:
            anvil_strbuf_appendf(&emit->code, "\tlsl %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_SHR:
            anvil_strbuf_appendf(&emit->code, "\tlsr %s, %s, %s\n", dst, a, b);
            break;
        case ANVIL_MIR_OP_SAR:
            anvil_strbuf_appendf(&emit->code, "\tasr %s, %s, %s\n", dst, a, b);
            break;
        default:
            emit->failed = true;
            break;
    }
}

/* Code that a condition skips, labelled after instruction `index`. */
static void mir_emit_skip_branch(arm64_mir_emit_t *emit, const anvil_mir_cond_code_t *code, size_t index)
{
    anvil_strbuf_appendf(&emit->code, "\tb.%s %s%s_skip_%zu\n", code->name, emit->abi->format->local_label_prefix, anvil_mir_func_name(emit->mir), index);
}

static void mir_emit_skip_label(arm64_mir_emit_t *emit, size_t index)
{
    anvil_strbuf_appendf(&emit->code, "%s%s_skip_%zu:\n", emit->abi->format->local_label_prefix, anvil_mir_func_name(emit->mir), index);
}

/* The boolean of the flags' condition into `value`: cset, or for a union
 * of two codes the first's cset, then 1 (csinc of the zero register) where
 * the second holds; an inverted union is the inverses' intersection (csel
 * of the zero register). */
static void mir_emit_cset(arm64_mir_emit_t *emit, anvil_mir_cond_t cond, anvil_mir_vreg_t value)
{
    const char *dst = mir_reg_name(emit, value);
    const char *zero = mir_gpr_width(emit->mir, value) > 32 ? "xzr" : "wzr";
    if (emit->failed)
        return;
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        anvil_strbuf_appendf(&emit->code, "\tmov %s, #%d\n", dst, anvil_mir_cond_always(cond));
        return;
    }
    anvil_mir_cond_union_t decided;
    bool inverted;
    if (!anvil_mir_cond_decide(&conditions, cond, &decided, &inverted)) {
        emit->failed = true;
        return;
    }
    anvil_mir_order_t order = (anvil_mir_order_t)cond.order;
    if (decided.count == 1) {
        const anvil_mir_cond_code_t *code = inverted ? anvil_mir_cond_code_inverse(&conditions, decided.code[0], order) : decided.code[0];
        if (!code) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\tcset %s, %s\n", dst, code->name);
        return;
    }
    const anvil_mir_cond_code_t *first = inverted ? anvil_mir_cond_code_inverse(&conditions, decided.code[0], order) : decided.code[0];
    const anvil_mir_cond_code_t *second = anvil_mir_cond_code_inverse(&conditions, decided.code[1], order);
    if (!first || !second) {
        emit->failed = true;
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\tcset %s, %s\n\t%s %s, %s, %s, %s\n", dst, first->name, inverted ? "csel" : "csinc", dst, dst, zero, second->name);
}

/* x + (a cmp b) found (anvil_mir_isel_condition_add,
 * anvil_mir_isel_flag_reader_add): the add at `add` prints cinc of `other`
 * under `code` and the extension nothing, unless another fold already
 * prints the add (mir_claimed), a cinc is pending, or `other` is a
 * constant. */
static bool mir_plan_cinc(arm64_mir_emit_t *emit, size_t extension, size_t add, anvil_mir_vreg_t other, const char *code)
{
    int64_t constant;
    if (!emit->skip || emit->cinc_at != SIZE_MAX || mir_claimed(emit, add) || mir_claimed(emit, extension) ||
        anvil_mir_isel_constant(&emit->isel, other, &constant))
        return false;
    emit->skip[extension] = true;
    emit->cinc_at = add;
    emit->cinc_cond = code;
    emit->cinc_other = other;
    return true;
}

/* The flags of the compare at `index` hold `cond` for every reader of its
 * result (anvil_mir_isel_flag_readers), which then read them: false when
 * they do not all.  For ZEXT readers its boolean is set from them too, or
 * for one read only by an add, cinc there on them (no extension). */
static bool mir_fuse(arm64_mir_emit_t *emit, size_t index, anvil_mir_cond_t cond)
{
    size_t last = anvil_mir_isel_flag_readers(emit->mir, &emit->isel, index, mir_keeps_flags, &emit->isel);
    anvil_mir_instr_info_t compare;
    if (last == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, index, &compare))
        return false;
    emit->fused = true;
    emit->fused_cond = cond;
    emit->fused_last = last;
    size_t extension = SIZE_MAX, add = SIZE_MAX;
    anvil_mir_vreg_t other = ANVIL_MIR_NO_VREG;
    const anvil_mir_cond_code_t *code = anvil_mir_cond_code(&conditions, cond);
    bool counted = code && anvil_mir_isel_flag_reader_add(emit->mir, &emit->isel, index, last, &extension, &add, &other) &&
                   mir_plan_cinc(emit, extension, add, other, code->name);
    if (!counted && anvil_mir_isel_flag_extensions(emit->mir, index, last, &extension))
        mir_emit_cset(emit, cond, compare.def);
    return true;
}

static void mir_emit_cmp(arm64_mir_emit_t *emit,
                         size_t instr_index,
                         const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs;
    anvil_mir_vreg_t rhs;
    if (!mir_get_uses2(emit->mir, instr_index, &lhs, &rhs)) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *lhs_info = mir_vreg_info_checked(emit, lhs);
    const char *a = mir_reg_name(emit, lhs);
    const char *b = mir_reg_name(emit, rhs);
    if (!lhs_info || emit->failed) return;

    anvil_mir_cond_t cond;
    if (!anvil_mir_cond_of_instr(emit->mir, instr_index, info, &cond)) {
        emit->failed = true;
        return;
    }
    if (lhs_info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "\tfcmp %s, %s\n", a, b);
        if (mir_fuse(emit, instr_index, cond))
            return;
    } else {
        int64_t imm;
        bool immediate = mir_rhs_immediate(emit, instr_index, info, &imm);
        if (instr_index == emit->test_at) {
            /* The tst before it set the flags.  anvil_mir_isel_and_test
             * found these flag readers with the same facts and hook. */
            emit->test_at = SIZE_MAX;
            emit->failed |= !mir_fuse(emit, instr_index, cond);
            return;
        }
        if (instr_index == emit->bit_test_at) {
            emit->bit_test_at = SIZE_MAX;
            emit->fused_bit_reg = mir_reg_name(emit, emit->bit_source);
            emit->fused_bit = emit->bit;
            emit->fused_zero_eq = info->op == ANVIL_MIR_OP_CMP_EQ;
            return;
        }
        /* x < 0 and x >= 0 feeding the branch: tbnz / tbz on the sign bit. */
        unsigned sign_bits = mir_gpr_width(emit->mir, lhs);
        if (immediate && imm == 0 && (info->op == ANVIL_MIR_OP_CMP_LT || info->op == ANVIL_MIR_OP_CMP_GE) && lhs_info->size_bits == sign_bits &&
            anvil_mir_isel_feeds_next_branch(&emit->isel, instr_index, info)) {
            emit->fused_bit_reg = a;
            emit->fused_bit = sign_bits - 1;
            emit->fused_zero_eq = info->op == ANVIL_MIR_OP_CMP_GE;
            return;
        }
        if (immediate && imm == 0 && (info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE) &&
            anvil_mir_isel_feeds_next_branch(&emit->isel, instr_index, info)) {
            emit->fused_zero_reg = a;
            emit->fused_zero_eq = info->op == ANVIL_MIR_OP_CMP_EQ;
            return;
        }
        /* == 0 or != 0 of the value just computed: the S form of its
         * instruction sets the flags (adds, subs, ands). */
        const anvil_regalloc_assignment_t *left = anvil_mir_get_assignment(emit->mir, lhs);
        if (immediate && imm == 0 && (info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE) && left && !left->spilled &&
            anvil_mir_isel_flag_readers(emit->mir, &emit->isel, instr_index, mir_keeps_flags, &emit->isel) != SIZE_MAX &&
            anvil_print_flags_take(&emit->flags, &emit->code, left->phys_reg, (int)mir_gpr_width(emit->mir, lhs) / 8)) {
            mir_fuse(emit, instr_index, cond);
            return;
        }
        char field[ARM64_ARITH_IMM_TEXT];
        if (immediate)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", imm < 0 ? "cmn" : "cmp", a, mir_arith_imm_text(field, imm));
        else
            anvil_strbuf_appendf(&emit->code, "\tcmp %s, %s\n", a, b);
        if (mir_fuse(emit, instr_index, cond))
            return;
        /* x + (a cmp b): cinc adds the condition (no cset, no extension). */
        size_t extension = SIZE_MAX, add = SIZE_MAX;
        anvil_mir_vreg_t other = ANVIL_MIR_NO_VREG;
        if (anvil_mir_isel_condition_add(emit->mir, &emit->isel, instr_index, &extension, &add, &other) &&
            mir_plan_cinc(emit, extension, add, other, mir_cmp_cond(info->op)))
            return;
        /* -(a cmp b): csetm writes all ones where it holds. */
        size_t negate;
        if (emit->skip && anvil_mir_isel_condition_mask(emit->mir, &emit->isel, instr_index, &extension, &negate) && !mir_claimed(emit, extension) &&
            !mir_claimed(emit, negate)) {
            emit->skip[extension] = true;
            emit->csetm_at = negate;
            emit->csetm_cond = mir_cmp_cond(info->op);
            return;
        }
    }
    mir_emit_cset(emit, cond, info->def);
}

/* The test (`test`, e.g. "b.lt " or "cbnz w0, ") of the branch at `index`
 * to `target`, which reaches `range` bytes (anvil_branch_reach_apply
 * prints `opposite` over a b when the target is farther). */
static void mir_emit_test_branch(arm64_mir_emit_t *emit, size_t index, const char *test, const char *opposite, size_t range, anvil_mir_block_t target)
{
    size_t at = emit->code.len;
    anvil_strbuf_appendf(&emit->code, "\t%s", test);
    emit->failed |= !mir_emit_branch_target(emit, target);
    anvil_strbuf_append(&emit->code, "\n");
    anvil_branch_reach_add_site(&emit->reach, &emit->code, at, strlen(test), anvil_mir_layout_target(&emit->layout, target), range, opposite, "b ",
                                emit->abi->format->local_label_prefix, anvil_mir_func_name(emit->mir), index);
}

/* `test` is a register test such as "cbnz w0, " and `inverse` its
 * inverse, reaching `range` bytes; a target that is the next block falls
 * through. */
static void mir_emit_cond_branch(arm64_mir_emit_t *emit, size_t index, const char *test, const char *inverse, size_t range, anvil_mir_block_t true_block,
                                 anvil_mir_block_t false_block)
{
    anvil_mir_layout_branch_t branch;
    anvil_mir_layout_branch(&emit->layout, emit->block, true_block, false_block, &branch);
    mir_emit_test_branch(emit, index, branch.inverted ? inverse : test, branch.inverted ? test : inverse, range, branch.target);
    if (branch.jump != ANVIL_MIR_NO_BLOCK) {
        anvil_strbuf_append(&emit->code, "\tb ");
        emit->failed |= !mir_emit_branch_target(emit, branch.jump);
        anvil_strbuf_append(&emit->code, "\n");
    }
}

/* The branch at `index` on the flags' condition `cond`: each b.cond
 * relaxed over its inverse when its target is far (the second of two
 * labelled past the function's instruction indexes). */
static void mir_emit_flags_branch(arm64_mir_emit_t *emit, size_t index, anvil_mir_cond_t cond, anvil_mir_block_t true_block, anvil_mir_block_t false_block)
{
    anvil_mir_branch_plan_t plan;
    if (!anvil_mir_cond_branch_plan(&conditions, cond, &emit->layout, emit->block, true_block, false_block, &plan)) {
        emit->failed = true;
        return;
    }
    for (size_t i = 0; i < plan.steps; i++) {
        const anvil_mir_cond_code_t *inverse = anvil_mir_cond_code_inverse(&conditions, plan.code[i], (anvil_mir_order_t)cond.order);
        if (!inverse) {
            emit->failed = true;
            return;
        }
        char test[16], opposite[16];
        snprintf(test, sizeof(test), "b.%s ", plan.code[i]->name);
        snprintf(opposite, sizeof(opposite), "b.%s ", inverse->name);
        size_t site = i ? anvil_mir_num_instrs(emit->mir) + index : index;
        mir_emit_test_branch(emit, site, test, opposite, ARM64_CONDITIONAL_BRANCH_RANGE, plan.target[i]);
    }
    if (plan.jump != ANVIL_MIR_NO_BLOCK) {
        anvil_strbuf_append(&emit->code, "\tb ");
        emit->failed |= !mir_emit_branch_target(emit, plan.jump);
        anvil_strbuf_append(&emit->code, "\n");
    }
}

static void mir_emit_unary(arm64_mir_emit_t *emit,
                           size_t instr_index,
                           const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    const char *dst = mir_reg_name(emit, info->def);
    const char *s = mir_reg_name(emit, src);
    if (!def_info || emit->failed) return;

    if (instr_index == emit->csetm_at) {
        emit->csetm_at = SIZE_MAX;
        anvil_strbuf_appendf(&emit->code, "\tcsetm %s, %s\n", dst, emit->csetm_cond);
        return;
    }
    if ((info->op == ANVIL_MIR_OP_NEG || info->op == ANVIL_MIR_OP_NOT) &&
        mir_select_arm(emit, instr_index, info, src, info->op == ANVIL_MIR_OP_NEG ? MIR_ARM_NEGATE : MIR_ARM_INVERT))
        return;
    if (info->op == ANVIL_MIR_OP_NEG) {
        if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
            anvil_strbuf_appendf(&emit->code, "\tfneg %s, %s\n", dst, s);
        } else {
            anvil_strbuf_appendf(&emit->code, "\tneg %s, %s\n", dst, s);
        }
    } else if (info->op == ANVIL_MIR_OP_FABS &&
               def_info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "\tfabs %s, %s\n", dst, s);
    } else if (info->op == ANVIL_MIR_OP_NOT &&
               def_info->reg_class == ANVIL_MIR_REG_GPR) {
        anvil_strbuf_appendf(&emit->code, "\tmvn %s, %s\n", dst, s);
    } else {
        emit->failed = true;
    }
}

static void mir_emit_frame_addr(arm64_mir_emit_t *emit,
                                const anvil_mir_instr_info_t *info)
{
    if (info->frame_slot < 0 ||
        (size_t)info->frame_slot >= emit->num_frame_slot_offsets) {
        emit->failed = true;
        return;
    }

    /* Spelled by the accesses that read it (mir_frame_base). */
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    const char *dst = mir_reg_name(emit, info->def);
    if (emit->failed) return;

    int64_t displacement = (info->has_imm ? info->imm : 0) - (int64_t)emit->frame_slot_offsets[info->frame_slot];
    const char *base = mir_frame_register(emit, &displacement);
    arm64_emit_add_offset(&emit->code, dst, base, displacement);
}

static void mir_emit_dyn_alloca(arm64_mir_emit_t *emit,
                                size_t instr_index,
                                const anvil_mir_instr_info_t *info)
{
    if (!info->has_imm || info->imm <= 0 || info->num_uses != 1) {
        emit->failed = true;
        return;
    }

    anvil_mir_vreg_t count = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (count == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const char *dst = mir_reg_name(emit, info->def);
    const char *count_reg = mir_reg_name(emit, count);
    if (emit->failed) return;

    if (info->imm == 1) {
        anvil_strbuf_appendf(&emit->code, "\tmov x16, %s\n", count_reg);
    } else {
        arm64_emit_mov_imm(&emit->code, "x17", info->imm);
        anvil_strbuf_appendf(&emit->code, "\tmul x16, %s, x17\n", count_reg);
    }
    anvil_strbuf_append(&emit->code, "\tadd x16, x16, #15\n");
    anvil_strbuf_append(&emit->code, "\tand x16, x16, #0xfffffffffffffff0\n");
    anvil_strbuf_append(&emit->code, "\tsub sp, sp, x16\n");
    /* Outgoing stack arguments stay at [sp, #0..outgoing_size): the block
     * starts above them (it reuses the old argument area). */
    arm64_emit_add_offset(&emit->code, dst, "sp", emit->outgoing_size);
}

/* sp copied to `extent`, or set back from it (the outgoing area below a
 * saved sp is the one in place when it was saved). */
static void mir_emit_stack_extent(arm64_mir_emit_t *emit, anvil_mir_vreg_t extent, bool save)
{
    if (extent == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    const char *reg = mir_reg_name(emit, extent);
    if (emit->failed)
        return;
    if (save)
        anvil_strbuf_appendf(&emit->code, "\tmov %s, sp\n", reg);
    else
        anvil_strbuf_appendf(&emit->code, "\tmov sp, %s\n", reg);
}

static bool arm64_fp_immediate(int64_t value, uint16_t size_bits)
{
    uint64_t bits = (uint64_t)value;
    /* imm8 = a:b:cdefgh is a : NOT(b) : b repeated : cdefgh, then zeros:
     * +-(16..31)/16 * 2^(-3..4). */
    if (size_bits <= 32) {
        uint32_t word = (uint32_t)bits;
        uint32_t b = (word >> 29) & 1u;
        return (word & 0x7ffffu) == 0 && ((word >> 25) & 0x1fu) == (b ? 0x1fu : 0) && ((word >> 30) & 1u) == !b;
    }
    uint64_t b = (bits >> 61) & 1u;
    return (bits & UINT64_C(0xffffffffffff)) == 0 && ((bits >> 54) & 0xffu) == (b ? 0xffu : 0) && ((bits >> 62) & 1u) == !b;
}

/* +0.0 by MOVI (no load); a value FMOV encodes in place; bits one integer
 * instruction builds through x16 and FMOV (two instructions, no load); any
 * other from the function's literal pool in a read-only constant section,
 * through x16: its page, then a load at the page offset (no reach limit,
 * unlike a PC-relative literal load). */
static void mir_emit_fp_constant(arm64_mir_emit_t *emit, anvil_mir_vreg_t def, const anvil_mir_vreg_info_t *info, int64_t imm)
{
    const anvil_regalloc_assignment_t *assignment = mir_assignment_checked(emit, def);
    const char *dst = mir_reg_name(emit, def);
    int size = anvil_mir_size_bytes(info->size_bits);
    bool single = size <= 4;
    if (!assignment || emit->failed)
        return;
    uint64_t bits = anvil_mir_isel_fp_bits(info->size_bits, imm);
    if (bits == 0) {
        anvil_strbuf_appendf(&emit->code, "\tmovi d%d, #0\n", assignment->phys_reg);
        return;
    }
    if (arm64_fp_immediate((int64_t)bits, info->size_bits)) {
        double value = anvil_fp_ieee_value(bits, (size_t)size);
        /* At most eight significant digits, exact in decimal. */
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, #%.8f\n", dst, value);
        return;
    }
    if (arm64_mov_imm_count((int64_t)bits, single ? 32 : 64) == 1) {
        const char *scratch = single ? "w16" : "x16";
        arm64_emit_mov_imm(&emit->code, scratch, (int64_t)bits);
        anvil_strbuf_appendf(&emit->code, "\tfmov %s, %s\n", dst, scratch);
        return;
    }
    const char *label = anvil_gnu_literal(&emit->literals, emit->abi->format, anvil_mir_func_name(emit->mir), bits, 0, (unsigned)size);
    if (!label) {
        emit->failed = true;
        return;
    }
    anvil_strbuf_append(&emit->code, "\tadrp x16, ");
    anvil_strbuf_appendf(&emit->code, emit->abi->symbol_page, label);
    anvil_strbuf_appendf(&emit->code, "\n\tldr %s, [x16, ", dst);
    anvil_strbuf_appendf(&emit->code, emit->abi->symbol_page_offset, label);
    anvil_strbuf_append(&emit->code, "]\n");
}

static void mir_emit_mov(arm64_mir_emit_t *emit,
                         const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    const char *dst = mir_reg_name(emit, info->def);
    if (!def_info || emit->failed) return;
    if (!anvil_mir_isel_materialize(&emit->isel, info->def)) return;

    if (!info->has_imm) {
        anvil_strbuf_appendf(&emit->code, "\tmov %s, #0\n", dst);
        return;
    }

    if (def_info->reg_class == ANVIL_MIR_REG_FPR)
        mir_emit_fp_constant(emit, info->def, def_info, info->imm);
    else
        arm64_emit_mov_imm(&emit->code, dst, info->imm);
}

/* `symbol` + `offset` as the ABI spells a part of it (`format`). */
static void mir_symbol_part(arm64_mir_emit_t *emit, const char *format, const char *symbol, int64_t offset)
{
    char spelled[512];
    char addend[ANVIL_ASM_ADDEND_SIZE];
    char text[sizeof(spelled) + sizeof(addend)];
    if (!mir_symbol_spelling(emit, symbol, spelled, sizeof(spelled))) {
        emit->failed = true;
        return;
    }
    snprintf(text, sizeof(text), "%s%s", spelled, anvil_asm_addend(addend, offset));
    anvil_strbuf_appendf(&emit->code, format, text);
}

/* adrp + add, or adrp alone when every access based on it adds the page
 * offset itself (anvil_mir_isel_low_part). */
static void mir_emit_symbol_addr(arm64_mir_emit_t *emit,
                                 const anvil_mir_instr_info_t *info)
{
    if (!info->symbol || !info->symbol[0]) {
        emit->failed = true;
        return;
    }

    const char *dst = mir_reg_name(emit, info->def);
    if (emit->failed) return;

    const char *low_symbol;
    int64_t offset = info->has_imm ? info->imm : 0;
    if (info->symbol_got) {
        char symbol[512];
        if (!mir_symbol_spelling(emit, info->symbol, symbol, sizeof(symbol))) {
            emit->failed = true;
            return;
        }
        emit->abi->emit_symbol_got(&emit->code, dst, symbol, offset);
        return;
    }
    bool low_part = anvil_mir_isel_low_part(&emit->isel, info->def, &low_symbol, &offset);
    anvil_strbuf_appendf(&emit->code, "\tadrp %s, ", dst);
    mir_symbol_part(emit, emit->abi->symbol_page, info->symbol, offset);
    if (low_part) {
        anvil_strbuf_append(&emit->code, "\n");
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\n\tadd %s, %s, ", dst, dst);
    mir_symbol_part(emit, emit->abi->symbol_page_offset, info->symbol, offset);
    anvil_strbuf_append(&emit->code, "\n");
}

/* A load or store of `size` bytes based on the high part of a symbol's
 * address: `op reg, [base, low part]`. */
static bool mir_emit_low_part_access(arm64_mir_emit_t *emit, anvil_mir_vreg_t ptr, const char *op, const char *reg, const char *base)
{
    const char *symbol;
    int64_t offset;
    if (!anvil_mir_isel_low_part(&emit->isel, ptr, &symbol, &offset))
        return false;
    anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, ", op, reg, base);
    mir_symbol_part(emit, emit->abi->symbol_page_offset, symbol, offset);
    anvil_strbuf_append(&emit->code, "]\n");
    return true;
}

/* The isel facts' low-part hook: a scaled load or store reads its page
 * offset (:lo12:) shifted by the access size, so the address must be a
 * multiple of it. */
static bool mir_takes_low_part(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                               uint32_t address_align)
{
    const anvil_mir_func_t *mir = ctx;
    (void)symbol;
    (void)offset;
    const anvil_mir_vreg_info_t *value_info = anvil_mir_get_vreg_info(mir, anvil_mir_isel_accessed_value(mir, index, info, use));
    return value_info && address_align >= (uint32_t)anvil_mir_size_bytes(value_info->size_bits);
}

/* `op reg, [base, index, lsl #log2(scale)]`, the index being use
 * `index_use` (scale 1 or the access size; no displacement). */
static void mir_emit_indexed_access(arm64_mir_emit_t *emit, size_t instr_index, size_t index_use, const char *op, const char *reg,
                                    const char *base, unsigned scale, anvil_mir_index_extend_t extend)
{
    anvil_mir_vreg_t index = anvil_mir_get_instr_use(emit->mir, instr_index, index_use);
    if (index == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    const char *index_name = mir_reg_name(emit, index);
    unsigned shift = 0;
    while ((1u << shift) < scale)
        shift++;
    if (emit->failed)
        return;
    /* A 32-bit index widens in the address. */
    const char *widen = extend == ANVIL_MIR_INDEX_SEXT32 ? "sxtw" : extend == ANVIL_MIR_INDEX_ZEXT32 ? "uxtw" : NULL;
    if (widen && shift)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, %s, %s #%u]\n", op, reg, base, index_name, widen, shift);
    else if (widen)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, %s, %s]\n", op, reg, base, index_name, widen);
    else if (shift)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, %s, lsl #%u]\n", op, reg, base, index_name, shift);
    else
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, %s]\n", op, reg, base, index_name);
}

static bool mir_rhs_immediate(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, int64_t *out);

/* Whether a pending fold reads general register `phys` when it prints, at
 * an instruction later than the one that defined the value: its read moved
 * past whatever prints in between. */
static bool mir_pending_reads_gpr(const arm64_mir_emit_t *emit, int phys)
{
    mir_pending_fold_t pending[MIR_PENDING_FOLDS];
    mir_pending_folds(emit, pending);
    for (size_t p = 0; p < MIR_PENDING_FOLDS; p++)
        for (size_t r = 0; pending[p].at != SIZE_MAX && r < 2; r++)
            if (anvil_mir_isel_holds_gpr(emit->mir, pending[p].reads[r], phys))
                return true;
    return false;
}

/* An access at [base] whose register's next use in the block is
 * `add base, base, #k` (k a `multiple` in low..high): the post-indexed
 * form does both; a load's target is not the base.  Returns k and marks
 * the add as printed. */
static bool mir_post_index(arm64_mir_emit_t *emit, size_t instr_index, anvil_mir_vreg_t base, anvil_mir_vreg_t value, int64_t *disp, int64_t low,
                           int64_t high, int64_t multiple)
{
    const anvil_regalloc_assignment_t *b = anvil_mir_get_assignment(emit->mir, base);
    const anvil_regalloc_assignment_t *v = anvil_mir_get_assignment(emit->mir, value);
    const anvil_mir_vreg_info_t *vi = anvil_mir_get_vreg_info(emit->mir, value);
    if (!b || !v || !vi || b->spilled || v->spilled || (vi->reg_class == ANVIL_MIR_REG_GPR && v->phys_reg == b->phys_reg) ||
        !anvil_mir_isel_whole_address(&emit->isel, base) || mir_pending_reads_gpr(emit, b->phys_reg))
        return false;
    bool writes;
    anvil_mir_instr_info_t next;
    size_t at = anvil_mir_isel_next_gpr_access(emit->mir, instr_index, b->phys_reg, &writes);
    /* The first instruction to touch the register: the in-place add. */
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, at, &next) || next.op != ANVIL_MIR_OP_ADD || next.num_uses != 2 || !writes ||
        !mir_rhs_immediate(emit, at, &next, disp) || *disp < low || *disp > high || *disp % multiple)
        return false;
    const anvil_regalloc_assignment_t *l = anvil_mir_get_assignment(emit->mir, anvil_mir_get_instr_use(emit->mir, at, 0));
    if (!l || l->spilled || l->phys_reg != b->phys_reg || !emit->skip || mir_claimed(emit, at))
        return false;
    emit->skip[at] = true;
    return true;
}

/* An in-place `add p, p, #k` (ARM64_UNSCALED_MIN to ARM64_UNSCALED_MAX) whose next reader or writer of
 * p's register in the block is an access at [p] (not loading into p):
 * the access writes p back first (pre-index), the add prints nothing. */
static bool mir_pre_index(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    int64_t disp;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    const anvil_regalloc_assignment_t *b = anvil_mir_get_assignment(emit->mir, info->def), *l = anvil_mir_get_assignment(emit->mir, lhs);
    const anvil_mir_vreg_info_t *bi = anvil_mir_get_vreg_info(emit->mir, info->def);
    if (!emit->pre_disp || !b || !l || b->spilled || l->spilled || b->phys_reg != l->phys_reg || !bi || bi->reg_class != ANVIL_MIR_REG_GPR ||
        bi->size_bits != 64 || !mir_rhs_immediate(emit, instr_index, info, &disp) || disp < ARM64_UNSCALED_MIN || disp > ARM64_UNSCALED_MAX)
        return false;
    bool writes;
    anvil_mir_instr_info_t next;
    size_t at = anvil_mir_isel_next_gpr_access(emit->mir, instr_index, b->phys_reg, &writes);
    /* The first to touch it (accesses another base writes back and adds
     * printed as nothing leave it alone): an access through it alone. */
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, at, &next) || (next.op != ANVIL_MIR_OP_LOAD && next.op != ANVIL_MIR_OP_STORE) ||
        next.index_scale || (next.has_imm && next.imm) || writes || mir_claimed(emit, at) || emit->pre_disp[at])
        return false;
    anvil_mir_vreg_t accessed = anvil_mir_get_instr_use(emit->mir, at, anvil_mir_op_address_operand(next.op));
    const anvil_regalloc_assignment_t *p = anvil_mir_get_assignment(emit->mir, accessed);
    if (!p || p->spilled || p->phys_reg != b->phys_reg || !anvil_mir_isel_whole_address(&emit->isel, accessed))
        return false;
    if (next.op == ANVIL_MIR_OP_STORE) {
        anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, at, 0);
        const anvil_regalloc_assignment_t *v = anvil_mir_get_assignment(emit->mir, value);
        const anvil_mir_vreg_info_t *vi = anvil_mir_get_vreg_info(emit->mir, value);
        /* The stored register is not the base (writeback over it). */
        if (!v || !vi || (vi->reg_class == ANVIL_MIR_REG_GPR && v->phys_reg == b->phys_reg))
            return false;
    }
    emit->pre_disp[at] = (int16_t)disp;
    return true;
}

/* The register a store reads `value` from: the zero register for a
 * constant zero held in none (mir_takes_immediate, anvil_mir_isel_unheld_constant). */
static const char *mir_stored_name(arm64_mir_emit_t *emit, anvil_mir_vreg_t value, int size)
{
    int64_t constant;
    if (anvil_mir_isel_unheld_constant(&emit->isel, value, &constant) && constant == 0)
        return size <= 4 ? "wzr" : "xzr";
    return mir_reg_name(emit, value);
}

static const char *mir_frame_base(arm64_mir_emit_t *emit, anvil_mir_vreg_t base, int64_t *offset);

/* The access right after instruction `index` (base `base`, the loaded or
 * stored `value`, `size` bytes at `offset`) when the two make one ldp/stp:
 * the same kind, plain, through the same base register at offset + size,
 * of the same class and width, and for loads into distinct registers
 * other than the base.  With `frame`, `base` is a frame address in no
 * register (mir_frame_base) and `offset` counts from the frame register
 * (x29, or sp without a frame), as the next access's must.  Marks it printed and prints the pair, written back when
 * it starts at [base] and an in-place add of the base follows. */
static bool mir_emit_pair(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t base, anvil_mir_vreg_t value,
                          int size, int64_t offset, bool load, bool frame)
{
    size_t next_index = anvil_mir_isel_next_printed(emit->mir, &emit->isel, index);
    anvil_mir_instr_info_t next;
    if (!emit->skip || (size != 4 && size != 8 && size != 16) || offset % size || offset / size < -64 || offset / size > 62 ||
        next_index == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, next_index, &next) || next.block != info->block ||
        next.op != info->op || next.index_scale || mir_claimed(emit, next_index) || (emit->pre_disp && emit->pre_disp[next_index]) ||
        next.clobbers[ANVIL_MIR_REG_GPR] || next.scratch[ANVIL_MIR_REG_GPR])
        return false;
    anvil_mir_vreg_t next_base = anvil_mir_get_instr_use(emit->mir, next_index, anvil_mir_op_address_operand(next.op));
    anvil_mir_vreg_t next_value = load ? next.def : anvil_mir_get_instr_use(emit->mir, next_index, 0);
    int64_t next_offset = 0;
    const char *frame_register = NULL;
    if (frame ? !(frame_register = mir_frame_base(emit, next_base, &next_offset)) : !anvil_mir_isel_whole_address(&emit->isel, next_base))
        return false;
    if (next_offset + (next.has_imm ? next.imm : 0) != offset + size)
        return false;
    const anvil_regalloc_assignment_t *b = frame ? NULL : anvil_mir_get_assignment(emit->mir, base);
    const anvil_regalloc_assignment_t *nb = frame ? NULL : anvil_mir_get_assignment(emit->mir, next_base);
    const anvil_regalloc_assignment_t *v = anvil_mir_get_assignment(emit->mir, value), *nv = anvil_mir_get_assignment(emit->mir, next_value);
    const anvil_mir_vreg_info_t *vi = anvil_mir_get_vreg_info(emit->mir, value), *nvi = anvil_mir_get_vreg_info(emit->mir, next_value);
    if ((!frame && (!b || !nb || b->spilled || nb->spilled || b->phys_reg != nb->phys_reg)) || !v || !nv || !vi || !nvi || v->spilled || nv->spilled ||
        vi->reg_class != nvi->reg_class || anvil_mir_size_bytes(nvi->size_bits) != size)
        return false;
    /* The frame register (x29 or sp) is in no pool: no value shares it. */
    bool gpr = vi->reg_class == ANVIL_MIR_REG_GPR, shares_base = !frame && gpr && (v->phys_reg == b->phys_reg || nv->phys_reg == b->phys_reg);
    /* Plain loads only (no sign extension); w/x by width. */
    if (load && gpr && ((vi->is_signed && size < 8) || (nvi->is_signed && size < 8)))
        return false;
    if (load && (v->phys_reg == nv->phys_reg || shares_base))
        return false;
    const char *first = load ? mir_reg_name(emit, value) : mir_stored_name(emit, value, size);
    const char *second = load ? mir_reg_name(emit, next_value) : mir_stored_name(emit, next_value, size);
    const char *base_name = frame ? frame_register : mir_reg_name(emit, base);
    if (emit->failed)
        return false;
    emit->skip[next_index] = true;
    int64_t post = 0;
    /* Writeback: neither register is the base. */
    if (!frame && offset == 0 && !shares_base &&
        mir_post_index(emit, next_index, base, next_value, &post, -64 * (int64_t)size, 63 * (int64_t)size, size)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, [%s], #%lld\n", load ? "ldp" : "stp", first, second, base_name, (long long)post);
        return true;
    }
    if (offset)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, [%s, #%lld]\n", load ? "ldp" : "stp", first, second, base_name, (long long)offset);
    else
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, [%s]\n", load ? "ldp" : "stp", first, second, base_name);
    return true;
}

/* A frame slot's displacement from x29. */
static int64_t mir_slot_displacement(const arm64_mir_emit_t *emit, int slot)
{
    return -(int64_t)emit->frame_slot_offsets[slot];
}

/* anvil_dwarf_slot_location_fn: the slot as the accesses address it, once
 * the frame is set up. */
static bool mir_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset)
{
    const arm64_mir_emit_t *emit = printer;
    if (!emit->has_frame || emit->wrapped || slot < 0 || (size_t)slot >= emit->num_frame_slot_offsets)
        return false;
    *dwarf_register = ARM64_DWARF_X29;
    *offset = mir_slot_displacement(emit, slot);
    return true;
}

/* An access base held in no register (anvil_mir_isel_takes_frame_base):
 * a frame slot's address, the frame register (returned) plus `*offset`;
 * NULL otherwise. */
static const char *mir_frame_base(arm64_mir_emit_t *emit, anvil_mir_vreg_t base, int64_t *offset)
{
    int slot;
    int64_t extra;
    if (anvil_mir_isel_materialize(&emit->isel, base) || !anvil_mir_isel_frame_address(&emit->isel, base, &slot, &extra))
        return NULL;
    if (slot < 0 || (size_t)slot >= emit->num_frame_slot_offsets) {
        emit->failed = true;
        return NULL;
    }
    *offset = extra + mir_slot_displacement(emit, slot);
    return mir_frame_register(emit, offset);
}

static void mir_emit_load(arm64_mir_emit_t *emit,
                          size_t instr_index,
                          const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t ptr = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (ptr == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    const anvil_regalloc_assignment_t *def_assignment =
        mir_assignment_checked(emit, info->def);
    const char *dst = mir_reg_name(emit, info->def);
    const char *base = mir_reg_name(emit, ptr);
    if (!def_info || !def_assignment || emit->failed) return;

    int size = anvil_mir_size_bytes(def_info->size_bits);
    bool is_signed = def_info->is_signed;
    int dst_phys = def_assignment->phys_reg, dst_size = size;
    anvil_mir_vreg_t loaded = info->def;
    /* Read only by its extension: one extending load into the extension's
     * register (ldrsb/ldrsh/ldrsw x; a w destination zero-extends to 64
     * bits).  Not with pre-index writeback, chosen for the load's own
     * register. */
    bool pre_index = emit->pre_disp && emit->pre_disp[instr_index];
    anvil_mir_instr_info_t extension;
    size_t reader = emit->skip && !pre_index ? anvil_mir_isel_extending_reader(emit->mir, &emit->isel, instr_index, &extension) : SIZE_MAX;
    if (reader != SIZE_MAX && !mir_claimed(emit, reader)) {
        const anvil_mir_vreg_info_t *wide = anvil_mir_get_vreg_info(emit->mir, extension.def);
        const anvil_regalloc_assignment_t *wide_assignment = anvil_mir_get_assignment(emit->mir, extension.def);
        if (wide_assignment && wide_assignment->phys_reg >= 0 && wide_assignment->phys_reg < ARM64_GENERAL_REGISTERS) {
            is_signed = extension.op == ANVIL_MIR_OP_SEXT;
            dst_phys = wide_assignment->phys_reg;
            dst_size = anvil_mir_size_bytes(wide->size_bits);
            loaded = extension.def;
            emit->skip[reader] = true;
        }
    }
    /* A signed load into x extends to 64 bits; a w one zero-extends. */
    bool x_form = size > 4 || (is_signed && (size == 4 || dst_size > 4));
    if (def_info->reg_class == ANVIL_MIR_REG_GPR)
        dst = mir_gpr_name_for_size(dst_phys, x_form ? 8 : 4);
    int64_t frame = 0;
    const char *frame_base = mir_frame_base(emit, ptr, &frame);
    if (frame_base) {
        int64_t at = frame + (info->has_imm ? info->imm : 0);
        if (loaded != info->def || !mir_emit_pair(emit, instr_index, info, ptr, info->def, size, at, true, true))
            mir_emit_base_offset_access(&emit->code, mir_load_op(def_info->reg_class, size, is_signed), dst, frame_base, size, at);
        return;
    }
    if (info->index_scale) {
        mir_emit_indexed_access(emit, instr_index, 1, mir_load_op(def_info->reg_class, size, is_signed), dst, base,
                                info->index_scale, (anvil_mir_index_extend_t)info->index_extend);
        return;
    }
    if (mir_emit_low_part_access(emit, ptr, mir_load_op(def_info->reg_class, size, is_signed), dst, base))
        return;
    if (pre_index) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, #%d]!\n", mir_load_op(def_info->reg_class, size, is_signed), dst, base,
                             emit->pre_disp[instr_index]);
        return;
    }
    if (loaded == info->def && mir_emit_pair(emit, instr_index, info, ptr, info->def, size, info->has_imm ? info->imm : 0, true, false))
        return;
    int64_t post = 0;
    if (!(info->has_imm && info->imm) && mir_post_index(emit, instr_index, ptr, loaded, &post, ARM64_UNSCALED_MIN, ARM64_UNSCALED_MAX, 1)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s], #%lld\n", mir_load_op(def_info->reg_class, size, is_signed), dst, base,
                             (long long)post);
        return;
    }
    mir_emit_base_offset_access(&emit->code, mir_load_op(def_info->reg_class, size, is_signed), dst, base, size,
                                info->has_imm ? info->imm : 0);
}

static void mir_emit_store(arm64_mir_emit_t *emit, size_t instr_index)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    anvil_mir_vreg_t ptr = anvil_mir_get_instr_use(emit->mir, instr_index, 1);
    if (value == ANVIL_MIR_NO_VREG || ptr == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    const anvil_mir_vreg_info_t *value_info = mir_vreg_info_checked(emit, value);
    const char *base = mir_reg_name(emit, ptr);
    if (!value_info || emit->failed) return;

    int size = anvil_mir_size_bytes(value_info->size_bits);
    const char *src = mir_stored_name(emit, value, size);
    anvil_mir_instr_info_t info;
    int64_t offset = 0;
    if (anvil_mir_get_instr_info(emit->mir, instr_index, &info) &&
        info.has_imm) {
        offset = info.imm;
    }
    int64_t frame = 0;
    const char *frame_base = mir_frame_base(emit, ptr, &frame);
    if (frame_base) {
        if (!mir_emit_pair(emit, instr_index, &info, ptr, value, size, frame + offset, false, true))
            mir_emit_base_offset_access(&emit->code, mir_store_op(value_info->reg_class, size), src, frame_base, size, frame + offset);
        return;
    }
    if (info.index_scale) {
        mir_emit_indexed_access(emit, instr_index, 2, mir_store_op(value_info->reg_class, size), src, base, info.index_scale,
                                (anvil_mir_index_extend_t)info.index_extend);
        return;
    }
    if (mir_emit_low_part_access(emit, ptr, mir_store_op(value_info->reg_class, size), src, base))
        return;
    if (emit->pre_disp && emit->pre_disp[instr_index]) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s, #%d]!\n", mir_store_op(value_info->reg_class, size), src, base, emit->pre_disp[instr_index]);
        return;
    }
    if (mir_emit_pair(emit, instr_index, &info, ptr, value, size, offset, false, false))
        return;
    int64_t post = 0;
    if (offset == 0 && mir_post_index(emit, instr_index, ptr, value, &post, ARM64_UNSCALED_MIN, ARM64_UNSCALED_MAX, 1)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, [%s], #%lld\n", mir_store_op(value_info->reg_class, size), src, base, (long long)post);
        return;
    }
    mir_emit_base_offset_access(&emit->code,
                                mir_store_op(value_info->reg_class, size),
                                src, base, size, offset);
}

static void mir_emit_incoming_stack_arg(arm64_mir_emit_t *emit,
                                        const anvil_mir_instr_info_t *info)
{
    if (!info->has_imm) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    const anvil_regalloc_assignment_t *def_assignment =
        mir_assignment_checked(emit, info->def);
    const char *dst = mir_reg_name(emit, info->def);
    if (!def_info || !def_assignment || emit->failed) return;

    int size = anvil_mir_size_bytes(def_info->size_bits);
    if (def_info->reg_class == ANVIL_MIR_REG_GPR &&
        def_info->is_signed && size == 4) {
        dst = arm64_xreg_names[def_assignment->phys_reg];
    }

    if (!mir_emit_incoming_stack_access(emit, mir_load_op(def_info->reg_class, size, def_info->is_signed), dst, info->imm))
        emit->failed = true;
}

/* How an extension prints: a copy (one register prints nothing; a sign
 * extension to 64 bits copies the whole register), `mov w` even in place
 * (clearing the upper half), or an extend instruction. */
typedef enum { ARM64_EXTEND_COPY, ARM64_EXTEND_MOV_W, ARM64_EXTEND_INSTR } arm64_extend_form_t;

static arm64_extend_form_t mir_extend_form(const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info, int src_size,
                                           int dst_size, bool sign_extend)
{
    /* Loads extend bytes and halfwords to 32 bits (ldrs[bh] w; ldr[bh] w
     * zero-extending to 64), words to 64 (ldrsw x, ldr w), and a
     * w-register write clears the upper half. */
    if (anvil_mir_isel_already_extended(facts, src, src_info, src_size, dst_size, sign_extend, src_size == 4 ? 8 : 4))
        return ARM64_EXTEND_COPY;
    if (src_size <= 2 || (sign_extend && dst_size > 4 && src_size <= 4))
        return ARM64_EXTEND_INSTR;
    if (sign_extend)
        return ARM64_EXTEND_COPY;
    /* A w-register write already cleared the upper half (an omitted TRUNC
     * or COPY in the same register did not, nor does a signed word load,
     * printed as ldrsw x). */
    anvil_mir_opcode_t src_op = anvil_mir_isel_def_op(facts, src);
    return anvil_mir_isel_writes_zero_extended(src_op) && !(src_op == ANVIL_MIR_OP_LOAD && src_info->is_signed) ? ARM64_EXTEND_COPY : ARM64_EXTEND_MOV_W;
}

static bool mir_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                 const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info)
{
    (void)ctx;
    (void)index;
    return mir_extend_form(facts, src, src_info, anvil_mir_size_bytes(src_info->size_bits), anvil_mir_size_bytes(dst_info->size_bits), op == ANVIL_MIR_OP_SEXT) ==
           ARM64_EXTEND_COPY;
}

/* An extension of a byte, halfword or word read only by an add or
 * subtract shortly after, as its second operand (either, for an add), with
 * nothing writing the source between: the reader extends the operand
 * itself (`add x0, x1, w2, sxtw`, the extended-register form).  Prints
 * nothing when it folds. */
static bool mir_fold_extension(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source, int src_size,
                               int dst_size, bool sign_extend)
{
    static const char *const kinds[2][3] = {{"uxtb", "uxth", "uxtw"}, {"sxtb", "sxth", "sxtw"}};
    if (emit->shift_target != SIZE_MAX || src_size >= dst_size || (src_size != 1 && src_size != 2 && src_size != 4))
        return false;
    size_t reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || mir_claimed(emit, reader) || !anvil_mir_get_instr_info(emit->mir, reader, &next) ||
        (next.op != ANVIL_MIR_OP_ADD && next.op != ANVIL_MIR_OP_SUB) || next.num_uses != 2 ||
        next.def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(emit->mir, next.def);
    if (!result || result->reg_class != ANVIL_MIR_REG_GPR || mir_gpr_width(emit->mir, next.def) != mir_gpr_width(emit->mir, info->def))
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, reader, 0), rhs = anvil_mir_get_instr_use(emit->mir, reader, 1);
    int64_t other_imm;
    if (lhs == rhs || (rhs != info->def && !(next.op == ANVIL_MIR_OP_ADD && lhs == info->def)) || mir_rhs_immediate(emit, reader, &next, &other_imm))
        return false;
    emit->shift_target = reader;
    emit->shift_def = info->def;
    emit->shift_source = source;
    emit->shift_kind = kinds[sign_extend][src_size == 1 ? 0 : src_size == 2 ? 1 : 2];
    emit->shift_amount = 0;
    emit->shift_extends = true;
    return true;
}

/* A sign extension of a byte, halfword or word read only by a left shift
 * by a constant shortly after: one sbfiz at the shift (`sbfiz x0, x1, #3,
 * #32` for (i64)w << 3), through mir_fold_field's printing; a zero
 * extension is a mask, which mir_fold_field composes (ubfiz).  Prints
 * nothing when it folds. */
static bool mir_fold_sign_extension_shift(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t source,
                                          int src_size)
{
    if (emit->field_target != SIZE_MAX || !emit->skip || (src_size != 1 && src_size != 2 && src_size != 4))
        return false;
    size_t reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    anvil_mir_instr_info_t next;
    int64_t amount;
    if (reader == SIZE_MAX || mir_claimed(emit, reader) || !anvil_mir_get_instr_info(emit->mir, reader, &next) || next.op != ANVIL_MIR_OP_SHL ||
        next.def == ANVIL_MIR_NO_VREG || anvil_mir_get_instr_use(emit->mir, reader, 0) != info->def || !mir_rhs_immediate(emit, reader, &next, &amount))
        return false;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(emit->mir, next.def);
    unsigned bits = mir_gpr_width(emit->mir, info->def), field = (unsigned)src_size * 8;
    if (!result || result->reg_class != ANVIL_MIR_REG_GPR || mir_gpr_width(emit->mir, next.def) != bits || amount <= 0 || amount >= (int64_t)bits)
        return false;
    mir_claim_field(emit, reader, source, bits, "sbfiz", (unsigned)amount, field < bits - (unsigned)amount ? field : bits - (unsigned)amount);
    return true;
}

static void mir_emit_gpr_extend(arm64_mir_emit_t *emit,
                                size_t instr_index,
                                const anvil_mir_instr_info_t *info,
                                bool sign_extend)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *dst_info = mir_vreg_info_checked(emit, info->def);
    const anvil_mir_vreg_info_t *src_info = mir_vreg_info_checked(emit, src);
    const anvil_regalloc_assignment_t *dst_assignment =
        mir_assignment_checked(emit, info->def);
    const anvil_regalloc_assignment_t *src_assignment =
        mir_assignment_checked(emit, src);
    if (!dst_info || !src_info || !dst_assignment || !src_assignment) return;
    if (dst_info->reg_class != ANVIL_MIR_REG_GPR ||
        src_info->reg_class != ANVIL_MIR_REG_GPR) {
        emit->failed = true;
        return;
    }

    int src_size = anvil_mir_size_bytes(src_info->size_bits);
    int dst_size = anvil_mir_size_bytes(dst_info->size_bits);
    bool same = dst_assignment->phys_reg == src_assignment->phys_reg;
    arm64_extend_form_t form = mir_extend_form(&emit->isel, src, src_info, src_size, dst_size, sign_extend);
    bool prints_nothing = form == ARM64_EXTEND_COPY && same;
    /* An extension printing nothing (a copy in its own register) saves no
     * instruction as the reader's extended operand, which some cores run
     * a cycle slower than a plain one, nor as a ubfiz or ubfx with its
     * shifting or masking reader, which alone may fold into its own reader
     * as a shifted operand. */
    if (!prints_nothing && src_size < dst_size &&
        (mir_fold_extension(emit, instr_index, info, src, src_size, dst_size, sign_extend) ||
         (sign_extend ? mir_fold_sign_extension_shift(emit, instr_index, info, src, src_size) : mir_fold_field(emit, instr_index, info, 0))))
        return;
    const char *dst_w = arm64_wreg_names[dst_assignment->phys_reg];
    const char *src_w = arm64_wreg_names[src_assignment->phys_reg];
    const char *dst_reg = mir_gpr_name_for_size(dst_assignment->phys_reg, dst_size);

    switch (form) {
    case ARM64_EXTEND_COPY: {
        /* A copy of a sign extended to 64 bits keeps the whole register
         * (a w-register mov would clear the upper half). */
        bool whole = sign_extend && dst_size == 8;
        if (!same)
            anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", whole ? dst_reg : dst_w, whole ? arm64_xreg_names[src_assignment->phys_reg] : src_w);
        return;
    }
    case ARM64_EXTEND_MOV_W:
        anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", dst_w, src_w);
        return;
    case ARM64_EXTEND_INSTR:
        break;
    }
    if (sign_extend)
        anvil_strbuf_appendf(&emit->code, "\tsxt%c %s, %s\n", src_size <= 1 ? 'b' : src_size <= 2 ? 'h' : 'w', dst_reg, src_w);
    else
        anvil_strbuf_appendf(&emit->code, "\tuxt%c %s, %s\n", src_size <= 1 ? 'b' : 'h', dst_w, src_w);
}

static void mir_emit_cast(arm64_mir_emit_t *emit,
                          size_t instr_index,
                          const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *dst_info = mir_vreg_info_checked(emit, info->def);
    const anvil_mir_vreg_info_t *src_info = mir_vreg_info_checked(emit, src);
    if (!dst_info || !src_info) return;

    switch (info->op) {
        case ANVIL_MIR_OP_ZEXT:
            mir_emit_gpr_extend(emit, instr_index, info, false);
            break;
        case ANVIL_MIR_OP_SEXT:
            mir_emit_gpr_extend(emit, instr_index, info, true);
            break;
        case ANVIL_MIR_OP_TRUNC:
        case ANVIL_MIR_OP_BITCAST:
            mir_emit_copy(emit, info->def, src);
            break;
        case ANVIL_MIR_OP_SITOFP:
        case ANVIL_MIR_OP_UITOFP: {
            if (dst_info->reg_class != ANVIL_MIR_REG_FPR ||
                src_info->reg_class != ANVIL_MIR_REG_GPR) {
                emit->failed = true;
                return;
            }
            const char *dst = mir_reg_name(emit, info->def);
            const char *src_reg = mir_reg_name(emit, src);
            if (emit->failed) return;
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n",
                                 info->op == ANVIL_MIR_OP_SITOFP ? "scvtf" : "ucvtf",
                                 dst, src_reg);
            break;
        }
        case ANVIL_MIR_OP_FPTOSI:
        case ANVIL_MIR_OP_FPTOUI: {
            if (dst_info->reg_class != ANVIL_MIR_REG_GPR ||
                src_info->reg_class != ANVIL_MIR_REG_FPR) {
                emit->failed = true;
                return;
            }
            const char *dst = mir_reg_name(emit, info->def);
            const char *src_reg = mir_reg_name(emit, src);
            if (emit->failed) return;
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n",
                                 info->op == ANVIL_MIR_OP_FPTOSI ? "fcvtzs" : "fcvtzu",
                                 dst, src_reg);
            break;
        }
        case ANVIL_MIR_OP_FPEXT:
        case ANVIL_MIR_OP_FPTRUNC: {
            if (dst_info->reg_class != ANVIL_MIR_REG_FPR ||
                src_info->reg_class != ANVIL_MIR_REG_FPR) {
                emit->failed = true;
                return;
            }
            const char *dst = mir_reg_name(emit, info->def);
            const char *src_reg = mir_reg_name(emit, src);
            if (emit->failed) return;
            anvil_strbuf_appendf(&emit->code, "\tfcvt %s, %s\n", dst, src_reg);
            break;
        }
        default:
            emit->failed = true;
            break;
    }
}

/* A select's arm: its register, the zero register for a constant 0 taken
 * as an immediate (mir_takes_immediate), NULL for another constant
 * (*constant: 1 or -1 by the hook). */
static const char *mir_select_operand(arm64_mir_emit_t *emit, anvil_mir_vreg_t vreg, unsigned width, int64_t *constant)
{
    *constant = 0;
    if (anvil_mir_isel_unheld_constant(&emit->isel, vreg, constant)) {
        *constant = mir_imm_in_width(*constant, width);
        return *constant == 0 ? (width > 32 ? "xzr" : "wzr") : NULL;
    }
    return mir_reg_name(emit, vreg);
}

/* dst = cond ? then_reg : else_reg where arm `arm` (1: then, 2: else) is
 * `form` of `source` (csinc: source + 1, csinv: ~source, csneg: -source)
 * and one code decides cond: printed as that instruction.  False, printing
 * nothing, where it takes more codes. */
static bool mir_emit_arm_select(arm64_mir_emit_t *emit, anvil_mir_cond_t cond, unsigned arm, const char *form, const char *dst, const char *then_reg,
                                const char *else_reg, const char *source)
{
    anvil_mir_cond_union_t decided;
    bool inverted = false, decides = anvil_mir_cond_decide(&conditions, cond, &decided, &inverted);
    bool folded_taken = (arm == 1) != inverted;
    const anvil_mir_cond_code_t *code = decides && decided.count == 1 ? decided.code[0] : NULL;
    if (code && folded_taken)
        code = anvil_mir_cond_code_inverse(&conditions, code, (anvil_mir_order_t)cond.order);
    if (!code)
        return false;
    const char *kept = folded_taken ? (inverted ? then_reg : else_reg) : (inverted ? else_reg : then_reg);
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n", form, dst, kept, source, code->name);
    return true;
}

static void mir_emit_select(arm64_mir_emit_t *emit,
                            size_t instr_index,
                            const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t cond_vreg = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    anvil_mir_vreg_t then_v = anvil_mir_get_instr_use(emit->mir, instr_index, 1);
    anvil_mir_vreg_t else_v = anvil_mir_get_instr_use(emit->mir, instr_index, 2);
    if (cond_vreg == ANVIL_MIR_NO_VREG ||
        then_v == ANVIL_MIR_NO_VREG ||
        else_v == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = mir_vreg_info_checked(emit, info->def);
    const char *cond_reg = mir_reg_name(emit, cond_vreg);
    const char *dst = mir_reg_name(emit, info->def);
    unsigned width = mir_gpr_width(emit->mir, info->def);
    int64_t then_constant, else_constant;
    const char *then_reg = mir_select_operand(emit, then_v, width, &then_constant);
    const char *else_reg = mir_select_operand(emit, else_v, width, &else_constant);
    if (!def_info || emit->failed) return;

    /* On the flags of the fused compare right before, or of the boolean. */
    anvil_mir_cond_t cond = anvil_mir_cond_nonzero();
    if (emit->fused)
        cond = emit->fused_cond;
    else
        anvil_strbuf_appendf(&emit->code, "\tcmp %s, #0\n", cond_reg);
    emit->fused = emit->fused && instr_index < emit->fused_last;
    const char *op = def_info->reg_class == ANVIL_MIR_REG_FPR ? "fcsel" : "csel";
    bool folding = instr_index == emit->arm_at;
    if (!then_reg || !else_reg) {
        /* An arm of 1 or -1: csinc or csinv of the zero register on one
         * code, else moved into x17 (then) or x16 (else; x17 beside an arm
         * folded below, which may use x16). */
        const char *zero = width > 32 ? "xzr" : "wzr";
        unsigned arm = then_reg ? 2u : 1u;
        int64_t constant = arm == 1 ? then_constant : else_constant;
        if (!folding && (!then_reg != !else_reg) && (constant == 1 || constant == -1) &&
            mir_emit_arm_select(emit, cond, arm, mir_arm_forms[constant == 1 ? MIR_ARM_INCREMENT : MIR_ARM_INVERT].select, dst,
                                then_reg ? then_reg : zero, else_reg ? else_reg : zero, zero))
            return;
        if (!then_reg) {
            then_reg = mir_gpr_scratch_name(def_info->size_bits, ARM64_X17);
            arm64_emit_mov_imm(&emit->code, then_reg, then_constant);
        }
        if (!else_reg) {
            else_reg = mir_gpr_scratch_name(def_info->size_bits, folding ? ARM64_X17 : ARM64_X16);
            arm64_emit_mov_imm(&emit->code, else_reg, else_constant);
        }
    }
    if (folding) {
        /* One arm is x + 1, ~x or -x: csinc, csinv or csneg on one code;
         * else computed into x16 first. */
        emit->arm_at = SIZE_MAX;
        const char *source = mir_reg_name(emit, emit->arm_source);
        if (emit->failed)
            return;
        if (mir_emit_arm_select(emit, cond, emit->arm, mir_arm_forms[emit->arm_op].select, dst, then_reg, else_reg, source))
            return;
        const char *scratch = mir_gpr_scratch_name(def_info->size_bits, ARM64_X16);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s%s\n", mir_arm_forms[emit->arm_op].alone, scratch, source, mir_arm_forms[emit->arm_op].operand);
        if (emit->arm == 1)
            then_reg = scratch;
        else
            else_reg = scratch;
    }
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, eq\n", op, dst, anvil_mir_cond_always(cond) ? then_reg : else_reg,
                             anvil_mir_cond_always(cond) ? then_reg : else_reg);
        return;
    }
    const char *arms[3] = {NULL, then_reg, else_reg};
    unsigned dst_arms = (strcmp(dst, then_reg) == 0 ? 1u : 0u) | (strcmp(dst, else_reg) == 0 ? 2u : 0u);
    anvil_mir_select_plan_t plan;
    if (!anvil_mir_select_plan(&conditions, cond, dst_arms, 0, &plan) || plan.skips == plan.count) {
        emit->failed = true;
        return;
    }
    for (size_t i = 0; i < plan.skips; i++)
        mir_emit_skip_branch(emit, plan.codes[i], instr_index);
    for (size_t i = plan.skips; i < plan.count; i++)
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n", op, dst, arms[plan.taken], i == plan.skips ? arms[3 - plan.taken] : dst,
                             plan.codes[i]->name);
    if (plan.skips)
        mir_emit_skip_label(emit, instr_index);
}

static void mir_emit_call_stack_arg(arm64_mir_emit_t *emit,
                                    size_t instr_index,
                                    const anvil_mir_instr_info_t *info)
{
    int offset = 0;
    if (!info->has_imm || info->num_uses != 1 || (!info->tail && !anvil_mir_isel_stack_offset(info->imm, 0, &offset))) {
        emit->failed = true;
        return;
    }

    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (value == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *value_info =
        mir_vreg_info_checked(emit, value);
    const char *src = mir_reg_name(emit, value);
    if (!value_info || emit->failed) return;

    int size = anvil_mir_size_bytes(value_info->size_bits);
    /* A sibling call's argument: where the function's own arrived. */
    if (info->tail)
        emit->failed |= !mir_emit_incoming_stack_access(emit, mir_store_op(value_info->reg_class, size), src, info->imm);
    else
        mir_emit_sp_access(&emit->code, mir_store_op(value_info->reg_class, size), src, offset);
}

static void mir_emit_spill_load(arm64_mir_emit_t *emit,
                                const anvil_mir_instr_info_t *info)
{
    if (info->spill_slot < 0 ||
        (size_t)info->spill_slot >= emit->num_spill_offsets) {
        emit->failed = true;
        return;
    }

    anvil_mir_spill_slot_info_t slot;
    if (!anvil_mir_get_spill_slot_info(emit->mir, info->spill_slot, &slot)) {
        emit->failed = true;
        return;
    }

    const char *dst = mir_reg_name(emit, info->def);
    if (emit->failed) return;
    int size = anvil_mir_size_bytes(slot.size_bits);
    arm64_emit_frame_access(&emit->code, mir_load_op(slot.reg_class, size, false), dst,
                          emit->spill_offsets[info->spill_slot]);
}

static void mir_emit_spill_store(arm64_mir_emit_t *emit,
                                 size_t instr_index,
                                 const anvil_mir_instr_info_t *info)
{
    if (info->spill_slot < 0 ||
        (size_t)info->spill_slot >= emit->num_spill_offsets) {
        emit->failed = true;
        return;
    }

    anvil_mir_vreg_t src_vreg = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src_vreg == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    anvil_mir_spill_slot_info_t slot;
    if (!anvil_mir_get_spill_slot_info(emit->mir, info->spill_slot, &slot)) {
        emit->failed = true;
        return;
    }

    const char *src = mir_reg_name(emit, src_vreg);
    if (emit->failed) return;
    int size = anvil_mir_size_bytes(slot.size_bits);
    arm64_emit_frame_access(&emit->code, mir_store_op(slot.reg_class, size), src,
                          emit->spill_offsets[info->spill_slot]);
}

static void mir_emit_ret(arm64_mir_emit_t *emit,
                         size_t instr_index,
                         const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_sibling_return(emit->mir, instr_index))
        return;
    if (info->num_uses > 0) {
        anvil_mir_vreg_t ret = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
        const anvil_mir_vreg_info_t *ret_info = mir_vreg_info_checked(emit, ret);
        const anvil_regalloc_assignment_t *assignment =
            mir_assignment_checked(emit, ret);
        if (!ret_info || !assignment) return;

        if (ret_info->reg_class == ANVIL_MIR_REG_FPR) {
            const char *src = mir_reg_name(emit, ret);
            const char *dst = anvil_mir_size_bytes(ret_info->size_bits) <= 4 ? "s0" : "d0";
            if (assignment->phys_reg != 0) {
                anvil_strbuf_appendf(&emit->code, "\tfmov %s, %s\n", dst, src);
            }
        } else {
            const char *src = mir_reg_name(emit, ret);
            const char *dst = anvil_mir_size_bytes(ret_info->size_bits) <= 4 ? "w0" : "x0";
            if (assignment->phys_reg != 0) {
                anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", dst, src);
            }
        }
    }
    if (!emit->failed)
        mir_emit_epilogue(emit, "\tret\n");
}

/* The epilogue before a sibling call's jump (anvil_mir_isel_place_call). */
static void mir_emit_exit(void *emit, const char *exit)
{
    mir_emit_epilogue(emit, exit);
}

/* A call, or a sibling call: the epilogue, then a branch. */
static void mir_emit_call(arm64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_strbuf_t text;
    anvil_strbuf_init(&text);
    if (info->symbol && info->symbol[0]) {
        char symbol[512];
        if (mir_symbol_spelling(emit, info->symbol, symbol, sizeof(symbol)))
            anvil_strbuf_appendf(&text, "\t%s %s\n", info->tail ? "b" : "bl", symbol);
    } else {
        anvil_mir_vreg_t target = info->num_uses ? anvil_mir_get_instr_use(emit->mir, instr_index, 0) : ANVIL_MIR_NO_VREG;
        const char *target_reg = target != ANVIL_MIR_NO_VREG ? mir_reg_name(emit, target) : NULL;
        if (target_reg && !emit->failed)
            anvil_strbuf_appendf(&text, "\t%s %s\n", info->tail ? "br" : "blr", target_reg);
    }
    if (!anvil_mir_isel_place_call(&emit->code, &text, info->tail, mir_emit_exit, emit))
        emit->failed = true;
}

static void mir_emit_va_start(arm64_mir_emit_t *emit, const anvil_mir_instr_info_t *instruction)
{
    const char *destination = mir_reg_name(emit, instruction->def);
    int frame_offset = instruction->frame_slot >= 0 ? emit->frame_slot_offsets[instruction->frame_slot] : 0;
    if (!emit->failed)
        emit->abi->emit_va_start(&emit->code, destination, frame_offset, instruction);
}

/* A read-modify-write or compare-and-swap in one LSE instruction (ARMv8.1
 * atomics): SWP, LDADD (a subtraction adds the negated operand), LDCLR (an
 * AND clears the complement), LDSET, LDEOR and CAS, each with A (acquire)
 * and L (release) as the order asks.  The previous value lands in the
 * result's register, never the zero register, whose acquire forms would
 * not order later loads; a CAS compares and returns in one register, the
 * result's when it is neither the address nor the desired value, x9
 * otherwise. */
static void mir_emit_lse_atomic(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instruction, bool acquire, bool release)
{
    anvil_mir_vreg_t typed = instruction->def;
    const anvil_mir_vreg_info_t *type = mir_vreg_info_checked(emit, typed);
    const anvil_regalloc_assignment_t *result = mir_assignment_checked(emit, typed);
    const char *address = mir_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, 0));
    const char *operand = mir_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, 1));
    const char *destination = mir_reg_name(emit, typed);
    if (!type || !result || emit->failed)
        return;
    bool wide = type->size_bits == 64;
    const char *suffix = type->size_bits == 8 ? "b" : (type->size_bits == 16 ? "h" : "");
    const char *ordering = acquire && release ? "al" : acquire ? "a" : release ? "l" : "";
    if (instruction->ir_op == ANVIL_OP_ATOMIC_CMPXCHG) {
        anvil_mir_vreg_t desired_vreg = anvil_mir_get_instr_use(emit->mir, index, 2);
        const char *desired = mir_reg_name(emit, desired_vreg);
        const anvil_regalloc_assignment_t *pointer = mir_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, index, 0));
        const anvil_regalloc_assignment_t *replacement = mir_assignment_checked(emit, desired_vreg);
        if (!pointer || !replacement || emit->failed)
            return;
        bool in_place = result->phys_reg != pointer->phys_reg && result->phys_reg != replacement->phys_reg;
        const char *swapped = in_place ? destination : wide ? "x9" : "w9";
        if (strcmp(swapped, operand) != 0)
            anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", swapped, operand);
        anvil_strbuf_appendf(&emit->code, "\tcas%s%s %s, %s, [%s]\n", ordering, suffix, swapped, desired, address);
        if (!in_place)
            anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", destination, swapped);
        return;
    }
    static const char *const operations[] = {
        [ANVIL_ATOMIC_EXCHANGE] = "swp", [ANVIL_ATOMIC_ADD] = "ldadd", [ANVIL_ATOMIC_SUB] = "ldadd",
        [ANVIL_ATOMIC_AND] = "ldclr", [ANVIL_ATOMIC_OR] = "ldset", [ANVIL_ATOMIC_XOR] = "ldeor",
    };
    anvil_atomic_rmw_t rmw = instruction->atomic.rmw;
    if ((unsigned)rmw >= sizeof(operations) / sizeof(operations[0])) {
        emit->failed = true;
        return;
    }
    if (rmw == ANVIL_ATOMIC_SUB || rmw == ANVIL_ATOMIC_AND) {
        const char *temporary = wide ? "x10" : "w10";
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", rmw == ANVIL_ATOMIC_SUB ? "neg" : "mvn", temporary, operand);
        operand = temporary;
    }
    anvil_strbuf_appendf(&emit->code, "\t%s%s%s %s, %s, [%s]\n", operations[rmw], ordering, suffix, operand, destination, address);
}

static void mir_emit_atomic(arm64_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instruction)
{
    if (instruction->ir_op == ANVIL_OP_ATOMIC_FENCE)
    {
        if (instruction->atomic.order != ANVIL_ORDER_RELAXED)
            anvil_strbuf_append(&emit->code, "\tdmb ish\n");

        return;
    }

    anvil_mir_vreg_t pointer = anvil_mir_get_instr_use(emit->mir, index, 0);
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 1);
    anvil_mir_vreg_t typed = instruction->def != ANVIL_MIR_NO_VREG ? instruction->def : value;
    const anvil_mir_vreg_info_t *type = mir_vreg_info_checked(emit, typed);
    const char *address = mir_reg_name(emit, pointer);
    const char *operand = instruction->num_uses > 1 ? mir_reg_name(emit, value) : NULL;
    if (!type || emit->failed)
        return;

    unsigned bits = type->size_bits;
    const char *suffix = bits == 8 ? "b" : (bits == 16 ? "h" : "");
    const char *old = bits == 64 ? "x9" : "w9";
    const char *temporary = bits == 64 ? "x10" : "w10";
    anvil_memory_order_t order = instruction->atomic.order, failure = instruction->atomic.failure_order;
    bool compare = instruction->ir_op == ANVIL_OP_ATOMIC_CMPXCHG;
    bool acquire = order == ANVIL_ORDER_ACQUIRE || order == ANVIL_ORDER_ACQ_REL || order == ANVIL_ORDER_SEQ_CST ||
                   (compare && (failure == ANVIL_ORDER_ACQUIRE || failure == ANVIL_ORDER_SEQ_CST));
    bool release = order == ANVIL_ORDER_RELEASE || order == ANVIL_ORDER_ACQ_REL || order == ANVIL_ORDER_SEQ_CST;
    anvil_cpu_features_t features = anvil_mir_func_cpu_features(emit->mir);

    if (instruction->ir_op == ANVIL_OP_ATOMIC_LOAD)
    {
        /* RCpc: an acquire load need not wait for earlier release stores
         * (ldapr); sequential consistency keeps ldar. */
        const char *load = !acquire ? "ldr" : order != ANVIL_ORDER_SEQ_CST && (features & ANVIL_FEATURE_ARM64_RCPC) ? "ldapr" : "ldar";
        const char *destination = mir_reg_name(emit, instruction->def);
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\t%s%s %s, [%s]\n", load, suffix, destination, address);
        return;
    }
    if (instruction->ir_op == ANVIL_OP_ATOMIC_STORE)
    {
        anvil_strbuf_appendf(&emit->code, "\t%s%s %s, [%s]\n", release ? "stlr" : "str", suffix, operand, address);
        return;
    }
    if (features & ANVIL_FEATURE_ARM64_ATOMICS)
    {
        mir_emit_lse_atomic(emit, index, instruction, acquire, release);
        return;
    }

    const char *name = anvil_mir_func_name(emit->mir);
    if (compare)
    {
        if (bits < 32)
            anvil_strbuf_appendf(&emit->code, "\t%s w10, %s\n", bits == 8 ? "uxtb" : "uxth", operand);
        else
            anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", temporary, operand);

        operand = mir_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, 2));
    }

    anvil_strbuf_appendf(&emit->code, "%s%s_atomic_%zu_retry:\n\t%s%s %s, [%s]\n", emit->abi->format->local_label_prefix, name, index,
                         acquire ? "ldaxr" : "ldxr", suffix, old, address);
    const char *replacement = operand;
    if (compare)
    {
        anvil_strbuf_appendf(&emit->code, "\tcmp %s, %s\n\tb.ne %s%s_atomic_%zu_mismatch\n", old, temporary, emit->abi->format->local_label_prefix, name, index);
    }
    else if (instruction->atomic.rmw != ANVIL_ATOMIC_EXCHANGE)
    {
        static const char *operations[] = { NULL, "add", "sub", "and", "orr", "eor" };
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", operations[instruction->atomic.rmw], temporary, old, operand);
        replacement = temporary;
    }

    /* The status register is distinct from the address and stored value;
     * retrying the exclusive pair implements strong compare/exchange. */
    anvil_strbuf_appendf(&emit->code, "\t%s%s w11, %s, [%s]\n\tcbnz w11, %s%s_atomic_%zu_retry\n",
                         release ? "stlxr" : "stxr", suffix, replacement, address, emit->abi->format->local_label_prefix, name, index);
    if (compare)
    {
        anvil_strbuf_appendf(&emit->code, "\tb %s%s_atomic_%zu_done\n%s%s_atomic_%zu_mismatch:\n\tclrex\n%s%s_atomic_%zu_done:\n", emit->abi->format->local_label_prefix,
                             name, index, emit->abi->format->local_label_prefix, name, index, emit->abi->format->local_label_prefix, name, index);
    }

    const char *destination = mir_reg_name(emit, instruction->def);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\tmov %s, %s\n", destination, old);
}

static void mir_emit_instr(arm64_mir_emit_t *emit,
                           size_t instr_index,
                           const anvil_mir_instr_info_t *info)
{
    if (emit->skip && emit->skip[instr_index])
        return;
    if (!anvil_mir_isel_registerless_ok(emit->mir, &emit->isel, instr_index, info)) {
        emit->failed = true;
        return;
    }
    switch (anvil_mir_isel_carry_next(&emit->carry, emit->mir, &emit->isel, instr_index, mir_carry_accept, emit)) {
        case ANVIL_MIR_CARRY_PRINT:
            break;
        case ANVIL_MIR_CARRY_NOTHING:
            return;
        case ANVIL_MIR_CARRY_SOURCE:
            mir_emit_carry_source(emit, instr_index, info);
            return;
        case ANVIL_MIR_CARRY_FLAGS:
            mir_emit_carry_flags(emit, instr_index, info);
            return;
        case ANVIL_MIR_CARRY_STEP:
            mir_emit_carry_step(emit, info);
            return;
    }
    if (instr_index == emit->complement_at) {
        mir_emit_complement(emit, info);
        return;
    }
    if (mir_start_complement(emit, instr_index))
        return;
    if (mir_start_widening(emit, instr_index, info))
        return;
    if (instr_index == emit->insert.insert) {
        mir_emit_insert(emit, info);
        return;
    }
    if (mir_start_insert(emit, instr_index))
        return;
    switch (info->op) {
        case ANVIL_MIR_OP_VA_START:
            mir_emit_va_start(emit, info);
            break;

        case ANVIL_MIR_OP_ATOMIC:
            mir_emit_atomic(emit, instr_index, info);
            break;

        case ANVIL_MIR_OP_MOV:
            mir_emit_mov(emit, info);
            break;
        case ANVIL_MIR_OP_COPY: {
            anvil_mir_vreg_t src =
                anvil_mir_get_instr_use(emit->mir, instr_index, 0);
            if (src == ANVIL_MIR_NO_VREG) {
                emit->failed = true;
                break;
            }
            mir_emit_copy(emit, info->def, src);
            break;
        }
        case ANVIL_MIR_OP_VECTOR:
            mir_emit_vector(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_SCALAR:
            mir_emit_scalar(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_ADD:
        case ANVIL_MIR_OP_SUB:
        case ANVIL_MIR_OP_MUL:
        case ANVIL_MIR_OP_DIV:
        case ANVIL_MIR_OP_SDIV:
        case ANVIL_MIR_OP_UDIV:
        case ANVIL_MIR_OP_FDIV:
        case ANVIL_MIR_OP_SMOD:
        case ANVIL_MIR_OP_UMOD:
        case ANVIL_MIR_OP_AND:
        case ANVIL_MIR_OP_OR:
        case ANVIL_MIR_OP_XOR:
        case ANVIL_MIR_OP_SHL:
        case ANVIL_MIR_OP_SHR:
        case ANVIL_MIR_OP_SAR:
            mir_emit_binary(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_NEG:
        case ANVIL_MIR_OP_NOT:
        case ANVIL_MIR_OP_FABS:
            mir_emit_unary(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_ZEXT:
        case ANVIL_MIR_OP_SEXT:
        case ANVIL_MIR_OP_TRUNC:
        case ANVIL_MIR_OP_BITCAST:
        case ANVIL_MIR_OP_SITOFP:
        case ANVIL_MIR_OP_UITOFP:
        case ANVIL_MIR_OP_FPTOSI:
        case ANVIL_MIR_OP_FPTOUI:
        case ANVIL_MIR_OP_FPEXT:
        case ANVIL_MIR_OP_FPTRUNC:
            mir_emit_cast(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_SELECT:
            mir_emit_select(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_FCMP:
        case ANVIL_MIR_OP_CMP:
        case ANVIL_MIR_OP_CMP_EQ:
        case ANVIL_MIR_OP_CMP_NE:
        case ANVIL_MIR_OP_CMP_LT:
        case ANVIL_MIR_OP_CMP_LE:
        case ANVIL_MIR_OP_CMP_GT:
        case ANVIL_MIR_OP_CMP_GE:
        case ANVIL_MIR_OP_CMP_ULT:
        case ANVIL_MIR_OP_CMP_ULE:
        case ANVIL_MIR_OP_CMP_UGT:
        case ANVIL_MIR_OP_CMP_UGE:
            mir_emit_cmp(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_SYMBOL_ADDR:
            mir_emit_symbol_addr(emit, info);
            break;
        case ANVIL_MIR_OP_LOAD:
            mir_emit_load(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_STORE:
            mir_emit_store(emit, instr_index);
            break;
        case ANVIL_MIR_OP_FRAME_ADDR:
            mir_emit_frame_addr(emit, info);
            break;
        case ANVIL_MIR_OP_DYN_ALLOCA:
            mir_emit_dyn_alloca(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_STACK_SAVE:
            mir_emit_stack_extent(emit, info->def, true);
            break;
        case ANVIL_MIR_OP_STACK_RESTORE:
            mir_emit_stack_extent(emit, anvil_mir_get_instr_use(emit->mir, instr_index, 0), false);
            break;
        case ANVIL_MIR_OP_INCOMING_STACK_ARG:
            mir_emit_incoming_stack_arg(emit, info);
            break;
        case ANVIL_MIR_OP_CALL:
            mir_emit_call(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_CALL_STACK_ARG:
            mir_emit_call_stack_arg(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_BR:
            if (anvil_mir_layout_falls_into(&emit->layout, emit->block, info->true_block))
                break;
            anvil_strbuf_append(&emit->code, "\tb ");
            if (!mir_emit_branch_target(emit, info->true_block)) {
                emit->failed = true;
                break;
            }
            anvil_strbuf_append(&emit->code, "\n");
            break;
        case ANVIL_MIR_OP_BR_COND: {
            anvil_mir_vreg_t cond =
                anvil_mir_get_instr_use(emit->mir, instr_index, 0);
            if (cond == ANVIL_MIR_NO_VREG) {
                emit->failed = true;
                break;
            }
            char taken[32], inverse[32];
            size_t range = ARM64_CONDITIONAL_BRANCH_RANGE;
            if (emit->fused_bit_reg) {
                range = ARM64_BIT_BRANCH_RANGE;
                snprintf(taken, sizeof(taken), "%s %s, #%u, ", emit->fused_zero_eq ? "tbz" : "tbnz", emit->fused_bit_reg, emit->fused_bit);
                snprintf(inverse, sizeof(inverse), "%s %s, #%u, ", emit->fused_zero_eq ? "tbnz" : "tbz", emit->fused_bit_reg, emit->fused_bit);
                emit->fused_bit_reg = NULL;
            } else if (emit->fused_zero_reg) {
                snprintf(taken, sizeof(taken), "%s %s, ", emit->fused_zero_eq ? "cbz" : "cbnz", emit->fused_zero_reg);
                snprintf(inverse, sizeof(inverse), "%s %s, ", emit->fused_zero_eq ? "cbnz" : "cbz", emit->fused_zero_reg);
                emit->fused_zero_reg = NULL;
            } else if (emit->fused) {
                emit->fused = false;
                mir_emit_flags_branch(emit, instr_index, emit->fused_cond, info->true_block, info->false_block);
                break;
            } else {
                const char *cond_reg = mir_reg_name(emit, cond);
                if (emit->failed) break;
                snprintf(taken, sizeof(taken), "cbnz %s, ", cond_reg);
                snprintf(inverse, sizeof(inverse), "cbz %s, ", cond_reg);
            }
            mir_emit_cond_branch(emit, instr_index, taken, inverse, range, info->true_block, info->false_block);
            break;
        }
        case ANVIL_MIR_OP_RET:
            mir_emit_ret(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_SPILL_LOAD:
            mir_emit_spill_load(emit, info);
            break;
        case ANVIL_MIR_OP_SPILL_STORE:
            mir_emit_spill_store(emit, instr_index, info);
            break;
        case ANVIL_MIR_OP_KEEPALIVE:
        case ANVIL_MIR_OP_CALL_RESULT:
            break;
        case ANVIL_MIR_OP_RET_VALUE_PART:
            emit->failed = true;
            break;
        default:
            emit->failed = true;
            break;
    }
}

bool anvil_arm64_emit_mir_abi(const anvil_mir_func_t *mir,
                              anvil_abi_t abi,
                              char **output,
                              size_t *len)
{
    if (!mir || !output) return false;
    *output = NULL;
    if (len) *len = 0;
    if (!anvil_arm64_verify_mir_legal(mir, NULL, 0)) return false;

    arm64_mir_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.shift_target = SIZE_MAX;
    emit.madd_target = SIZE_MAX;
    emit.field_target = SIZE_MAX;
    emit.bit_test_at = emit.test_at = SIZE_MAX;
    emit.cinc_at = emit.csetm_at = emit.arm_at = SIZE_MAX;
    emit.insert.insert = emit.complement_at = emit.widening_at = SIZE_MAX;
    anvil_mir_isel_carry_state_init(&emit.carry);
    emit.mir = mir;
    emit.abi = arm64_get_abi_desc(abi);
    if (!emit.abi) return false;
    emit.pre_disp = calloc(anvil_mir_num_instrs(mir) ? anvil_mir_num_instrs(mir) : 1, sizeof(*emit.pre_disp));
    emit.skip = calloc(anvil_mir_num_instrs(mir) ? anvil_mir_num_instrs(mir) : 1, sizeof(*emit.skip));
    anvil_strbuf_init(&emit.code);
    anvil_branch_reach_init(&emit.reach);
    if (!emit.code.data || !emit.skip || !emit.pre_disp) {
        anvil_branch_reach_destroy(&emit.reach);
        free(emit.skip);
        free(emit.pre_disp);
        anvil_strbuf_destroy(&emit.code);
        return false;
    }

    /* The facts first: the frame saves the registers printed code writes. */
    if (!anvil_mir_isel_facts_build(&emit.isel, mir, mir_takes_immediate, anvil_mir_isel_takes_frame_base, mir_load_zero_extends, (void *)mir) ||
        !anvil_mir_isel_low_parts_build(&emit.isel, mir_takes_low_part, (void *)mir) || !mir_prepare_frame(&emit) ||
        !anvil_mir_layout_build(&emit.layout, mir) ||
        !((emit.wrapped = emit.has_frame && anvil_mir_isel_frameless_prefix(mir, &emit.isel, anvil_mir_frame_block(mir))), true)) {
        anvil_mir_layout_destroy(&emit.layout);
        anvil_branch_reach_destroy(&emit.reach);
        anvil_strbuf_destroy(&emit.code);
        free(emit.skip);
        free(emit.pre_disp);
        free(emit.spill_offsets);
        free(emit.frame_slot_offsets);
        anvil_mir_isel_facts_destroy(&emit.isel);
        return false;
    }

    mir_emit_prologue(&emit);

    size_t num_blocks = anvil_mir_num_blocks(mir);
    size_t num_instrs = anvil_mir_num_instrs(mir);
    for (size_t b = 0; b < num_blocks && !emit.failed && !emit.code.failed; b++) {
        if (emit.layout.skip[b])
            continue;  /* prints only a jump: branches go where it leads */
        anvil_mir_layout_print_alignment(&emit.code, &emit.layout, mir, (anvil_mir_block_t)b);
        if (!mir_emit_label(&emit, (anvil_mir_block_t)b)) {
            emit.failed = true;
            break;
        }
        emit.block = (anvil_mir_block_t)b;
        anvil_print_flags_reset(&emit.flags);
        bool frame_entry = emit.wrapped && b == anvil_mir_frame_block(mir);
        anvil_dwarf_lines_block(&emit.lines, &emit.code, frame_entry);
        if (frame_entry)
            mir_emit_frame_entry(&emit);

        for (size_t i = 0; i < num_instrs && !emit.failed && !emit.code.failed; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info)) {
                emit.failed = true;
                break;
            }
            if (info.block != (anvil_mir_block_t)b) continue;
            anvil_dwarf_lines_instr(&emit.lines, &emit.code, i);
            size_t printed = emit.code.len;
            mir_emit_instr(&emit, i, &info);
            anvil_print_flags_after(&emit.flags, mir, i, &info, emit.code.len != printed, mir_keeps_flags, &emit.isel);
            anvil_dwarf_lines_instr_done(&emit.lines, &emit.code);
        }
    }
    if (!emit.failed && !anvil_branch_reach_apply(&emit.reach, &emit.code, ARM64_INSTRUCTION_BYTES))
        emit.failed = true;
    anvil_branch_reach_destroy(&emit.reach);

    if (!emit.failed && !emit.code.failed) {
        char symbol[512];
        anvil_dwarf_lines_end(&emit.lines, &emit.code, mir_slot_location, &emit);
        if (emit.abi->format->cfi)
            anvil_strbuf_append(&emit.code, "\t.cfi_endproc\n");
        if (mir_symbol_spelling(&emit, anvil_mir_func_name(mir), symbol, sizeof(symbol)))
            emit.abi->emit_function_footer(&emit.code, symbol);
        else
            emit.failed = true;
    }
    if (!emit.failed && !emit.code.failed && emit.literals.count &&
        !anvil_gnu_literal_pool_emit(&emit.code, &emit.literals, emit.abi->format, anvil_mir_func_name(mir)))
        emit.failed = true;
    if (!emit.failed && !emit.code.failed && !anvil_gnu_emit_mir_strings(&emit.code, mir, emit.abi->format, 1))
        emit.failed = true;
    anvil_gnu_literal_pool_destroy(&emit.literals);

    free(emit.spill_offsets);
    free(emit.frame_slot_offsets);
    free(emit.skip);
    free(emit.pre_disp);
    anvil_mir_isel_facts_destroy(&emit.isel);
    anvil_mir_layout_destroy(&emit.layout);
    if (emit.failed || emit.code.failed) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    return anvil_obj_finish_text(NULL, mir, &emit.code, emit.abi->format, false, output, len) == ANVIL_OK;
}

bool anvil_arm64_emit_mir(const anvil_mir_func_t *mir,
                          char **output,
                          size_t *len)
{
    return anvil_arm64_emit_mir_abi(mir, ANVIL_ABI_SYSV, output, len);
}

void arm64_emit_add_offset(anvil_strbuf_t *code, const char *dst, const char *src, int64_t offset)
{
    const int64_t shifted_limit = INT64_C(1) << (2 * ARM64_ARITH_IMM_SHIFT);
    if (offset == 0) {
        if (strcmp(dst, src) != 0)
            anvil_strbuf_appendf(code, "\tmov %s, %s\n", dst, src);
        return;
    }
    const char *op = offset < 0 ? "sub" : "add";
    if (offset > -shifted_limit && offset < shifted_limit) {
        int64_t magnitude = offset < 0 ? -offset : offset;
        int64_t high = magnitude >> ARM64_ARITH_IMM_SHIFT;
        int64_t low = magnitude & ARM64_ARITH_IMM_MAX;
        char field[ARM64_ARITH_IMM_TEXT];
        if (arm64_arith_immediate((uint64_t)magnitude)) {
            anvil_strbuf_appendf(code, "\t%s %s, %s, %s\n", op, dst, src, arm64_arith_immediate_text(field, (uint64_t)magnitude));
            return;
        }
        if (arm64_mov_imm_count(magnitude, 64) > 1) {
            anvil_strbuf_appendf(code, "\t%s %s, %s, %s\n", op, dst, src, arm64_arith_immediate_text(field, (uint64_t)(high << ARM64_ARITH_IMM_SHIFT)));
            anvil_strbuf_appendf(code, "\t%s %s, %s, %s\n", op, dst, dst, arm64_arith_immediate_text(field, (uint64_t)low));
            return;
        }
    }
    if (offset < 0 && offset != INT64_MIN) {
        arm64_emit_mov_imm(code, "x16", -offset);
    } else {
        arm64_emit_mov_imm(code, "x16", offset);
        op = "add";
    }
    anvil_strbuf_appendf(code, "\t%s %s, %s, x16\n", op, dst, src);
}
