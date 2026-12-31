#include "x86_gas.h"
#include "../../common/asm_addend.h"
#include "x86_sse_vector.h"
#include "../x86_address.h"
#include "../x86_tuning.h"
#include "../../common/parallel_move.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

/* The condition codes (the text after j, set and cmov).  After `ucomis b, a`
 * (or fucomip with ST(0) = a, ST(1) = b) unordered sets ZF, PF and CF,
 * a < b CF, a == b ZF. */
static const anvil_mir_cond_code_t condition_codes[] = {
    {"e", MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 0},      {"ne", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_INTEGER, 0},
    {"l", MIR_LT, ANVIL_MIR_ORDERS_SIGNED, 0},       {"ge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"le", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0}, {"g", MIR_GT, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"b", MIR_LT, ANVIL_MIR_ORDERS_UNSIGNED, 0},     {"ae", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"be", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0}, {"a", MIR_GT, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"p", MIR_UN, ANVIL_MIR_ORDERS_FP, 0},           {"np", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"a", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},           {"ae", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},
    {"b", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},      {"be", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},
    {"e", MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 0},      {"ne", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
};

static const anvil_mir_cond_table_t conditions = {condition_codes, sizeof(condition_codes) / sizeof(condition_codes[0])};

static bool x86_gas_label_name(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    return anvil_obj_emit_block_label(code, label_prefix, mir, block);
}

bool x86_gas_emit_label(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    if (!x86_gas_label_name(code, label_prefix, mir, block))
        return false;
    anvil_strbuf_append(code, ":\n");
    return true;
}

bool x86_gas_emit_branch_target(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    return x86_gas_label_name(code, label_prefix, mir, block);
}

/* `<mnemonic><cc> <label of target>`. */
static bool x86_gas_emit_jump_insn(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, const char *mnemonic,
                                   const char *cc, anvil_mir_block_t target)
{
    anvil_strbuf_appendf(code, "\t%s%s ", mnemonic, cc);
    if (!x86_gas_label_name(code, label_prefix, mir, target))
        return false;
    anvil_strbuf_append(code, "\n");
    return true;
}

bool x86_gas_emit_jump(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, const anvil_mir_layout_t *layout,
                       anvil_mir_block_t current, anvil_mir_block_t target)
{
    return anvil_mir_layout_falls_into(layout, current, target) ||
           x86_gas_emit_jump_insn(code, label_prefix, mir, "jmp", "", anvil_mir_layout_target(layout, target));
}

/* An integer compare reading its loaded operand from the memory operand
 * `address` (anvil_mir_isel_compare_reads; `load_is_lhs`, its side)
 * against the register `other_reg` (named without %). */
static void emit_memory_compare(anvil_strbuf_t *code, const char *suffix, const char *address, bool load_is_lhs, const char *other_reg)
{
    if (load_is_lhs)
        anvil_strbuf_appendf(code, "\tcmp%s %%%s, %s\n", suffix, other_reg, address);
    else
        anvil_strbuf_appendf(code, "\tcmp%s %s, %%%s\n", suffix, address, other_reg);
}

/* AT&T register operands: the general registers by width (1, 2, 4, 8
 * bytes) and the vector registers by width (xmm, ymm); a register's
 * name is its operand without the %. */
#define X86_VECTOR_NAMES(p) \
    {p "0",  p "1",  p "2",  p "3",  p "4",  p "5",  p "6",  p "7",  p "8",  p "9",  p "10", p "11", p "12", p "13", p "14", p "15", \
     p "16", p "17", p "18", p "19", p "20", p "21", p "22", p "23", p "24", p "25", p "26", p "27", p "28", p "29", p "30", p "31"}

static const char *const vector_operands[2][X86_GAS_VECTOR_REGS] = {X86_VECTOR_NAMES("%xmm"), X86_VECTOR_NAMES("%ymm")};
static const char *const gpr_operands[4][16] = {
    {"%al", "%cl", "%dl", "%bl", "%spl", "%bpl", "%sil", "%dil", "%r8b", "%r9b", "%r10b", "%r11b", "%r12b", "%r13b", "%r14b", "%r15b"},
    {"%ax", "%cx", "%dx", "%bx", "%sp", "%bp", "%si", "%di", "%r8w", "%r9w", "%r10w", "%r11w", "%r12w", "%r13w", "%r14w", "%r15w"},
    {"%eax", "%ecx", "%edx", "%ebx", "%esp", "%ebp", "%esi", "%edi", "%r8d", "%r9d", "%r10d", "%r11d", "%r12d", "%r13d", "%r14d", "%r15d"},
    {"%rax", "%rcx", "%rdx", "%rbx", "%rsp", "%rbp", "%rsi", "%rdi", "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15"},
};

const char *x86_gas_gpr(int phys, int bytes)
{
    if (phys < 0 || phys >= 16)
        return "?";
    return x86_gas_gpr_operand(phys, bytes) + 1;
}

const char *x86_gas_vector_operand(int phys, unsigned bytes)
{
    unsigned register_bytes = x86_sse_register_bytes(bytes * 8);
    if (phys < 0 || phys >= X86_GAS_VECTOR_REGS || !register_bytes)
        return "?";
    return vector_operands[register_bytes > 16][phys];
}

const char *x86_gas_gpr_operand(int phys, int bytes)
{
    if (phys < 0 || phys >= 16)
        return "?";
    return gpr_operands[bytes == 1 ? 0 : bytes == 2 ? 1 : bytes == 4 ? 2 : 3][phys];
}

void x86_gas_init_cpu(x86_gas_t *gas)
{
    gas->vex = x86_sse_vex(anvil_mir_func_cpu_features(gas->mir));
    gas->upper_vectors = x86_sse_register_bytes(anvil_mir_widest_vreg_bits(gas->mir, ANVIL_MIR_REG_FPR)) > 16;
    gas->length_changing_prefixes = x86_tuning_length_changing_prefixes(anvil_mir_func_cpu_model(gas->mir));
}

void x86_gas_clear_upper_vectors(x86_gas_t *gas)
{
    if (gas->upper_vectors)
        anvil_strbuf_append(&gas->code, "\tvzeroupper\n");
}

void x86_gas_print3(x86_gas_t *gas, const char *mnemonic, const char *src, const char *src1, const char *dst)
{
    if (!x86_sse_print3(&gas->code, gas->vex, mnemonic, src, src1, dst))
        gas->failed = true;
}

const char *x86_gas_size_suffix(int bytes)
{
    return bytes == 1 ? "b" : bytes == 2 ? "w" : bytes == 4 ? "l" : "q";
}

int x86_gas_phys_of(x86_gas_t *gas, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(gas->mir, vreg);
    if (!assignment || assignment->spilled || assignment->phys_reg < 0) {
        gas->failed = true;
        return -1;
    }
    return assignment->phys_reg;
}

const char *x86_gas_frame(x86_gas_t *gas, int disp)
{
    char *text = gas->frame_text[gas->frame_next++ % 8];
    snprintf(text, sizeof(gas->frame_text[0]), "%d(%%%s)", disp + gas->frame_bias, gas->frame_reg);
    return text;
}

/* Whether frame slot `slot` (a spill where negative) is addressed from
 * slot_reg: a slot of a realigned frame's own. */
static bool slot_realigned(const x86_gas_t *gas, int slot)
{
    return gas->slot_reg && anvil_mir_slot_is_own(gas->mir, slot);
}

/* A frame slot's displacement from the register it is addressed from. */
static int64_t slot_displacement(const x86_gas_t *gas, int slot)
{
    return (int64_t)(slot_realigned(gas, slot) ? gas->slot_bias : gas->frame_bias) - gas->frame_slot_offsets[slot];
}

static const char *slot_register(const x86_gas_t *gas, int slot)
{
    return slot_realigned(gas, slot) ? gas->slot_reg : gas->frame_reg;
}

/* `disp` bytes past frame slot `slot`, laid out at `offset` (a spill
 * where `slot` is negative), as a memory operand. */
static const char *slot_operand(x86_gas_t *gas, int slot, int offset, int64_t disp)
{
    if (!slot_realigned(gas, slot))
        return x86_gas_frame(gas, (int)disp - offset);
    char *text = gas->frame_text[gas->frame_next++ % 8];
    snprintf(text, sizeof(gas->frame_text[0]), "%lld(%%%s)", (long long)(disp + gas->slot_bias - offset), gas->slot_reg);
    return text;
}

/* As the printer addresses the slot; a function whose first blocks run
 * without the frame has its slots there only past them. */
bool x86_gas_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset)
{
    const x86_gas_t *gas = printer;
    if (gas->wrapped || slot < 0 || (size_t)slot >= gas->num_frame_slot_offsets)
        return false;
    *dwarf_register = slot_realigned(gas, slot) ? gas->slot_dwarf_register : gas->frame_dwarf_register;
    *offset = slot_displacement(gas, slot);
    return true;
}

bool x86_gas_address_reads(x86_gas_t *gas, size_t address_index, const anvil_mir_instr_info_t *address, int phys)
{
    size_t uses = address->index_scale ? 2 : 1;
    for (size_t u = 0; u < uses && u < address->num_uses; u++)
        if (x86_gas_phys_of(gas, anvil_mir_get_instr_use(gas->mir, address_index, u)) == phys)
            return true;
    return false;
}

void x86_gas_parallel_move(void *user, int dst, int src)
{
    x86_gas_t *gas = user;
    anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(gas->pointer_bytes), x86_gas_gpr(src, gas->pointer_bytes),
                         x86_gas_gpr(dst, gas->pointer_bytes));
}

void x86_gas_parallel_swap(void *user, int a, int b)
{
    x86_gas_t *gas = user;
    anvil_strbuf_appendf(&gas->code, "\txchg%s %%%s, %%%s\n", x86_gas_size_suffix(gas->pointer_bytes), x86_gas_gpr(a, gas->pointer_bytes),
                         x86_gas_gpr(b, gas->pointer_bytes));
}

void x86_gas_emit_frame_addr(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    if (info->frame_slot < 0 || (size_t)info->frame_slot >= gas->num_frame_slot_offsets) {
        gas->failed = true;
        return;
    }
    /* Spelled by the memory operands that read it. */
    if (!anvil_mir_isel_materialize(&gas->isel, info->def))
        return;
    int dst = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    const char *slot = slot_operand(gas, info->frame_slot, gas->frame_slot_offsets[info->frame_slot], info->has_imm ? info->imm : 0);
    anvil_strbuf_appendf(&gas->code, "\tlea%s %s, %%%s\n", x86_gas_size_suffix(gas->pointer_bytes), slot, x86_gas_gpr(dst, gas->pointer_bytes));
}

/* The bytes a general register moves to and from spill slot `slot`. */
static int spill_bytes(const x86_gas_t *gas, const anvil_mir_spill_slot_info_t *slot)
{
    int bytes = anvil_mir_size_bytes(slot->size_bits);
    return bytes < gas->min_gpr_move ? gas->min_gpr_move : bytes;
}

/* A spill slot's frame operand and the bytes a general register moves. */
static bool spill_slot(x86_gas_t *gas, const anvil_mir_instr_info_t *info, anvil_mir_spill_slot_info_t *slot, const char **mem, int *bytes)
{
    if (info->spill_slot < 0 || (size_t)info->spill_slot >= gas->num_spill_offsets || !anvil_mir_get_spill_slot_info(gas->mir, info->spill_slot, slot)) {
        gas->failed = true;
        return false;
    }
    *mem = slot_operand(gas, -1, gas->spill_offsets[info->spill_slot], 0);
    *bytes = spill_bytes(gas, slot);
    return true;
}

static void emit_gpr_load(x86_gas_t *gas, const char *mem, const anvil_mir_vreg_info_t *info, int phys);

/* Whether a reload of `bytes` (spill_slot's) prints extending. */
static bool reload_extends(int bytes)
{
    return bytes < X86_GAS_OPERATION_BYTES;
}

bool x86_gas_load_zero_extends(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    /* emit_gpr_load: movz of a narrow value, movl (zeroing the upper half)
     * or movq of a wider one. */
    if (def->is_signed)
        return false;
    if (info->op == ANVIL_MIR_OP_LOAD)
        return true;
    const x86_gas_t *gas = ctx;
    anvil_mir_spill_slot_info_t slot;
    if (info->spill_slot < 0 || !anvil_mir_get_spill_slot_info(gas->mir, info->spill_slot, &slot))
        return false;
    /* A reload moving more than the value (a narrow value in i386's 4-byte
     * slots) brings the bits above it that the spilled register held. */
    int bytes = spill_bytes(gas, &slot);
    return reload_extends(bytes) || bytes * 8 == def->size_bits;
}

void x86_gas_emit_spill_load(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    anvil_mir_spill_slot_info_t slot;
    const char *mem;
    int bytes;
    if (!spill_slot(gas, info, &slot, &mem, &bytes) || !anvil_mir_get_vreg_info(gas->mir, info->def)) {
        gas->failed = true;
        return;
    }
    if (slot.reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_load(gas, info->def, mem);
        return;
    }
    int def = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    /* A narrow value reloads extended to 32 bits (emit_gpr_load), which
     * writes the whole register. */
    if (reload_extends(bytes))
        emit_gpr_load(gas, mem, anvil_mir_get_vreg_info(gas->mir, info->def), def);
    else
        anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", x86_gas_size_suffix(bytes), mem, x86_gas_gpr(def, bytes));
}

void x86_gas_emit_spill_store(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_spill_slot_info_t slot;
    const char *mem;
    int bytes;
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(gas->mir, index, 0);
    if (value == ANVIL_MIR_NO_VREG || !spill_slot(gas, info, &slot, &mem, &bytes)) {
        gas->failed = true;
        return;
    }
    if (slot.reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_store(gas, value, mem);
        return;
    }
    int src = x86_gas_phys_of(gas, value);
    if (!gas->failed)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %s\n", x86_gas_size_suffix(bytes), x86_gas_gpr(src, bytes), mem);
}

/* The local label `kind` ("skip", "take") of the instruction at `index`:
 * code that a condition skips, or that it takes. */
static const char *local_label(const x86_gas_t *gas, const char *kind, size_t index, char *out, size_t size)
{
    snprintf(out, size, "%s%s_%s_%zu", gas->format->local_label_prefix, anvil_mir_func_name(gas->mir), kind, index);
    return out;
}

static void emit_local_branch(x86_gas_t *gas, const char *jump, const char *kind, size_t index)
{
    char label[256];
    anvil_strbuf_appendf(&gas->code, "\t%s %s\n", jump, local_label(gas, kind, index, label, sizeof(label)));
}

static void emit_local_label(x86_gas_t *gas, const char *kind, size_t index)
{
    char label[256];
    anvil_strbuf_appendf(&gas->code, "%s:\n", local_label(gas, kind, index, label, sizeof(label)));
}

static void emit_code_branch(x86_gas_t *gas, const anvil_mir_cond_code_t *code, const char *kind, size_t index)
{
    char jump[16];
    snprintf(jump, sizeof(jump), "j%s", code->name);
    emit_local_branch(gas, jump, kind, index);
}

static void emit_skip_branch(x86_gas_t *gas, const anvil_mir_cond_code_t *code, size_t index)
{
    emit_code_branch(gas, code, "skip", index);
}

static void emit_skip_label(x86_gas_t *gas, size_t index)
{
    emit_local_label(gas, "skip", index);
}

static bool byte_register(const x86_gas_t *gas, int phys)
{
    return !gas->has_byte || gas->has_byte(phys);
}

/* The condition the flags hold for the BR_COND or SELECT at `index`: the
 * fused compare's, else that of its condition register, tested here. */
static anvil_mir_cond_t reader_condition(x86_gas_t *gas, size_t index)
{
    if (gas->fused) {
        gas->fused = index < gas->fused_last;
        return gas->fused_cond;
    }
    anvil_mir_vreg_t cond = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *cond_info = cond == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, cond);
    int cond_phys = cond_info ? x86_gas_phys_of(gas, cond) : -1;
    if (!cond_info || gas->failed) {
        gas->failed = true;
        return anvil_mir_cond_nonzero();
    }
    /* A boolean tests in its byte register. */
    int bytes = byte_register(gas, cond_phys) ? anvil_mir_size_bytes(cond_info->size_bits) : 4;
    const char *reg = x86_gas_gpr(cond_phys, bytes);
    anvil_strbuf_appendf(&gas->code, "\ttest%s %%%s, %%%s\n", x86_gas_size_suffix(bytes), reg, reg);
    return anvil_mir_cond_nonzero();
}

/* An arm of the SELECT at `index` (use 1 or 2) as an operand (*phys: its
 * register): its constant when that is never materialized
 * (x86_gas_use_takes_immediate), else its register. */
