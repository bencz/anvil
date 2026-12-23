#include "../x86_64_internal.h"
#include "../../common/asm_addend.h"
#include "../x86_address.h"
#include "anvil/anvil_analysis.h"
#include "../../common/mir_isel.h"
#include "../../common/parallel_move.h"
#include "x86_gas.h"
#include "../../common/gnu_data.h"
#include "../../common/print_flags.h"
#include "x86_sse_vector.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The saved RBP's slot of the frame record (X86_64_FRAME_RECORD_BYTES):
 * RSP sits that far above where RBP would point in a function without a
 * frame. */
enum { X64_RBP_SLOT_BYTES = 8 };

typedef struct {
    x86_gas_t base;
    const anvil_x64_abi_desc_t *desc;
    int gpr_save_offsets[16];
    int fpr_save_offsets[X64_ABI_FPRS];
    bool has_frame;
    /* The last literal asked for, as a RIP-relative operand (valid until
     * the next one). */
    anvil_strbuf_t literal_operand;
} x64_mir_emit_t;


/* A GOT address's addend past a 32-bit displacement: built in R11 and
 * added (x64_emit_symbol_addr). */
static bool x64_got_addend_in_r11(const anvil_mir_instr_info_t *info)
{
    return info->symbol_got && info->has_imm && !anvil_mir_isel_fits_int32(info->imm);
}

/* The GPRs the emitters below overwrite before they have read all of an
 * instruction's operands or written its result: CL for a variable count (no BMI2),
 * RDX:RAX for division and the high half of a product, and the temporaries
 * of conversions to floating point, of dynamic allocation, of bsr/bsf's
 * count of zero and of a GOT address's addend beyond 32 bits. */
static uint64_t x64_printer_gpr_scratch(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, const anvil_x64_abi_desc_t *desc,
                                        size_t index, const anvil_mir_instr_info_t *info)
{
    const uint64_t rax = UINT64_C(1) << X64_RAX, rcx = UINT64_C(1) << X64_RCX, rdx = UINT64_C(1) << X64_RDX;
    const uint64_t r10 = UINT64_C(1) << X64_R10, r11 = UINT64_C(1) << X64_R11;
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    const anvil_mir_vreg_info_t *source = info->num_uses ? anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0)) : NULL;
    int64_t count;
    switch (info->op) {
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return def && def->reg_class == ANVIL_MIR_REG_GPR && x86_gas_shift_count_in_cl(mir, def) &&
                       !x86_gas_facts_imm(mir, facts, false, anvil_mir_get_instr_use(mir, index, 1), &count)
                   ? rcx
                   : 0;
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return rax | rdx;
    case ANVIL_MIR_OP_SCALAR:
        if (info->ir_op == ANVIL_OP_ROTL)
            return x86_gas_facts_imm(mir, facts, false, anvil_mir_get_instr_use(mir, index, 1), &count) ? 0 : rcx;
        if (x86_gas_bit_scan_at(mir, index, info, x86_sse_isa, x86_sse_isa_count))
            return r11;
        if (info->ir_op == ANVIL_OP_ABS) {
            const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(x86_sse_isa, x86_sse_isa_count, mir, index, info, anvil_mir_func_cpu_features(mir));
            return isa && x86_gas_abs_scratch(mir, index, isa->mnemonic) ? r11 : 0;
        }
        return info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH ? rax | rdx : 0;
    case ANVIL_MIR_OP_UITOFP:
        return source && source->size_bits > 32 ? r11 | rax : r11;
    case ANVIL_MIR_OP_DYN_ALLOCA:
        return desc->is_win64 ? r11 | rax | r10 : r11;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        return x64_got_addend_in_r11(info) ? r11 : 0;
    default:
        return 0;
    }
}

bool x64_annotate_printer_scratch(anvil_mir_func_t *mir, const anvil_x64_abi_desc_t *desc)
{
    anvil_mir_isel_facts_t facts;
    if (!anvil_mir_isel_facts_build(&facts, mir, NULL, NULL, NULL, NULL))
        return false;
    bool ok = true;
    for (size_t index = 0; ok && index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        ok = anvil_mir_get_instr_info(mir, index, &info);
        uint64_t scratch = ok ? x64_printer_gpr_scratch(mir, &facts, desc, index, &info) : 0;
        ok = ok && anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, scratch) && x86_gas_annotate_count(mir, index, &info, scratch);
        int result = ok ? x86_gas_result_register(mir, &info, true) : -1;
        ok = ok && (result < 0 || anvil_mir_set_instr_result_reg(mir, index, result));
    }
    anvil_mir_isel_facts_destroy(&facts);
    return ok;
}

static const anvil_mir_vreg_info_t *x64_vreg_info_checked(x64_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->base.mir, vreg);
    if (!info)
        emit->base.failed = true;
    return info;
}

