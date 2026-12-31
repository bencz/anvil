#include "gas32_internal.h"
#include "../../common/asm_addend.h"
#include "../x86_address.h"
#include "../../common/parallel_move.h"
#include "x86_gas.h"
#include "../../common/gnu_data.h"
#include "anvil/anvil_analysis.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The atomic loop's temporary: EBX, callee-saved and allocatable, so its
 * printer scratch (x86_gas_t.atomic_temp_scratch). */
#define X86_ATOMIC_TEMP X86_EBX

/* Whether the bsr or bsf of a count takes zero's count from ECX by a
 * cmov (P6 family and later) rather than a branch. */
static bool x86_bit_scan_cmov(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    return (anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_X86_CMOV) && x86_gas_bit_scan_at(mir, index, info, x86_scalar_isa, x86_scalar_isa_count);
}

/* GPRs the emitters below write before reading all of an instruction's
 * operands: CL for a variable shift count (without BMI2), ECX for zero's
 * count of a bit scan, EBX for the new values of an atomic cmpxchg loop
 * (the prologue then saves it, with its unwind rule). */
static uint64_t x86_printer_gpr_scratch(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index,
                                        const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    int64_t count;
    switch (info->op) {
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return def && def->reg_class == ANVIL_MIR_REG_GPR && x86_gas_shift_count_in_cl(mir, def) &&
                       !x86_gas_facts_imm(mir, facts, true, anvil_mir_get_instr_use(mir, index, 1), &count)
                   ? UINT64_C(1) << X86_ECX
                   : 0;
    case ANVIL_MIR_OP_SCALAR:
        /* A rotation by a variable count reads it from CL; ABS works in
         * ECX (x86_gas_emit_abs). */
        if (info->ir_op == ANVIL_OP_ABS) {
            const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(x86_scalar_isa, x86_scalar_isa_count, mir, index, info, anvil_mir_func_cpu_features(mir));
            return isa && x86_gas_abs_scratch(mir, index, isa->mnemonic) ? UINT64_C(1) << X86_ECX : 0;
        }
        if (info->ir_op == ANVIL_OP_ROTL)
            return !x86_gas_facts_imm(mir, facts, true, anvil_mir_get_instr_use(mir, index, 1), &count) ? UINT64_C(1) << X86_ECX : 0;
        return x86_bit_scan_cmov(mir, index, info) ? UINT64_C(1) << X86_ECX : 0;
    case ANVIL_MIR_OP_ATOMIC:
        return x86_gas_atomic_loops(info, def && facts->use_count[info->def]) ? UINT64_C(1) << X86_ATOMIC_TEMP : 0;
    default:
        return 0;
    }
}

/* GPRs they overwrite only after reading the operands: EDX:EAX for
 * division and the high half of a product, EAX for a dynamic allocation. */
static uint64_t x86_printer_gpr_clobbers(const anvil_mir_instr_info_t *info)
{
    const uint64_t eax = UINT64_C(1) << X86_EAX, edx = UINT64_C(1) << X86_EDX;
    switch (info->op) {
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return eax | edx;
    case ANVIL_MIR_OP_SCALAR:
        return info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH ? eax | edx : 0;
    case ANVIL_MIR_OP_DYN_ALLOCA:
        return eax;
    default:
        return 0;
    }
}

x86_sse_printer_t x86_sse_unit_printer(x86_mir_emit_t *emit)
{
    return (x86_sse_printer_t){
        .code = &emit->base.code,
        .mir = emit->base.mir,
        .num_xmm = X86_NUM_FPR,
        .features = anvil_mir_func_cpu_features(emit->base.mir),
        .temp = X86_SSE_TEMP,
        .temp2 = X86_SSE_TEMP2,
    };
}

/* Whether the SSE2 unit's printers may write X86_SSE_TEMP for this
 * instruction: a lane-wise operation, an FP select that may print without
 * a branch (`select_temp`), a two-address subtraction or division (no
 * AVX) whose result register may hold its right operand, and an unsigned
 * conversion from 2^31 up. */
static bool x86_uses_sse_temp(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, bool select_temp)
{
    if (!(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_X86_SSE2))
        return false;
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    const anvil_mir_vreg_info_t *source = info->num_uses ? anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0)) : NULL;
    switch (info->op) {
    case ANVIL_MIR_OP_VECTOR:
        return true;
    case ANVIL_MIR_OP_SELECT:
        return select_temp;
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_FDIV:
        return def && def->reg_class == ANVIL_MIR_REG_FPR && x86_sse_two_address(mir);
    case ANVIL_MIR_OP_FPTOUI:
        return source && source->reg_class == ANVIL_MIR_REG_FPR;
    default:
        return false;
    }
}

/* The FP select at `index` may print without a branch (x86_fp_select_plan:
 * the shape is known only once the constants are placed) where the
 * temporary fits beside what it holds (anvil_mir_select_temp_fits over the
 * `fpr_pool` allocatable XMM registers); `held` is computed on the first.
 * A bound (maxsd, minsd) needs the temporary only where its destination is
 * the register of the operand it reads second, and branches there without
 * it: it takes one only where a register more stays free, since one taken
 * where the values live across it fill the rest (an unrolled body's
 * accumulators) sends them to the stack. */
static bool x86_fp_select_takes_temp(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info,
                                     size_t fpr_pool, size_t **held, bool *takes)
{
    const anvil_mir_vreg_info_t *def = info->op == ANVIL_MIR_OP_SELECT ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    if (!def || def->reg_class != ANVIL_MIR_REG_FPR || !(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_X86_SSE2))
        return true;
    anvil_mir_instr_info_t compare;
    anvil_mir_fp_select_t plan;
    if (!*held)
        *held = anvil_mir_class_pressure(mir, ANVIL_MIR_REG_FPR);
    if (!*held)
        return false;
    bool bound = index && anvil_mir_get_instr_info(mir, index - 1, &compare) && x86_fp_select_read(facts, index - 1, &compare, &plan) && plan.bound;
    *takes = anvil_mir_select_temp_fits(*held, index, bound && fpr_pool ? fpr_pool - 1 : fpr_pool);
    return true;
}