static const char *select_arm(x86_gas_t *gas, size_t index, size_t use, int bytes, char *text, size_t size, int *phys)
{
    anvil_mir_vreg_t arm = anvil_mir_get_instr_use(gas->mir, index, use);
    int64_t imm;
    *phys = -1;
    if (x86_gas_known_imm(gas, arm, &imm) && !anvil_mir_isel_materialize(&gas->isel, arm)) {
        snprintf(text, size, "$%lld", (long long)(bytes == 4 ? (int32_t)imm : imm));
        return text;
    }
    *phys = x86_gas_phys_of(gas, arm);
    snprintf(text, size, "%%%s", gas->failed ? "?" : x86_gas_gpr(*phys, bytes));
    return text;
}

/* The one cmpss or cmpsd giving the mask of `cond` itself (all ones where
 * it holds), in the function's encoding, a quiet one where the function
 * keeps the FP environment; NULL where that takes more. */
static const anvil_mir_cond_code_t *fp_mask_compare(const x86_gas_t *gas, anvil_mir_cond_t cond)
{
    return x86_sse_fp_mask_compare(gas->vex, anvil_mir_func_fp_environment_kept(gas->mir), cond);
}

bool x86_fp_select_read(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_fp_select_t *plan)
{
    if (!anvil_mir_fp_select(facts, index, info, true, plan))
        return false;
    if (plan->bound && anvil_mir_func_fp_environment_kept(facts->mir))
        plan->bound = false;
    return true;
}

/* Whether the planned select needs the printer's temporary: a legacy bound
 * whose destination holds the operand it reads second, a legacy mask
 * always, a VEX mask where the destination holds an arm (else the compare
 * writes the destination). */
static bool fp_select_needs_temp(const x86_gas_t *gas, const anvil_mir_fp_select_t *plan, int dst)
{
    if (plan->bound)
        return !gas->vex && dst == anvil_mir_isel_register(gas->mir, plan->right) && dst != anvil_mir_isel_register(gas->mir, plan->left);
    return !gas->vex || dst == anvil_mir_isel_register(gas->mir, plan->yes) || dst == anvil_mir_isel_register(gas->mir, plan->no);
}

/* The FP select the FP compare at `index` leaves to it, printed without a
 * branch (the compare prints nothing): a bound by maxss or minss (maxsd,
 * minsd), whose result is the second operand for a NaN and for two zeros,
 * as C's select is, but where the function keeps the FP environment (they
 * raise the invalid exception on a quiet NaN, the branch's ucomiss does
 * not); else a mask of one cmpss (cmpsd) for the condition:
 * with AVX, vblendvps (vblendvpd) of the arms by it, shorter than the
 * branch and always taken; without, where the shared cost rule wants it
 * (anvil_mir_fp_select_mask_wanted), the mask of whichever arm the
 * destination holds, choosing by andps, andnps and orps.  Some forms need
 * the temporary (fp_select_needs_temp): one the printer keeps aside, or
 * the allocatable one where the select declares it as scratch
 * (x86_annotate_printer_registers), which keeps the select's operands out
 * of it but not the compare's: a legacy mask whose compare reads it
 * branches. */
static bool x86_fp_select_plan(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_fp_select_t plan;
    anvil_mir_instr_info_t select;
    if (gas->fp_temp < 0 || !x86_fp_select_read(&gas->isel, index, info, &plan) || !anvil_mir_get_instr_info(gas->mir, plan.select, &select))
        return false;
    const anvil_mir_vreg_info_t *operand = anvil_mir_get_vreg_info(gas->mir, plan.x);
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(gas->mir, select.def);
    if (!operand || !def || def->size_bits != operand->size_bits || (def->size_bits != 32 && def->size_bits != 64))
        return false;
    if (!plan.bound && !x86_sse_fp_select_masks(gas->vex, anvil_mir_func_fp_environment_kept(gas->mir), plan.cond,
                                                anvil_mir_fp_select_mask_wanted(&gas->isel, &plan)))
        return false;
    if (gas->fp_temp_allocatable) {
        int dst = anvil_mir_isel_register(gas->mir, select.def);
        bool scratch = select.scratch[ANVIL_MIR_REG_FPR] >> gas->fp_temp & 1;
        if (dst < 0 || (!scratch && fp_select_needs_temp(gas, &plan, dst)))
            return false;
        if (scratch && !plan.bound && !gas->vex && (anvil_mir_isel_register(gas->mir, plan.x) == gas->fp_temp || anvil_mir_isel_register(gas->mir, plan.y) == gas->fp_temp))
            return false;
    }
    gas->fp_select = plan;
    return true;
}

static void emit_fp_move(x86_gas_t *gas, int from, int to)
{
    if (from != to)
        x86_sse_print2(&gas->code, gas->vex, X86_SSE_COPY, x86_gas_vector_operand(from, 16), x86_gas_vector_operand(to, 16));
}

static void emit_fp_planned_select(x86_gas_t *gas, const anvil_mir_instr_info_t *info, const char *suffix)
{
    const anvil_mir_fp_select_t *plan = &gas->fp_select;
    int dst = x86_gas_phys_of(gas, info->def), temp = gas->fp_temp;
    if (plan->bound) {
        /* maxss r, d: d = d > r ? d : r; vmaxss r, l, d: d = l > r ? l : r. */
        int left = x86_gas_phys_of(gas, plan->left), right = x86_gas_phys_of(gas, plan->right);
        int into = fp_select_needs_temp(gas, plan, dst) ? temp : dst;
        char mnemonic[8];
        if (gas->failed)
            return;
        snprintf(mnemonic, sizeof(mnemonic), "%s%s", plan->max ? "max" : "min", suffix);
        x86_gas_print3(gas, mnemonic, x86_gas_vector_operand(right, 16), x86_gas_vector_operand(left, 16), x86_gas_vector_operand(into, 16));
        emit_fp_move(gas, into, dst);
        return;
    }
    int yes = x86_gas_phys_of(gas, plan->yes), no = x86_gas_phys_of(gas, plan->no);
    if (gas->failed)
        return;
    if (yes == no) {
        emit_fp_move(gas, yes, dst);
        return;
    }
    /* The legacy form masks the arm the destination holds (`kept`, the
     * other arm where it is clear): (mask & kept) | (~mask & other). */
    bool keeps_no = !gas->vex && dst == no;
    const anvil_mir_cond_code_t *code = fp_mask_compare(gas, keeps_no ? anvil_mir_cond_inverse(plan->cond) : plan->cond);
    if (!code) {
        gas->failed = true;
        return;
    }
    int left = x86_gas_phys_of(gas, code->value ? plan->y : plan->x), right = x86_gas_phys_of(gas, code->value ? plan->x : plan->y);
    int mask = fp_select_needs_temp(gas, plan, dst) ? temp : dst;
    if (gas->failed)
        return;
    const char *m = x86_gas_vector_operand(mask, 16), *d = x86_gas_vector_operand(dst, 16);
    if (gas->vex) {
        anvil_strbuf_appendf(&gas->code, "\tvcmp%s $%s, %s, %s, %s\n", suffix, code->name, x86_gas_vector_operand(right, 16), x86_gas_vector_operand(left, 16), m);
        anvil_strbuf_appendf(&gas->code, "\tvblendvp%c %s, %s, %s, %s\n", suffix[1], m, x86_gas_vector_operand(yes, 16), x86_gas_vector_operand(no, 16), d);
        return;
    }
    emit_fp_move(gas, left, mask);
    anvil_strbuf_appendf(&gas->code, "\tcmp%s $%s, %s, %s\n", suffix, code->name, x86_gas_vector_operand(right, 16), m);
    emit_fp_move(gas, keeps_no ? no : yes, dst);
    anvil_strbuf_appendf(&gas->code, "\tandps %s, %s\n\tandnps %s, %s\n\torps %s, %s\n", m, d, x86_gas_vector_operand(keeps_no ? yes : no, 16), m, m, d);
}

/* An FP select: as planned, or one arm copied and a branch around the
 * copy of the other, the way round whose skip the condition codes decide;
 * where the destination holds the arm that copy would overwrite, a branch
 * to the copy of the other arm instead. */
static void emit_fp_select(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info)
{
    const char *suffix = def_info->size_bits <= 32 ? "ss" : "sd";
    /* The printer's FP selects are SSE's, of scalars (x87 values do not
     * select; a vector chosen by a condition branches in the IR lowering). */
    if (gas->fp_temp < 0 || def_info->size_bits > 64) {
        gas->failed = true;
        return;
    }
    if (index == gas->fp_select.select) {
        emit_fp_planned_select(gas, info, suffix);
        gas->fp_select.select = SIZE_MAX;
        return;
    }
    int dst = x86_gas_phys_of(gas, info->def), yes = x86_gas_phys_of(gas, anvil_mir_get_instr_use(gas->mir, index, 1));
    int no = x86_gas_phys_of(gas, anvil_mir_get_instr_use(gas->mir, index, 2));
    anvil_mir_cond_t cond = reader_condition(gas, index);
    if (gas->failed)
        return;
    if (yes == no || anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        emit_fp_move(gas, anvil_mir_cond_never(cond) ? no : yes, dst);
        return;
    }
    /* `first` copied, then `second` unless a skip code holds: no first,
     * skipping on the inverse, or yes first, skipping on the condition. */
    anvil_mir_cond_union_t on_inverse, on_cond;
    bool by_inverse = anvil_mir_cond_union(&conditions, anvil_mir_cond_inverse(cond), &on_inverse);
    bool by_cond = anvil_mir_cond_union(&conditions, cond, &on_cond);
    if (!by_inverse && !by_cond) {
        gas->failed = true;
        return;
    }
    bool yes_first = by_cond && (!by_inverse || dst == yes || (dst != no && on_cond.count < on_inverse.count));
    int first = yes_first ? yes : no, second = yes_first ? no : yes;
    const anvil_mir_cond_union_t *skips = yes_first ? &on_cond : &on_inverse;
    if (second == dst) {
        for (size_t i = 0; i < skips->count; i++)
            emit_code_branch(gas, skips->code[i], "take", index);
        emit_local_branch(gas, "jmp", "skip", index);
        emit_local_label(gas, "take", index);
        emit_fp_move(gas, first, dst);
        emit_skip_label(gas, index);
        return;
    }
    emit_fp_move(gas, first, dst);
    for (size_t i = 0; i < skips->count; i++)
        emit_skip_branch(gas, skips->code[i], index);
    emit_fp_move(gas, second, dst);
    emit_skip_label(gas, index);
}

void x86_gas_emit_select(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (info->num_uses != 3 || !def_info) {
        gas->failed = true;
        return;
    }
    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        emit_fp_select(gas, index, info, def_info);
        return;
    }
    int bytes = def_info->size_bits > 32 ? 8 : 4;
    const char *suffix = x86_gas_size_suffix(bytes);
    char then_text[32], else_text[32];
    int arms[3];
    const char *texts[3] = { NULL, select_arm(gas, index, 1, bytes, then_text, sizeof(then_text), &arms[1]),
                             select_arm(gas, index, 2, bytes, else_text, sizeof(else_text), &arms[2]) };
    int dst = x86_gas_phys_of(gas, info->def);
    anvil_mir_cond_t cond = reader_condition(gas, index);
    if (gas->failed)
        return;
    const char *dst_text = x86_gas_gpr(dst, bytes);
    /* mov leaves the flags (an immediate zero too, unlike xor). */
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        unsigned from = anvil_mir_cond_always(cond) ? 1 : 2;
        if (arms[from] != dst)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", suffix, texts[from], dst_text);
        return;
    }
    unsigned dst_arms = (arms[1] == dst ? 1u : 0u) | (arms[2] == dst ? 2u : 0u);
    unsigned avoid = arms[1] < 0 ? 1 : arms[2] < 0 ? 2 : 0;
    anvil_mir_select_plan_t plan;
    if ((arms[1] < 0 && arms[2] < 0) || !anvil_mir_select_plan(&conditions, cond, dst_arms, avoid, &plan)) {
        gas->failed = true;
        return;
    }
    unsigned other = 3 - plan.taken;
    for (size_t i = 0; i < plan.skips; i++)
        emit_skip_branch(gas, plan.codes[i], index);
    if (plan.skips == plan.count) {
        anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", suffix, texts[other], dst_text);
    } else if (arms[plan.taken] == dst) {
        /* dst keeps `taken` where the code holds: the other arm under its
         * inverse. */
        const anvil_mir_cond_code_t *inverse = anvil_mir_cond_code_inverse(&conditions, plan.codes[plan.skips], (anvil_mir_order_t)cond.order);
        if (!inverse || arms[other] < 0) {
            gas->failed = true;
            return;
        }
        anvil_strbuf_appendf(&gas->code, "\tcmov%s%s %s, %%%s\n", inverse->name, suffix, texts[other], dst_text);
    } else {
        if (arms[other] != dst)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", suffix, texts[other], dst_text);
        for (size_t i = plan.skips; i < plan.count; i++)
            anvil_strbuf_appendf(&gas->code, "\tcmov%s%s %s, %%%s\n", plan.codes[i]->name, suffix, texts[plan.taken], dst_text);
    }
    if (plan.skips)
        emit_skip_label(gas, index);
}

bool x86_gas_incoming_offset(const x86_gas_t *gas, int64_t imm, int *offset)
{
    int biased = 0;
    return gas->frame_bias <= INT32_MAX - gas->incoming_base && anvil_mir_isel_stack_offset(imm, gas->incoming_base, offset) &&
           anvil_mir_isel_stack_offset(imm, gas->incoming_base + gas->frame_bias, &biased);
}

void x86_gas_emit_call_stack_arg(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *value_info = anvil_mir_get_vreg_info(gas->mir, value);
    int offset = 0;
    bool placed = info->has_imm &&
                  (info->tail ? x86_gas_incoming_offset(gas, info->imm, &offset) : anvil_mir_isel_stack_offset(info->imm, gas->outgoing_base, &offset));
    if (info->num_uses != 1 || !placed || !value_info) {
        gas->failed = true;
        return;
    }
    /* A sibling call's argument: where the function's own arrived. */
    char mem[32];
    if (info->tail)
        snprintf(mem, sizeof(mem), "%s", x86_gas_frame(gas, offset));
    else
        snprintf(mem, sizeof(mem), "%d(%%%s)", offset, gas->stack_reg);
    if (value_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_store(gas, value, mem);
        return;
    }
    int bytes = anvil_mir_size_bytes(value_info->size_bits);
    if (bytes < gas->min_gpr_move)
        bytes = gas->min_gpr_move;
    int64_t imm;
    if (x86_gas_known_imm(gas, value, &imm) && x86_gas_use_takes_immediate(gas, index, info, 0, imm)) {
        anvil_strbuf_appendf(&gas->code, "\tmov%s $%lld, %s\n", x86_gas_size_suffix(bytes), (long long)imm, mem);
        return;
    }
    int src = x86_gas_phys_of(gas, value);
    if (!gas->failed)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %s\n", x86_gas_size_suffix(bytes), x86_gas_gpr(src, bytes), mem);
}

/* A value the instruction reads in 32 bits or less: its immediate is the
 * value modulo 2^32. */
static bool narrow_operand(const anvil_mir_func_t *mir, bool wraps_imm32, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = wraps_imm32 ? NULL : anvil_mir_get_vreg_info(mir, vreg);
    return wraps_imm32 || (info && info->size_bits <= 32);
}

bool x86_gas_facts_imm(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, bool wraps_imm32, anvil_mir_vreg_t vreg, int64_t *out)
{
    int64_t value;
    if (!anvil_mir_isel_constant(facts, vreg, &value))
        return false;
    if (narrow_operand(mir, wraps_imm32, vreg))
        value = (int32_t)value;
    else if (!anvil_mir_isel_fits_int32(value))
        return false;
    *out = value;
    return true;
}

bool x86_gas_known_imm(const x86_gas_t *gas, anvil_mir_vreg_t vreg, int64_t *out)
{
    return x86_gas_facts_imm(gas->mir, &gas->isel, gas->wraps_imm32, vreg, out);
}

/* Whether the SELECT at `index` (`info`) can take arm `use` as a constant
 * moved into its destination: the select plan then needs no conditional
 * move of that arm (anvil_mir_select_plan).  A register tested against
 * zero and an integer compare of general registers are one code either
 * way round; an FP compare's condition is the one its printer leaves,
 * operands exchanged where that takes fewer codes (x86_gas_emit_cmp), and
 * oeq and une then need two codes the constant's way round. */