static bool x64_prepare_frame(x64_mir_emit_t *emit)
{
    for (size_t i = 0; i < 16; i++) {
        emit->gpr_save_offsets[i] = -1;
    }

    if (!anvil_mir_outgoing_area(emit->base.mir, 8, emit->desc->shadow_space, emit->desc->stack_alignment, &emit->base.outgoing_size))
        return false;

    int offset = 0;
    for (size_t i = 0; i < 16; i++)
        emit->fpr_save_offsets[i] = -1;

    /* The pools' registers a call preserves (Win64 also XMM6-15, saved
     * whole: 16 bytes each). */
    int saved[16];
    size_t count = anvil_mir_isel_saved_registers(emit->base.mir, &emit->base.isel, ANVIL_MIR_REG_GPR, emit->desc->alloc_gpr_regs,
                                                  (size_t)emit->desc->num_alloc_gpr_regs, emit->desc->call_gpr_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->gpr_save_offsets[saved[c]] = offset += 8;
    count = anvil_mir_isel_saved_registers(emit->base.mir, &emit->base.isel, ANVIL_MIR_REG_FPR, emit->desc->alloc_fpr_regs,
                                           (size_t)emit->desc->num_alloc_fpr_regs, emit->desc->call_fpr_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->fpr_save_offsets[saved[c]] = offset = anvil_align_int(offset, 16) + 16;

    /* Addressed downward from RBP. */
    anvil_mir_slot_rules_t rules = {8, emit->desc->stack_alignment, 8, 8, true, 0, emit->base.incoming_base};
    if (!anvil_mir_layout_slots(emit->base.mir, offset, &rules, &emit->base.frame_slot_offsets, &emit->base.num_frame_slot_offsets, &emit->base.spill_offsets,
                                &emit->base.num_spill_offsets, &offset))
        return false;

    offset += emit->base.outgoing_size;
    emit->base.frame_size = anvil_align_int(offset, 16);
    emit->base.frame_bias = emit->desc->is_win64 ? emit->base.frame_size : 0;
    /* A leaf with no frame bytes runs on the caller's frame (no RBP setup).
     * On Win64 it is a leaf function of the unwind rules: it calls nothing
     * and changes neither RSP nor a nonvolatile register, so it needs no
     * unwind data (no .seh_proc). */
    emit->has_frame = emit->base.frame_size > 0 || anvil_mir_needs_frame_record(emit->base.mir);
    /* Without a frame RSP stays at the return address, one RBP slot above
     * where RBP would point: frame offsets (the incoming area's) count
     * from there. */
    emit->base.frame_reg = emit->has_frame ? "rbp" : "rsp";
    emit->base.frame_dwarf_register = emit->has_frame ? X86_64_DWARF_RBP : X86_64_DWARF_RSP;
    if (!emit->has_frame)
        emit->base.frame_bias = -X64_RBP_SLOT_BYTES;
    return true;
}

/* Frame offsets are measured down from the saved RBP slot. Win64 records a
 * frame pointer at the bottom of the fixed allocation so unwind can recover
 * RSP even after a dynamic alloca (SEH frame offsets are limited to 240). */
static int x64_frame_disp(const x64_mir_emit_t *emit, int offset)
{
    return emit->base.frame_bias - offset;
}

/* The memory operand `disp`(%rbp), from the printer's ring of frame
 * operand buffers. */
static const char *x64_rbp_operand(x64_mir_emit_t *emit, int disp)
{
    return x86_gas_frame(&emit->base, disp - emit->base.frame_bias);
}

/* Probe every crossed guard page before moving RSP. Using inline probes
 * keeps generated GAS independent of MSVC/MinGW's different chkstk symbols.
 * R11 holds the size; RAX/R10 are reserved emitter temporaries. */
static void x64_emit_stack_probe(x64_mir_emit_t *emit, size_t id)
{
    const char *name = anvil_mir_func_name(emit->base.mir);
    anvil_strbuf_append(&emit->base.code, "\tmovq %rsp, %rax\n\tmovq %rsp, %r10\n\tsubq %r11, %r10\n");
    anvil_strbuf_appendf(&emit->base.code, "%s%s_probe_%zu_loop:\n", emit->desc->format->local_label_prefix, name, id);
    anvil_strbuf_append(&emit->base.code, "\tsubq $4096, %rax\n\tcmpq %r10, %rax\n");
    anvil_strbuf_appendf(&emit->base.code, "\tjb %s%s_probe_%zu_done\n", emit->desc->format->local_label_prefix, name, id);
    anvil_strbuf_append(&emit->base.code, "\ttestb $0, (%rax)\n");
    anvil_strbuf_appendf(&emit->base.code, "\tjmp %s%s_probe_%zu_loop\n", emit->desc->format->local_label_prefix, name, id);
    anvil_strbuf_appendf(&emit->base.code, "%s%s_probe_%zu_done:\n", emit->desc->format->local_label_prefix, name, id);
    anvil_strbuf_append(&emit->base.code, "\ttestb $0, (%r10)\n");
}

static void x64_emit_frame_entry(x64_mir_emit_t *emit);

/* Win64: a dynamic allocation probes the pages it crosses. */
static void x64_alloca_probe(void *gas, size_t index)
{
    x64_emit_stack_probe(gas, index);
}

static void x64_emit_prologue(x64_mir_emit_t *emit)
{
    const char *name = anvil_mir_func_name(emit->base.mir);
    const char *prefix = emit->base.symbol_prefix;
    char symbol[512];
    snprintf(symbol, sizeof(symbol), "%s%s", prefix, name);
    if (emit->desc->is_darwin) {
        anvil_strbuf_append(&emit->base.code, emit->desc->format->text_section);
        anvil_obj_emit_binding(&emit->base.code, emit->desc->format, anvil_mir_func_linkage(emit->base.mir), symbol);
        anvil_strbuf_append(&emit->base.code, "\t.p2align 4\n");
        anvil_strbuf_appendf(&emit->base.code, "%s%s:\n", prefix, name);
    } else if (emit->desc->is_win64) {
        anvil_strbuf_append(&emit->base.code, emit->desc->format->text_section);
        anvil_obj_emit_binding(&emit->base.code, emit->desc->format, anvil_mir_func_linkage(emit->base.mir), symbol);
        anvil_strbuf_appendf(&emit->base.code, "\t.def %s%s; .scl %d; .type 32; .endef\n", prefix, name,
                             anvil_mir_func_linkage(emit->base.mir) == ANVIL_LINK_INTERNAL ? 3 : 2);
        if (emit->has_frame)
            anvil_strbuf_appendf(&emit->base.code, "\t.seh_proc %s%s\n", prefix, name);
        anvil_strbuf_appendf(&emit->base.code, "%s%s:\n", prefix, name);
    } else {
        anvil_strbuf_append(&emit->base.code, emit->desc->format->text_section);
        anvil_obj_emit_binding(&emit->base.code, emit->desc->format, anvil_mir_func_linkage(emit->base.mir), symbol);
        anvil_strbuf_appendf(&emit->base.code, "\t.type %s%s, @function\n", prefix, name);
        anvil_strbuf_appendf(&emit->base.code, "%s%s:\n", prefix, name);
    }

    bool cfi = emit->desc->format->cfi;
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_startproc\n");
    anvil_dwarf_lines_begin(&emit->base.lines, &emit->base.code, emit->desc->format, emit->base.mir);
    if (!emit->has_frame || emit->base.wrapped)
        return;
    x64_emit_frame_entry(emit);
}

/* The frame: rbp, locals, saves and va_start's homing (at the entry, or at
 * the frame block). */
static void x64_emit_frame_entry(x64_mir_emit_t *emit)
{
    bool cfi = emit->desc->format->cfi;
    anvil_strbuf_append(&emit->base.code, "\tpushq %rbp\n");
    if (emit->desc->is_win64)
        anvil_strbuf_append(&emit->base.code, "\t.seh_pushreg %rbp\n");
    if (cfi)
        anvil_strbuf_appendf(&emit->base.code, "\t.cfi_def_cfa_offset %d\n\t.cfi_offset %%rbp, -%d\n", X86_64_FRAME_RECORD_BYTES, X86_64_FRAME_RECORD_BYTES);
    if (!emit->desc->is_win64)
        anvil_strbuf_append(&emit->base.code, "\tmovq %rsp, %rbp\n");
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_def_cfa_register %rbp\n");
    if (emit->base.frame_size > 0) {
        if (emit->desc->is_win64 && emit->base.frame_size >= 4096) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovq $%d, %%r11\n", emit->base.frame_size);
            x64_emit_stack_probe(emit, SIZE_MAX);
        }
        anvil_strbuf_appendf(&emit->base.code, "\tsubq $%d, %%rsp\n", emit->base.frame_size);
        if (emit->desc->is_win64)
            anvil_strbuf_appendf(&emit->base.code, "\t.seh_stackalloc %d\n", emit->base.frame_size);
    }

    if (emit->desc->is_win64)
        anvil_strbuf_append(&emit->base.code, "\tmovq %rsp, %rbp\n\t.seh_setframe %rbp, 0\n");

    for (int reg = 0; reg < 16; reg++) {
        if (emit->gpr_save_offsets[reg] >= 0) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovq %%%s, %d(%%rbp)\n", x86_gas_gpr(reg, 8), x64_frame_disp(emit, emit->gpr_save_offsets[reg]));
            if (cfi)
                anvil_strbuf_appendf(&emit->base.code, "\t.cfi_offset %%%s, %d\n", x86_gas_gpr(reg, 8),
                                     x64_frame_disp(emit, emit->gpr_save_offsets[reg]) - X86_64_FRAME_RECORD_BYTES);
            if (emit->desc->is_win64)
                anvil_strbuf_appendf(&emit->base.code, "\t.seh_savereg %%%s, %d\n", x86_gas_gpr(reg, 8), emit->base.frame_size - emit->gpr_save_offsets[reg]);
        }
    }
    for (int reg = 6; reg < 16; reg++) {
        if (emit->fpr_save_offsets[reg] >= 0) {
            x86_sse_print2(&emit->base.code, emit->base.vex, "movdqu", x86_gas_vector_operand(reg, 16), x86_gas_frame(&emit->base, -emit->fpr_save_offsets[reg]));
            anvil_strbuf_appendf(&emit->base.code, "\t.seh_savexmm %%xmm%d, %d\n", reg, emit->base.frame_size - emit->fpr_save_offsets[reg]);
        }
    }
    if (emit->desc->is_win64)
        anvil_strbuf_append(&emit->base.code, "\t.seh_endprologue\n");

    /* Home the incoming register bits before parameter copies or generated
     * instructions can overwrite them. Win64 variadic FP arguments also arrive
     * in these GPRs, so the cursor sees one contiguous sequence of 8-byte slots. */
    for (size_t index = 0; index < anvil_mir_num_instrs(emit->base.mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->base.mir, index, &info)) {
            emit->base.failed = true;
            return;
        }
        if (info.op != ANVIL_MIR_OP_VA_START)
            continue;

        if (!emit->desc->is_win64) {
            if (info.frame_slot < 0 || (size_t)info.frame_slot >= emit->base.num_frame_slot_offsets) {
                emit->base.failed = true;
                return;
            }

            /* Only the registers past the named arguments: va_arg starts
             * at gp_offset and fp_offset.  %al bounds the vector registers
             * the caller passes, so with none the XMM saves are skipped. */
            int save = -emit->base.frame_slot_offsets[info.frame_slot] + 32;
            const char *registers[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
            for (unsigned slot = info.named_gpr; slot < 6; slot++)
                anvil_strbuf_appendf(&emit->base.code, "\tmovq %%%s, %d(%%rbp)\n", registers[slot], save + (int)slot * 8);
            if (info.named_fpr >= 8)
                continue;
            const char *prefix = emit->desc->format->local_label_prefix, *name = anvil_mir_func_name(emit->base.mir);
            anvil_strbuf_appendf(&emit->base.code, "\ttestb %%al, %%al\n\tje %s%s_va_%zu\n", prefix, name, index);
            for (unsigned slot = info.named_fpr; slot < 8; slot++)
                x86_sse_print2(&emit->base.code, emit->base.vex, "movups", x86_gas_vector_operand((int)slot, 16), x64_rbp_operand(emit, save + 48 + (int)slot * 16));
            anvil_strbuf_appendf(&emit->base.code, "%s%s_va_%zu:\n", prefix, name, index);
            continue;
        }

        /* The home area past the frame record: a slot per register argument,
         * written only past the named ones (va_arg starts there). */
        int home_bytes = emit->desc->num_int_arg_regs * emit->base.pointer_bytes;
        if (!emit->desc->is_win64 || emit->base.frame_size > INT_MAX - X86_64_FRAME_RECORD_BYTES - home_bytes) {
            emit->base.failed = true;
            return;
        }
        int first_unnamed = info.has_imm && info.imm > 0 ? (info.imm < emit->desc->num_int_arg_regs ? (int)info.imm : emit->desc->num_int_arg_regs) : 0;
        for (int slot = first_unnamed; slot < emit->desc->num_int_arg_regs; slot++)
            anvil_strbuf_appendf(&emit->base.code, "\tmovq %%%s, %s\n", x86_gas_gpr(emit->desc->int_arg_regs[slot], emit->base.pointer_bytes),
                                 x86_gas_frame(&emit->base, X86_64_FRAME_RECORD_BYTES + slot * emit->base.pointer_bytes));

        break;
    }
}