bool x86_annotate_printer_registers(anvil_mir_func_t *mir, size_t fpr_pool)
{
    anvil_mir_isel_facts_t facts;
    if (!anvil_mir_isel_facts_build(&facts, mir, NULL, NULL, NULL, NULL))
        return false;
    size_t *held = NULL;
    bool ok = true;
    for (size_t index = 0; ok && index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        bool select_temp = false;
        ok = anvil_mir_get_instr_info(mir, index, &info) && x86_fp_select_takes_temp(mir, &facts, index, &info, fpr_pool, &held, &select_temp);
        uint64_t clobbers = ok ? x86_printer_gpr_clobbers(&info) : 0;
        /* Reductions and accumulations fold through a second XMM temp. */
        bool second_temp = ok && info.op == ANVIL_MIR_OP_VECTOR && (anvil_op_is_reduction(info.ir_op) || info.widening);
        uint64_t xmm_scratch = (second_temp ? UINT64_C(1) << X86_SSE_TEMP2 : 0) | (ok && x86_uses_sse_temp(mir, index, &info, select_temp) ? UINT64_C(1) << X86_SSE_TEMP : 0);
        uint64_t scratch = ok ? x86_printer_gpr_scratch(mir, &facts, index, &info) : 0;
        ok = ok && (!xmm_scratch || anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_FPR, xmm_scratch)) &&
             anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, scratch) && x86_gas_annotate_count(mir, index, &info, scratch) &&
             (!clobbers || anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, info.clobbers[ANVIL_MIR_REG_GPR] | clobbers));
        int result = ok ? x86_gas_result_register(mir, &info, false) : -1;
        ok = ok && (result < 0 || anvil_mir_set_instr_result_reg(mir, index, result));
    }
    free(held);
    anvil_mir_isel_facts_destroy(&facts);
    return ok;
}

static bool x86_func_returns_fp(const anvil_mir_func_t *mir)
{
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info))
            return false;
        if (info.op != ANVIL_MIR_OP_RET || info.num_uses == 0)
            continue;
        anvil_mir_vreg_t ret = anvil_mir_get_instr_use(mir, i, 0);
        const anvil_mir_vreg_info_t *rinfo = anvil_mir_get_vreg_info(mir, ret);
        if (rinfo && rinfo->reg_class == ANVIL_MIR_REG_FPR)
            return true;
    }
    return false;
}

static bool x86_prepare_frame(x86_mir_emit_t *emit)
{
    for (size_t i = 0; i < 8; i++) {
        emit->gpr_save_offsets[i] = -1;
    }

    if (!anvil_mir_outgoing_area(emit->base.mir, 4, 0, (uint32_t)emit->plat->stack_alignment, &emit->base.outgoing_size))
        return false;
    emit->fp_returns = x86_func_returns_fp(emit->base.mir);

    int offset = 0;
    emit->realign = anvil_mir_frame_realignment(emit->base.mir, X86_32_SLOT_ALIGN);
    emit->frame_pointer = x86_keeps_frame_pointer(emit->base.mir);
    /* Without a frame pointer the saves are pushes, the first into EBP's
     * would-be slot (offset 0). */
    int first_save = emit->frame_pointer ? 4 : 0;
    emit->num_pushes = 0;
    /* The pool's registers a call preserves (anvil_x86_regalloc_mir's). */
    const anvil_x86_cc_desc_t *convention = anvil_x86_get_cc_desc(ANVIL_CC_CDECL);
    int pool[X86_GPR_POOL_MAX], saved[X86_GPR_POOL_MAX];
    if (!convention)
        return false;
    int pool_size = x86_gpr_pool(emit->base.mir, convention, pool);
    size_t count = anvil_mir_isel_saved_registers(emit->base.mir, &emit->base.isel, ANVIL_MIR_REG_GPR, pool, (size_t)pool_size, convention->call_gpr_clobbers,
                                                  saved);
    emit->realign_based = x86_realign_based(emit->base.mir);
    if (emit->realign_based &&
        !anvil_mir_isel_save_frame_base(emit->base.mir, &emit->base.isel, ANVIL_MIR_REG_GPR, X86_32_REALIGN_BASE, saved, &count,
                                        sizeof(saved) / sizeof(saved[0])))
        return false;
    for (size_t c = 0; c < count; c++) {
        emit->gpr_save_offsets[saved[c]] = offset = first_save + 4 * emit->num_pushes;
        emit->num_pushes++;
    }

    /* Calls (and runtime helpers) need the stack aligned; floating point
     * moves values through two scratch words. */
    bool calls = false, floating = false;
    for (size_t i = 0; i < anvil_mir_num_instrs(emit->base.mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->base.mir, i, &info))
            return false;
        calls |= !info.tail && (info.op == ANVIL_MIR_OP_CALL || info.clobbers[ANVIL_MIR_REG_GPR] != 0);
    }
    for (size_t i = 0; i < anvil_mir_num_vregs(emit->base.mir); i++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->base.mir, (anvil_mir_vreg_t)i);
        floating |= info && info->reg_class == ANVIL_MIR_REG_FPR;
    }
    emit->scratch_a_off = emit->scratch_b_off = -1;
    if (floating || emit->fp_returns) {
        offset += 4;
        emit->scratch_a_off = offset;
        offset += 4;
        emit->scratch_b_off = offset;
    }

    int fp_bytes = emit->fp->frame_bytes(emit);
    if (fp_bytes > 0) {
        offset = anvil_align_int(offset, 8) + fp_bytes;
        emit->fp_area_off = offset;
    }

    /* Addressed downward from EBP (or ESP at the same distance), which lies
     * 8 bytes above an aligned boundary: the return address and the saved
     * EBP (or its slot) below the caller's aligned ESP.  A realigned frame
     * lays them out below the end of an area of their own, aligned, above
     * the outgoing arguments. */
    anvil_mir_slot_rules_t rules = {X86_32_SLOT_ALIGN, (uint32_t)emit->plat->stack_alignment, 4, 4, true, X86_32_FRAME_BASE_MISALIGN, emit->base.incoming_base};
    emit->base.slot_reg = NULL;
    if (emit->realign) {
        if (!anvil_mir_layout_realigned_slots(emit->base.mir, &rules, emit->realign, emit->base.outgoing_size, &emit->base.frame_slot_offsets,
                                              &emit->base.num_frame_slot_offsets, &emit->base.spill_offsets, &emit->base.num_spill_offsets,
                                              &emit->realign_size) ||
            !anvil_add_align_int(offset, 0, X86_32_SLOT_ALIGN, &emit->base.frame_size))
            return false;
        emit->base.slot_reg = x86_gas_gpr(emit->realign_based ? X86_32_REALIGN_BASE : X86_ESP, 4);
        emit->base.slot_dwarf_register = emit->realign_based ? X86_32_DWARF_ESI : X86_32_DWARF_ESP;
        emit->base.slot_bias = emit->realign_size;
        emit->base.frame_reg = "ebp";
        emit->base.frame_dwarf_register = X86_32_DWARF_EBP;
        emit->base.frame_bias = 0;
        return true;
    }
    if (!anvil_mir_layout_slots(emit->base.mir, offset, &rules, &emit->base.frame_slot_offsets, &emit->base.num_frame_slot_offsets, &emit->base.spill_offsets,
                                &emit->base.num_spill_offsets, &offset))
        return false;

    if (!anvil_add_align_int(offset, emit->base.outgoing_size, 1, &offset))
        return false;
    /* Entry leaves ESP 4 bytes below an aligned boundary and the EBP push
     * (or its slot) another 4: the frame restores the alignment for calls.
     * A function calling nothing with no aligned locals needs no
     * alignment, and without saves or a frame no EBP slot either. */
    int align = emit->plat->stack_alignment;
    if (emit->frame_pointer || calls || anvil_mir_has_local_frame_slots(emit->base.mir)) {
        if (!anvil_add_align_int(offset, X86_32_FRAME_BASE_MISALIGN, align, &emit->base.frame_size))
            return false;
        emit->base.frame_size -= X86_32_FRAME_BASE_MISALIGN;
    } else {
        emit->base.frame_size = offset == 0 && emit->num_pushes == 0 ? -4 : offset;
    }
    emit->base.frame_reg = emit->frame_pointer ? "ebp" : "esp";
    emit->base.frame_dwarf_register = emit->frame_pointer ? X86_32_DWARF_EBP : X86_32_DWARF_ESP;
    emit->base.frame_bias = emit->frame_pointer ? 0 : emit->base.frame_size;
    return true;
}