static bool select_takes_constant(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, size_t use)
{
    anvil_mir_vreg_t cond = anvil_mir_get_instr_use(mir, index, 0);
    anvil_mir_instr_info_t at;
    for (size_t i = index; i-- > 0;) {
        if (!anvil_mir_get_instr_info(mir, i, &at) || at.block != info->block)
            return true;
        if (at.def != cond)
            continue;
        if (!anvil_mir_op_is_any_compare(at.op))
            return true;
        const anvil_mir_vreg_info_t *lhs = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, i, 0));
        if (!lhs || (lhs->reg_class != ANVIL_MIR_REG_GPR && lhs->reg_class != ANVIL_MIR_REG_FPR))
            return false;
        if (lhs->reg_class == ANVIL_MIR_REG_GPR)
            return at.op != ANVIL_MIR_OP_FCMP;
        anvil_mir_cond_t read;
        anvil_mir_select_plan_t plan;
        if (!anvil_mir_cond_of_instr(mir, i, &at, &read))
            return false;
        if (anvil_mir_cond_prefers_swap(&conditions, read))
            read = anvil_mir_cond_swapped(read);
        return anvil_mir_select_plan(&conditions, read, 0, (unsigned)use, &plan);
    }
    return true;
}

/* Whether the condition of `op` reads CF together with ZF (a, be).  Intel
 * cores rename CF apart from the other flags, so a cmov or set of these
 * takes a micro-op more than one of b or ae, which read CF alone. */
static bool reads_carry_and_zero(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_CMP_UGT || op == ANVIL_MIR_OP_CMP_ULE;
}

/* The immediate a `size`-byte compare `*op` with the constant `imm`
 * prints, and the order it then tests (*op): the constant at the compare's
 * width; x u> 0 as x != 0 and x u<= 0 as x == 0; an unsigned order whose
 * condition would read CF and ZF against c + 1 (x u> c is x u>= c + 1),
 * which exists below the width's maximum only (at 64 bits it would wrap to
 * 0, and x u> max is never true), must fit an imm32 and must not stall the
 * decoder where c does (x86_tuning_immediate_stalls: 127 + 1 leaves imm8). */
static int64_t compare_immediate(const x86_gas_t *gas, int size, int64_t imm, anvil_mir_opcode_t *op)
{
    imm = size == 1 ? (int8_t)imm : size == 2 ? (int16_t)imm : imm;
    if (!reads_carry_and_zero(*op))
        return imm;
    uint64_t mask = anvil_opt_width_mask(8 * (unsigned)size), value = (uint64_t)imm & mask, next = value + 1;
    if (next == 1) {
        *op = *op == ANVIL_MIR_OP_CMP_UGT ? ANVIL_MIR_OP_CMP_NE : ANVIL_MIR_OP_CMP_EQ;
        return imm;
    }
    int64_t shown = size == 8 ? (int64_t)next : size == 4 ? (int32_t)next : size == 2 ? (int16_t)next : (int8_t)next;
    unsigned lcp = gas->length_changing_prefixes;
    if (value == mask || !anvil_mir_isel_fits_int32(shown) ||
        (x86_tuning_immediate_stalls(lcp, size, shown, false) && !x86_tuning_immediate_stalls(lcp, size, imm, false)))
        return imm;
    *op = *op == ANVIL_MIR_OP_CMP_UGT ? ANVIL_MIR_OP_CMP_UGE : ANVIL_MIR_OP_CMP_ULT;
    return shown;
}

/* Whether a `bytes`-wide compare `op` takes the constant `imm` as its
 * immediate (else from a register): unless the immediate it prints
 * stalls the decoder. */
static bool compare_takes_immediate(const x86_gas_t *gas, int bytes, anvil_mir_opcode_t op, int64_t imm)
{
    return !x86_tuning_immediate_stalls(gas->length_changing_prefixes, bytes, compare_immediate(gas, bytes, imm, &op), false);
}

/* Whether the integer operation `op` takes its constant left operand as
 * the immediate (c OP x printed as x OP c), given whether its right
 * operand is in place (`right_in_place`: an immediate, in no register):
 * only an operation that commutes, and never both operands, so
 * x & 0xffffffff, whose 64-bit mask is no imm32, reads x from a register.
 * The isel's choice (x86_gas_use_takes_immediate), the printer
 * (x86_gas_emit_gpr_arith) and the flag-keeping prediction
 * (arith_operands) all follow it. */
static bool left_constant_is_immediate(anvil_mir_opcode_t op, bool right_in_place)
{
    switch (op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        return !right_in_place;
    default:
        return false;
    }
}

/* Mirrors the binary-operation, compare and select printers. */
bool x86_gas_use_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const x86_gas_t *gas = ctx;
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(gas->mir, info->def) : NULL;
    bool fits = narrow_operand(gas->mir, gas->wraps_imm32, anvil_mir_get_instr_use(gas->mir, index, use)) || anvil_mir_isel_fits_int32(value);
    int64_t other;
    /* x & 0xffffffff on 64 bits: movl (x86_gas_emit_gpr_arith). */
    if (info->op == ANVIL_MIR_OP_AND && use == 1 && value == UINT32_MAX && def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits == 64)
        return true;
    /* A stored integer, or one passed on the stack: mov $imm, mem (64-bit:
     * a sign-extended imm32). */
    if ((info->op == ANVIL_MIR_OP_STORE || info->op == ANVIL_MIR_OP_CALL_STACK_ARG) && use == 0 && !info->byte_reversed) {
        const anvil_mir_vreg_info_t *stored = anvil_mir_get_vreg_info(gas->mir, anvil_mir_get_instr_use(gas->mir, index, 0));
        if (!stored || stored->reg_class != ANVIL_MIR_REG_GPR || stored->size_bits > gas->pointer_bytes * 8 || (stored->size_bits > 32 && !fits))
            return false;
        int bytes = anvil_mir_size_bytes(stored->size_bits);
        if (info->op == ANVIL_MIR_OP_CALL_STACK_ARG && bytes < gas->min_gpr_move)
            bytes = gas->min_gpr_move;
        return !x86_tuning_immediate_stalls(gas->length_changing_prefixes, bytes, value,
                                            info->op == ANVIL_MIR_OP_CALL_STACK_ARG || info->memory_update == ANVIL_MIR_OP_INVALID);
    }
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || !fits)
        return false;
    /* One constant arm of a select: mov $imm into the destination. */
    if (info->op == ANVIL_MIR_OP_SELECT)
        return info->num_uses == 3 && (use == 1 || use == 2) && !x86_gas_known_imm(gas, anvil_mir_get_instr_use(gas->mir, index, 3 - use), &other) &&
               select_takes_constant(gas->mir, index, info, use);
    if (info->num_uses != 2)
        return false;
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        /* The right operand when constant, else a constant left one
         * (left_constant_is_immediate). */
        return use == 1 || left_constant_is_immediate(info->op, anvil_mir_isel_constant(&gas->isel, anvil_mir_get_instr_use(gas->mir, index, 1), &other) &&
                                                                    x86_gas_use_takes_immediate(ctx, index, info, 1, other));
    case ANVIL_MIR_OP_SUB:
        /* The right operand when constant, else a zero left one (neg). */
        return use == 1 || (value == 0 && !x86_gas_known_imm(gas, anvil_mir_get_instr_use(gas->mir, index, 1), &other));
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return use == 1;
    case ANVIL_MIR_OP_SCALAR:
        return info->ir_op == ANVIL_OP_ROTL && use == 1;
    default:
        if (anvil_mir_op_is_compare(info->op)) {
            const anvil_mir_vreg_info_t *lhs = anvil_mir_get_vreg_info(gas->mir, anvil_mir_get_instr_use(gas->mir, index, 0));
            return use == 1 && lhs && lhs->reg_class == ANVIL_MIR_REG_GPR &&
                   compare_takes_immediate(gas, anvil_mir_size_bytes(lhs->size_bits), info->op, value);
        }
        return false;
    }
}

bool x86_gas_memory_operand(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, size_t base_use, char *out, size_t out_len)
{
    anvil_mir_vreg_t base = anvil_mir_get_instr_use(gas->mir, index, base_use);
    anvil_mir_vreg_t index_vreg = info->index_scale ? anvil_mir_get_instr_use(gas->mir, index, base_use + 1) : ANVIL_MIR_NO_VREG;
    if (base == ANVIL_MIR_NO_VREG || (info->index_scale && index_vreg == ANVIL_MIR_NO_VREG)) {
        gas->failed = true;
        return false;
    }
    int64_t imm = info->has_imm ? info->imm : 0, offset;
    const char *symbol;
    int slot;
    char disp[300] = "";
    bool in_place = !anvil_mir_isel_materialize(&gas->isel, base);
    bool absolute = in_place && anvil_mir_isel_symbol(&gas->isel, base, &symbol, &offset);
    bool frame = in_place && !absolute && anvil_mir_isel_frame_address(&gas->isel, base, &slot, &offset);
    const char *prefix = absolute ? x86_gas_symbol_ref_prefix(gas, symbol) : "";
    if (frame && (slot < 0 || (size_t)slot >= gas->num_frame_slot_offsets)) {
        gas->failed = true;
        return false;
    }
    char addend[ANVIL_ASM_ADDEND_SIZE];
    if (absolute)
        snprintf(disp, sizeof(disp), "%s%s%s", prefix, symbol, anvil_asm_addend(addend, imm + offset));
    else if (frame)
        snprintf(disp, sizeof(disp), "%lld", (long long)(imm + offset + slot_displacement(gas, slot)));
    else if (imm)
        snprintf(disp, sizeof(disp), "%lld", (long long)imm);
    /* A symbol relative to the instruction, a frame slot relative to the
     * frame register. */
    const char *base_name = frame ? slot_register(gas, slot) : absolute ? (gas->symbol_operands == X86_GAS_SYMBOL_PC_RELATIVE ? "rip" : NULL)
                                                              : x86_gas_gpr(x86_gas_phys_of(gas, base), gas->pointer_bytes);
    if (info->index_scale)
        snprintf(out, out_len, "%s(%s%s,%%%s,%u)", disp, base_name ? "%" : "", base_name ? base_name : "",
                 x86_gas_gpr(x86_gas_phys_of(gas, index_vreg), gas->pointer_bytes), info->index_scale);
    else if (base_name)
        snprintf(out, out_len, "%s(%%%s)", disp, base_name);
    else
        snprintf(out, out_len, "%s", disp);
    return !gas->failed;
}

/* INCOMING_STACK_ARG `info`'s stack slot as a memory operand. */
static const char *incoming_slot(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    return x86_gas_frame(gas, gas->incoming_base + (int)info->imm);
}

/* Whether a pending fold already prints instruction `index` its own way. */
static bool x86_gas_claimed(const x86_gas_t *gas, size_t index)
{
    if (index == SIZE_MAX)
        return false;
    size_t pending[] = {gas->fold_target, gas->test_at, gas->complement_at, gas->scaled_add, gas->fold_extension};
    for (size_t p = 0; p < sizeof(pending) / sizeof(pending[0]); p++)
        if (pending[p] == index)
            return true;
    return anvil_mir_isel_carry_claims(&gas->carry, index);
}

static bool fold_into(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, size_t reader)
{
    if (x86_gas_claimed(gas, reader))
        return false;
    if (info->op == ANVIL_MIR_OP_INCOMING_STACK_ARG)
        snprintf(gas->fold_address, sizeof(gas->fold_address), "%s", incoming_slot(gas, info));
    else if (!x86_gas_memory_operand(gas, index, info, 0, gas->fold_address, sizeof(gas->fold_address)))
        return false;
    gas->fold_target = reader;
    gas->fold_load = index;
    return true;
}

const char *x86_gas_take_fold(x86_gas_t *gas, size_t index, anvil_mir_vreg_t *loaded)
{
    anvil_mir_instr_info_t load;
    if (index != gas->fold_target)
        return NULL;
    gas->fold_target = SIZE_MAX;
    if (!anvil_mir_get_instr_info(gas->mir, gas->fold_load, &load)) {
        gas->failed = true;
        return NULL;
    }
    *loaded = load.def;
    return gas->fold_address;
}

/* The compare the load at `index` reaches through its extension
 * (anvil_mir_isel_storage_compare_reader, *extension) against a constant
 * the storage compares alike at its own `bits`
 * (anvil_mir_isel_storage_compare: *storage under *storage_op), at most a
 * register wide.  SIZE_MAX when there is none. */
static size_t storage_compare(x86_gas_t *gas, size_t index, unsigned bits, size_t *extension, int64_t *storage, anvil_mir_opcode_t *storage_op)
{
    anvil_mir_instr_info_t widened, compare_info;
    anvil_mir_vreg_t compared;
    int64_t value;
    size_t compare = anvil_mir_isel_storage_compare_reader(gas->mir, &gas->isel, index, extension, &compared);
    if (compare == SIZE_MAX || *extension == SIZE_MAX || !anvil_mir_get_instr_info(gas->mir, *extension, &widened) ||
        !anvil_mir_get_instr_info(gas->mir, compare, &compare_info))
        return SIZE_MAX;
    const anvil_mir_vreg_info_t *wide = anvil_mir_get_vreg_info(gas->mir, widened.def);
    if (!wide || wide->size_bits > gas->pointer_bytes * 8 || !x86_gas_known_imm(gas, compared, &value) ||
        !anvil_mir_isel_storage_compare(bits, widened.op, compare_info.op, wide->size_bits, value, storage, storage_op))
        return SIZE_MAX;
    return compare_takes_immediate(gas, anvil_mir_size_bytes(bits), *storage_op, *storage) ? compare : SIZE_MAX;
}

/* Whether the FMA at `reader` (`next`) reading `loaded` from memory writes
 * a register one of its other operands is in: the 132, 213 or 231 form
 * then needs no copy (x86_sse_vector.c), which loading into the
 * destination would not need either. */
static bool fma_takes_memory(const x86_gas_t *gas, size_t reader, const anvil_mir_instr_info_t *next, anvil_mir_vreg_t loaded)
{
    const anvil_regalloc_assignment_t *dst = anvil_mir_get_assignment(gas->mir, next->def);
    for (size_t use = 0; dst && !dst->spilled && use < next->num_uses; use++) {
        anvil_mir_vreg_t operand = anvil_mir_get_instr_use(gas->mir, reader, use);
        const anvil_regalloc_assignment_t *held = operand == loaded ? NULL : anvil_mir_get_assignment(gas->mir, operand);
        if (held && !held->spilled && held->phys_reg == dst->phys_reg)
            return true;
    }
    return false;
}

/* A vector load read by the shared SSE printer as a memory operand
 * (x86_sse_memory_operand), on i386 too: at any address in a VEX form, in
 * a legacy one only where the access states the alignment of its bytes
 * (an access aligned to its elements alone would fault). */
static bool fold_vector_load(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info)
{
    anvil_mir_instr_info_t next;
    if (!gas->vex && info->memory_access.alignment < (size_t)anvil_mir_size_bytes(def_info->size_bits))
        return false;
    size_t reader = anvil_mir_isel_fold_reader(gas->mir, &gas->isel, index, ANVIL_MIR_ISEL_FOLD_WINDOW, true);
    if (reader == SIZE_MAX || reader == gas->scaled_add || !anvil_mir_get_instr_info(gas->mir, reader, &next) ||
        next.op != ANVIL_MIR_OP_VECTOR)
        return false;
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(x86_sse_isa, x86_sse_isa_count, gas->mir, reader, &next, anvil_mir_func_cpu_features(gas->mir));
    if (next.ir_op == ANVIL_OP_FMA && !fma_takes_memory(gas, reader, &next, info->def))
        return false;
    for (size_t use = 0; use < next.num_uses; use++) {
        if (anvil_mir_get_instr_use(gas->mir, reader, use) == info->def)
            return x86_sse_memory_operand(isa, &next, use) && fold_into(gas, index, info, reader);
    }
    return false;
}