/* The epilogue, leaving through `exit` (a return, or a sibling call's
 * jump). */
static void x64_emit_epilogue(x64_mir_emit_t *emit, const char *exit)
{
    bool cfi = emit->desc->format->cfi;
    /* Before the frame block nothing was saved. */
    if (!emit->has_frame || (emit->base.wrapped && emit->base.block < anvil_mir_frame_block(emit->base.mir))) {
        anvil_strbuf_append(&emit->base.code, exit);
        return;
    }
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_remember_state\n");
    for (int reg = 15; reg >= 6; reg--) {
        if (emit->fpr_save_offsets[reg] >= 0) {
            x86_sse_print2(&emit->base.code, emit->base.vex, "movdqu", x86_gas_frame(&emit->base, -emit->fpr_save_offsets[reg]), x86_gas_vector_operand(reg, 16));
        }
    }
    for (int reg = 15; reg >= 0; reg--) {
        if (emit->gpr_save_offsets[reg] >= 0) {
            anvil_strbuf_appendf(&emit->base.code, "\tmovq %d(%%rbp), %%%s\n", x64_frame_disp(emit, emit->gpr_save_offsets[reg]), x86_gas_gpr(reg, 8));
        }
    }
    if (emit->desc->is_win64)
        anvil_strbuf_appendf(&emit->base.code, "\tleaq %d(%%rbp), %%rsp\n", emit->base.frame_size);
    else
        anvil_strbuf_append(&emit->base.code, "\tmovq %rbp, %rsp\n");
    anvil_strbuf_append(&emit->base.code, "\tpopq %rbp\n");
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_def_cfa %rsp, 8\n");
    anvil_strbuf_append(&emit->base.code, exit);
    if (cfi)
        anvil_strbuf_append(&emit->base.code, "\t.cfi_restore_state\n");
}

/* A literal-pool label as the memory operand `label(%rip)`, valid until the
 * next one; NULL, the printing failed, for NULL (the pool failed) or when
 * memory runs out. */
static const char *x64_rip_operand(x64_mir_emit_t *emit, const char *label)
{
    if (!label)
        return NULL;
    emit->literal_operand.len = 0;
    anvil_strbuf_appendf(&emit->literal_operand, "%s(%%rip)", label);
    if (emit->literal_operand.failed || !emit->literal_operand.data) {
        emit->base.failed = true;
        return NULL;
    }
    return emit->literal_operand.data;
}

/* The literal-pool entry of `size` bytes holding `bits`, as an operand. */
static const char *x64_rip_literal(x64_mir_emit_t *emit, uint64_t bits, unsigned size)
{
    return x64_rip_operand(emit, x86_gas_literal(&emit->base, bits, 0, size));
}