static void x86_emit_func_header(x86_mir_emit_t *emit)
{
    const char *name = anvil_mir_func_name(emit->base.mir);
    const char *prefix = emit->base.symbol_prefix;
    const anvil_obj_format_t *format = emit->plat->format;
    anvil_linkage_t linkage = anvil_mir_func_linkage(emit->base.mir);
    char symbol[512];
    snprintf(symbol, sizeof(symbol), "%s%s", prefix, name);
    if (emit->plat->is_macho) {
        anvil_strbuf_append(&emit->base.code, format->text_section);
        anvil_obj_emit_binding(&emit->base.code, format, linkage, symbol);
        anvil_strbuf_append(&emit->base.code, "\t.p2align 4\n");
        anvil_strbuf_appendf(&emit->base.code, "%s%s:\n", prefix, name);
    } else if (emit->plat->is_coff) {
        char decorated[512];
        if (!emit->source_func ||
            !x86_decorated_symbol(emit->plat, emit->desc, emit->source_func->type, name, decorated, sizeof(decorated)))
            snprintf(decorated, sizeof(decorated), "%s%s", prefix, name);
        anvil_strbuf_append(&emit->base.code, format->text_section);
        anvil_obj_emit_binding(&emit->base.code, format, linkage, decorated);
        anvil_strbuf_appendf(&emit->base.code, "\t.def %s; .scl %d; .type 32; .endef\n", decorated, linkage == ANVIL_LINK_INTERNAL ? 3 : 2);
        anvil_strbuf_appendf(&emit->base.code, "%s:\n", decorated);
    } else {
        anvil_strbuf_append(&emit->base.code, format->text_section);
        anvil_obj_emit_binding(&emit->base.code, format, linkage, symbol);
        anvil_obj_emit_function_type(&emit->base.code, format, prefix, name);
        anvil_strbuf_appendf(&emit->base.code, "%s%s:\n", prefix, name);
    }
}

static void x86_emit_frame_entry(x86_mir_emit_t *emit);

/* Before the frame lowers ESP by at most `distance` bytes (a guard page
 * or more), the pages below it are touched in order from the top, each
 * within a page of the last (the system commits its guard page only
 * then); EAX counts and is kept, ESP is back where it was after the loop.
 * Only COFF has a guard page, and it prints no CFI. */
static void x86_emit_frame_probe(x86_mir_emit_t *emit, int distance)
{
    int page = emit->plat->format->stack_guard_page;
    anvil_strbuf_appendf(&emit->base.code, "\tpushl %%eax\n\tmovl $%d, %%eax\n", -page);
    x86_gas_probe_label(&emit->base, "", SIZE_MAX, "loop", ":\n");
    anvil_strbuf_appendf(&emit->base.code, "\ttestb $0, 4(%%esp,%%eax)\n\tsubl $%d, %%eax\n\tcmpl $%d, %%eax\n", page, -distance);
    x86_gas_probe_label(&emit->base, "\tjg ", SIZE_MAX, "loop", "\n");
    anvil_strbuf_appendf(&emit->base.code, "\ttestb $0, %d(%%esp)\n\tpopl %%eax\n", 4 - distance);
}

/* A dynamic allocation of the bytes in EAX (alloca_scratch, the
 * instruction's clobber) lowers ESP a page at a time, touching each, then
 * by the rest, touching its end; EBP bases the frame. */
static void x86_alloca_probe(void *gas, size_t index)
{
    x86_mir_emit_t *emit = gas;
    int page = emit->plat->format->stack_guard_page;
    x86_gas_probe_label(&emit->base, "", index, "loop", ":\n");
    anvil_strbuf_appendf(&emit->base.code, "\tcmpl $%d, %%eax\n", page);
    x86_gas_probe_label(&emit->base, "\tjb ", index, "done", "\n");
    anvil_strbuf_appendf(&emit->base.code, "\tsubl $%d, %%esp\n\ttestb $0, (%%esp)\n\tsubl $%d, %%eax\n", page, page);
    x86_gas_probe_label(&emit->base, "\tjmp ", index, "loop", "\n");
    x86_gas_probe_label(&emit->base, "", index, "done", ":\n");
    anvil_strbuf_append(&emit->base.code, "\tsubl %eax, %esp\n\ttestb $0, (%esp)\n");
}

static void x86_emit_prologue(x86_mir_emit_t *emit)
{
    bool cfi = emit->plat->format->cfi;
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_startproc\n");
    anvil_dwarf_lines_begin(&emit->base.lines, &emit->base.code, emit->plat->format, emit->base.mir);
    if (!emit->base.wrapped)
        x86_emit_frame_entry(emit);
}