bool x86_gas_fold_load(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info)
{
    bool fpr = def_info->reg_class == ANVIL_MIR_REG_FPR;
    /* One fold at a time: a pending one keeps its operand. */
    if (gas->fold_target != SIZE_MAX || info->memory_access.is_volatile || info->byte_reversed || gas->isel.use_count[info->def] != 1)
        return false;
    if (fpr && def_info->size_bits > 64)
        return fold_vector_load(gas, index, info, def_info);
    if ((fpr && !gas->fp_memory_operands) || (!fpr && def_info->reg_class != ANVIL_MIR_REG_GPR) || (!fpr && def_info->size_bits > gas->pointer_bytes * 8))
        return false;
    /* The reader, a few instructions on in the block: nothing between may
     * write memory or the address's registers. */
    anvil_mir_instr_info_t next;
    size_t reader = anvil_mir_isel_fold_reader(gas->mir, &gas->isel, index, ANVIL_MIR_ISEL_FOLD_WINDOW, true);
    if (reader == SIZE_MAX || reader == gas->scaled_add || !anvil_mir_get_instr_info(gas->mir, reader, &next))
        return false;
    /* An integer compare of the load's width with a register, either side
     * (narrow loads too: the compare reads just their bytes); a byte
     * compare's register is a byte register.  With an immediate, the load
     * on the left: `cmp $imm, mem` does not fuse with the branch after it,
     * but it takes as many micro-ops as a load and a fused `test`/`cmp`,
     * one instruction less and no register. */
    bool load_is_lhs;
    anvil_mir_vreg_t compared;
    int64_t imm;
    if (!fpr && anvil_mir_isel_compare_reads(gas->mir, reader, info->def, def_info->size_bits, &load_is_lhs, &compared)) {
        if (x86_gas_known_imm(gas, compared, &imm) && compare_takes_immediate(gas, anvil_mir_size_bytes(def_info->size_bits), next.op, imm))
            return load_is_lhs && fold_into(gas, index, info, reader);
        int phys = x86_gas_phys_of(gas, compared);
        if (gas->failed || (def_info->size_bits == 8 && gas->has_byte && !gas->has_byte(phys)))
            return false;
        return fold_into(gas, index, info, reader);
    }
    /* An extension read only by a compare with a constant the storage
     * compares alike: the compare reads the storage at its own width
     * (`zext(load u8) u> 200` is `cmpb $-55, mem` and `setae`), and
     * the extension prints nothing. */
    int64_t storage;
    anvil_mir_opcode_t storage_op;
    size_t extension, compare = fpr ? SIZE_MAX : storage_compare(gas, index, def_info->size_bits, &extension, &storage, &storage_op);
    if (compare != SIZE_MAX) {
        if (!fold_into(gas, index, info, compare))
            return false;
        gas->fold_extension = extension;
        gas->fold_storage = storage;
        gas->fold_storage_op = storage_op;
        return true;
    }
    /* An extension of the loaded value: movs/movz from memory; a scalar
     * FMA reads it from memory in any position (x86_sse_vector.c). */
    if ((!fpr && (next.op == ANVIL_MIR_OP_SEXT || next.op == ANVIL_MIR_OP_ZEXT)) ||
        (fpr && next.op == ANVIL_MIR_OP_SCALAR && next.ir_op == ANVIL_OP_FMA && fma_takes_memory(gas, reader, &next, info->def)))
        return fold_into(gas, index, info, reader);
    /* An operation reading it from memory, whose other operand is no
     * immediate. */
    anvil_mir_vreg_t other;
    if (def_info->size_bits < 32 || anvil_mir_isel_load_operand(gas->mir, &gas->isel, index, &other) != reader || (!fpr && x86_gas_known_imm(gas, other, &imm)))
        return false;
    return fold_into(gas, index, info, reader);
}

/* A general register loaded from `mem`: narrow integers extended to 32
 * bits. */
static void emit_gpr_load(x86_gas_t *gas, const char *mem, const anvil_mir_vreg_info_t *info, int phys)
{
    int bytes = anvil_mir_size_bytes(info->size_bits);
    const char *op = bytes == 1 ? (info->is_signed ? "movsbl" : "movzbl") : bytes == 2 ? (info->is_signed ? "movswl" : "movzwl") : NULL;
    if (op)
        anvil_strbuf_appendf(&gas->code, "\t%s %s, %%%s\n", op, mem, x86_gas_gpr(phys, X86_GAS_OPERATION_BYTES));
    else
        anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", x86_gas_size_suffix(bytes), mem, x86_gas_gpr(phys, bytes));
}

/* movbe between a register and memory (`load`: into the register). */
static bool emit_reversed_access(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int phys, int bytes, const char *address, bool load)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(gas->scalar_isa, gas->scalar_isa_count, gas->mir, index, info, anvil_mir_func_cpu_features(gas->mir));
    if (!isa || gas->failed)
        return false;
    if (load)
        anvil_strbuf_appendf(&gas->code, "\t%s %s, %%%s\n", isa->mnemonic, address, x86_gas_gpr(phys, bytes));
    else
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s, %s\n", isa->mnemonic, x86_gas_gpr(phys, bytes), address);
    return true;
}

void x86_gas_emit_load(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    char address[sizeof(gas->fold_address)];
    if (!def_info) {
        gas->failed = true;
        return;
    }
    int def = x86_gas_phys_of(gas, info->def);
    if (gas->failed || x86_gas_fold_load(gas, index, info, def_info) || !x86_gas_memory_operand(gas, index, info, 0, address, sizeof(address)))
        return;
    if (info->byte_reversed) {
        gas->failed |= !emit_reversed_access(gas, index, info, def, anvil_mir_size_bytes(def_info->size_bits), address, true);
        return;
    }
    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_load(gas, info->def, address);
        return;
    }
    emit_gpr_load(gas, address, def_info, def);
}

/* The two-operand integer instruction of `op` (NULL: none). */
static const char *integer_mnemonic(anvil_mir_opcode_t op)
{
    switch (op) {
    case ANVIL_MIR_OP_ADD:
        return "add";
    case ANVIL_MIR_OP_SUB:
        return "sub";
    case ANVIL_MIR_OP_MUL:
        return "imul";
    case ANVIL_MIR_OP_AND:
        return "and";
    case ANVIL_MIR_OP_OR:
        return "or";
    case ANVIL_MIR_OP_XOR:
        return "xor";
    default:
        return NULL;
    }
}

void x86_gas_emit_store(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *value_info = value == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, value);
    char address[sizeof(gas->fold_address)];
    if (!value_info || gas->failed || !x86_gas_memory_operand(gas, index, info, 1, address, sizeof(address))) {
        gas->failed = true;
        return;
    }
    if (value_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_store(gas, value, address);
        return;
    }
    int bytes = anvil_mir_size_bytes(value_info->size_bits);
    if (info->byte_reversed) {
        gas->failed |= !emit_reversed_access(gas, index, info, x86_gas_phys_of(gas, value), bytes, address, false);
        return;
    }
    /* A memory update (anvil_mir_fold_memory_updates): the operation with
     * memory as its destination, `add $1, mem` or `xor %r, mem`. */
    const char *mnemonic = info->memory_update == ANVIL_MIR_OP_INVALID ? "mov" : integer_mnemonic(info->memory_update);
    if (!mnemonic) {
        gas->failed = true;
        return;
    }
    int64_t imm;
    if (anvil_mir_isel_constant(&gas->isel, value, &imm) && x86_gas_use_takes_immediate(gas, index, info, 0, imm)) {
        long long shown = bytes == 1 ? (long long)(uint8_t)imm : bytes == 2 ? (long long)(uint16_t)imm : bytes == 4 ? (long long)(uint32_t)imm : (long long)imm;
        anvil_strbuf_appendf(&gas->code, "\t%s%s $%lld, %s\n", mnemonic, x86_gas_size_suffix(bytes), shown, address);
        return;
    }
    int src = x86_gas_phys_of(gas, value);
    if (gas->failed || (bytes == 1 && gas->has_byte && !gas->has_byte(src))) {
        gas->failed = true;
        return;
    }
    anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s, %s\n", mnemonic, x86_gas_size_suffix(bytes), x86_gas_gpr(src, bytes), address);
}

const char *x86_gas_literal(x86_gas_t *gas, uint64_t low, uint64_t high, unsigned size)
{
    const char *label = anvil_gnu_literal(&gas->literals, gas->format, anvil_mir_func_name(gas->mir), low, high, size);
    if (!label)
        gas->failed = true;
    return label;
}

const char *x86_gas_sign_mask(x86_gas_t *gas, bool negate, bool single)
{
    uint64_t sign = anvil_opt_sign_bit(single ? 32 : 64);
    return negate ? x86_gas_literal(gas, sign, 0, 16) : x86_gas_literal(gas, ~sign, ~UINT64_C(0), 16);
}

void x86_gas_emit_literals(x86_gas_t *gas)
{
    if (gas->literals.count && !anvil_gnu_literal_pool_emit(&gas->code, &gas->literals, gas->format, anvil_mir_func_name(gas->mir)))
        gas->failed = true;
    anvil_gnu_literal_pool_destroy(&gas->literals);
}

bool x86_gas_takes_address(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset, uint32_t address_align)
{
    const x86_gas_t *gas = ctx;
    (void)index;
    (void)address_align;
    bool base = use == anvil_mir_op_address_operand(info->op);
    if (!base || !anvil_mir_isel_fits_int32(offset))
        return false;
    if (!symbol)
        return true;
    return gas->symbol_operands == X86_GAS_SYMBOL_ABSOLUTE || (gas->symbol_operands == X86_GAS_SYMBOL_PC_RELATIVE && !info->index_scale);
}

static bool x86_gas_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                     const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info);
/* Whether the ADD, SUB or MUL `info` prints as lea, which keeps the flags,
 * into `dst` (the right operand the constant `imm` when `b_imm`): a
 * constant added into another register, x * (2^k + 1) (*shift: k), two
 * registers added into a third; not the add or subtract of a carry chain
 * (`carries`), whose carry the chain reads. */
static bool arith_lea(const anvil_mir_instr_info_t *info, int dst, int a, int b, bool b_imm, int64_t imm, int width, bool carries, unsigned *shift)
{
    if (carries)
        return false;
    if (b_imm && info->op == ANVIL_MIR_OP_MUL)
        return anvil_mir_isel_mul_form(imm, (unsigned)width * 8, shift) == ANVIL_MIR_MUL_SHIFT_ADD &&
               x86_address_mode(NULL, 1u << *shift, 0, 0, ANVIL_MIR_INDEX_PLAIN);
    if (b_imm)
        return dst != a && (info->op == ANVIL_MIR_OP_ADD || (info->op == ANVIL_MIR_OP_SUB && imm != INT32_MIN));
    return info->op == ANVIL_MIR_OP_ADD && dst != a && dst != b;
}

/* The operands of the GPR binary operation at `index` as
 * x86_gas_emit_gpr_arith reads them: a constant on the right (*imm) when
 * the right one is, or the left one is and left_constant_is_immediate. */
static bool arith_operands(const x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int *a, int *b, int64_t *imm)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    *a = anvil_mir_isel_register(gas->mir, lhs);
    *b = anvil_mir_isel_register(gas->mir, rhs);
    if (x86_gas_known_imm(gas, rhs, imm))
        return true;
    if (left_constant_is_immediate(info->op, anvil_mir_isel_in_place(&gas->isel, rhs)) && x86_gas_known_imm(gas, lhs, imm)) {
        *a = *b;
        return true;
    }
    return false;
}

/* After allocation (`gas`): an ADD, SUB or MUL x86_gas_emit_gpr_arith
 * prints as lea, no load or incoming stack argument folding into it
 * (anvil_mir_isel_reads_folded_load), nor
 * one a carry chain could start at (anvil_mir_isel_carry_chain: whether
 * the printer takes the chain is decided when it reaches it). */
static bool arith_keeps_flags(const x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || info->num_uses != 2 || index == gas->fold_target)
        return false;
    if (anvil_mir_isel_reads_folded_load(gas->mir, &gas->isel, index))
        return false;
    int size = anvil_mir_size_bytes(def->size_bits), width = x86_gas_operation_bytes(size), a, b;
    int64_t imm = 0;
    unsigned shift = 0;
    bool b_imm = arith_operands(gas, index, info, &a, &b, &imm);
    int dst = anvil_mir_isel_register(gas->mir, info->def);
    anvil_mir_isel_carry_t chain;
    bool carries = anvil_mir_isel_carry_chain(gas->mir, &gas->isel, index, &chain);
    return dst >= 0 && a >= 0 && (b_imm || b >= 0) && arith_lea(info, dst, a, b, b_imm, imm, width, carries, &shift);
}

bool x86_gas_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)mir;
    (void)index;
    return info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB || info->op == ANVIL_MIR_OP_AND || info->op == ANVIL_MIR_OP_OR ||
           info->op == ANVIL_MIR_OP_XOR;
}

/* anvil_mir_keeps_flags_fn: moves, loads (of incoming arguments too),
 * stores, frame addresses (lea), constants but a general register's zero
 * (xor), extensions (movz, movs), floating-point arithmetic (SSE and x87
 * leave EFLAGS; not NEG and FABS, which i386 position-independent code
 * computes on the stack), and after allocation (`user`: the printer) an
 * integer one printed as lea.  Not a symbol's address: i386
 * position-independent code adds the GOT's offset. */
bool x86_gas_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_moves_data(info->op))
        return true;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    bool fp = def && def->reg_class == ANVIL_MIR_REG_FPR;
    switch (info->op) {
    case ANVIL_MIR_OP_STORE:
        return info->memory_update == ANVIL_MIR_OP_INVALID;
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
    case ANVIL_MIR_OP_FRAME_ADDR:
        return true;
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_FDIV:
        return fp;
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
        return def && !fp;
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
        return fp || (user && arith_keeps_flags(user, index, info));
    case ANVIL_MIR_OP_MOV: {
        int64_t value = info->has_imm ? info->imm : 0;
        return def && (fp || (def->size_bits <= 32 ? (int32_t)value : value) != 0);
    }
    default:
        return false;
    }
}

void x86_gas_set_fp_temp(x86_gas_t *gas, int temp, const int *pool, int count)
{
    gas->fp_temp = temp;
    gas->fp_temp_allocatable = temp >= 0 && count > 0 && anvil_mir_isel_register_listed(pool, (size_t)count, temp);
}

bool x86_gas_mark_registerless(anvil_mir_func_t *mir, void (*mode)(x86_gas_t *gas, const void *user), const void *user)
{
    if (!anvil_mir_gather_flag_readers(mir, x86_gas_keeps_flags, NULL))
        return false;
    x86_gas_t probe;
    memset(&probe, 0, sizeof(probe));
    probe.mir = mir;
    probe.fp_temp = -1;
    probe.fp_select.select = SIZE_MAX;
    mode(&probe, user);
    x86_gas_init_cpu(&probe);
    return anvil_mir_isel_mark_registerless(mir, &probe.isel, x86_gas_use_takes_immediate, x86_gas_takes_address, x86_gas_load_zero_extends, x86_gas_extension_copies, &probe);
}

const char *x86_gas_symbol_ref_prefix(const x86_gas_t *gas, const char *symbol)
{
    return symbol && symbol[0] == '.' ? "" : gas->symbol_prefix;
}

/* The register shifts read a variable count from (CL), and those
 * division and high products leave their results in (AL/EAX/RAX,
 * DL/EDX/RDX). */
enum { X86_GAS_ACCUMULATOR_REG = 0, X86_GAS_COUNT_REG = 1, X86_GAS_DATA_REG = 2 };

int x86_gas_result_register(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, bool byte_division)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR)
        return -1;
    switch (info->op) {
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
        return X86_GAS_ACCUMULATOR_REG;
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return byte_division && def->size_bits <= 8 ? X86_GAS_ACCUMULATOR_REG : X86_GAS_DATA_REG;
    case ANVIL_MIR_OP_SCALAR:
        return info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH ? X86_GAS_DATA_REG : -1;
    default:
        return -1;
    }
}

bool x86_gas_annotate_count(anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, uint64_t gpr_scratch)
{
    bool shift = info->op == ANVIL_MIR_OP_SHL || info->op == ANVIL_MIR_OP_SHR || info->op == ANVIL_MIR_OP_SAR ||
                 (info->op == ANVIL_MIR_OP_SCALAR && info->ir_op == ANVIL_OP_ROTL);
    if (!shift || info->num_uses < 2 || !(gpr_scratch >> X86_GAS_COUNT_REG & 1))
        return true;
    return anvil_mir_set_instr_operand_reg(mir, index, 1, X86_GAS_COUNT_REG);
}

bool x86_gas_shift_count_in_cl(const anvil_mir_func_t *mir, const anvil_mir_vreg_info_t *def)
{
    return def->size_bits < 32 || !(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_X86_BMI2);
}