/* The printer's first XMM temporary (x86_gas_t.fp_temp: anvil_x64_abi_desc_t.sse_temps[0]). */
static const char *x64_sse_temp(const x64_mir_emit_t *emit)
{
    return x86_gas_vector_operand(emit->base.fp_temp, 16);
}

/* The register of an FP vreg (scalar or vector), as an operand at the
 * vreg's width. */
static const char *x64_fp_operand(x86_gas_t *gas, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(gas->mir, vreg);
    int phys = x86_gas_phys_of(gas, vreg);
    unsigned bytes = info ? x86_sse_register_bytes(info->size_bits) : 0;
    if (!bytes || phys < 0 || phys >= X64_NUM_FPR) {
        gas->failed = true;
        return "?";
    }
    return x86_gas_vector_operand(phys, bytes);
}

/* An FP register to or from memory (the shared spill and stack-argument
 * printers' hooks). */
static void x64_fp_move(x86_gas_t *gas, anvil_mir_vreg_t vreg, const char *mem, bool load)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(gas->mir, vreg);
    const char *reg = x64_fp_operand(gas, vreg);
    if (!info || gas->failed) {
        gas->failed = true;
        return;
    }
    const char *op = x86_sse_move_op(anvil_mir_size_bytes(info->size_bits));
    if (load)
        x86_sse_print2(&gas->code, gas->vex, op, mem, reg);
    else
        x86_sse_print2(&gas->code, gas->vex, op, reg, mem);
}

static void x64_fp_compare(void *user, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    x86_gas_t *gas = user;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(gas->mir, a);
    int a_phys = x86_gas_phys_of(gas, a), b_phys = x86_gas_phys_of(gas, b);
    if (!info || gas->failed) {
        gas->failed = true;
        return;
    }
    x86_sse_print2(&gas->code, gas->vex, anvil_mir_size_bytes(info->size_bits) <= 4 ? "ucomiss" : "ucomisd", x86_gas_vector_operand(b_phys, 16),
                   x86_gas_vector_operand(a_phys, 16));
}

static void x64_fp_load(void *gas, anvil_mir_vreg_t vreg, const char *mem)
{
    x64_fp_move(gas, vreg, mem, true);
}

static void x64_fp_store(void *gas, anvil_mir_vreg_t vreg, const char *mem)
{
    x64_fp_move(gas, vreg, mem, false);
}

/* FPR <- FPR, and the bit moves between an FPR and a GPR. */
static void x64_fp_copy(void *user, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    x64_mir_emit_t *emit = user;
    const anvil_mir_vreg_info_t *dst_info = x64_vreg_info_checked(emit, dst);
    const anvil_mir_vreg_info_t *src_info = x64_vreg_info_checked(emit, src);
    int dst_phys = x86_gas_phys_of(&emit->base, dst);
    int src_phys = x86_gas_phys_of(&emit->base, src);
    if (!dst_info || !src_info || emit->base.failed)
        return;
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR && src_info->reg_class == ANVIL_MIR_REG_FPR) {
        if (dst_phys != src_phys)
            x86_sse_print2(&emit->base.code, emit->base.vex, X86_SSE_COPY, x64_fp_operand(&emit->base, src), x64_fp_operand(&emit->base, dst));
    } else if (dst_info->reg_class == ANVIL_MIR_REG_FPR) {
        int size = anvil_mir_size_bytes(dst_info->size_bits);
        x86_sse_print2(&emit->base.code, emit->base.vex, size <= 4 ? "movd" : "movq", x86_gas_gpr_operand(src_phys, size <= 4 ? 4 : 8),
                       x86_gas_vector_operand(dst_phys, 16));
    } else {
        int size = anvil_mir_size_bytes(src_info->size_bits);
        x86_sse_print2(&emit->base.code, emit->base.vex, size <= 4 ? "movd" : "movq", x86_gas_vector_operand(src_phys, 16),
                       x86_gas_gpr_operand(dst_phys, size <= 4 ? 4 : 8));
    }
}

/* +0.0 by xorps (no load, no dependency on the register's old value);
 * any other FP constant from the function's literal pool. */
static void x64_fp_constant(void *user, anvil_mir_vreg_t dst, uint64_t bits)
{
    x64_mir_emit_t *emit = user;
    const anvil_mir_vreg_info_t *info = x64_vreg_info_checked(emit, dst);
    int dst_phys = x86_gas_phys_of(&emit->base, dst);
    if (!info || emit->base.failed)
        return;
    const char *xmm = x86_gas_vector_operand(dst_phys, 16);
    bool single = anvil_mir_size_bytes(info->size_bits) <= 4;
    bits = anvil_mir_isel_fp_bits(info->size_bits, (int64_t)bits);
    if (bits == 0) {
        x86_gas_print3(&emit->base, "xorps", xmm, xmm, xmm);
        return;
    }
    const char *label = x64_rip_literal(emit, bits, single ? 4 : 8);
    if (label)
        x86_sse_print2(&emit->base.code, emit->base.vex, single ? "movss" : "movsd", label, xmm);
}

/* Division in RDX:RAX, which are this instruction's scratch: no operand
 * is there. */
static void x64_gpr_divide(void *user, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size)
{
    x64_mir_emit_t *emit = user;
    (void)index;
    const char *suf = x86_gas_size_suffix(size);
    const char *a = x86_gas_gpr(a_phys, size);
    const char *b = x86_gas_gpr(b_phys, size);
    /* The register the division leaves the result in (annotated). */
    bool annotated = info->result_reg >= 0;
    switch (info->op) {
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD: {
        if (!annotated) {
            emit->base.failed = true;
            return;
        }
        bool is_signed = info->op == ANVIL_MIR_OP_SDIV || info->op == ANVIL_MIR_OP_SMOD;
        bool is_mod = info->op == ANVIL_MIR_OP_SMOD || info->op == ANVIL_MIR_OP_UMOD;
        /* RDX:RAX are this instruction's scratch: no operand is there.
         * Narrow operands move and results leave at the operation width,
         * whole registers: a byte dividend extended into EAX is AX for
         * idivb/divb, a remainder in AH is extended into EAX. */
        int moved = x86_gas_operation_bytes(size);
        const char *moved_suffix = x86_gas_size_suffix(moved), *rax_moved = x86_gas_gpr(X64_RAX, moved);
        if (size == 1) {
            anvil_strbuf_appendf(&emit->base.code, "\tmov%sbl %%%s, %%%s\n", is_signed ? "s" : "z", a, rax_moved);
            anvil_strbuf_appendf(&emit->base.code, "\t%sb %%%s\n", is_signed ? "idiv" : "div", b);
            if (is_mod)
                anvil_strbuf_append(&emit->base.code, "\tmovzbl %ah, %eax\n");
        } else {
            anvil_strbuf_appendf(&emit->base.code, "\tmov%s %%%s, %%%s\n", moved_suffix, x86_gas_gpr(a_phys, moved), rax_moved);
            if (is_signed) {
                const char *ext = size == 2 ? "\tcwtd\n" : size == 4 ? "\tcltd\n" : "\tcqto\n";
                anvil_strbuf_append(&emit->base.code, ext);
                anvil_strbuf_appendf(&emit->base.code, "\tidiv%s %%%s\n", suf, b);
            } else {
                anvil_strbuf_appendf(&emit->base.code, "\txorl %%edx, %%edx\n");
                anvil_strbuf_appendf(&emit->base.code, "\tdiv%s %%%s\n", suf, b);
            }
        }
        if (dst_phys != info->result_reg)
            anvil_strbuf_appendf(&emit->base.code, "\tmov%s %%%s, %%%s\n", moved_suffix, x86_gas_gpr(info->result_reg, moved), x86_gas_gpr(dst_phys, moved));
        break;
    }
    default:
        emit->base.failed = true;
        break;
    }
}