/* The frame: pushes or EBP, locals (at the entry, or at the frame block). */
static void x86_emit_frame_entry(x86_mir_emit_t *emit)
{
    bool cfi = emit->plat->format->cfi;
    if (emit->frame_pointer) {
        anvil_strbuf_append(&emit->base.code, "\tpushl %ebp\n");
        if (cfi)
            anvil_strbuf_append(&emit->base.code, "\t.cfi_def_cfa_offset 8\n\t.cfi_offset %ebp, -8\n");
        anvil_strbuf_append(&emit->base.code, "\tmovl %esp, %ebp\n");
        if (cfi)
            anvil_strbuf_append(&emit->base.code, "\t.cfi_def_cfa_register %ebp\n");
        /* The realignment lowers ESP by less than its alignment. */
        int distance = emit->base.frame_size + (emit->realign ? (int)emit->realign + emit->realign_size : 0);
        if (emit->plat->format->stack_guard_page && distance >= emit->plat->format->stack_guard_page)
            x86_emit_frame_probe(emit, distance);
        if (emit->base.frame_size > 0)
            anvil_strbuf_appendf(&emit->base.code, "\tsubl $%d, %%esp\n", emit->base.frame_size);
        if (emit->realign)
            anvil_strbuf_appendf(&emit->base.code, "\tandl $%d, %%esp\n\tsubl $%d, %%esp\n", -(int)emit->realign, emit->realign_size);
    } else {
        /* The same layout from ESP: the saves pushed, from EBP's would-be
         * slot down, then the rest. */
        for (int pushed = 0; pushed < emit->num_pushes; pushed++) {
            for (int reg = 0; reg < 8; reg++) {
                if (emit->gpr_save_offsets[reg] != 4 * pushed)
                    continue;
                anvil_strbuf_appendf(&emit->base.code, "\tpushl %%%s\n", x86_gas_gpr(reg, 4));
                if (cfi)
                    anvil_strbuf_appendf(&emit->base.code, "\t.cfi_def_cfa_offset %d\n\t.cfi_offset %%%s, %d\n", 8 + 4 * pushed, x86_gas_gpr(reg, 4),
                                         -emit->gpr_save_offsets[reg] - 8);
            }
        }
        int rest = emit->base.frame_size + 4 - 4 * emit->num_pushes;
        if (emit->plat->format->stack_guard_page && rest >= emit->plat->format->stack_guard_page)
            x86_emit_frame_probe(emit, rest);
        if (rest > 0) {
            anvil_strbuf_appendf(&emit->base.code, "\tsubl $%d, %%esp\n", rest);
            if (cfi)
                anvil_strbuf_appendf(&emit->base.code, "\t.cfi_def_cfa_offset %d\n", emit->base.frame_size + 8);
        }
        return;
    }

    for (int reg = 0; reg < 8; reg++) {
        if (emit->gpr_save_offsets[reg] >= 0) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %s\n", x86_gas_gpr(reg, 4), x86_gas_frame(&emit->base, -(emit->gpr_save_offsets[reg])));
            if (cfi)
                anvil_strbuf_appendf(&emit->base.code, "\t.cfi_offset %%%s, %d\n", x86_gas_gpr(reg, 4), -emit->gpr_save_offsets[reg] - 8);
        }
    }
    /* The realigned slots' base, once the caller's value is saved. */
    if (emit->realign_based)
        anvil_strbuf_appendf(&emit->base.code, "\tmovl %%esp, %%%s\n", emit->base.slot_reg);
}

/* The epilogue, leaving through `exit`: a return, or a sibling call's
 * jump.  Before the frame block (nothing saved) only the exit. */
static void x86_emit_epilogue(x86_mir_emit_t *emit, const char *exit)
{
    if (emit->base.wrapped && emit->base.block < anvil_mir_frame_block(emit->base.mir)) {
        anvil_strbuf_append(&emit->base.code, exit);
        return;
    }
    bool cfi = emit->plat->format->cfi;
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_remember_state\n");
    if (emit->frame_pointer) {
        for (int reg = 7; reg >= 0; reg--) {
            if (emit->gpr_save_offsets[reg] >= 0)
                anvil_strbuf_appendf(&emit->base.code, "\tmovl %s, %%%s\n", x86_gas_frame(&emit->base, -(emit->gpr_save_offsets[reg])), x86_gas_gpr(reg, 4));
        }
        anvil_strbuf_append(&emit->base.code, "\tmovl %ebp, %esp\n");
        anvil_strbuf_append(&emit->base.code, "\tpopl %ebp\n");
    } else {
        int rest = emit->base.frame_size + 4 - 4 * emit->num_pushes;
        if (rest > 0)
            anvil_strbuf_appendf(&emit->base.code, "\taddl $%d, %%esp\n", rest);
        for (int popped = emit->num_pushes - 1; popped >= 0; popped--) {
            for (int reg = 0; reg < 8; reg++) {
                if (emit->gpr_save_offsets[reg] == 4 * popped)
                    anvil_strbuf_appendf(&emit->base.code, "\tpopl %%%s\n", x86_gas_gpr(reg, 4));
            }
        }
    }
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_def_cfa %esp, 4\n");
    anvil_strbuf_append(&emit->base.code, exit);
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_restore_state\n");
}

/* The return, dropping `pop_bytes` (as the lowering recorded on RET) from
 * the caller's stack. */
static void x86_emit_return(x86_mir_emit_t *emit, int64_t pop_bytes)
{
    x86_gas_clear_upper_vectors(&emit->base);
    char exit[48];
    if (pop_bytes > 0)
        snprintf(exit, sizeof(exit), "\tret $%lld\n", (long long)pop_bytes);
    else
        snprintf(exit, sizeof(exit), "\tret\n");
    x86_emit_epilogue(emit, exit);
}

/* EAX <- lo, EDX <- hi as one parallel move; the sources may sit in
 * either destination. */
static void x86_emit_result_pair_move(x86_mir_emit_t *emit, int lo_phys, int hi_phys, int lo_reg, int hi_reg)
{
    int dst[2], src[2];
    size_t count = 0;
    if (lo_phys >= 0) { dst[count] = lo_reg; src[count++] = lo_phys; }
    if (hi_phys >= 0) { dst[count] = hi_reg; src[count++] = hi_phys; }
    x86_gas_parallel_moves(&emit->base, dst, src, count);
}

/* The reverse: def <- EAX, hi_def <- EDX right after a call. */
static void x86_emit_call_pair_move(x86_mir_emit_t *emit, int def_phys, int hi_phys, int lo_reg, int hi_reg)
{
    int dst[2], src[2];
    size_t count = 0;
    if (def_phys >= 0) { dst[count] = def_phys; src[count++] = lo_reg; }
    if (hi_phys >= 0) { dst[count] = hi_phys; src[count++] = hi_reg; }
    x86_gas_parallel_moves(&emit->base, dst, src, count);
}

/* Integer arithmetic.  ADD..XOR and MUL work on the full registers (the
 * low bits of a narrow result are the same); shifts use the operand width.
 * Variable shift counts go through CL, the instruction's printer scratch
 * (no operand or result is there); division uses EDX:EAX, which only
 * clobbers. */
/* Division in EDX:EAX. */
static void x86_gpr_divide(void *user, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size)
{
    x86_mir_emit_t *emit = user;
    (void)index;
    (void)size;
    const char *a = x86_gas_gpr(a_phys, 4), *b = x86_gas_gpr(b_phys, 4), *dst = x86_gas_gpr(dst_phys, 4);
    switch (info->op) {
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD: {
        if (info->result_reg < 0) {
            emit->base.failed = true;
            return;
        }
        bool is_signed = info->op == ANVIL_MIR_OP_SDIV || info->op == ANVIL_MIR_OP_SMOD;
        /* A divisor in EAX or EDX, which the dividend overwrites, divides
         * from a stack copy. */
        bool divisor_in_pair = b_phys == X86_EAX || b_phys == X86_EDX;
        if (divisor_in_pair)
            anvil_strbuf_appendf(&emit->base.code, "\tpushl %%%s\n", b);
        if (a_phys != X86_EAX)
            anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%eax\n", a);
        anvil_strbuf_append(&emit->base.code, is_signed ? "\tcltd\n" : "\txorl %edx, %edx\n");
        if (divisor_in_pair)
            anvil_strbuf_appendf(&emit->base.code, "\t%sl (%%esp)\n\taddl $4, %%esp\n", is_signed ? "idiv" : "div");
        else
            anvil_strbuf_appendf(&emit->base.code, "\t%sl %%%s\n", is_signed ? "idiv" : "div", b);
        if (dst_phys != info->result_reg)
            anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(info->result_reg, 4), dst);
        break;
    }
    default:
        emit->base.failed = true;
        break;
    }
}