static bool emit_shift(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size, int width)
{
    /* A left shift's low bytes do not depend on the width it computes at
     * (the count is masked to 5 bits at 8 to 32 bits alike); a right shift
     * brings the upper bits down. */
    if (info->op == ANVIL_MIR_OP_SHL)
        size = width;
    const char *sh = info->op == ANVIL_MIR_OP_SHL ? "shl" : info->op == ANVIL_MIR_OP_SHR ? "shr" : "sar";
    const char *move = x86_gas_size_suffix(width), *suffix = x86_gas_size_suffix(size);
    const char *a = x86_gas_gpr(a_phys, width), *dst = x86_gas_gpr(dst_phys, width);
    int64_t count = 0;
    if (size == 1 && gas->has_byte && !gas->has_byte(dst_phys)) {
        gas->failed = true;
        return true;
    }
    if (x86_gas_known_imm(gas, anvil_mir_get_instr_use(gas->mir, index, 1), &count)) {
        if (dst_phys != a_phys)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", move, a, dst);
        anvil_strbuf_appendf(&gas->code, "\t%s%s $%d, %%%s\n", sh, suffix, (int)(count & (size == 8 ? 63 : 31)), x86_gas_gpr(dst_phys, size));
        return true;
    }
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (def_info && !x86_gas_shift_count_in_cl(gas->mir, def_info)) {
        anvil_strbuf_appendf(&gas->code, "\t%sx %%%s, %%%s, %%%s\n", sh, x86_gas_gpr(b_phys, size), x86_gas_gpr(a_phys, size), x86_gas_gpr(dst_phys, size));
        return true;
    }
    /* CL is the printer's temporary; dst may share b's register: b reaches
     * CL first (x86_gas_annotate_count lets b live there). */
    if (b_phys != X86_GAS_COUNT_REG)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", move, x86_gas_gpr(b_phys, width), x86_gas_gpr(X86_GAS_COUNT_REG, width));
    if (dst_phys != a_phys)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", move, a, dst);
    anvil_strbuf_appendf(&gas->code, "\t%s%s %%cl, %%%s\n", sh, suffix, x86_gas_gpr(dst_phys, size));
    return true;
}

/* Whether x86_gas_emit_gpr_arith prints a subtract as neg and add: its
 * result in the subtrahend's register, not the minuend's.  CF then tells
 * no borrow. */
static bool subtract_negates(x86_gas_t *gas, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    int64_t imm;
    if (info->op != ANVIL_MIR_OP_SUB || x86_gas_known_imm(gas, rhs, &imm) || (x86_gas_known_imm(gas, lhs, &imm) && imm == 0))
        return false;
    int dst = x86_gas_phys_of(gas, info->def);
    return dst != x86_gas_phys_of(gas, lhs) && dst == x86_gas_phys_of(gas, rhs);
}

/* The instructions after a scaling shift fold_scaled_index looks through
 * for its add. */
enum { SCALED_INDEX_WINDOW = 4 };

/* A shift left (or a multiply by a power of two) of a 32-bit or
 * pointer-wide value by a scale an index takes (2, 4, 8: x86_address_mode),
 * read only by an add shortly after with nothing writing its source between
 * (anvil_mir_isel_fold_reader): the add prints lea with the source as a
 * scaled index, the shift nothing. */
static bool fold_scaled_index(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info)
{
    unsigned bits = def_info->size_bits, shift = 0;
    int64_t count;
    if (gas->scaled_add != SIZE_MAX || def_info->reg_class != ANVIL_MIR_REG_GPR || (bits != 32 && bits != (unsigned)gas->pointer_bytes * 8) ||
        (info->op != ANVIL_MIR_OP_SHL && info->op != ANVIL_MIR_OP_MUL) || !x86_gas_known_imm(gas, anvil_mir_get_instr_use(gas->mir, index, 1), &count))
        return false;
    if (info->op == ANVIL_MIR_OP_SHL)
        shift = (unsigned)(count & (bits - 1));
    else if (anvil_mir_isel_mul_form(count, bits, &shift) != ANVIL_MIR_MUL_SHIFT)
        return false;
    /* A shift past the scales (1 << 32 would truncate to 0, no index to
     * x86_address_mode) folds nothing. */
    unsigned scale = shift < CHAR_BIT * sizeof(unsigned) ? 1u << shift : 0;
    if (scale < 2 || !x86_address_mode(NULL, scale, 0, 0, ANVIL_MIR_INDEX_PLAIN))
        return false;
    size_t reader = anvil_mir_isel_fold_reader(gas->mir, &gas->isel, index, SCALED_INDEX_WINDOW, false);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || reader == gas->fold_target || anvil_mir_isel_carry_claims(&gas->carry, reader) || anvil_mir_isel_reads_carry(gas->mir, &gas->isel, reader) ||
        !anvil_mir_get_instr_info(gas->mir, reader, &next) || next.op != ANVIL_MIR_OP_ADD || next.num_uses != 2)
        return false;
    const anvil_mir_vreg_info_t *sum = next.def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, next.def);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, reader, 0), rhs = anvil_mir_get_instr_use(gas->mir, reader, 1);
    int64_t displacement;
    anvil_mir_vreg_t other = lhs == info->def ? rhs : lhs;
    if (!sum || sum->reg_class != ANVIL_MIR_REG_GPR || sum->size_bits != bits || lhs == rhs ||
        (x86_gas_known_imm(gas, other, &displacement) && !x86_address_mode(NULL, scale, displacement, 0, ANVIL_MIR_INDEX_PLAIN)))
        return false;
    gas->scaled_add = reader;
    gas->scaled_value = info->def;
    gas->scaled_index = anvil_mir_get_instr_use(gas->mir, index, 0);
    gas->scale = scale;
    return true;
}

/* The add a shift folded into: lea of the other operand (a register, or a
 * constant as the displacement) plus the shift's source scaled. */
static bool emit_scaled_add(x86_gas_t *gas, size_t index, int dst_phys, int width)
{
    gas->scaled_add = SIZE_MAX;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    anvil_mir_vreg_t other = lhs == gas->scaled_value ? rhs : lhs;
    const char *scaled = x86_gas_gpr(x86_gas_phys_of(gas, gas->scaled_index), gas->pointer_bytes);
    const char *dst = x86_gas_gpr(dst_phys, width), *suffix = x86_gas_size_suffix(width);
    int64_t displacement;
    if (x86_gas_known_imm(gas, other, &displacement))
        anvil_strbuf_appendf(&gas->code, "\tlea%s %lld(,%%%s,%u), %%%s\n", suffix, (long long)displacement, scaled, gas->scale, dst);
    else
        anvil_strbuf_appendf(&gas->code, "\tlea%s (%%%s,%%%s,%u), %%%s\n", suffix, x86_gas_gpr(x86_gas_phys_of(gas, other), gas->pointer_bytes), scaled,
                             gas->scale, dst);
    return true;
}

bool x86_gas_emit_gpr_arith(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size)
{
    unsigned shift = 0;
    int width = x86_gas_operation_bytes(size), pointer = gas->pointer_bytes;
    if (info->op == ANVIL_MIR_OP_SHL || info->op == ANVIL_MIR_OP_SHR || info->op == ANVIL_MIR_OP_SAR)
        return gas->failed || emit_shift(gas, index, info, dst_phys, a_phys, b_phys, size, width);
    const char *mnemonic = integer_mnemonic(info->op);
    if (!mnemonic)
        return false;
    if (gas->failed)
        return true;
    if (index == gas->scaled_add)
        return emit_scaled_add(gas, index, dst_phys, width);
    const char *suffix = x86_gas_size_suffix(width);
    const char *a = x86_gas_gpr(a_phys, width), *b = x86_gas_gpr(b_phys, width), *dst = x86_gas_gpr(dst_phys, width);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    /* A carry chain's add or subtract (carry_accept): the add or
     * sub form, not lea, which sets no flags. */
    bool carries = gas->carry.active && gas->carry.source == index;
    int64_t imm = 0;
    bool b_imm = x86_gas_known_imm(gas, rhs, &imm);
    if (!b_imm && info->op == ANVIL_MIR_OP_SUB && x86_gas_known_imm(gas, lhs, &imm) && imm == 0) {
        /* 0 - x (x86_gas_use_takes_immediate): neg, whose CF is the borrow. */
        if (dst_phys != b_phys)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, b, dst);
        anvil_strbuf_appendf(&gas->code, "\tneg%s %%%s\n", suffix, dst);
        anvil_print_flags_set(&gas->flags, dst_phys, width);
        return true;
    }
    if (!b_imm && left_constant_is_immediate(info->op, anvil_mir_isel_in_place(&gas->isel, rhs)) && x86_gas_known_imm(gas, lhs, &imm)) {
        /* c OP x == x OP c. */
        b_imm = true;
        a_phys = b_phys;
        a = b;
    }
    /* x & 0xff, 0xffff or (64-bit) 0xffffffff, the last no imm32: one
     * zero-extending move, into any register (no flags, unlike and). */
    int64_t raw = 0;
    bool masked = info->op == ANVIL_MIR_OP_AND && anvil_mir_isel_constant(&gas->isel, rhs, &raw);
    uint64_t mask = (uint64_t)raw & anvil_opt_width_mask(8 * (unsigned)width);
    if (masked && (mask == 0xff || mask == 0xffff || (width == 8 && mask == UINT32_MAX)) && (mask != 0xff || !gas->has_byte || gas->has_byte(a_phys))) {
        const char *move = mask == 0xff ? "movzbl" : mask == 0xffff ? "movzwl" : "movl";
        int from = mask == 0xff ? 1 : mask == 0xffff ? 2 : 4;
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s, %%%s\n", move, x86_gas_gpr(a_phys, from), x86_gas_gpr(dst_phys, 4));
        return true;
    }
    if (b_imm) {
        anvil_mir_mul_form_t form = info->op == ANVIL_MIR_OP_MUL ? anvil_mir_isel_mul_form(imm, (unsigned)width * 8, &shift) : ANVIL_MIR_MUL_MULTIPLY;
        bool lea = arith_lea(info, dst_phys, a_phys, b_phys, true, imm, width, carries, &shift);
        if (form == ANVIL_MIR_MUL_SHIFT) {
            if (dst_phys != a_phys)
                anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, a, dst);
            if (shift != 0)
                anvil_strbuf_appendf(&gas->code, "\tshl%s $%u, %%%s\n", suffix, shift, dst);
        } else if (lea && info->op == ANVIL_MIR_OP_MUL) {
            /* x * (2^k + 1): x + x * 2^k, one lea for scales 2, 4, 8. */
            anvil_strbuf_appendf(&gas->code, "\tlea%s (%%%s,%%%s,%u), %%%s\n", suffix, x86_gas_gpr(a_phys, pointer), x86_gas_gpr(a_phys, pointer), 1u << shift, dst);
        } else if (info->op == ANVIL_MIR_OP_MUL) {
            anvil_strbuf_appendf(&gas->code, "\timul%s $%lld, %%%s, %%%s\n", suffix, (long long)imm, x86_gas_gpr(a_phys, width), dst);
        } else if (lea) {
            long long offset = info->op == ANVIL_MIR_OP_ADD ? (long long)imm : -(long long)imm;
            anvil_strbuf_appendf(&gas->code, "\tlea%s %lld(%%%s), %%%s\n", suffix, offset, x86_gas_gpr(a_phys, pointer), dst);
        } else {
            if (dst_phys != a_phys)
                anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, a, dst);
            anvil_strbuf_appendf(&gas->code, "\t%s%s $%lld, %%%s\n", mnemonic, suffix, (long long)imm, dst);
            anvil_print_flags_set(&gas->flags, dst_phys, width);
        }
        return true;
    }
    bool lea = arith_lea(info, dst_phys, a_phys, b_phys, false, 0, width, carries, &shift);
    if (dst_phys == a_phys)
        anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s, %%%s\n", mnemonic, suffix, b, dst);
    else if (lea)
        anvil_strbuf_appendf(&gas->code, "\tlea%s (%%%s,%%%s), %%%s\n", suffix, x86_gas_gpr(a_phys, pointer), x86_gas_gpr(b_phys, pointer), dst);
    else if (subtract_negates(gas, info, lhs, rhs))
        /* dst holds the subtrahend: a - b == -b + a. */
        anvil_strbuf_appendf(&gas->code, "\tneg%s %%%s\n\tadd%s %%%s, %%%s\n", suffix, dst, suffix, a, dst);
    else if (dst_phys != b_phys)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n\t%s%s %%%s, %%%s\n", suffix, a, dst, mnemonic, suffix, b, dst);
    else
        anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s, %%%s\n", mnemonic, suffix, a, dst);
    /* Every form but lea (and imul's) ends with the operation into dst,
     * which sets ZF from the result (and an add CF from its overflow). */
    if (!lea && info->op != ANVIL_MIR_OP_MUL)
        anvil_print_flags_set(&gas->flags, dst_phys, width);
    return true;
}

bool x86_gas_fuses(const x86_gas_t *gas, size_t index)
{
    return anvil_mir_isel_flag_readers(gas->mir, &gas->isel, index, x86_gas_keeps_flags, (void *)gas) != SIZE_MAX;
}

/* The boolean of the condition the flags hold, in 32 bits: setcc and its
 * zero extension; with two codes, 1 (0) where the first holds (its
 * inverse), else the second's setcc. */
static void emit_setcc(x86_gas_t *gas, size_t index, anvil_mir_cond_t cond, const char *dst8, const char *dst32)
{
    anvil_mir_cond_union_t decided;
    bool inverted = false;
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        anvil_strbuf_appendf(&gas->code, "\tmovl $%d, %%%s\n", anvil_mir_cond_always(cond), dst32);
        return;
    }
    if (!anvil_mir_cond_decide(&conditions, cond, &decided, &inverted)) {
        gas->failed = true;
        return;
    }
    if (decided.count == 1) {
        const anvil_mir_cond_code_t *code = inverted ? anvil_mir_cond_code_inverse(&conditions, decided.code[0], (anvil_mir_order_t)cond.order) : decided.code[0];
        if (!code) {
            gas->failed = true;
            return;
        }
        anvil_strbuf_appendf(&gas->code, "\tset%s %%%s\n\tmovzbl %%%s, %%%s\n", code->name, dst8, dst8, dst32);
        return;
    }
    const anvil_mir_cond_code_t *last = decided.code[1];
    if (inverted && !(last = anvil_mir_cond_code_inverse(&conditions, last, (anvil_mir_order_t)cond.order))) {
        gas->failed = true;
        return;
    }
    /* mov leaves the flags; setcc writes the low byte of a 0 or 1. */
    anvil_strbuf_appendf(&gas->code, "\tmovl $%d, %%%s\n", !inverted, dst32);
    emit_skip_branch(gas, decided.code[0], index);
    anvil_strbuf_appendf(&gas->code, "\tset%s %%%s\n", last->name, dst8);
    emit_skip_label(gas, index);
}

/* The flags of the compare at `index` hold `cond` for its readers; for
 * ZEXT readers its boolean is set from them too (setcc keeps them). */
static void fuse(x86_gas_t *gas, size_t index, anvil_mir_cond_t cond)
{
    gas->fused_last = anvil_mir_isel_flag_readers(gas->mir, &gas->isel, index, x86_gas_keeps_flags, gas);
    gas->fused = gas->fused_last != SIZE_MAX;
    gas->failed |= !gas->fused;
    gas->fused_cond = cond;
    size_t extension;
    anvil_mir_instr_info_t compare;
    if (!gas->fused || !anvil_mir_isel_flag_extensions(gas->mir, index, gas->fused_last, &extension) || !anvil_mir_get_instr_info(gas->mir, index, &compare))
        return;
    int phys = x86_gas_phys_of(gas, compare.def);
    if (!gas->failed && !byte_register(gas, phys))
        gas->failed = true;
    if (!gas->failed)
        emit_setcc(gas, index, cond, x86_gas_gpr(phys, 1), x86_gas_gpr(phys, 4));
}

/* An integer compare's flags (false when the compare needs no code of its
 * own: the flags of the value just computed tell already).  An unsigned
 * order whose condition would read CF and ZF compares the other way round
 * (*op: the order the flags then hold), or against c + 1 for a constant c:
 * x u> c is x u>= c + 1, for c below the width's maximum (c + 1 would wrap
 * to 0: x u<= max is always true, x u< 0 always false). */