/* The shared SSE printer over this function's registers and temps. */
static x86_sse_printer_t x64_sse_printer(x64_mir_emit_t *emit)
{
    return (x86_sse_printer_t){
        .code = &emit->base.code,
        .mir = emit->base.mir,
        .num_xmm = X64_NUM_FPR,
        .gpr64 = true,
        .features = anvil_mir_func_cpu_features(emit->base.mir),
        .temp = emit->base.fp_temp,
        .temp2 = emit->desc->sse_temps[1],
    };
}

static void x64_emit_sse_destructive(x64_mir_emit_t *emit, const char *mnemonic, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs,
                                     anvil_mir_vreg_t rhs, bool commutative)
{
    x86_sse_printer_t printer = x64_sse_printer(emit);
    x86_sse_emit_destructive(&printer, mnemonic, def, lhs, rhs, commutative);
    emit->base.failed |= printer.failed;
}

/* A lane-wise operation, or a scalar one the table prices: the general
 * register ones here, the SSE ones through the shared printer. */
static void x64_emit_vector(x64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(x86_sse_isa, x86_sse_isa_count, emit->base.mir, instr_index, info, anvil_mir_func_cpu_features(emit->base.mir));
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->base.mir, instr_index, 0);
    anvil_mir_vreg_t rhs = info->num_uses > 1 ? anvil_mir_get_instr_use(emit->base.mir, instr_index, 1) : ANVIL_MIR_NO_VREG;
    if (!isa || lhs == ANVIL_MIR_NO_VREG) {
        emit->base.failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_ROTL) {
        x86_gas_emit_rotate(&emit->base, instr_index, info, isa->mnemonic);
        return;
    }
    if (info->ir_op == ANVIL_OP_CTPOP || info->ir_op == ANVIL_OP_CTLZ || info->ir_op == ANVIL_OP_CTTZ || info->ir_op == ANVIL_OP_BSWAP) {
        x86_gas_emit_bit_operation(&emit->base, instr_index, info, isa, X64_R11);
        return;
    }
    if (info->ir_op == ANVIL_OP_ABS && info->op == ANVIL_MIR_OP_SCALAR) {
        x86_gas_emit_abs(&emit->base, instr_index, info, isa->mnemonic, X64_R11);
        return;
    }
    if (info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH) {
        /* RAX and RDX are emitter temporaries: a into RAX, the high half
         * from RDX, where the result may be. */
        int size = info->imm == 64 ? 8 : 4, dst_phys = x86_gas_phys_of(&emit->base, info->def);
        const char *a = x86_gas_gpr(x86_gas_phys_of(&emit->base, lhs), size), *b = x86_gas_gpr(x86_gas_phys_of(&emit->base, rhs), size);
        if (info->result_reg < 0)
            emit->base.failed = true;
        if (emit->base.failed)
            return;
        anvil_strbuf_appendf(&emit->base.code, "\tmov%s %%%s, %%%s\n\t%s %%%s\n", x86_gas_size_suffix(size), a, x86_gas_gpr(X64_RAX, size), isa->mnemonic, b);
        if (dst_phys != info->result_reg)
            anvil_strbuf_appendf(&emit->base.code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(size), x86_gas_gpr(info->result_reg, size),
                                 x86_gas_gpr(dst_phys, size));
        return;
    }
    x86_sse_printer_t printer = x64_sse_printer(emit);
    printer.memory = x86_gas_take_fold(&emit->base, instr_index, &printer.loaded);
    x86_sse_emit_vector(&printer, isa, instr_index, info);
    emit->base.failed |= printer.failed;
}

static void x64_fp_binary(void *user, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    x64_mir_emit_t *emit = user;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->base.mir, def);
    bool single = info && anvil_mir_size_bytes(info->size_bits) <= 4;
    const char *mnemonic = op == ANVIL_MIR_OP_ADD ? (single ? "addss" : "addsd") : op == ANVIL_MIR_OP_SUB ? (single ? "subss" : "subsd")
                         : op == ANVIL_MIR_OP_MUL ? (single ? "mulss" : "mulsd") : op == ANVIL_MIR_OP_DIV || op == ANVIL_MIR_OP_FDIV ? (single ? "divss" : "divsd")
                                                                                                                                   : NULL;
    if (!info || !mnemonic) {
        emit->base.failed = true;
        return;
    }
    x64_emit_sse_destructive(emit, mnemonic, def, lhs, rhs, op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_MUL);
}

/* NEG and FABS: the sign bit flipped or cleared through the function's
 * mask constants. */
static void x64_fp_unary(void *user, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t src)
{
    x64_mir_emit_t *emit = user;
    const anvil_mir_vreg_info_t *info = x64_vreg_info_checked(emit, def);
    int dst_phys = x86_gas_phys_of(&emit->base, def), src_phys = x86_gas_phys_of(&emit->base, src);
    if (!info || emit->base.failed)
        return;
    bool single = anvil_mir_size_bytes(info->size_bits) <= 4, neg = op == ANVIL_MIR_OP_NEG;
    const char *mask = x64_rip_operand(emit, x86_gas_sign_mask(&emit->base, neg, single));
    if (!mask)
        return;
    x86_gas_print3(&emit->base, neg ? (single ? "xorps" : "xorpd") : (single ? "andps" : "andpd"), mask,
                   x86_gas_vector_operand(src_phys, 16), x86_gas_vector_operand(dst_phys, 16));
}

/* SSE conversions; into an XMM register they merge into its upper bits,
 * so it is zeroed first, breaking the dependency on its old value.  The
 * VEX FPEXT and FPTRUNC take those bits from their FP source instead. */