/* An SSE operation `isa` names (SSE2 CPUs), through the printer x86-64
 * shares. */
static void x86_emit_sse(x86_mir_emit_t *emit, const anvil_vector_isa_t *isa, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    x86_sse_printer_t printer = x86_sse_unit_printer(emit);
    printer.memory = x86_gas_take_fold(&emit->base, instr_index, &printer.loaded);
    x86_sse_emit_vector(&printer, isa, instr_index, info);
    emit->base.failed |= printer.failed;
}

static void x86_emit_vector(x86_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    x86_emit_sse(emit, anvil_vector_isa_for_mir(x86_sse_isa, x86_sse_isa_count, emit->base.mir, instr_index, info, anvil_mir_func_cpu_features(emit->base.mir)),
                 instr_index, info);
}

/* A scalar operation the table prices: an FP unit instruction (a fused
 * multiply-add through the shared SSE printer), or the high half of a
 * product (EDX:EAX, which the instruction clobbers).  FP rows follow the
 * FP unit the caller's features chose; the general-register rows follow
 * the MIR's features, as its lowering did. */
static void x86_emit_scalar(x86_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(emit->base.mir, instr_index, 0);
    const anvil_mir_vreg_info_t *a_info = a == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(emit->base.mir, a);
    anvil_cpu_features_t features = a_info && a_info->reg_class == ANVIL_MIR_REG_FPR ? emit->features : anvil_mir_func_cpu_features(emit->base.mir);
    const anvil_vector_isa_t *isa = a_info ? anvil_vector_isa_for_mir(x86_scalar_isa, x86_scalar_isa_count, emit->base.mir, instr_index, info, features) : NULL;
    if (!isa) {
        emit->base.failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_ROTL) {
        x86_gas_emit_rotate(&emit->base, instr_index, info, isa->mnemonic);
        return;
    }
    if (info->ir_op == ANVIL_OP_CTPOP || info->ir_op == ANVIL_OP_CTLZ || info->ir_op == ANVIL_OP_CTTZ || info->ir_op == ANVIL_OP_BSWAP) {
        x86_gas_emit_bit_operation(&emit->base, instr_index, info, isa, x86_bit_scan_cmov(emit->base.mir, instr_index, info) ? X86_ECX : -1);
        return;
    }
    if (isa->form == X86_FORM_FMA3) {
        x86_emit_sse(emit, isa, instr_index, info);
        return;
    }
    if (info->ir_op == ANVIL_OP_ABS) {
        x86_gas_emit_abs(&emit->base, instr_index, info, isa->mnemonic, X86_ECX);
        return;
    }
    if (info->ir_op != ANVIL_OP_UMULH && info->ir_op != ANVIL_OP_SMULH) {
        emit->fp->apply(emit, isa->mnemonic, info->def, a);
        return;
    }
    anvil_mir_vreg_t b = anvil_mir_get_instr_use(emit->base.mir, instr_index, 1);
    int a_phys = x86_gas_phys_of(&emit->base, a);
    int b_phys = b == ANVIL_MIR_NO_VREG ? -1 : x86_gas_phys_of(&emit->base, b);
    int dst_phys = x86_gas_phys_of(&emit->base, info->def);
    if (b_phys < 0 || info->result_reg < 0 || emit->base.failed) {
        emit->base.failed = true;
        return;
    }
    /* The product commutes: a multiplier already in EAX is the one kept
     * there (MUL reads the other before it writes EDX). */
    if (b_phys == X86_EAX) {
        b_phys = a_phys;
        a_phys = X86_EAX;
    }
    if (a_phys != X86_EAX)
        anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%eax\n", x86_gas_gpr(a_phys, 4));
    anvil_strbuf_appendf(&emit->base.code, "\t%s %%%s\n", isa->mnemonic, x86_gas_gpr(b_phys, 4));
    if (dst_phys != info->result_reg)
        anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(info->result_reg, 4), x86_gas_gpr(dst_phys, 4));
}


void x86_emit_got_pointer(x86_mir_emit_t *emit, anvil_strbuf_t *out, const char *reg, bool cfa_on_stack)
{
    const char *function = anvil_mir_func_name(emit->base.mir);
    unsigned label = emit->pic_labels++;
    /* The call pushes the label's address and the pop takes it back: a CFA
     * computed from ESP follows both. */
    bool cfi = cfa_on_stack && emit->plat->format->cfi;
    anvil_strbuf_appendf(out, "\tcall .L%s_pic%u\n.L%s_pic%u:\n", function, label, function, label);
    if (cfi)
        anvil_strbuf_append(out, "\t.cfi_adjust_cfa_offset 4\n");
    anvil_strbuf_appendf(out, "\tpopl %%%s\n", reg);
    if (cfi)
        anvil_strbuf_append(out, "\t.cfi_adjust_cfa_offset -4\n");
    anvil_strbuf_appendf(out, "\taddl $_GLOBAL_OFFSET_TABLE_+(.-.L%s_pic%u), %%%s\n", function, label, reg);
}

static void x86_emit_symbol_addr(x86_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (!info->symbol || !info->symbol[0]) {
        emit->base.failed = true;
        return;
    }
    if (!anvil_mir_isel_materialize(&emit->base.isel, info->def))
        return;

    int dst_phys = x86_gas_phys_of(&emit->base, info->def);
    if (emit->base.failed)
        return;

    const char *prefix = x86_gas_symbol_ref_prefix(&emit->base, info->symbol);
    const char *dst = x86_gas_gpr(dst_phys, 4);
    int64_t imm = info->has_imm ? info->imm : 0;
    char addend[ANVIL_ASM_ADDEND_SIZE];
    if (emit->reloc != ANVIL_RELOC_STATIC) {
        /* From the GOT, or GOT-relative for this module's own symbols. */
        x86_emit_got_pointer(emit, &emit->base.code, dst, !emit->frame_pointer);
        if (info->symbol_got) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovl %s%s@GOT(%%%s), %%%s\n", prefix, info->symbol, dst, dst);
            if (imm)
                anvil_strbuf_appendf(&emit->base.code, "\taddl $%lld, %%%s\n", (long long)imm, dst);
        } else {
            anvil_strbuf_appendf(&emit->base.code, "\tleal %s%s@GOTOFF%s(%%%s), %%%s\n", prefix, info->symbol, anvil_asm_addend(addend, imm), dst, dst);
        }
        return;
    }
    anvil_strbuf_appendf(&emit->base.code, "\tmovl $%s%s%s, %%%s\n", prefix, info->symbol, anvil_asm_addend(addend, imm), dst);
}