static bool integer_compare(x86_gas_t *gas, size_t index, const anvil_mir_vreg_info_t *lhs_info, bool fuses, anvil_mir_opcode_t *op)
{
    bool swap = reads_carry_and_zero(*op);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    int size = anvil_mir_size_bytes(lhs_info->size_bits);
    const char *suffix = x86_gas_size_suffix(size);
    bool load_is_lhs;
    anvil_mir_vreg_t compared, loaded;
    int64_t imm = 0;
    /* The folded load is the memory operand; compared with a constant,
     * `cmp $imm, mem` (the load on the left, x86_gas_fold_load), through
     * its extension at the storage's width. */
    const char *memory = x86_gas_take_fold(gas, index, &loaded);
    bool through_extension = memory && gas->fold_extension != SIZE_MAX;
    if (through_extension) {
        const anvil_mir_vreg_info_t *stored = anvil_mir_get_vreg_info(gas->mir, loaded);
        gas->fold_extension = SIZE_MAX;
        if (!stored) {
            gas->failed = true;
            return true;
        }
        size = anvil_mir_size_bytes(stored->size_bits);
        suffix = x86_gas_size_suffix(size);
        imm = gas->fold_storage;
        *op = gas->fold_storage_op;
    } else if (memory) {
        if (!anvil_mir_isel_compare_reads(gas->mir, index, loaded, lhs_info->size_bits, &load_is_lhs, &compared)) {
            gas->failed = true;
            return true;
        }
        if (!load_is_lhs || !x86_gas_known_imm(gas, compared, &imm) || !compare_takes_immediate(gas, size, *op, imm)) {
            const char *other = x86_gas_gpr(x86_gas_phys_of(gas, compared), size);
            if (swap)
                *op = anvil_mir_isel_swapped_compare(*op);
            if (!gas->failed)
                emit_memory_compare(&gas->code, suffix, memory, load_is_lhs != swap, other);
            return true;
        }
    }
    int a_phys = x86_gas_phys_of(gas, lhs), b_phys = x86_gas_phys_of(gas, rhs);
    const char *a = x86_gas_gpr(a_phys, size);
    if (gas->failed || (size == 1 && !memory && !byte_register(gas, a_phys))) {
        gas->failed = true;
        return true;
    }
    if (through_extension || (x86_gas_known_imm(gas, rhs, &imm) && compare_takes_immediate(gas, size, *op, imm))) {
        imm = compare_immediate(gas, size, imm, op);
        /* == 0 or != 0 of the value just computed: its flags tell. */
        if (imm == 0 && fuses && !memory && (*op == ANVIL_MIR_OP_CMP_EQ || *op == ANVIL_MIR_OP_CMP_NE) &&
            anvil_print_flags_take(&gas->flags, &gas->code, a_phys, size))
            return false;
        /* test sets the flags of a compare with zero, in fewer bytes. */
        if (memory)
            anvil_strbuf_appendf(&gas->code, "\tcmp%s $%lld, %s\n", suffix, (long long)imm, memory);
        else if (imm == 0)
            anvil_strbuf_appendf(&gas->code, "\ttest%s %%%s, %%%s\n", suffix, a, a);
        else
            anvil_strbuf_appendf(&gas->code, "\tcmp%s $%lld, %%%s\n", suffix, (long long)imm, a);
        return true;
    }
    if (size == 1 && !byte_register(gas, b_phys)) {
        gas->failed = true;
        return true;
    }
    if (swap)
        *op = anvil_mir_isel_swapped_compare(*op);
    anvil_strbuf_appendf(&gas->code, "\tcmp%s %%%s, %%%s\n", suffix, swap ? a : x86_gas_gpr(b_phys, size), swap ? x86_gas_gpr(b_phys, size) : a);
    return true;
}

/* What prints a chain found at `source` (anvil_mir_isel_carry_next): an
 * add or sub (from a register, an immediate or a folded load) at a chain,
 * not computed wider than its value nor a subtract printed as neg and add
 * or an add printed as lea (fold_scaled_index);
 * cmp at a step's compare (emit_carry_flags).  adc and sbb read x
 * from an immediate or a register at least as wide as operations compute
 * at. */
static bool carry_accept(void *printer, anvil_mir_isel_carry_kind_t kind, size_t source, const anvil_mir_isel_carry_t *carry)
{
    x86_gas_t *gas = printer;
    anvil_mir_instr_info_t info;
    int64_t imm;
    const anvil_mir_vreg_info_t *incoming = anvil_mir_get_vreg_info(gas->mir, carry->incoming);
    /* A load folds into the source or the compare, which print it as a
     * memory operand; the step, which reads the carry, takes none. */
    if (!incoming || !(x86_gas_known_imm(gas, carry->incoming, &imm) || incoming->size_bits >= X86_GAS_OPERATION_BYTES * 8) ||
        (source != gas->fold_target && x86_gas_claimed(gas, source)) || (carry->compare != gas->fold_target && x86_gas_claimed(gas, carry->compare)) ||
        x86_gas_claimed(gas, carry->extension) || x86_gas_claimed(gas, carry->step) || !anvil_mir_get_instr_info(gas->mir, source, &info))
        return false;
    if (kind == ANVIL_MIR_CARRY_COMPARE)
        return (info.op == ANVIL_MIR_OP_CMP_ULT || info.op == ANVIL_MIR_OP_CMP_UGT) && !x86_gas_fuses(gas, source);
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(gas->mir, info.def);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, source, 0), rhs = anvil_mir_get_instr_use(gas->mir, source, 1);
    return def && def->reg_class == ANVIL_MIR_REG_GPR && anvil_mir_size_bytes(def->size_bits) >= X86_GAS_OPERATION_BYTES &&
           source != gas->scaled_add && (source == gas->fold_target || !subtract_negates(gas, &info, lhs, rhs)) && !gas->failed;
}

/* A step's compare: cmp, whose CF is the condition when the order it
 * holds is a u< b (integer_compare may hold another for a constant); the
 * condition as a value otherwise, the chain then printing as usual. */
static void emit_carry_flags(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *lhs_info = lhs == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, lhs);
    int dst_phys = info->def == ANVIL_MIR_NO_VREG ? -1 : x86_gas_phys_of(gas, info->def);
    if (!lhs_info || dst_phys < 0 || gas->failed) {
        gas->failed = true;
        return;
    }
    anvil_mir_instr_info_t compare = *info;
    integer_compare(gas, index, lhs_info, false, &compare.op);
    if (gas->failed || compare.op == ANVIL_MIR_OP_CMP_ULT)
        return;
    anvil_mir_isel_carry_drop(&gas->carry);
    emit_setcc(gas, index, anvil_mir_cond_of_compare(compare.op), x86_gas_gpr(dst_phys, 1), x86_gas_gpr(dst_phys, 4));
}

void x86_gas_emit_cmp(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    if (index == gas->test_at) {
        /* The test before it set the flags.  anvil_mir_isel_and_test found
         * these flag readers with the same facts and hook: fuse finds them
         * again. */
        gas->test_at = SIZE_MAX;
        fuse(gas, index, anvil_mir_cond_of_compare(info->op));
        return;
    }
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    const anvil_mir_vreg_info_t *lhs_info = lhs == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, lhs);
    if (!lhs_info || rhs == ANVIL_MIR_NO_VREG) {
        gas->failed = true;
        return;
    }
    if (x86_fp_select_plan(gas, index, info))
        return;
    int dst_phys = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    /* Booleans live in the byte registers (the allocator's narrow ones). */
    const char *dst8 = byte_register(gas, dst_phys) ? x86_gas_gpr(dst_phys, 1) : NULL;
    const char *dst32 = x86_gas_gpr(dst_phys, 4);
    bool fuses = x86_gas_fuses(gas, index);
    if (!dst8 && !fuses) {
        gas->failed = true;
        return;
    }
    if (lhs_info->reg_class == ANVIL_MIR_REG_FPR) {
        /* Operands exchanged where fewer codes then decide the condition
         * (a < b as b > a: CF is also set unordered). */
        anvil_mir_cond_t cond;
        if (!anvil_mir_cond_of_instr(gas->mir, index, info, &cond)) {
            gas->failed = true;
            return;
        }
        bool swap = anvil_mir_cond_prefers_swap(&conditions, cond);
        gas->fp_compare(gas, swap ? rhs : lhs, swap ? lhs : rhs);
        if (swap)
            cond = anvil_mir_cond_swapped(cond);
        if (fuses)
            fuse(gas, index, cond);
        else if (!gas->failed)
            emit_setcc(gas, index, cond, dst8, dst32);
        return;
    }
    anvil_mir_instr_info_t compare = *info;
    if (!integer_compare(gas, index, lhs_info, fuses, &compare.op) || fuses) {
        /* Consumed only by the branch or select right after it: the flags. */
        if (!gas->failed)
            fuse(gas, index, anvil_mir_cond_of_compare(compare.op));
        return;
    }
    if (gas->failed)
        return;
    emit_setcc(gas, index, anvil_mir_cond_of_compare(compare.op), dst8, dst32);
}

/* The instruction a load folded into: its other operand first, then the
 * operation from memory (an add's carry as add from registers leaves it). */
static void emit_folded_binary(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs,
                               const anvil_mir_vreg_info_t *def_info)
{
    anvil_mir_vreg_t loaded;
    if (!x86_gas_take_fold(gas, index, &loaded))
        return;
    anvil_mir_vreg_t other = rhs == loaded ? lhs : rhs;
    bool fpr = def_info->reg_class == ANVIL_MIR_REG_FPR;
    int size = anvil_mir_size_bytes(def_info->size_bits);
    int width = fpr ? size : x86_gas_operation_bytes(size);
    const char *op = fpr && info->op == ANVIL_MIR_OP_MUL ? "mul" : integer_mnemonic(info->op);
    if (!op)
        op = "div";
    const char *suffix = fpr ? (size <= 4 ? "ss" : "sd") : x86_gas_size_suffix(width);
    int dst_phys = x86_gas_phys_of(gas, info->def), keep_phys = x86_gas_phys_of(gas, other);
    if (gas->failed)
        return;
    if (fpr) {
        char mnemonic[8];
        snprintf(mnemonic, sizeof(mnemonic), "%s%s", op, suffix);
        x86_gas_print3(gas, mnemonic, gas->fold_address, x86_gas_vector_operand(keep_phys, 16), x86_gas_vector_operand(dst_phys, 16));
        return;
    }
    const char *dst = x86_gas_gpr(dst_phys, width);
    if (dst_phys != keep_phys)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, x86_gas_gpr(keep_phys, width), dst);
    anvil_strbuf_appendf(&gas->code, "\t%s%s %s, %%%s\n", op, suffix, gas->fold_address, dst);
    if (info->op != ANVIL_MIR_OP_MUL)
        anvil_print_flags_set(&gas->flags, dst_phys, width);
}

/* x & c tested against zero (anvil_mir_isel_and_test): test, which keeps
 * x and writes no register (a mask within a narrow value's own bits when
 * the test is wider; a sign-extended 32-bit immediate). */
static bool emit_and_as_test(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int a_phys, int size, int width)
{
    int64_t mask;
    if (info->op != ANVIL_MIR_OP_AND || gas->test_at != SIZE_MAX)
        return false;
    size_t reader = anvil_mir_isel_and_test(gas->mir, &gas->isel, index, x86_gas_keeps_flags, gas, &mask);
    if (reader == SIZE_MAX || x86_gas_claimed(gas, reader) || (size < width && ((uint64_t)mask >> (8 * size)) != 0) ||
        (width == 8 && !anvil_mir_isel_fits_int32(mask)))
        return false;
    if (width < 8)
        mask = (int32_t)mask;
    anvil_strbuf_appendf(&gas->code, "\ttest%s $%lld, %%%s\n", x86_gas_size_suffix(width), (long long)mask, x86_gas_gpr(a_phys, width));
    gas->test_at = reader;
    return true;
}

void x86_gas_emit_binary(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (lhs == ANVIL_MIR_NO_VREG || rhs == ANVIL_MIR_NO_VREG || !def_info) {
        gas->failed = true;
        return;
    }
    if (index == gas->fold_target) {
        emit_folded_binary(gas, index, info, lhs, rhs, def_info);
        return;
    }
    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_binary(gas, info->op, info->def, lhs, rhs);
        return;
    }
    int size = anvil_mir_size_bytes(def_info->size_bits);
    int width = x86_gas_operation_bytes(size);
    int dst_phys = x86_gas_phys_of(gas, info->def), a_phys = x86_gas_phys_of(gas, lhs), b_phys = x86_gas_phys_of(gas, rhs);
    if (gas->failed || emit_and_as_test(gas, index, info, a_phys, size, width) || fold_scaled_index(gas, index, info, def_info) ||
        x86_gas_emit_gpr_arith(gas, index, info, dst_phys, a_phys, b_phys, size))
        return;
    gas->gpr_divide(gas, index, info, dst_phys, a_phys, b_phys, size);
}

void x86_gas_emit_copy(x86_gas_t *gas, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = anvil_mir_get_vreg_info(gas->mir, dst), *src_info = anvil_mir_get_vreg_info(gas->mir, src);
    if (!dst_info || !src_info) {
        gas->failed = true;
        return;
    }
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR || src_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_copy(gas, dst, src);
        return;
    }
    int dst_phys = x86_gas_phys_of(gas, dst), src_phys = x86_gas_phys_of(gas, src);
    if (gas->failed || dst_phys == src_phys)
        return;
    int bytes = anvil_mir_size_bytes(dst_info->size_bits);
    bytes = x86_gas_operation_bytes(bytes);
    anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(bytes), x86_gas_gpr(src_phys, bytes), x86_gas_gpr(dst_phys, bytes));
}

void x86_gas_emit_mov(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (!def_info) {
        gas->failed = true;
        return;
    }
    if (!anvil_mir_isel_materialize(&gas->isel, info->def))
        return;
    int dst_phys = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    int64_t imm = info->has_imm ? info->imm : 0;
    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        gas->fp_constant(gas, info->def, (uint64_t)imm);
        return;
    }
    /* The shortest form: xor for zero (x86_gas_keeps_flags keeps no flags
     * across it), movl for a value of 32 bits or one that fits 32 unsigned
     * bits (it zero-extends), movq for a signed 32-bit immediate, movabsq
     * otherwise. */
    const char *dst32 = x86_gas_gpr(dst_phys, 4);
    if (def_info->size_bits <= 32)
        imm = (int32_t)imm;
    if (imm == 0)
        anvil_strbuf_appendf(&gas->code, "\txorl %%%s, %%%s\n", dst32, dst32);
    else if (def_info->size_bits <= 32 || (imm > 0 && imm <= (int64_t)UINT32_MAX))
        anvil_strbuf_appendf(&gas->code, "\tmovl $%lld, %%%s\n", (long long)imm, dst32);
    else if (imm >= INT32_MIN && imm < 0)
        anvil_strbuf_appendf(&gas->code, "\tmovq $%lld, %%%s\n", (long long)imm, x86_gas_gpr(dst_phys, 8));
    else
        anvil_strbuf_appendf(&gas->code, "\tmovabsq $%lld, %%%s\n", (long long)imm, x86_gas_gpr(dst_phys, 8));
}

void x86_gas_emit_unary(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    if (src == ANVIL_MIR_NO_VREG || !def_info) {
        gas->failed = true;
        return;
    }
    if (def_info->reg_class == ANVIL_MIR_REG_FPR && (info->op == ANVIL_MIR_OP_NEG || info->op == ANVIL_MIR_OP_FABS)) {
        gas->fp_unary(gas, info->op, info->def, src);
        return;
    }
    if (def_info->reg_class != ANVIL_MIR_REG_GPR || (info->op != ANVIL_MIR_OP_NEG && info->op != ANVIL_MIR_OP_NOT)) {
        gas->failed = true;
        return;
    }
    int bytes = anvil_mir_size_bytes(def_info->size_bits);
    bytes = x86_gas_operation_bytes(bytes);
    const char *suffix = x86_gas_size_suffix(bytes);
    int dst_phys = x86_gas_phys_of(gas, info->def), src_phys = x86_gas_phys_of(gas, src);
    const char *dst = x86_gas_gpr(dst_phys, bytes);
    if (gas->failed)
        return;
    if (src_phys != dst_phys)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, x86_gas_gpr(src_phys, bytes), dst);
    anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s\n", info->op == ANVIL_MIR_OP_NEG ? "neg" : "not", suffix, dst);
    /* neg sets ZF from its result; not leaves the flags. */
    if (info->op == ANVIL_MIR_OP_NEG)
        anvil_print_flags_set(&gas->flags, dst_phys, bytes);
}

static bool abs_by_cmov(const char *mnemonic)
{
    return strncmp(mnemonic, "cmovs", 5) == 0;
}

/* The sign-spread form always works in the scratch, the cmovs form only
 * where the result may take the operand's register: an operand read later
 * keeps its own, unless spill materialization reloads it into the
 * result's (x86_gas_emit_abs branches then). */
bool x86_gas_abs_scratch(const anvil_mir_func_t *mir, size_t index, const char *mnemonic)
{
    return !abs_by_cmov(mnemonic) || !anvil_mir_isel_read_later(mir, index, anvil_mir_get_instr_use(mir, index, 0));
}