static void x64_fp_convert(void *user, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t src)
{
    x64_mir_emit_t *emit = user;
    const anvil_mir_vreg_info_t *dst_info = x64_vreg_info_checked(emit, def);
    const anvil_mir_vreg_info_t *src_info = x64_vreg_info_checked(emit, src);
    if (!dst_info || !src_info)
        return;
    anvil_strbuf_t *code = &emit->base.code;
    bool vex = emit->base.vex;
    char mnemonic[16];
    switch (op) {
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP: {
        if (dst_info->reg_class != ANVIL_MIR_REG_FPR || src_info->reg_class != ANVIL_MIR_REG_GPR) {
            emit->base.failed = true;
            return;
        }
        int dst_size = anvil_mir_size_bytes(dst_info->size_bits);
        int src_size = anvil_mir_size_bytes(src_info->size_bits);
        const char *dst = x64_fp_operand(&emit->base, def), *sd = dst_size <= 4 ? "s" : "d";
        int src_phys = x86_gas_phys_of(&emit->base, src);
        if (emit->base.failed)
            return;
        x86_gas_print3(&emit->base, "xorps", dst, dst, dst);
        if (op == ANVIL_MIR_OP_SITOFP) {
            src_size = src_size < 4 ? 4 : src_size;
            snprintf(mnemonic, sizeof(mnemonic), "cvtsi2s%s%s", sd, src_size <= 4 ? "l" : "q");
            x86_gas_print3(&emit->base, mnemonic, x86_gas_gpr_operand(src_phys, src_size), dst, dst);
            break;
        }
        snprintf(mnemonic, sizeof(mnemonic), "cvtsi2s%sq", sd);
        if (src_size <= 4) {
            anvil_strbuf_appendf(code, "\tmovl %%%s, %%r11d\n", x86_gas_gpr(src_phys, 4));
            x86_gas_print3(&emit->base, mnemonic, "%r11", dst, dst);
            break;
        }
        /* Values with bit 63 set convert at half scale, keeping the low
         * bit for rounding, and are then doubled. */
        const char *s = x86_gas_gpr(src_phys, 8);
        anvil_strbuf_appendf(code, "\ttestq %%%s, %%%s\n\tjs 1f\n", s, s);
        x86_gas_print3(&emit->base, mnemonic, x86_gas_gpr_operand(src_phys, 8), dst, dst);
        anvil_strbuf_appendf(code, "\tjmp 2f\n1:\tmovq %%%s, %%r11\n\tshrq %%r11\n", s);
        anvil_strbuf_appendf(code, "\tmovq %%%s, %%rax\n\tandl $1, %%eax\n\torq %%rax, %%r11\n", s);
        x86_gas_print3(&emit->base, mnemonic, "%r11", dst, dst);
        snprintf(mnemonic, sizeof(mnemonic), "adds%s", sd);
        x86_gas_print3(&emit->base, mnemonic, dst, dst, dst);
        anvil_strbuf_append(code, "2:\n");
        break;
    }
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI: {
        if (dst_info->reg_class != ANVIL_MIR_REG_GPR || src_info->reg_class != ANVIL_MIR_REG_FPR) {
            emit->base.failed = true;
            return;
        }
        int src_size = anvil_mir_size_bytes(src_info->size_bits);
        int dst_size = anvil_mir_size_bytes(dst_info->size_bits);
        if (dst_size < 4)
            dst_size = 4;
        const char *s = x64_fp_operand(&emit->base, src);
        const char *sd = src_size <= 4 ? "s" : "d";
        bool is_unsigned = op == ANVIL_MIR_OP_FPTOUI;
        /* An unsigned 32-bit result is the low half of the 64-bit one. */
        const char *dst = x86_gas_gpr_operand(x86_gas_phys_of(&emit->base, def), dst_size <= 4 && !is_unsigned ? 4 : 8);
        if (emit->base.failed)
            return;
        char convert[16];
        snprintf(convert, sizeof(convert), "cvtts%s2si", sd);
        if (!is_unsigned || dst_size <= 4) {
            x86_sse_print2(code, vex, convert, s, dst);
            break;
        }
        /* From 2^63 up: convert x - 2^63 (exact there) and set bit 63.  The
         * difference goes to the temporary, so the source stays intact. */
        const char *limit = x64_sse_temp(emit);
        unsigned limit_size = src_size <= 4 ? sizeof(float) : sizeof(double);
        const char *limit_label = x64_rip_literal(emit, anvil_fp_ieee_bits(0x1p63, limit_size), limit_size);
        if (!limit_label)
            return;
        snprintf(mnemonic, sizeof(mnemonic), "movs%s", sd);
        x86_sse_print2(code, vex, mnemonic, limit_label, limit);
        snprintf(mnemonic, sizeof(mnemonic), "ucomis%s", sd);
        x86_sse_print2(code, vex, mnemonic, limit, s);
        anvil_strbuf_append(code, "\tjae 1f\n");
        x86_sse_print2(code, vex, convert, s, dst);
        anvil_strbuf_append(code, "\tjmp 2f\n1:\n");
        snprintf(mnemonic, sizeof(mnemonic), "subs%s", sd);
        x86_gas_print3(&emit->base, mnemonic, limit_label, s, limit);
        x86_sse_print2(code, vex, convert, limit, dst);
        anvil_strbuf_appendf(code, "\tbtcq $63, %s\n2:\n", dst);
        break;
    }
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC: {
        const char *dst = x64_fp_operand(&emit->base, def);
        const char *s = x64_fp_operand(&emit->base, src);
        if (!emit->base.failed)
            x86_sse_print_low_lane(code, vex, op == ANVIL_MIR_OP_FPEXT ? "cvtss2sd" : "cvtsd2ss", s, dst);
        break;
    }
    default:
        emit->base.failed = true;
        break;
    }
}

static void x64_emit_symbol_addr(x64_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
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
    const char *dst = x86_gas_gpr(dst_phys, 8);
    if (info->symbol_got) {
        /* The GOT slot holds the symbol's final address; an addend past a
         * 32-bit displacement goes through R11 (x64_printer_gpr_scratch). */
        anvil_strbuf_appendf(&emit->base.code, "\tmovq %s%s@GOTPCREL(%%rip), %%%s\n", prefix, info->symbol, dst);
        if (!info->has_imm || info->imm == 0)
            return;
        if (!x64_got_addend_in_r11(info)) {
            anvil_strbuf_appendf(&emit->base.code, "\tleaq %lld(%%%s), %%%s\n", (long long)info->imm, dst, dst);
            return;
        }
        const char *scratch = x86_gas_gpr(X64_R11, 8);
        anvil_strbuf_appendf(&emit->base.code, "\tmovabsq $%lld, %%%s\n\taddq %%%s, %%%s\n", (long long)info->imm, scratch, scratch, dst);
        return;
    }
    char addend[ANVIL_ASM_ADDEND_SIZE];
    anvil_strbuf_appendf(&emit->base.code, "\tleaq %s%s%s(%%rip), %%%s\n", prefix, info->symbol, anvil_asm_addend(addend, info->has_imm ? info->imm : 0), dst);
}

static bool x64_target_instr(void *user, size_t instr_index, const anvil_mir_instr_info_t *info);

/* The x86-64 mode of the shared printer (`user`: the ABI, NULL for the
 * registerless marking). */