/* The FP unit's register-memory moves, for the shared spill and
 * stack-argument printers. */
static void x86_fp_load(void *gas, anvil_mir_vreg_t vreg, const char *mem)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->load(emit, vreg, mem);
}

static void x86_fp_store(void *gas, anvil_mir_vreg_t vreg, const char *mem)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->store(emit, vreg, mem);
}

static void x86_fp_compare(void *gas, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->compare(emit, a, b);
}

static void x86_fp_copy(void *gas, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->copy(emit, dst, src);
}

static void x86_fp_constant(void *gas, anvil_mir_vreg_t dst, uint64_t bits)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->constant(emit, dst, bits);
}

static void x86_fp_unary(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->unary(emit, op, dst, src);
}

static void x86_fp_convert(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->convert(emit, op, dst, src);
}

static void x86_fp_binary(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    x86_mir_emit_t *emit = gas;
    emit->fp->binary(emit, op, def, lhs, rhs);
}

static bool x86_target_instr(void *user, size_t instr_index, const anvil_mir_instr_info_t *info);

/* The i386 mode of the shared printer (`user`: the platform, NULL for the
 * registerless marking). */
static void x86_mode(x86_gas_t *gas, const void *user)
{
    const anvil_x86_plat_desc_t *plat = user;
    gas->pointer_bytes = 4;
    gas->scalar_isa = x86_scalar_isa;
    gas->scalar_isa_count = x86_scalar_isa_count;
    gas->symbol_prefix = plat ? plat->sym_prefix : "";
    /* Known only when printing (the relocation model): absolute when
     * position-dependent. */
    gas->symbol_operands = X86_GAS_SYMBOL_IN_REGISTER;
    gas->wraps_imm32 = true;
    /* Known only when printing (the FP unit): x87 arithmetic takes none. */
    gas->fp_memory_operands = false;
    gas->stack_reg = "esp";
    gas->min_gpr_move = 4;
    /* Above the saved EBP and the return address. */
    gas->incoming_base = 8;
    gas->alloca_scratch = X86_EAX;
    gas->stack_probe = plat && plat->format->stack_guard_page ? x86_alloca_probe : NULL;
    gas->atomic_temp = X86_ATOMIC_TEMP;
    gas->atomic_temp_scratch = true;
    gas->has_byte = x86_reg_has_byte;
    gas->fp_load = x86_fp_load;
    gas->fp_store = x86_fp_store;
    gas->fp_compare = x86_fp_compare;
    gas->fp_binary = x86_fp_binary;
    gas->gpr_divide = x86_gpr_divide;
    gas->fp_copy = x86_fp_copy;
    gas->fp_constant = x86_fp_constant;
    gas->fp_unary = x86_fp_unary;
    gas->fp_convert = x86_fp_convert;
    gas->target_instr = x86_target_instr;
    gas->format = plat ? plat->format : NULL;
}

bool anvil_x86_mark_registerless(anvil_mir_func_t *mir)
{
    return x86_gas_mark_registerless(mir, x86_mode, NULL);
}

/* The epilogue before a sibling call's jump (anvil_mir_isel_place_call). */
static void x86_emit_exit(void *emit, const char *exit)
{
    x86_emit_epilogue(emit, exit);
}

static void x86_emit_call(x86_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_x86_cc_desc_t *call_desc = anvil_x86_get_cc_desc(info->call_cc);
    if (!call_desc) {
        emit->base.failed = true;
        return;
    }
    bool direct = info->symbol && info->symbol[0];
    size_t arg_start = direct ? 0 : 1;

    /* Register arguments move in parallel: an argument may sit in another
     * argument's register.  An indirect target in one of those registers
     * moves along into EAX (no convention passes an argument there, and the
     * call clobbers it). */
    int move_src[ANVIL_PARALLEL_MOVE_MAX], move_dst[ANVIL_PARALLEL_MOVE_MAX];
    size_t num_moves = 0;
    for (size_t u = arg_start; u < info->num_uses; u++) {
        size_t idx = u - arg_start;
        if ((int)idx >= call_desc->num_reg_int_args || num_moves == ANVIL_PARALLEL_MOVE_MAX - 1)
            break;
        move_src[num_moves] = x86_gas_phys_of(&emit->base, anvil_mir_get_instr_use(emit->base.mir, instr_index, u));
        move_dst[num_moves++] = call_desc->reg_int_args[idx];
        if (emit->base.failed)
            return;
    }
    int target_phys = direct ? -1 : x86_gas_phys_of(&emit->base, anvil_mir_get_instr_use(emit->base.mir, instr_index, 0));
    for (size_t m = 0; target_phys >= 0 && m < num_moves; m++) {
        if (move_dst[m] == target_phys) {
            move_src[num_moves] = target_phys;
            move_dst[num_moves++] = X86_EAX;
            target_phys = X86_EAX;
            break;
        }
    }
    if (emit->base.failed)
        return;
    x86_gas_parallel_moves(&emit->base, move_dst, move_src, num_moves);
    x86_gas_clear_upper_vectors(&emit->base);

    /* A sibling call jumps after the epilogue, an indirect target in EAX,
     * which the epilogue keeps. */
    if (info->tail && target_phys >= 0 && target_phys != X86_EAX) {
        anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%eax\n", x86_gas_gpr(target_phys, 4));
        target_phys = X86_EAX;
    }
    const char *op = info->tail ? "jmp" : "call";
    anvil_strbuf_t text;
    anvil_strbuf_init(&text);
    if (direct) {
        /* Lowering already spelled COFF stdcall/fastcall names in full. */
        bool decorated = emit->plat->is_coff && call_desc->decor != X86_DECOR_NONE;
        const char *prefix = decorated ? "" : x86_gas_symbol_ref_prefix(&emit->base, info->symbol);
        if (info->symbol_got && emit->reloc != ANVIL_RELOC_STATIC) {
            /* Through the GOT entry (EAX carries no argument here). */
            x86_emit_got_pointer(emit, &text, "eax", info->tail || !emit->frame_pointer);
            anvil_strbuf_appendf(&text, "\t%s *%s%s@GOT(%%eax)\n", op, prefix, info->symbol);
        } else {
            anvil_strbuf_appendf(&text, "\t%s %s%s\n", op, prefix, info->symbol);
        }
    } else {
        anvil_strbuf_appendf(&text, "\t%s *%%%s\n", op, x86_gas_gpr(target_phys, 4));
    }
    if (!anvil_mir_isel_place_call(&emit->base.code, &text, info->tail, x86_emit_exit, emit))
        emit->base.failed = true;
    if (info->tail)
        return;

    /* A callee that dropped stack bytes leaves ESP above the outgoing
     * argument area the frame reserved. */
    if (info->has_imm && info->imm > 0)
        anvil_strbuf_appendf(&emit->base.code, "\tsubl $%lld, %%esp\n", (long long)info->imm);

    /* A 32-bit CALL_RESULT right after the call takes EDX; both moves
     * happen together. */
    int def_phys = info->def != ANVIL_MIR_NO_VREG ? x86_gas_phys_of(&emit->base, info->def) : -1;
    int hi_phys = -1;
    anvil_mir_instr_info_t next;
    if (anvil_mir_get_instr_info(emit->base.mir, instr_index + 1, &next) && next.op == ANVIL_MIR_OP_CALL_RESULT &&
        next.block == info->block) {
        const anvil_mir_vreg_info_t *next_info = x86_vreg_info_checked(emit, next.def);
        if (next_info && next_info->reg_class == ANVIL_MIR_REG_GPR) {
            hi_phys = x86_gas_phys_of(&emit->base, next.def);
            emit->call_hi_moved = true;
        }
    }
    if (!emit->base.failed)
        x86_emit_call_pair_move(emit, def_phys, hi_phys, call_desc->int_ret_reg, call_desc->int_ret_hi_reg);
}