void x86_gas_emit_abs(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const char *mnemonic, int scratch)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(gas->mir, index, 0);
    int bytes = info->imm == 64 ? 8 : 4, dst_phys = x86_gas_phys_of(gas, info->def), src_phys = x86_gas_phys_of(gas, src);
    const char *suffix = x86_gas_size_suffix(bytes), *dst = x86_gas_gpr(dst_phys, bytes), *value = x86_gas_gpr(src_phys, bytes);
    const char *temp = x86_gas_gpr(scratch, bytes);
    if (gas->failed || src == ANVIL_MIR_NO_VREG)
        return;
    if (abs_by_cmov(mnemonic)) {
        /* -x, or x where -x is negative (INT_MIN stays itself). */
        const char *kept = value;
        if (dst_phys == src_phys && !((info->scratch[ANVIL_MIR_REG_GPR] >> scratch) & 1)) {
            const char *function = anvil_mir_func_name(gas->mir);
            anvil_strbuf_appendf(&gas->code, "\ttest%s %%%s, %%%s\n\tjns %s%s_abs_%zu\n\tneg%s %%%s\n%s%s_abs_%zu:\n", suffix, dst, dst,
                                 gas->format->local_label_prefix, function, index, suffix, dst, gas->format->local_label_prefix, function, index);
            /* The skip path writes nothing, yet a narrower result counts as
             * zero-extended (anvil_mir_isel_writes_zero_extended): a 32-bit
             * move onto itself clears the upper half. */
            if (bytes < gas->pointer_bytes)
                anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, dst, dst);
            return;
        }
        if (dst_phys == src_phys) {
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, value, temp);
            kept = temp;
        } else {
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, value, dst);
        }
        anvil_strbuf_appendf(&gas->code, "\tneg%s %%%s\n\t%s %%%s, %%%s\n", suffix, dst, mnemonic, kept, dst);
        return;
    }
    /* (x ^ s) - s, s = x >> (width - 1) arithmetic. */
    anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n\t%s $%d, %%%s\n", suffix, value, temp, mnemonic, bytes * 8 - 1, temp);
    if (dst_phys != src_phys)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, value, dst);
    anvil_strbuf_appendf(&gas->code, "\txor%s %%%s, %%%s\n\tsub%s %%%s, %%%s\n", suffix, temp, dst, suffix, temp, dst);
}

/* With BMI1, a complement fold (anvil_mir_isel_complement) of an AND of
 * 32 or 64 bits with a complemented operand: the AND prints
 * `andn other, source, dst` (dst = ~source & other), setting the flags as
 * and does. */
static bool start_complement(x86_gas_t *gas, size_t index)
{
    anvil_mir_isel_complement_t found;
    anvil_mir_instr_info_t reader;
    if (!(anvil_mir_func_cpu_features(gas->mir) & ANVIL_FEATURE_X86_BMI1) || gas->complement_at != SIZE_MAX || x86_gas_claimed(gas, index) ||
        !anvil_mir_isel_complement(gas->mir, &gas->isel, index, &found) || found.result || found.logic != ANVIL_MIR_OP_AND)
        return false;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_instr_info(gas->mir, found.at, &reader) ? anvil_mir_get_vreg_info(gas->mir, reader.def) : NULL;
    if (!def || (def->size_bits != 32 && def->size_bits != 64) || def->size_bits > (unsigned)gas->pointer_bytes * 8 || x86_gas_claimed(gas, found.at))
        return false;
    gas->complement_at = found.at;
    gas->complement_source = found.operands[1];
    gas->complement_other = found.operands[0];
    return true;
}

static void emit_complement(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    gas->complement_at = SIZE_MAX;
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(gas->mir, info->def);
    int bytes = def ? (def->size_bits + 7) / 8 : 0, dst_phys = x86_gas_phys_of(gas, info->def);
    int source_phys = x86_gas_phys_of(gas, gas->complement_source), other_phys = x86_gas_phys_of(gas, gas->complement_other);
    if (!def || gas->failed) {
        gas->failed = true;
        return;
    }
    anvil_strbuf_appendf(&gas->code, "\tandn%s %%%s, %%%s, %%%s\n", x86_gas_size_suffix(bytes), x86_gas_gpr(other_phys, bytes),
                         x86_gas_gpr(source_phys, bytes), x86_gas_gpr(dst_phys, bytes));
    anvil_print_flags_set(&gas->flags, dst_phys, bytes);
}

/* How an extension of `src` prints: a copy of the whole register (one
 * register prints nothing), a 32-bit copy, `movl` (zeroing the upper half,
 * even in place), or `movs`/`movz`. */
typedef enum { X86_EXTEND_COPY, X86_EXTEND_COPY32, X86_EXTEND_MOVL, X86_EXTEND_MOVS, X86_EXTEND_MOVZ } x86_extend_form_t;

static x86_extend_form_t extend_form(const x86_gas_t *gas, const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info,
                                     int src_size, int dst_size, bool sign_extend)
{
    /* The whole register: a copy. */
    if (src_size == dst_size && dst_size >= gas->pointer_bytes)
        return X86_EXTEND_COPY;
    /* x86_gas_emit_load extends narrow integers to 32 bits (movs*l, movz*l
     * zero-extending to 64). */
    if (anvil_mir_isel_already_extended(facts, src, src_info, src_size, dst_size, sign_extend, X86_GAS_OPERATION_BYTES))
        return X86_EXTEND_COPY32;
    if (sign_extend)
        return src_size == dst_size ? X86_EXTEND_COPY : X86_EXTEND_MOVS;
    if (src_size < X86_GAS_OPERATION_BYTES)
        return X86_EXTEND_MOVZ;
    /* A 32-bit operation already zeroed the upper half (an omitted TRUNC or
     * COPY in the same register did not). */
    return anvil_mir_isel_writes_zero_extended(anvil_mir_isel_def_op(facts, src)) ? X86_EXTEND_COPY32 : X86_EXTEND_MOVL;
}

/* The operand and result widths an extension prints at. */
static void extend_sizes(const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info, int *src_size, int *dst_size)
{
    *src_size = anvil_mir_size_bytes(src_info->size_bits);
    *dst_size = anvil_mir_size_bytes(dst_info->size_bits);
    if (*dst_size < *src_size)
        *dst_size = *src_size;
    *dst_size = x86_gas_operation_bytes(*dst_size);
}

static bool x86_gas_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                     const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info)
{
    const x86_gas_t *gas = ctx;
    int src_size, dst_size;
    extend_sizes(src_info, dst_info, &src_size, &dst_size);
    x86_extend_form_t form = extend_form(gas, facts, src, src_info, src_size, dst_size, op == ANVIL_MIR_OP_SEXT);
    return form == X86_EXTEND_COPY || form == X86_EXTEND_COPY32 || anvil_mir_isel_extension_unobserved(gas->mir, facts, index);
}

void x86_gas_emit_gpr_extend(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, bool sign_extend)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *dst_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    const anvil_mir_vreg_info_t *src_info = src == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, src);
    int dst_phys = x86_gas_phys_of(gas, info->def), src_phys = x86_gas_phys_of(gas, src);
    if (!dst_info || !src_info || gas->failed || dst_info->reg_class != ANVIL_MIR_REG_GPR || src_info->reg_class != ANVIL_MIR_REG_GPR) {
        gas->failed = true;
        return;
    }
    int src_size, dst_size;
    extend_sizes(src_info, dst_info, &src_size, &dst_size);
    anvil_mir_vreg_t loaded;
    const char *memory = x86_gas_take_fold(gas, index, &loaded);
    if (memory) {
        /* The extension of a folded load: one extending load (a 32-bit
         * destination zero-extends to 64 bits; a 16-bit one is written
         * whole, its l form). */
        const char *op = src_size == dst_size ? x86_gas_size_suffix(dst_size) : !sign_extend ? (src_size == 1 ? "zbl" : src_size == 2 ? "zwl" : "l")
                       : src_size == 1 ? (dst_size <= 4 ? "sbl" : "sbq") : src_size == 2 ? (dst_size <= 4 ? "swl" : "swq") : "slq";
        int width = src_size == dst_size ? dst_size : !sign_extend || dst_size <= 4 ? 4 : dst_size;
        anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", op, memory, x86_gas_gpr(dst_phys, width));
        return;
    }
    /* x86 has no form shifting an extension; a shift past its bits reads
     * the source as well. */
    x86_extend_form_t form = anvil_mir_isel_extension_unobserved(gas->mir, &gas->isel, index) ? X86_EXTEND_COPY
                                                                                              : extend_form(gas, &gas->isel, src, src_info, src_size, dst_size, sign_extend);
    switch (form) {
    case X86_EXTEND_COPY:
        if (src_phys != dst_phys)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(dst_size), x86_gas_gpr(src_phys, dst_size), x86_gas_gpr(dst_phys, dst_size));
        return;
    case X86_EXTEND_COPY32:
        if (src_phys != dst_phys)
            anvil_strbuf_appendf(&gas->code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(src_phys, 4), x86_gas_gpr(dst_phys, 4));
        return;
    case X86_EXTEND_MOVL:
        anvil_strbuf_appendf(&gas->code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(src_phys, 4), x86_gas_gpr(dst_phys, 4));
        return;
    case X86_EXTEND_MOVS: {
        const char *suffix = src_size == 1 ? (dst_size <= 4 ? "bl" : "bq") : src_size == 2 ? (dst_size <= 4 ? "wl" : "wq") : "lq";
        if (src_size == 1 && gas->has_byte && !gas->has_byte(src_phys)) {
            gas->failed = true;
            return;
        }
        /* movs* writes 32 or 64 bits: a 16-bit result is the low half. */
        anvil_strbuf_appendf(&gas->code, "\tmovs%s %%%s, %%%s\n", suffix, x86_gas_gpr(src_phys, src_size), x86_gas_gpr(dst_phys, dst_size <= 4 ? 4 : dst_size));
        return;
    }
    case X86_EXTEND_MOVZ:
        if (src_size == 1 && gas->has_byte && !gas->has_byte(src_phys)) {
            gas->failed = true;
            return;
        }
        anvil_strbuf_appendf(&gas->code, "\tmovz%s %%%s, %%%s\n", src_size == 1 ? "bl" : "wl", x86_gas_gpr(src_phys, src_size), x86_gas_gpr(dst_phys, 4));
        return;
    }
}

/* An operand of adc or sbb: an immediate or a register. */
static void carry_operand(x86_gas_t *gas, anvil_mir_vreg_t vreg, int bytes, char *out, size_t size)
{
    int64_t imm;
    if (x86_gas_known_imm(gas, vreg, &imm))
        snprintf(out, size, "$%lld", (long long)imm);
    else
        snprintf(out, size, "%%%s", x86_gas_gpr(x86_gas_phys_of(gas, vreg), bytes));
}

/* The add (subtract) of a compare's carry, x + (a u< b) (x - (a u< b)),
 * and of y chained to it, into the chained instruction's register: mov
 * keeps the carry.  y in that register is added as x would be, or for
 * 0 - y - borrow negated after adc $0 (a pair's negation); a subtrahend
 * there otherwise, or a load folded into the chained instruction, leaves it
 * to print on its own. */
static void emit_add_carry(x86_gas_t *gas, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_isel_carry_t *carry = &gas->carry.carry;
    anvil_mir_vreg_t def = info->def, from = carry->incoming, addend = ANVIL_MIR_NO_VREG;
    int64_t imm;
    bool zero_from = x86_gas_known_imm(gas, from, &imm) && imm == 0, negate = false;
    anvil_mir_instr_info_t chained;
    if (carry->chained != SIZE_MAX && carry->chained != gas->fold_target && anvil_mir_get_instr_info(gas->mir, carry->chained, &chained)) {
        int to = x86_gas_phys_of(gas, chained.def);
        int y = x86_gas_known_imm(gas, carry->addend, &imm) ? -1 : x86_gas_phys_of(gas, carry->addend);
        bool taken = to != y || !carry->subtract || zero_from;
        if (taken) {
            def = chained.def;
            addend = to == y && !carry->subtract ? from : carry->addend;
            from = to == y && !carry->subtract ? carry->addend : from;
            negate = to == y && carry->subtract;
            anvil_mir_isel_carry_took_chained(&gas->carry);
        }
    }
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, def);
    int to = x86_gas_phys_of(gas, def);
    if (!def_info || gas->failed) {
        gas->failed = true;
        return;
    }
    int bytes = x86_gas_operation_bytes(anvil_mir_size_bytes(def_info->size_bits));
    const char *suffix = x86_gas_size_suffix(bytes), *reg = x86_gas_gpr(to, bytes);
    if (negate) {
        anvil_strbuf_appendf(&gas->code, "\tadc%s $0, %%%s\n\tneg%s %%%s\n", suffix, reg, suffix, reg);
        return;
    }
    char source[64], operand[64] = "$0";
    carry_operand(gas, from, bytes, source, sizeof(source));
    if (addend != ANVIL_MIR_NO_VREG)
        carry_operand(gas, addend, bytes, operand, sizeof(operand));
    if (gas->failed)
        return;
    if (strcmp(source + 1, reg) != 0)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %s, %%%s\n", suffix, source, reg);
    anvil_strbuf_appendf(&gas->code, "\t%s%s %s, %%%s\n", carry->subtract ? "sbb" : "adc", suffix, operand, reg);
}

static void emit_cond_branch(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_cond_t cond = reader_condition(gas, index);
    anvil_mir_branch_plan_t plan;
    if (gas->failed || !anvil_mir_cond_branch_plan(&conditions, cond, &gas->layout, gas->block, info->true_block, info->false_block, &plan)) {
        gas->failed = true;
        return;
    }
    for (size_t i = 0; i < plan.steps; i++)
        gas->failed |= !x86_gas_emit_jump_insn(&gas->code, gas->format->local_label_prefix, gas->mir, "j", plan.code[i]->name,
                                               anvil_mir_layout_target(&gas->layout, plan.target[i]));
    if (plan.jump != ANVIL_MIR_NO_BLOCK)
        gas->failed |= !x86_gas_emit_jump(&gas->code, gas->format->local_label_prefix, gas->mir, &gas->layout, gas->block, plan.jump);
}

void x86_gas_emit_instr(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    /* The extension a storage compare read (x86_gas_fold_load) prints nothing. */
    if (index == gas->fold_extension)
        return;
    if (!anvil_mir_isel_registerless_ok(gas->mir, &gas->isel, index, info)) {
        gas->failed = true;
        return;
    }
    switch (anvil_mir_isel_carry_next(&gas->carry, gas->mir, &gas->isel, index, carry_accept, gas)) {
    case ANVIL_MIR_CARRY_PRINT:
    case ANVIL_MIR_CARRY_SOURCE:
        break;
    case ANVIL_MIR_CARRY_NOTHING:
        return;
    case ANVIL_MIR_CARRY_FLAGS:
        emit_carry_flags(gas, index, info);
        return;
    case ANVIL_MIR_CARRY_STEP:
        emit_add_carry(gas, info);
        return;
    }
    if (index == gas->complement_at) {
        emit_complement(gas, info);
        return;
    }
    if (start_complement(gas, index))
        return;
    switch (info->op) {
    case ANVIL_MIR_OP_MOV:
        x86_gas_emit_mov(gas, info);
        break;
    case ANVIL_MIR_OP_COPY: {
        anvil_mir_vreg_t src = anvil_mir_get_instr_use(gas->mir, index, 0);
        if (src == ANVIL_MIR_NO_VREG)
            gas->failed = true;
        else
            x86_gas_emit_copy(gas, info->def, src);
        break;
    }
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
        x86_gas_emit_binary(gas, index, info);
        break;
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_FABS:
        x86_gas_emit_unary(gas, index, info);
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
        x86_gas_emit_cmp(gas, index, info);
        break;
    case ANVIL_MIR_OP_LOAD:
        x86_gas_emit_load(gas, index, info);
        break;
    case ANVIL_MIR_OP_STORE:
        x86_gas_emit_store(gas, index, info);
        break;
    case ANVIL_MIR_OP_FRAME_ADDR:
        x86_gas_emit_frame_addr(gas, info);
        break;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        x86_gas_emit_call_stack_arg(gas, index, info);
        break;
    case ANVIL_MIR_OP_BR:
        gas->failed |= !x86_gas_emit_jump(&gas->code, gas->format->local_label_prefix, gas->mir, &gas->layout, gas->block, info->true_block);
        break;
    case ANVIL_MIR_OP_SELECT:
        x86_gas_emit_select(gas, index, info);
        break;
    case ANVIL_MIR_OP_BR_COND:
        emit_cond_branch(gas, index, info);
        break;
    case ANVIL_MIR_OP_SPILL_LOAD:
        x86_gas_emit_spill_load(gas, info);
        break;
    case ANVIL_MIR_OP_SPILL_STORE:
        x86_gas_emit_spill_store(gas, index, info);
        break;
    case ANVIL_MIR_OP_STACK_SAVE:
    case ANVIL_MIR_OP_STACK_RESTORE:
        x86_gas_emit_stack_extent(gas, index, info);
        break;
    case ANVIL_MIR_OP_KEEPALIVE:
        break;
    default:
        if (!gas->target_instr(gas, index, info))
            gas->failed = true;
        break;
    }
}