static void x64_mode(x86_gas_t *gas, const void *user)
{
    const anvil_x64_abi_desc_t *desc = user;
    gas->pointer_bytes = 8;
    gas->scalar_isa = x86_sse_isa;
    gas->scalar_isa_count = x86_sse_isa_count;
    gas->symbol_prefix = desc ? desc->sym_prefix : "";
    gas->symbol_operands = X86_GAS_SYMBOL_PC_RELATIVE;
    gas->wraps_imm32 = false;
    gas->fp_memory_operands = true;
    gas->stack_reg = "rsp";
    gas->frame_reg = "rbp";
    gas->frame_dwarf_register = X86_64_DWARF_RBP;
    gas->min_gpr_move = 1;
    gas->min_operation_bytes = 4;
    gas->outgoing_base = desc ? desc->shadow_space : 0;
    /* Above the saved RBP and the return address, and the callee's home area. */
    gas->incoming_base = X86_64_FRAME_RECORD_BYTES + gas->outgoing_base;
    gas->alloca_scratch = X64_R11;
    gas->atomic_temp = X64_R11;
    x86_gas_set_fp_temp(gas, desc ? desc->sse_temps[0] : -1, desc ? desc->alloc_fpr_regs : NULL, desc ? desc->num_alloc_fpr_regs : 0);
    gas->stack_probe = desc && desc->is_win64 ? x64_alloca_probe : NULL;
    gas->fp_load = x64_fp_load;
    gas->fp_store = x64_fp_store;
    gas->fp_compare = x64_fp_compare;
    gas->fp_binary = x64_fp_binary;
    gas->gpr_divide = x64_gpr_divide;
    gas->fp_copy = x64_fp_copy;
    gas->fp_constant = x64_fp_constant;
    gas->fp_unary = x64_fp_unary;
    gas->fp_convert = x64_fp_convert;
    gas->target_instr = x64_target_instr;
    gas->format = desc ? desc->format : NULL;
}

bool anvil_x64_mark_registerless(anvil_mir_func_t *mir)
{
    return x86_gas_mark_registerless(mir, x64_mode, NULL);
}

/* The epilogue before a sibling call's jump (anvil_mir_isel_place_call). */
static void x64_emit_exit(void *emit, const char *exit)
{
    x64_emit_epilogue(emit, exit);
}

/* A call, or a sibling call: the epilogue, then a jump. */
static void x64_emit_call(x64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if ((info->call_cc == ANVIL_CC_WIN64 && !emit->desc->is_win64) || (info->call_cc == ANVIL_CC_SYSV && emit->desc->is_win64) || (info->call_cc != ANVIL_CC_SYSV && info->call_cc != ANVIL_CC_WIN64)) {
        emit->base.failed = true;
        return;
    }
    bool direct = info->symbol && info->symbol[0];
    if (!emit->desc->is_win64 && info->has_imm) {
        if (info->imm < 0 || info->imm > 8) {
            emit->base.failed = true;
            return;
        }
        /* The vector registers a variadic callee may read, in AL: zero by
         * xorl, which writes the whole register (movb merges into RAX). */
        if (info->imm == 0)
            anvil_strbuf_append(&emit->base.code, "\txorl %eax, %eax\n");
        else
            anvil_strbuf_appendf(&emit->base.code, "\tmovb $%lld, %%al\n", (long long)info->imm);
    }

    x86_gas_clear_upper_vectors(&emit->base);
    const char *op = info->tail ? "jmp" : "call";
    anvil_strbuf_t text;
    anvil_strbuf_init(&text);
    if (direct) {
        anvil_strbuf_appendf(&text, "\t%s %s%s%s\n", op, x86_gas_symbol_ref_prefix(&emit->base, info->symbol), info->symbol,
                             info->symbol_got && emit->desc->plt_suffix ? emit->desc->plt_suffix : "");
    } else {
        anvil_mir_vreg_t target = anvil_mir_get_instr_use(emit->base.mir, instr_index, 0);
        int phys = target == ANVIL_MIR_NO_VREG ? -1 : x86_gas_phys_of(&emit->base, target);
        if (phys >= 0)
            anvil_strbuf_appendf(&text, "\t%s%s *%%%s\n", info->tail ? emit->desc->tail_jump_prefix : "", op, x86_gas_gpr(phys, 8));
    }
    if (!anvil_mir_isel_place_call(&emit->base.code, &text, info->tail, x64_emit_exit, emit))
        emit->base.failed = true;
}

static void x64_emit_ret(x64_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_sibling_return(emit->base.mir, instr_index))
        return;
    if (info->num_uses > 0) {
        anvil_mir_vreg_t ret = anvil_mir_get_instr_use(emit->base.mir, instr_index, 0);
        const anvil_mir_vreg_info_t *ret_info = x64_vreg_info_checked(emit, ret);
        int ret_phys = x86_gas_phys_of(&emit->base, ret);
        if (!ret_info || emit->base.failed)
            return;

        if (ret_info->reg_class == ANVIL_MIR_REG_FPR) {
            if (ret_phys != emit->desc->fp_ret_reg) {
                x86_sse_print2(&emit->base.code, emit->base.vex, X86_SSE_COPY, x86_gas_vector_operand(ret_phys, 16),
                               x86_gas_vector_operand(emit->desc->fp_ret_reg, 16));
            }
        } else {
            int size = x86_gas_operation_bytes(anvil_mir_size_bytes(ret_info->size_bits));
            if (ret_phys != emit->desc->int_ret_reg) {
                anvil_strbuf_appendf(&emit->base.code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(size), x86_gas_gpr(ret_phys, size), x86_gas_gpr(emit->desc->int_ret_reg, size));
            }
        }
    }
    if (emit->base.failed)
        return;
    x86_gas_clear_upper_vectors(&emit->base);
    x64_emit_epilogue(emit, "\tret\n");
}

/* Pointer -> RDX, operand -> RCX, expected -> RAX (CMPXCHG: expected in
 * RAX, desired in RCX), as one parallel move. */