static void x86_emit_ret(x86_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_sibling_return(emit->base.mir, instr_index))
        return;
    if (info->num_uses == 1) {
        anvil_mir_vreg_t ret = anvil_mir_get_instr_use(emit->base.mir, instr_index, 0);
        const anvil_mir_vreg_info_t *ret_info = x86_vreg_info_checked(emit, ret);
        int ret_phys = x86_gas_phys_of(&emit->base, ret);
        if (!ret_info || emit->base.failed)
            return;

        if (ret_info->reg_class == ANVIL_MIR_REG_FPR) {
            emit->fp->push_result(emit, ret);
        } else {
            x86_emit_result_pair_move(emit, ret_phys, emit->ret_hi_phys, emit->desc->int_ret_reg, emit->desc->int_ret_hi_reg);
        }
    }
    emit->ret_hi_phys = -1;
    if (!emit->base.failed)
        x86_emit_return(emit, info->has_imm ? info->imm : 0);
}

static void x86_emit_other(x86_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (info->def == ANVIL_MIR_NO_VREG) {
        return;
    }
    const anvil_mir_vreg_info_t *def_info = x86_vreg_info_checked(emit, info->def);
    if (!def_info || emit->base.failed)
        return;

    int phys = x86_gas_phys_of(&emit->base, info->def);
    if (emit->base.failed)
        return;

    if (def_info->reg_class == ANVIL_MIR_REG_GPR) {
        if (emit->call_hi_moved) {
            emit->call_hi_moved = false;
            return;
        }
        if (phys != emit->desc->int_ret_hi_reg) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(emit->desc->int_ret_hi_reg, 4), x86_gas_gpr(phys, 4));
        }
        return;
    }

    emit->fp->pop_result(emit, info->def);
}

/* Atomics: pointer in EDX, operand in ECX, accumulator EAX (CMPXCHG:
 * expected in EAX, desired in ECX); the old value comes back in EAX.
 * Lowering admits CMPXCHG/XADD only on i486 and later models. */