void x86_gas_emit_incoming_stack_arg(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    int offset = 0;
    if (!info->has_imm || !x86_gas_incoming_offset(gas, info->imm, &offset) || !def_info) {
        gas->failed = true;
        return;
    }
    int def = x86_gas_phys_of(gas, info->def);
    if (gas->failed || x86_gas_fold_load(gas, index, info, def_info))
        return;
    char mem[32];
    snprintf(mem, sizeof(mem), "%s", x86_gas_frame(gas, offset));
    if (def_info->reg_class == ANVIL_MIR_REG_FPR)
        gas->fp_load(gas, info->def, mem);
    else
        emit_gpr_load(gas, mem, def_info, def);
}

void x86_gas_probe_label(x86_gas_t *gas, const char *before, size_t id, const char *role, const char *after)
{
    anvil_strbuf_appendf(&gas->code, "%s%s%s_probe_%zu_%s%s", before, gas->format->local_label_prefix, anvil_mir_func_name(gas->mir), id, role, after);
}

void x86_gas_emit_dyn_alloca(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t count = anvil_mir_get_instr_use(gas->mir, index, 0);
    if (!info->has_imm || info->imm <= 0 || info->num_uses != 1 || count == ANVIL_MIR_NO_VREG) {
        gas->failed = true;
        return;
    }
    int pointer = gas->pointer_bytes;
    const char *suffix = x86_gas_size_suffix(pointer), *scratch = x86_gas_gpr(gas->alloca_scratch, pointer);
    const char *count_reg = x86_gas_gpr(x86_gas_phys_of(gas, count), pointer);
    int dst = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    /* The scratch register is the instruction's clobber: the count is read
     * first. */
    if (info->imm != 1)
        anvil_strbuf_appendf(&gas->code, "\timul%s $%lld, %%%s, %%%s\n", suffix, (long long)info->imm, count_reg, scratch);
    else if (strcmp(count_reg, scratch) != 0)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, count_reg, scratch);
    anvil_strbuf_appendf(&gas->code, "\tadd%s $15, %%%s\n\tand%s $-16, %%%s\n", suffix, scratch, suffix, scratch);
    /* Relocate the outgoing area below each dynamic allocation; otherwise
     * CALL_STACK_ARG (and Win64 callee home stores) overwrite the buffer. */
    if (gas->outgoing_size)
        anvil_strbuf_appendf(&gas->code, "\tadd%s $%d, %%%s\n", suffix, gas->outgoing_size, scratch);
    if (gas->stack_probe)
        gas->stack_probe(gas, index);
    else
        anvil_strbuf_appendf(&gas->code, "\tsub%s %%%s, %%%s\n", suffix, scratch, gas->stack_reg);
    anvil_strbuf_appendf(&gas->code, "\tlea%s %d(%%%s), %%%s\n", suffix, gas->outgoing_size, gas->stack_reg, x86_gas_gpr(dst, pointer));
}

/* The stack pointer copied out, or set back: the outgoing area below a
 * saved stack pointer is the one in place when it was saved. */
void x86_gas_emit_stack_extent(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    bool save = info->op == ANVIL_MIR_OP_STACK_SAVE;
    anvil_mir_vreg_t extent = save ? info->def : anvil_mir_get_instr_use(gas->mir, index, 0);
    if (extent == ANVIL_MIR_NO_VREG) {
        gas->failed = true;
        return;
    }
    const char *reg = x86_gas_gpr(x86_gas_phys_of(gas, extent), gas->pointer_bytes);
    if (gas->failed)
        return;
    const char *suffix = x86_gas_size_suffix(gas->pointer_bytes);
    if (save)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, gas->stack_reg, reg);
    else
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, reg, gas->stack_reg);
}

void x86_gas_emit_cast(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(gas->mir, index, 0);
    const anvil_mir_vreg_info_t *dst_info = anvil_mir_get_vreg_info(gas->mir, info->def);
    const anvil_mir_vreg_info_t *src_info = src == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(gas->mir, src);
    if (!dst_info || !src_info) {
        gas->failed = true;
        return;
    }
    anvil_mir_reg_class_t from = ANVIL_MIR_REG_FPR, to = ANVIL_MIR_REG_FPR;
    switch (info->op) {
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
        x86_gas_emit_gpr_extend(gas, index, info, info->op == ANVIL_MIR_OP_SEXT);
        return;
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_BITCAST:
        x86_gas_emit_copy(gas, info->def, src);
        return;
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP:
        from = ANVIL_MIR_REG_GPR;
        break;
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI:
        to = ANVIL_MIR_REG_GPR;
        break;
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC:
        break;
    default:
        gas->failed = true;
        return;
    }
    if (src_info->reg_class != from || dst_info->reg_class != to) {
        gas->failed = true;
        return;
    }
    gas->fp_convert(gas, info->op, info->def, src);
}

void x86_gas_parallel_moves(x86_gas_t *gas, const int *dst, const int *src, size_t count)
{
    static const anvil_parallel_move_ops_t ops = {x86_gas_parallel_move, x86_gas_parallel_swap, -1};
    if (!anvil_parallel_move(&ops, gas, dst, src, count))
        gas->failed = true;
}

/* The registers atomics take their operands in (EDX/RDX, ECX, EAX). */
enum { X86_GAS_AX = 0, X86_GAS_CX = 1, X86_GAS_DX = 2 };

void x86_gas_emit_atomic(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info)
{
    if (info->ir_op == ANVIL_OP_ATOMIC_FENCE) {
        /* Without SSE2's mfence a locked operation orders memory. */
        if (info->atomic.order == ANVIL_ORDER_SEQ_CST && (anvil_mir_func_cpu_features(gas->mir) & ANVIL_FEATURE_X86_SSE2))
            anvil_strbuf_append(&gas->code, "\tmfence\n");
        else if (info->atomic.order == ANVIL_ORDER_SEQ_CST)
            anvil_strbuf_appendf(&gas->code, "\tlock orl $0, (%%%s)\n", gas->stack_reg);
        return;
    }
    anvil_mir_vreg_t value = info->def != ANVIL_MIR_NO_VREG ? info->def : anvil_mir_get_instr_use(gas->mir, index, 1);
    const anvil_mir_vreg_info_t *type = anvil_mir_get_vreg_info(gas->mir, value);
    if (!type) {
        gas->failed = true;
        return;
    }
    int dst[3] = {X86_GAS_DX, X86_GAS_CX, X86_GAS_AX}, src[3];
    if (info->ir_op == ANVIL_OP_ATOMIC_CMPXCHG) {
        dst[1] = X86_GAS_AX;
        dst[2] = X86_GAS_CX;
    }
    size_t count = info->num_uses < 3 ? info->num_uses : 3;
    for (size_t operand = 0; operand < count; operand++)
        src[operand] = x86_gas_phys_of(gas, anvil_mir_get_instr_use(gas->mir, index, operand));
    if (gas->failed)
        return;
    x86_gas_parallel_moves(gas, dst, src, count);

    int size = anvil_mir_size_bytes(type->size_bits), width = x86_gas_operation_bytes(size);
    const char *suffix = x86_gas_size_suffix(size), *wide = x86_gas_size_suffix(width), *address = x86_gas_gpr(X86_GAS_DX, gas->pointer_bytes);
    const char *operand = x86_gas_gpr(X86_GAS_CX, size);
    /* A narrow value moves into a register extended to `width`, written
     * whole (emit_gpr_load); only the locked instructions' own operands are
     * byte or word registers. */
    char extend[8];
    snprintf(extend, sizeof(extend), "mov%c%cl", type->is_signed ? 's' : 'z', size == 1 ? 'b' : 'w');
    const char *load = size < X86_GAS_OPERATION_BYTES ? extend : "mov";
    const char *load_suffix = size < X86_GAS_OPERATION_BYTES ? "" : suffix;
    /* The register the result is left in, and whether it is extended there. */
    int result = X86_GAS_AX;
    bool extended = false;
    switch (info->ir_op) {
    case ANVIL_OP_ATOMIC_LOAD:
        anvil_strbuf_appendf(&gas->code, "\t%s%s (%%%s), %%%s\n", load, load_suffix, address, x86_gas_gpr(X86_GAS_AX, width));
        extended = true;
        break;
    case ANVIL_OP_ATOMIC_STORE:
        anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s, (%%%s)\n", info->atomic.order == ANVIL_ORDER_SEQ_CST ? "xchg" : "mov", suffix, operand, address);
        return;
    case ANVIL_OP_ATOMIC_CMPXCHG:
        anvil_strbuf_appendf(&gas->code, "\tlock cmpxchg%s %%%s, (%%%s)\n", suffix, operand, address);
        break;
    case ANVIL_OP_ATOMIC_RMW: {
        static const char *const operations[] = {
            [ANVIL_ATOMIC_ADD] = "add", [ANVIL_ATOMIC_SUB] = "sub", [ANVIL_ATOMIC_AND] = "and", [ANVIL_ATOMIC_OR] = "or", [ANVIL_ATOMIC_XOR] = "xor",
        };
        bool previous_read = info->def != ANVIL_MIR_NO_VREG && gas->isel.use_count[info->def];
        if (info->atomic.rmw != ANVIL_ATOMIC_EXCHANGE && !previous_read) {
            /* Nothing reads the previous value: the locked operation on
             * memory itself (a full barrier like the loop it replaces). */
            anvil_strbuf_appendf(&gas->code, "\tlock %s%s %%%s, (%%%s)\n", operations[info->atomic.rmw], suffix, operand, address);
            return;
        }
        if (!x86_gas_atomic_loops(info, previous_read)) {
            if (info->atomic.rmw == ANVIL_ATOMIC_SUB)
                anvil_strbuf_appendf(&gas->code, "\tneg%s %%%s\n", wide, x86_gas_gpr(X86_GAS_CX, width));
            const char *operation = info->atomic.rmw == ANVIL_ATOMIC_EXCHANGE ? "xchg" : "lock xadd";
            anvil_strbuf_appendf(&gas->code, "\t%s%s %%%s, (%%%s)\n", operation, suffix, operand, address);
            result = X86_GAS_CX;
        } else {
            if (gas->atomic_temp_scratch && !((info->scratch[ANVIL_MIR_REG_GPR] >> gas->atomic_temp) & 1)) {
                gas->failed = true;
                return;
            }
            const char *operation = operations[info->atomic.rmw];
            const char *temporary = x86_gas_gpr(gas->atomic_temp, size);
            const char *function = anvil_mir_func_name(gas->mir);
            anvil_strbuf_appendf(&gas->code, "\t%s%s (%%%s), %%%s\n%s%s_atomic_%zu:\n", load, load_suffix, address, x86_gas_gpr(X86_GAS_AX, width),
                                 gas->format->local_label_prefix, function, index);
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n\t%s%s %%%s, %%%s\n", wide, x86_gas_gpr(X86_GAS_AX, width), x86_gas_gpr(gas->atomic_temp, width),
                                 operation, wide, x86_gas_gpr(X86_GAS_CX, width), x86_gas_gpr(gas->atomic_temp, width));
            anvil_strbuf_appendf(&gas->code, "\tlock cmpxchg%s %%%s, (%%%s)\n\tjne %s%s_atomic_%zu\n", suffix, temporary, address, gas->format->local_label_prefix, function,
                                 index);
        }
        break;
    }
    default:
        gas->failed = true;
        return;
    }
    /* Narrow results are kept extended, as loads leave them. */
    if (info->def == ANVIL_MIR_NO_VREG)
        return;
    int def = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    if (size < X86_GAS_OPERATION_BYTES && !extended)
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s, %%%s\n", extend, x86_gas_gpr(result, size), x86_gas_gpr(def, width));
    else if (def != result)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", wide, x86_gas_gpr(result, width), x86_gas_gpr(def, width));
}

/* bsr or bsf, rather than lzcnt or tzcnt. */
static bool bit_scan_form(const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info)
{
    return isa && (info->ir_op == ANVIL_OP_CTLZ || info->ir_op == ANVIL_OP_CTTZ) &&
           !(isa->features & (ANVIL_FEATURE_X86_LZCNT | ANVIL_FEATURE_X86_BMI1));
}

/* Whether table entry `isa` of the count is bsr or bsf and the count
 * reads a zero (x86_gas_bit_scan_at). */
static bool bit_scan_with_zero(const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info)
{
    return bit_scan_form(isa, info) && !info->no_zero_case;
}

bool x86_gas_bit_scan_at(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, const anvil_vector_isa_t *table, size_t count)
{
    return bit_scan_with_zero(anvil_vector_isa_for_mir(table, count, mir, index, info, anvil_mir_func_cpu_features(mir)), info);
}

void x86_gas_emit_bit_operation(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_vector_isa_t *isa, int temp)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(gas->mir, index, 0);
    if (value == ANVIL_MIR_NO_VREG) {
        gas->failed = true;
        return;
    }
    int bytes = info->imm == 64 ? 8 : 4, bits = bytes * 8;
    int src = x86_gas_phys_of(gas, value), dst = x86_gas_phys_of(gas, info->def);
    if (gas->failed)
        return;
    const char *s = x86_gas_gpr(src, bytes), *d = x86_gas_gpr(dst, bytes), *suffix = x86_gas_size_suffix(bytes);
    if (info->ir_op == ANVIL_OP_BSWAP) {
        if (src != dst)
            anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", suffix, s, d);
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s\n", isa->mnemonic, d);
        return;
    }
    /* bsr gives the highest one's index, whose complement within the
     * width is the count (xor with width - 1), bsf the lowest one's; zero
     * sets ZF and leaves the result undefined, so its count arrives
     * separately (unless no zero is counted): the width, or for bsr what
     * the xor turns into it. */
    bool leading = info->ir_op == ANVIL_OP_CTLZ && bit_scan_form(isa, info);
    int zero = leading ? 2 * bits - 1 : bits;
    if (!bit_scan_with_zero(isa, info)) {
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s, %%%s\n", isa->mnemonic, s, d);
    } else if (temp >= 0) {
        anvil_strbuf_appendf(&gas->code, "\tmovl $%d, %%%s\n\t%s %%%s, %%%s\n\tcmove%s %%%s, %%%s\n", zero, x86_gas_gpr(temp, 4), isa->mnemonic, s, d,
                             suffix, x86_gas_gpr(temp, bytes), d);
    } else {
        anvil_strbuf_appendf(&gas->code, "\t%s %%%s, %%%s\n\tjnz 1f\n\tmovl $%d, %%%s\n1:\n", isa->mnemonic, s, d, zero, x86_gas_gpr(dst, 4));
    }
    if (leading)
        anvil_strbuf_appendf(&gas->code, "\txor%s $%d, %%%s\n", suffix, bits - 1, d);
}

void x86_gas_emit_rotate(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const char *mnemonic)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(gas->mir, index, 0), rhs = anvil_mir_get_instr_use(gas->mir, index, 1);
    if (lhs == ANVIL_MIR_NO_VREG || rhs == ANVIL_MIR_NO_VREG) {
        gas->failed = true;
        return;
    }
    int bytes = info->imm == 64 ? 8 : 4;
    int a = x86_gas_phys_of(gas, lhs), dst = x86_gas_phys_of(gas, info->def);
    int64_t count;
    bool immediate = x86_gas_known_imm(gas, rhs, &count);
    /* The count reaches CL first (dst may hold it), then a copy rotates. */
    if (!immediate && x86_gas_phys_of(gas, rhs) != X86_GAS_COUNT_REG)
        anvil_strbuf_appendf(&gas->code, "\tmovl %%%s, %%%s\n", x86_gas_gpr(x86_gas_phys_of(gas, rhs), 4), x86_gas_gpr(X86_GAS_COUNT_REG, 4));
    if (gas->failed)
        return;
    if (a != dst)
        anvil_strbuf_appendf(&gas->code, "\tmov%s %%%s, %%%s\n", x86_gas_size_suffix(bytes), x86_gas_gpr(a, bytes), x86_gas_gpr(dst, bytes));
    if (immediate)
        anvil_strbuf_appendf(&gas->code, "\t%s $%d, %%%s\n", mnemonic, (int)(count & (bytes * 8 - 1)), x86_gas_gpr(dst, bytes));
    else
        anvil_strbuf_appendf(&gas->code, "\t%s %%cl, %%%s\n", mnemonic, x86_gas_gpr(dst, bytes));
}