static bool x64_target_instr(void *user, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    x64_mir_emit_t *emit = user;
    switch (info->op) {
    case ANVIL_MIR_OP_ATOMIC:
        x86_gas_emit_atomic(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_VECTOR:
    case ANVIL_MIR_OP_SCALAR:
        x64_emit_vector(emit, instr_index, info);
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
        x64_emit_symbol_addr(emit, info);
        return true;
    case ANVIL_MIR_OP_VA_START: {
        if (!emit->desc->is_win64) {
            int first_unnamed = 0;
            if (info->frame_slot < 0 || (size_t)info->frame_slot >= emit->base.num_frame_slot_offsets || info->named_gpr > 6 || info->named_fpr > 8 ||
                !x86_gas_incoming_offset(&emit->base, (int64_t)info->named_stack_bytes, &first_unnamed)) {
                emit->base.failed = true;
                return true;
            }

            int base = -emit->base.frame_slot_offsets[info->frame_slot];
            int destination = x86_gas_phys_of(&emit->base, info->def);
            if (emit->base.failed)
                return true;

            anvil_strbuf_appendf(&emit->base.code, "\tmovl $%u, %d(%%rbp)\n", info->named_gpr * 8, base);
            anvil_strbuf_appendf(&emit->base.code, "\tmovl $%u, %d(%%rbp)\n", 48 + info->named_fpr * 16, base + 4);
            anvil_strbuf_appendf(&emit->base.code, "\tleaq %s, %%r11\n\tmovq %%r11, %d(%%rbp)\n", x86_gas_frame(&emit->base, first_unnamed), base + 8);
            anvil_strbuf_appendf(&emit->base.code, "\tleaq %d(%%rbp), %%r11\n\tmovq %%r11, %d(%%rbp)\n", base + 32, base + 16);
            anvil_strbuf_appendf(&emit->base.code, "\tleaq %d(%%rbp), %%%s\n", base, x86_gas_gpr(destination, 8));
            return true;
        }

        /* Win64: the home slot of the first unnamed argument, slot imm past
         * the frame record. */
        int slot_bytes = emit->base.pointer_bytes, offset = 0, biased = 0;
        if (!emit->desc->is_win64 || !info->has_imm || info->imm < 0 || info->imm > INT32_MAX / slot_bytes ||
            !anvil_mir_isel_stack_offset(info->imm * slot_bytes, X86_64_FRAME_RECORD_BYTES, &offset) ||
            !anvil_mir_isel_stack_offset(offset, emit->base.frame_bias, &biased)) {
            emit->base.failed = true;
            return true;
        }

        int destination = x86_gas_phys_of(&emit->base, info->def);
        if (emit->base.failed)
            return true;

        anvil_strbuf_appendf(&emit->base.code, "\tleaq %s, %%%s\n", x86_gas_frame(&emit->base, offset), x86_gas_gpr(destination, 8));
        return true;
    }
    case ANVIL_MIR_OP_DYN_ALLOCA:
        x86_gas_emit_dyn_alloca(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        x86_gas_emit_incoming_stack_arg(&emit->base, instr_index, info);
        return true;
    case ANVIL_MIR_OP_CALL:
        x64_emit_call(emit, instr_index, info);
        return true;
    case ANVIL_MIR_OP_RET:
        x64_emit_ret(emit, instr_index, info);
        return true;
    case ANVIL_MIR_OP_CALL_RESULT:
        /* An additional fixed-register result of the preceding call: the
         * allocator placed it in that register, so nothing moves. */
        if (x86_gas_phys_of(&emit->base, info->def) < 0)
            emit->base.failed = true;
        return true;
    default:
        return false;
    }
}

static void x64_emit_rodata(x64_mir_emit_t *emit)
{
    if (!anvil_gnu_emit_mir_strings(&emit->base.code, emit->base.mir, emit->desc->format))
        emit->base.failed = true;
    x86_gas_emit_literals(&emit->base);
}

bool anvil_x86_64_emit_mir_abi(const anvil_mir_func_t *mir, anvil_abi_t abi, anvil_syntax_t syntax, char **output, size_t *len)
{
    if (!mir || !output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;
    if (!anvil_x86_64_verify_mir_legal(mir, NULL, 0))
        return false;

    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(abi);
    if (!desc)
        return false;

    x64_mir_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.base.mir = mir;
    emit.base.test_at = SIZE_MAX;
    anvil_mir_isel_carry_state_init(&emit.base.carry);
    emit.base.fold_target = emit.base.scaled_add = emit.base.fold_extension = emit.base.complement_at = SIZE_MAX;
    emit.base.fp_select.select = SIZE_MAX;
    emit.desc = desc;
    emit.base.syntax = syntax == ANVIL_SYNTAX_DEFAULT ? ANVIL_SYNTAX_GAS : syntax;
    x64_mode(&emit.base, desc);
    x86_gas_init_cpu(&emit.base);
    anvil_strbuf_init(&emit.base.code);
    if (!emit.base.code.data)
        return false;

    /* The facts first: the frame saves the registers printed code writes. */
    if (!anvil_mir_isel_facts_build(&emit.base.isel, mir, x86_gas_use_takes_immediate, x86_gas_takes_address, x86_gas_load_zero_extends, &emit.base) || !x64_prepare_frame(&emit) ||
        !anvil_mir_layout_build(&emit.base.layout, mir)) {
        emit.base.wrapped = false;
        anvil_mir_layout_destroy(&emit.base.layout);
        anvil_strbuf_destroy(&emit.base.code);
        free(emit.base.spill_offsets);
        free(emit.base.frame_slot_offsets);
        anvil_mir_isel_facts_destroy(&emit.base.isel);
        return false;
    }

    anvil_strbuf_init(&emit.literal_operand);
    /* Win64's unwind directives describe a prologue at the entry. */
    emit.base.wrapped = emit.has_frame && !desc->is_win64 && anvil_mir_isel_frameless_prefix(mir, &emit.base.isel, anvil_mir_frame_block(mir));
    x64_emit_prologue(&emit);

    size_t num_blocks = anvil_mir_num_blocks(mir);
    size_t num_instrs = anvil_mir_num_instrs(mir);
    for (size_t b = 0; b < num_blocks && !emit.base.failed && !emit.base.code.failed; b++) {
        if (emit.base.layout.skip[b])
            continue;  /* prints only a jump: branches go where it leads */
        anvil_mir_layout_print_alignment(&emit.base.code, &emit.base.layout, mir, (anvil_mir_block_t)b);
        if (!x86_gas_emit_label(&emit.base.code, emit.desc->format->local_label_prefix, mir, (anvil_mir_block_t)b)) {
            emit.base.failed = true;
            break;
        }
        emit.base.block = (anvil_mir_block_t)b;
        bool frame_entry = emit.base.wrapped && b == anvil_mir_frame_block(mir);
        anvil_dwarf_lines_block(&emit.base.lines, &emit.base.code, frame_entry);
        if (frame_entry)
            x64_emit_frame_entry(&emit);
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
    if (!emit.base.failed && !emit.base.code.failed && emit.desc->format->cfi)
        anvil_strbuf_append(&emit.base.code, "\t.cfi_endproc\n");
    if (!emit.base.failed && !emit.base.code.failed && emit.desc->is_win64) {
        if (emit.has_frame)
            anvil_strbuf_append(&emit.base.code, "\t.seh_endproc\n");
    } else if (!emit.base.failed && !emit.base.code.failed && !emit.desc->is_darwin) {
        const char *prefix = emit.base.symbol_prefix;
        const char *name = anvil_mir_func_name(mir);
        anvil_strbuf_appendf(&emit.base.code, "\t.size %s%s, .-%s%s\n", prefix, name, prefix, name);
    }
    if (!emit.base.failed && !emit.base.code.failed) {
        x64_emit_rodata(&emit);
    }

    free(emit.base.spill_offsets);
    free(emit.base.frame_slot_offsets);
    anvil_mir_isel_facts_destroy(&emit.base.isel);
    anvil_mir_layout_destroy(&emit.base.layout);
    anvil_gnu_literal_pool_destroy(&emit.base.literals);
    anvil_strbuf_destroy(&emit.literal_operand);
    if (emit.base.failed || emit.base.code.failed) {
        anvil_strbuf_destroy(&emit.base.code);
        return false;
    }

    *output = anvil_strbuf_detach(&emit.base.code, len);
    return *output != NULL;
}

bool anvil_x86_64_emit_mir(const anvil_mir_func_t *mir, char **output, size_t *len)
{
    return anvil_x86_64_emit_mir_abi(mir, ANVIL_ABI_SYSV, ANVIL_SYNTAX_GAS, output, len);
}