static bool x86_target_instr(void *user, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    x86_mir_emit_t *emit = user;
    switch (info->op) {
    case ANVIL_MIR_OP_ATOMIC:
        x86_gas_emit_atomic(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_SCALAR:
        x86_emit_scalar(emit, instr_index, info);
        return true;
    case ANVIL_MIR_OP_VECTOR:
        x86_emit_vector(emit, instr_index, info);
        return true;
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
        x86_gas_emit_cast(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        x86_emit_symbol_addr(emit, info);
        return true;
    case ANVIL_MIR_OP_DYN_ALLOCA:
        x86_gas_emit_dyn_alloca(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        x86_gas_emit_incoming_stack_arg(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_VA_START: {
        /* Address of the first unnamed stack argument. */
        int offset = 0;
        if (!info->has_imm || !x86_gas_incoming_offset(&emit->base, info->imm, &offset)) {
            emit->base.failed = true;
            return true;
        }
        anvil_strbuf_appendf(&emit->base.code, "\tleal %s, %%%s\n", x86_gas_frame(&emit->base, offset), x86_gas_gpr(x86_gas_phys_of(&emit->base, info->def), 4));
        return true;
    }
    case ANVIL_MIR_OP_CALL:
        x86_emit_call(emit, instr_index, info);
        return true;
    case ANVIL_MIR_OP_RET:
        x86_emit_ret(emit, instr_index, info);
        return true;
    case ANVIL_MIR_OP_RET_VALUE_PART:
        /* Moved together with RET's value. */
        emit->ret_hi_phys = x86_gas_phys_of(&emit->base, anvil_mir_get_instr_use(emit->base.mir, instr_index, 0));
        return true;
    case ANVIL_MIR_OP_CALL_RESULT:
        x86_emit_other(emit, info);
        return true;
    default:
        return false;
    }
}

static void x86_emit_rodata(x86_mir_emit_t *emit)
{
    if (!anvil_gnu_emit_mir_strings(&emit->base.code, emit->base.mir, emit->plat->format, 1))
        emit->base.failed = true;
    x86_gas_emit_literals(&emit->base);
}

bool anvil_x86_emit_mir_features(const anvil_mir_func_t *mir, anvil_func_t *func, anvil_abi_t abi, anvil_syntax_t syntax,
                                 anvil_cpu_features_t features, char **output, size_t *len)
{
    return x86_emit_mir_reloc(mir, func, abi, syntax, features, ANVIL_RELOC_STATIC, output, len);
}

bool x86_emit_mir_reloc(const anvil_mir_func_t *mir, anvil_func_t *func, anvil_abi_t abi, anvil_syntax_t syntax,
                        anvil_cpu_features_t features, anvil_reloc_model_t reloc, char **output, size_t *len)
{
    if (!mir || !output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;
    if (!anvil_x86_verify_mir_legal(mir, NULL, 0))
        return false;

    if (func && (!func->type || func->type->kind != ANVIL_TYPE_FUNC))
        return false;
    const anvil_x86_cc_desc_t *desc = anvil_x86_get_cc_desc(func ? func->type->data.func.cc : ANVIL_CC_CDECL);
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(abi);
    if (!desc || !plat)
        return false;

    x86_mir_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.base.test_at = SIZE_MAX;
    anvil_mir_isel_carry_state_init(&emit.base.carry);
    emit.base.fold_target = emit.base.scaled_add = emit.base.fold_extension = emit.base.complement_at = SIZE_MAX;
    emit.base.mir = mir;
    emit.source_func = func;
    emit.desc = desc;
    emit.plat = plat;
    emit.base.syntax = syntax == ANVIL_SYNTAX_DEFAULT ? ANVIL_SYNTAX_GAS : syntax;
    emit.features = features;
    emit.reloc = reloc == ANVIL_RELOC_DEFAULT || !plat->format->got_relocations ? ANVIL_RELOC_STATIC : reloc;
    /* Floating point in SSE2 registers where the CPU model has them,
     * otherwise on the x87 FPU. */
    emit.fp = (features & ANVIL_FEATURE_X86_SSE2) ? &x86_fp_sse2_unit : &x86_fp_x87_unit;
    /* The x87 unit moves and spills only scalars: a function holding
     * vectors prints only with the SSE2 unit. */
    if (emit.fp == &x86_fp_x87_unit && anvil_mir_widest_vreg_bits(mir, ANVIL_MIR_REG_FPR) > 64)
        return false;
    x86_mode(&emit.base, plat);
    /* The SSE encoding and the vector rows follow the MIR's features, as
     * its legality and allocation did (two-address SSE only without AVX). */
    x86_gas_init_cpu(&emit.base);
    x86_gas_set_fp_temp(&emit.base, emit.fp == &x86_fp_sse2_unit ? X86_SSE_TEMP : -1, desc->alloc_fpr_regs, desc->num_alloc_fpr_regs);
    emit.base.fp_select.select = SIZE_MAX;
    emit.base.symbol_operands = emit.reloc == ANVIL_RELOC_STATIC ? X86_GAS_SYMBOL_ABSOLUTE : X86_GAS_SYMBOL_IN_REGISTER;
    emit.base.fp_memory_operands = emit.fp == &x86_fp_sse2_unit;
    emit.ret_hi_phys = -1;
    anvil_strbuf_init(&emit.base.code);
    if (!emit.base.code.data)
        return false;

    /* The facts first: the frame saves the registers printed code writes. */
    if (!anvil_mir_isel_facts_build(&emit.base.isel, mir, x86_gas_use_takes_immediate, x86_gas_takes_address, x86_gas_load_zero_extends, &emit.base)) {
        anvil_strbuf_destroy(&emit.base.code);
        return false;
    }

    if (!x86_prepare_frame(&emit) || !anvil_mir_layout_build(&emit.base.layout, mir)) {
        anvil_mir_layout_destroy(&emit.base.layout);
        anvil_mir_isel_facts_destroy(&emit.base.isel);
        anvil_strbuf_destroy(&emit.base.code);
        free(emit.base.spill_offsets);
        free(emit.base.frame_slot_offsets);
        return false;
    }

    x86_emit_func_header(&emit);
    /* A frame (EBP kept or anything pushed or allocated) set up at the
     * frame block when the blocks before it need none. */
    emit.base.wrapped = (emit.frame_pointer || emit.num_pushes > 0 || emit.base.frame_size + 4 - 4 * emit.num_pushes > 0) &&
                   anvil_mir_isel_frameless_prefix(mir, &emit.base.isel, anvil_mir_frame_block(mir));
    x86_emit_prologue(&emit);

    size_t num_blocks = anvil_mir_num_blocks(mir);
    size_t num_instrs = anvil_mir_num_instrs(mir);
    for (size_t b = 0; b < num_blocks && !emit.base.failed && !emit.base.code.failed; b++) {
        if (emit.base.layout.skip[b])
            continue;  /* prints only a jump: branches go where it leads */
        anvil_mir_layout_print_alignment(&emit.base.code, &emit.base.layout, mir, (anvil_mir_block_t)b);
        if (!x86_gas_emit_label(&emit.base.code, emit.plat->format->local_label_prefix, mir, (anvil_mir_block_t)b)) {
            emit.base.failed = true;
            break;
        }
        emit.base.block = (anvil_mir_block_t)b;
        bool frame_entry = emit.base.wrapped && b == anvil_mir_frame_block(mir);
        anvil_dwarf_lines_block(&emit.base.lines, &emit.base.code, frame_entry);
        if (frame_entry)
            x86_emit_frame_entry(&emit);
        /* A block may be entered from elsewhere: no flags carry in. */
        anvil_print_flags_reset(&emit.base.flags);

        for (size_t i = 0; i < num_instrs && !emit.base.failed && !emit.base.code.failed; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info)) {
                emit.base.failed = true;
                break;
            }
            if (info.block != (anvil_mir_block_t)b)
                continue;
            anvil_dwarf_lines_instr(&emit.base.lines, &emit.base.code, i);
            size_t printed = emit.base.code.len;
            x86_gas_emit_instr(&emit.base, i, &info);
            anvil_print_flags_after(&emit.base.flags, mir, i, &info, emit.base.code.len != printed, x86_gas_keeps_flags, &emit.base);
            anvil_dwarf_lines_instr_done(&emit.base.lines, &emit.base.code);
        }
    }

    if (!emit.base.failed && !emit.base.code.failed)
        anvil_dwarf_lines_end(&emit.base.lines, &emit.base.code, x86_gas_slot_location, &emit.base);
    if (!emit.base.failed && !emit.base.code.failed && emit.plat->format->cfi)
        anvil_strbuf_append(&emit.base.code, "\t.cfi_endproc\n");
    if (!emit.base.failed && !emit.base.code.failed)
        anvil_obj_emit_function_size(&emit.base.code, emit.plat->format, emit.base.symbol_prefix, anvil_mir_func_name(mir));
    if (!emit.base.failed && !emit.base.code.failed) {
        x86_emit_rodata(&emit);
    }

    anvil_gnu_literal_pool_destroy(&emit.base.literals);
    anvil_mir_isel_facts_destroy(&emit.base.isel);
    anvil_mir_layout_destroy(&emit.base.layout);
    free(emit.base.spill_offsets);
    free(emit.base.frame_slot_offsets);
    if (emit.base.failed || emit.base.code.failed) {
        anvil_strbuf_destroy(&emit.base.code);
        return false;
    }
    return anvil_obj_finish_text(NULL, mir, &emit.base.code, emit.plat->format, false, output, len) == ANVIL_OK;
}

/* The entry points without a CPU model assume the architecture's default. */
bool anvil_x86_emit_mir_abi(const anvil_mir_func_t *mir, anvil_func_t *func, anvil_abi_t abi, anvil_syntax_t syntax, char **output, size_t *len)
{
    return anvil_x86_emit_mir_features(mir, func, abi, syntax, anvil_cpu_model_features(anvil_arch_default_cpu(ANVIL_ARCH_X86)), output, len);
}

bool anvil_x86_emit_mir(const anvil_mir_func_t *mir, char **output, size_t *len)
{
    return anvil_x86_emit_mir_abi(mir, NULL, ANVIL_ABI_SYSV, ANVIL_SYNTAX_GAS, output, len);
}
