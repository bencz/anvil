/* GNU assembler output for the m68k family (Motorola syntax with
 * %-prefixed registers, as GCC writes it).
 *
 * Every integer operation works on whole 32-bit registers (the low bits of
 * a narrower result are the same); loads leave a narrow value extended by
 * its signedness.  Byte and word values, and the results and register
 * sources of the operations only data registers have (logic, shifts,
 * multiplication, division, extensions, condition sets, FPU transfers),
 * live in d0-d7 (anvil_m68k_annotate_printer); pointers may live in a1-a5.
 * a0 is the printer's own: the base of an access whose address sits in a
 * data register, a frame address beyond a 16-bit displacement, a ColdFire
 * FPU constant's address.  An operand an instruction cannot read from an
 * address register goes through the stack.  The frame is a6's (link/unlk):
 * the callee-saved registers, the 68881 rounding slot, the frame and spill
 * slots below it, the outgoing arguments at the stack pointer.
 *
 * Floating point: the 68881/68882 (68020, 68030) compute in extended
 * precision, so each result is rounded to its float or double width
 * through the rounding slot; the 68040, the 68060 and ColdFire round in
 * the instruction (fsadd, fdadd...).  Conversions to integers truncate
 * with fintrz (the 68040 runs it in its FPSP emulation).
 */

#include "../m68k_internal.h"
#include "../../common/asm_addend.h"
#include "../../common/dwarf.h"
#include "../../common/gnu_data.h"
#include "../../common/mir_cond.h"
#include "../../common/mir_isel.h"
#include "../../common/print_flags.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const m68k_gpr_names[M68K_NUM_GPR] = {"%d0", "%d1", "%d2", "%d3", "%d4", "%d5", "%d6", "%d7",
                                                         "%a0", "%a1", "%a2", "%a3", "%a4", "%a5", "%fp", "%sp"};
static const char *const m68k_fpr_names[M68K_NUM_FPR] = {"%fp0", "%fp1", "%fp2", "%fp3", "%fp4", "%fp5", "%fp6", "%fp7"};

/* The IEEE double images of 2^32 and 2^31 (the unsigned conversions'
 * adjustments). */
#define M68K_DOUBLE_2_POW_32 UINT64_C(0x41f0000000000000)
#define M68K_DOUBLE_2_POW_31 UINT64_C(0x41e0000000000000)

/* The FPU register the conversions to integers truncate in (their printer
 * scratch), and the data register taking the other half of a register
 * pair result: a remainder's quotient, a high product's low word. */
#define M68K_FP_TEMP 1
#define M68K_PAIR_TEMP M68K_D1
/* The registers an atomic operation works in (m68k_emit_atomic). */
#define M68K_ATOMIC_CLOBBERS ((UINT64_C(1) << M68K_D0) | (UINT64_C(1) << M68K_D1) | (UINT64_C(1) << M68K_A1))

/* An operand's text, symbols included; a longer one fails the function
 * (m68k_operand), as does a longer line (m68k_line). */
enum { M68K_OPERAND = 512, M68K_LINE = 1280 };

/* The largest count of an immediate shift and of addq/subq (3-bit fields,
 * 0 meaning 8). */
enum { M68K_QUICK_MAX = 8 };

typedef struct {
    uint64_t bits;
    unsigned size;
} m68k_constant_t;

typedef struct {
    const anvil_mir_func_t *mir;
    const anvil_func_t *func;
    const anvil_m68k_abi_t *abi;
    anvil_cpu_features_t features;
    anvil_strbuf_t code;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout;
    /* The instruction being printed. */
    size_t index;
    const anvil_mir_instr_info_t *info;
    anvil_mir_block_t block;
    bool failed;
    bool wrapped;
    anvil_dwarf_lines_t lines;

    bool has_frame;
    int frame_size;
    int outgoing_size;
    int *frame_slot_offsets;
    size_t num_frame_slot_offsets;
    int *spill_offsets;
    size_t num_spill_offsets;
    int saved_gprs[M68K_NUM_GPR];
    size_t num_saved_gprs;
    int gpr_save_offset;
    int saved_fprs[M68K_NUM_FPR];
    size_t num_saved_fprs;
    int fpr_save_offset;
    int round_offset;
    /* The alignment the prologue gives the frame slots and spills beyond
     * the stack's (anvil_mir_frame_realignment; 0: none): then they lie
     * below the ABI's realign_base_reg + local_bias, which is aligned to it,
     * while the saves stay below the frame pointer. */
    uint32_t realign;
    int local_bias;

    /* The condition the compare of `fused_def` printed for its flag readers
     * up to `fused_last` (anvil_mir_isel_flag_readers; ANVIL_MIR_NO_VREG:
     * none), and the compare an AND printed as a bit test for
     * (anvil_mir_isel_and_test; SIZE_MAX: none). */
    anvil_mir_cond_t fused;
    anvil_mir_vreg_t fused_def;
    size_t fused_last;
    size_t test_at;
    /* What the condition codes tell: every operation, compare and move
     * into a data register or memory sets them from its whole 32-bit
     * result (movea, adda and the FPU leave them). */
    anvil_print_flags_t flags;
    /* A load folded into its reader (m68k_fold_load): the reader's index
     * (SIZE_MAX: none), the loaded value and its memory operand. */
    size_t fold_target;
    anvil_mir_vreg_t fold_value;
    char fold_memory[M68K_OPERAND];
    /* Adds an access before them performed as its post-increment
     * (m68k_post_increment), by instruction. */
    bool *skip;
    /* By value, the bytes of a narrow load left unextended that it is or
     * copies (0: none, m68k_unextended_values). */
    uint8_t *unextended;

    m68k_constant_t *constants;
    size_t num_constants;
    size_t cap_constants;
    size_t next_label;
} m68k_emit_t;

static bool m68k_coldfire(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_M68K_COLDFIRE) != 0;
}

/* The size suffix of FPU register operands: extended on the 680x0, double
 * on ColdFire. */
static const char *m68k_fp_reg_size(const m68k_emit_t *emit)
{
    return m68k_coldfire(emit->features) ? "d" : "x";
}

static const char *m68k_fp_mem_size(uint16_t bits)
{
    return bits > 32 ? "d" : "s";
}

static const anvil_mir_vreg_info_t *m68k_info(m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    if (!info)
        emit->failed = true;
    return info;
}

static int m68k_phys(m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, vreg);
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    int limit = info && info->reg_class == ANVIL_MIR_REG_FPR ? M68K_NUM_FPR : M68K_NUM_GPR;
    if (!assignment || !info || assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= limit) {
        emit->failed = true;
        return 0;
    }
    return assignment->phys_reg;
}

static const char *m68k_reg(m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = m68k_info(emit, vreg);
    int phys = m68k_phys(emit, vreg);
    if (!info || emit->failed)
        return "?";
    return info->reg_class == ANVIL_MIR_REG_FPR ? m68k_fpr_names[phys] : m68k_gpr_names[phys];
}

static void m68k_line(m68k_emit_t *emit, const char *format, ...) ANVIL_PRINTF_LIKE(2, 3);

static void m68k_line(m68k_emit_t *emit, const char *format, ...)
{
    char buffer[M68K_LINE];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof(buffer)) {
        emit->failed = true;
        return;
    }
    anvil_strbuf_append(&emit->code, "\t");
    anvil_strbuf_append(&emit->code, buffer);
    anvil_strbuf_append(&emit->code, "\n");
}

static void m68k_operand(m68k_emit_t *emit, char out[M68K_OPERAND], const char *format, ...) ANVIL_PRINTF_LIKE(3, 4);

static void m68k_operand(m68k_emit_t *emit, char out[M68K_OPERAND], const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(out, M68K_OPERAND, format, args);
    va_end(args);
    if (length < 0 || length >= M68K_OPERAND)
        emit->failed = true;
}

static bool m68k_registerless(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, vreg);
    return info && info->registerless;
}

static bool m68k_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value);
static bool m68k_takes_symbol(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                              uint32_t address_align);

/* The first operand of the instruction being printed that reads `vreg`
 * (SIZE_MAX: none).  A constant, symbol or frame address is encoded in place
 * exactly where the selection hooks took it there. */
static size_t m68k_use_position(const m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    for (size_t use = 0; use < emit->info->num_uses; use++)
        if (anvil_mir_get_instr_use(emit->mir, emit->index, use) == vreg)
            return use;
    return SIZE_MAX;
}

static bool m68k_fold_constant(m68k_emit_t *emit, anvil_mir_vreg_t vreg, int64_t *value)
{
    size_t use = m68k_use_position(emit, vreg);
    return use != SIZE_MAX && anvil_mir_isel_constant(&emit->isel, vreg, value) &&
           m68k_takes_immediate((void *)emit->mir, emit->index, emit->info, use, *value);
}

static bool m68k_fold_symbol(m68k_emit_t *emit, anvil_mir_vreg_t vreg, const char **symbol, int64_t *offset)
{
    size_t use = m68k_use_position(emit, vreg);
    return use != SIZE_MAX && anvil_mir_isel_symbol(&emit->isel, vreg, symbol, offset) &&
           m68k_takes_symbol((void *)emit->mir, emit->index, emit->info, use, *symbol, *offset, 1);
}

static bool m68k_fold_frame(m68k_emit_t *emit, anvil_mir_vreg_t vreg, int *slot, int64_t *offset)
{
    size_t use = m68k_use_position(emit, vreg);
    return use != SIZE_MAX && anvil_mir_isel_frame_address(&emit->isel, vreg, slot, offset) &&
           m68k_takes_symbol((void *)emit->mir, emit->index, emit->info, use, NULL, *offset, 1);
}

bool m68k_size_suffixed_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && dot[1] && !dot[2] && strchr("bwlsBWLS", dot[1]);
}

/* `symbol` as an operand reads it (in quotes where it ends in a size); false,
 * the function failed, when it does not fit. */
static bool m68k_symbol(m68k_emit_t *emit, const char *symbol, char out[M68K_OPERAND])
{
    if (!anvil_gnu_symbol_spelling(out, M68K_OPERAND, NULL, symbol, m68k_size_suffixed_name)) {
        emit->failed = true;
        return false;
    }
    return true;
}

/* The immediate (`#value` or `#symbol+offset`) a use stands for in place;
 * false for a use in a register. */
static bool m68k_immediate(m68k_emit_t *emit, anvil_mir_vreg_t vreg, char out[M68K_OPERAND])
{
    int64_t value;
    const char *symbol;
    if (m68k_fold_constant(emit, vreg, &value)) {
        snprintf(out, M68K_OPERAND, "#%" PRId32, (int32_t)(uint32_t)value);
        return true;
    }
    if (m68k_fold_symbol(emit, vreg, &symbol, &value)) {
        char addend[ANVIL_ASM_ADDEND_SIZE], spelled[M68K_OPERAND];
        if (m68k_symbol(emit, symbol, spelled))
            m68k_operand(emit, out, "#%s%s", spelled, anvil_asm_addend(addend, value));
        return true;
    }
    return false;
}

/* A source operand: an immediate or its register. */
static void m68k_source(m68k_emit_t *emit, anvil_mir_vreg_t vreg, char out[M68K_OPERAND])
{
    if (!m68k_immediate(emit, vreg, out))
        snprintf(out, M68K_OPERAND, "%s", m68k_reg(emit, vreg));
}

/* Whether a use is read in place (no register). */
static bool m68k_folded(m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    int64_t value;
    const char *symbol;
    return m68k_fold_constant(emit, vreg, &value) || m68k_fold_symbol(emit, vreg, &symbol, &value);
}

static bool m68k_use_is_data(m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    return m68k_folded(emit, vreg) || m68k_is_data_reg(m68k_phys(emit, vreg));
}

/* `disp`(base), or through a0 (the printer's own) past the 68000's
 * d16(An); a displacement past 32 bits (an argument at the edge of int
 * beyond the frame record) fails the function. */
static void m68k_based_operand(m68k_emit_t *emit, const char *base, int64_t disp, char out[M68K_OPERAND])
{
    if (!anvil_mir_isel_fits_int32(disp)) {
        emit->failed = true;
        snprintf(out, M68K_OPERAND, "(%%a0)");
        return;
    }
    if (anvil_mir_isel_fits_int16(disp)) {
        snprintf(out, M68K_OPERAND, "%" PRId64 "(%s)", disp, base);
        return;
    }
    m68k_line(emit, "move.l %s,%%a0", base);
    m68k_line(emit, "add.l #%" PRId64 ",%%a0", disp);
    snprintf(out, M68K_OPERAND, "(%%a0)");
}

static void m68k_frame_operand(m68k_emit_t *emit, int64_t disp, char out[M68K_OPERAND])
{
    m68k_based_operand(emit, "%fp", disp, out);
}

static void m68k_slot_operand(m68k_emit_t *emit, int offset, int64_t disp, char out[M68K_OPERAND])
{
    m68k_frame_operand(emit, -(int64_t)offset + disp, out);
}

/* `disp` bytes into frame slot `slot` (a spill where negative) laid out
 * at `offset`: below the frame pointer, or the realigned base's end; an
 * incoming slot is the caller's, off the frame pointer. */
static void m68k_local_operand(m68k_emit_t *emit, int slot, int offset, int64_t disp, char out[M68K_OPERAND])
{
    anvil_mir_frame_slot_info_t info;
    bool incoming = slot >= 0 && anvil_mir_get_frame_slot_info(emit->mir, slot, &info) && info.incoming;
    if (!emit->realign || incoming) {
        m68k_slot_operand(emit, offset, disp, out);
        return;
    }
    m68k_based_operand(emit, m68k_gpr_names[emit->abi->realign_base_reg], (int64_t)emit->local_bias - offset + disp, out);
}

/* anvil_dwarf_slot_location_fn: the slot below the frame pointer (a6,
 * DWARF register 14: d0 to d7 are 0 to 7, a0 to a7 8 to 15), once the
 * whole function runs with its frame. */
static bool m68k_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset)
{
    enum { M68K_DWARF_FRAME_POINTER = 14 };
    const m68k_emit_t *emit = printer;
    anvil_mir_frame_slot_info_t info;
    if (!emit->has_frame || emit->wrapped || slot < 0 || (size_t)slot >= emit->num_frame_slot_offsets || !anvil_mir_get_frame_slot_info(emit->mir, slot, &info))
        return false;
    *dwarf_register = M68K_DWARF_FRAME_POINTER;
    *offset = -(int64_t)emit->frame_slot_offsets[slot];
    if (emit->realign && !info.incoming) {
        /* d0 to d7, then a0 to a7. */
        *dwarf_register = (unsigned)emit->abi->realign_base_reg;
        *offset += emit->local_bias;
    }
    return true;
}

static bool m68k_frame_slot_offset(m68k_emit_t *emit, int slot, int *offset)
{
    if (slot < 0 || (size_t)slot >= emit->num_frame_slot_offsets) {
        emit->failed = true;
        return false;
    }
    *offset = emit->frame_slot_offsets[slot];
    return true;
}

/* The memory operand of a LOAD or STORE: base use `base_use`, an index
 * after it when the instruction has one, displacement `imm`.  A base in a
 * data register goes to a0 first. */
static void m68k_memory(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, size_t base_use, char out[M68K_OPERAND])
{
    anvil_mir_vreg_t base = anvil_mir_get_instr_use(emit->mir, index, base_use);
    int64_t disp = info->has_imm ? info->imm : 0;
    bool indexed = info->num_uses > base_use + 1;
    if (base == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    const char *symbol;
    int64_t offset;
    int slot, slot_offset;
    if (!indexed && m68k_fold_symbol(emit, base, &symbol, &offset)) {
        char addend[ANVIL_ASM_ADDEND_SIZE], spelled[M68K_OPERAND];
        if (m68k_symbol(emit, symbol, spelled))
            m68k_operand(emit, out, "%s%s", spelled, anvil_asm_addend(addend, offset + disp));
        return;
    }
    if (!indexed && m68k_fold_frame(emit, base, &slot, &offset)) {
        if (m68k_frame_slot_offset(emit, slot, &slot_offset))
            m68k_local_operand(emit, slot, slot_offset, offset + disp, out);
        return;
    }
    int base_reg = m68k_phys(emit, base);
    if (!indexed) {
        if (m68k_is_data_reg(base_reg)) {
            m68k_line(emit, "move.l %s,%%a0", m68k_gpr_names[base_reg]);
            base_reg = M68K_A0;
        }
        snprintf(out, M68K_OPERAND, "%" PRId64 "(%s)", disp, m68k_gpr_names[base_reg]);
        return;
    }
    int index_reg = m68k_phys(emit, anvil_mir_get_instr_use(emit->mir, index, base_use + 1));
    unsigned scale = info->index_scale > 1 ? info->index_scale : 1;
    /* base + index commutes at scale 1. */
    if (scale == 1 && m68k_is_data_reg(base_reg) && !m68k_is_data_reg(index_reg)) {
        int swapped = base_reg;
        base_reg = index_reg;
        index_reg = swapped;
    }
    if (m68k_is_data_reg(base_reg)) {
        m68k_line(emit, "move.l %s,%%a0", m68k_gpr_names[base_reg]);
        base_reg = M68K_A0;
    }
    if (scale == 1)
        snprintf(out, M68K_OPERAND, "%" PRId64 "(%s,%s.l)", disp, m68k_gpr_names[base_reg], m68k_gpr_names[index_reg]);
    else
        snprintf(out, M68K_OPERAND, "%" PRId64 "(%s,%s.l*%u)", disp, m68k_gpr_names[base_reg], m68k_gpr_names[index_reg], scale);
}

static size_t m68k_constant(m68k_emit_t *emit, uint64_t bits, unsigned size)
{
    for (size_t i = 0; i < emit->num_constants; i++)
        if (emit->constants[i].bits == bits && emit->constants[i].size == size)
            return i;
    if (emit->num_constants == emit->cap_constants) {
        size_t cap = emit->cap_constants ? emit->cap_constants * 2 : 8;
        m68k_constant_t *grown = realloc(emit->constants, cap * sizeof(*grown));
        if (!grown) {
            emit->failed = true;
            return 0;
        }
        emit->constants = grown;
        emit->cap_constants = cap;
    }
    emit->constants[emit->num_constants] = (m68k_constant_t){bits, size};
    return emit->num_constants++;
}

/* The memory operand of a floating constant (`size` bytes) in the literal
 * pool: absolute on the 680x0, through a0 on ColdFire (whose FPU has no
 * absolute mode). */
static void m68k_constant_operand(m68k_emit_t *emit, uint64_t bits, unsigned size, char out[M68K_OPERAND])
{
    size_t id = m68k_constant(emit, bits, size);
    char label[M68K_OPERAND];
    m68k_operand(emit, label, "%s%s_fpc%zu", emit->abi->format->local_label_prefix, anvil_mir_func_name(emit->mir), id);
    if (m68k_coldfire(emit->features)) {
        m68k_line(emit, "lea %s,%%a0", label);
        snprintf(out, M68K_OPERAND, "(%%a0)");
        return;
    }
    m68k_operand(emit, out, "%s", label);
}

static void m68k_new_label(m68k_emit_t *emit, char out[M68K_OPERAND])
{
    m68k_operand(emit, out, "%s%s_l%zu", emit->abi->format->local_label_prefix, anvil_mir_func_name(emit->mir), emit->next_label++);
}

static void m68k_place_label(m68k_emit_t *emit, const char *label)
{
    anvil_strbuf_appendf(&emit->code, "%s:\n", label);
}

/* A 68881 result rounded to its float or double width through the
 * rounding slot; nothing where the instruction rounded. */
static void m68k_round(m68k_emit_t *emit, int reg, uint16_t bits)
{
    if (emit->features & ANVIL_FEATURE_M68K_FPU_ROUNDING)
        return;
    if (emit->round_offset < 0) {
        emit->failed = true;
        return;
    }
    char slot[M68K_OPERAND];
    m68k_slot_operand(emit, emit->round_offset, 0, slot);
    const char *size = m68k_fp_mem_size(bits);
    m68k_line(emit, "fmove.%s %s,%s", size, m68k_fpr_names[reg], slot);
    m68k_line(emit, "fmove.%s %s,%s", size, slot, m68k_fpr_names[reg]);
}

static bool m68k_def_is_gpr(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    return def && def->reg_class == ANVIL_MIR_REG_GPR;
}

static bool m68k_use_is_gpr(const anvil_mir_func_t *mir, size_t index, size_t use)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, use));
    return info && info->reg_class == ANVIL_MIR_REG_GPR;
}

/* Whether a GPR product by `value` is a shift left (`shift`, if not NULL). */
static bool m68k_mul_shift(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, int64_t value, unsigned *shift)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    unsigned amount;
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || anvil_mir_isel_mul_form(value, def->size_bits, &amount) != ANVIL_MIR_MUL_SHIFT)
        return false;
    if (shift)
        *shift = amount;
    return true;
}

/* Whether `info` shifts a word right by 31 where a shift costs a cycle a
 * bit (no ANVIL_FEATURE_M68K_BARREL_SHIFT): its sign bit, through the
 * extend bit (m68k_shift), as GCC prints it on the 68000. */
static bool m68k_sign_shift(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, int64_t count)
{
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    return (info->op == ANVIL_MIR_OP_SHR || info->op == ANVIL_MIR_OP_SAR) && def && def->size_bits == 32 && count == def->size_bits - 1 &&
           !(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_M68K_BARREL_SHIFT);
}

static bool m68k_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const anvil_mir_func_t *mir = ctx;
    anvil_cpu_features_t features = anvil_mir_func_cpu_features(mir);
    bool coldfire = m68k_coldfire(features);
    if (anvil_mir_op_is_compare(info->op))
        return use == 1 && m68k_use_is_gpr(mir, index, 0);
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        return use == 1 && m68k_def_is_gpr(mir, info);
    case ANVIL_MIR_OP_MUL:
        /* ColdFire's muls.l reads no immediate; a power of two is a shift. */
        return use == 1 && m68k_def_is_gpr(mir, info) && (!coldfire || m68k_mul_shift(mir, info, value, NULL));
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        /* ColdFire's divide unit reads no immediate. */
        return use == 1 && m68k_def_is_gpr(mir, info) && !(coldfire && (features & ANVIL_FEATURE_M68K_DIV32));
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return use == 1 && m68k_def_is_gpr(mir, info) && ((value >= 0 && value <= M68K_QUICK_MAX) || m68k_sign_shift(mir, info, value));
    case ANVIL_MIR_OP_STORE:
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        /* ColdFire stores no immediate to a displaced address. */
        return use == 0 && !coldfire && m68k_use_is_gpr(mir, index, 0);
    default:
        return false;
    }
}

static bool m68k_takes_symbol(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                              uint32_t address_align)
{
    const anvil_mir_func_t *mir = ctx;
    anvil_cpu_features_t features = anvil_mir_func_cpu_features(mir);
    (void)offset;
    (void)address_align;
    bool coldfire = m68k_coldfire(features);
    /* An address is compared for equality or in an unsigned order. */
    if (info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE || anvil_mir_op_is_unsigned_compare(info->op))
        return symbol && use == 1;
    switch (info->op) {
    case ANVIL_MIR_OP_LOAD:
        /* ColdFire's FPU reads no absolute address. */
        return use == 0 && info->num_uses == 1 && (!symbol || !coldfire || m68k_def_is_gpr(mir, info));
    case ANVIL_MIR_OP_STORE:
        if (use == 1)
            return info->num_uses == 2 && (!symbol || !coldfire || m68k_use_is_gpr(mir, index, 0));
        return symbol && use == 0 && !coldfire;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        return symbol && use == 0 && !coldfire;
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
        return symbol && use == 1;
    default:
        return false;
    }
}


/* Before allocation: a compare's flag readers gathered after it
 * (anvil_mir_gather_flag_readers), the constants and compares that need no
 * register marked.  The gathering asks the condition codes' rule for every
 * compare: an FPU compare's span keeps an FPU move it would not need to
 * (the printer then reads the boolean), and moves integer code it could
 * keep. */
bool anvil_m68k_mark_registerless(anvil_mir_func_t *mir)
{
    anvil_mir_isel_facts_t facts;
    return anvil_mir_gather_flag_readers(mir, m68k_keeps_flags, NULL) &&
           anvil_mir_isel_mark_registerless(mir, &facts, m68k_takes_immediate, m68k_takes_symbol, NULL, NULL, mir);
}

/* (d8,An,Xn.l*scale): an index with an 8-bit displacement, scaled where
 * the function's CPU scales (anvil_arch_index_scale_folds; `user` is the
 * function). */
bool anvil_m68k_address_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    (void)access_bits;
    return anvil_arch_index_scale_folds(anvil_arch_get_info(ANVIL_ARCH_M68K), anvil_mir_func_cpu_features(user), scale) && disp >= INT8_MIN &&
           disp <= INT8_MAX && extend != ANVIL_MIR_INDEX_ZEXT32;
}

static bool m68k_helper_multiply(anvil_cpu_features_t features, const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info->def);
    return !(features & ANVIL_FEATURE_M68K_MUL32) && def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits > 16;
}

static bool m68k_is_division(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_SDIV || op == ANVIL_MIR_OP_UDIV || op == ANVIL_MIR_OP_SMOD || op == ANVIL_MIR_OP_UMOD;
}

/* The shift a product by a constant power of two is (m68k_takes_immediate
 * folds that constant on every model). */
static bool m68k_folded_mul_shift(const anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info,
                                  unsigned *shift)
{
    int64_t value;
    return info->op == ANVIL_MIR_OP_MUL && info->num_uses == 2 && anvil_mir_isel_constant(facts, anvil_mir_get_instr_use(mir, index, 1), &value) &&
           m68k_mul_shift(mir, info, value, shift);
}

/* Whether the printer computes `info` by calling a run-time routine. */
static bool m68k_calls_helper(anvil_cpu_features_t features, const anvil_mir_isel_facts_t *facts, const anvil_mir_func_t *mir, size_t index,
                              const anvil_mir_instr_info_t *info)
{
    unsigned shift;
    if (info->op == ANVIL_MIR_OP_MUL)
        return m68k_helper_multiply(features, mir, info) && !m68k_folded_mul_shift(facts, mir, index, info, NULL);
    if (m68k_is_division(info->op))
        return m68k_def_is_gpr(mir, info) && !(features & ANVIL_FEATURE_M68K_DIV32);
    if (info->op == ANVIL_MIR_OP_DYN_ALLOCA)
        return info->has_imm && anvil_mir_isel_mul_form(info->imm, 32, &shift) != ANVIL_MIR_MUL_SHIFT && !(features & ANVIL_FEATURE_M68K_MUL32);
    return false;
}

/* UMULH, SMULH: mulu.l/muls.l with a register pair. */
static bool m68k_high_product(const anvil_mir_instr_info_t *info)
{
    return info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH;
}

/* Results only data registers can be written with. */
static bool m68k_data_result(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    if (!m68k_def_is_gpr(mir, info))
        return false;
    switch (info->op) {
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI:
    case ANVIL_MIR_OP_FCMP:
        return true;
    case ANVIL_MIR_OP_SCALAR:
        return m68k_high_product(info);
    case ANVIL_MIR_OP_BITCAST:
        return !m68k_use_is_gpr(mir, index, 0);
    default:
        return anvil_mir_op_is_compare(info->op);
    }
}

/* Register sources those instructions cannot read from an address
 * register. */
static bool m68k_data_source(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, size_t use)
{
    switch (info->op) {
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_MUL:
        return m68k_def_is_gpr(mir, info);
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return use == 1 && m68k_def_is_gpr(mir, info);
    case ANVIL_MIR_OP_SCALAR:
        return use == 1 && m68k_high_product(info);
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP:
    case ANVIL_MIR_OP_BITCAST:
        return m68k_use_is_gpr(mir, index, 0) && !m68k_def_is_gpr(mir, info);
    default:
        return false;
    }
}

/* Instruction `index`'s data registers, printer temporaries and run-time
 * call clobbers (anvil_m68k_annotate_printer). */
static bool m68k_annotate_instr(anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, size_t index)
{
    anvil_cpu_features_t features = anvil_mir_func_cpu_features(mir);
    const anvil_m68k_abi_t *abi = &anvil_m68k_sysv_abi;
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return false;
    if (m68k_data_result(mir, index, &info) && !anvil_mir_set_narrow(mir, info.def, true))
        return false;
    for (size_t use = 0; use < info.num_uses; use++)
        if (m68k_data_source(mir, index, &info, use) && !anvil_mir_set_narrow(mir, anvil_mir_get_instr_use(mir, index, use), true))
            return false;
    if (m68k_calls_helper(features, facts, mir, index, &info))
        return anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, info.clobbers[ANVIL_MIR_REG_GPR] | abi->call_gpr_clobbers) &&
               anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_FPR, info.clobbers[ANVIL_MIR_REG_FPR] | abi->call_fpr_clobbers);
    uint64_t gpr = 0, fpr = 0;
    if ((info.op == ANVIL_MIR_OP_SMOD || info.op == ANVIL_MIR_OP_UMOD) && m68k_def_is_gpr(mir, &info))
        gpr = UINT64_C(1) << M68K_PAIR_TEMP;
    if (info.op == ANVIL_MIR_OP_DYN_ALLOCA || (info.op == ANVIL_MIR_OP_SCALAR && m68k_high_product(&info)))
        gpr = UINT64_C(1) << M68K_PAIR_TEMP;
    if (info.op == ANVIL_MIR_OP_FPTOSI || info.op == ANVIL_MIR_OP_FPTOUI)
        fpr = UINT64_C(1) << M68K_FP_TEMP;
    if (info.op == ANVIL_MIR_OP_ATOMIC && info.ir_op != ANVIL_OP_ATOMIC_FENCE &&
        !anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, info.clobbers[ANVIL_MIR_REG_GPR] | M68K_ATOMIC_CLOBBERS))
        return false;
    return (!gpr || anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, gpr)) && (!fpr || anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_FPR, fpr));
}

/* Before allocation: the values that live in data registers, the
 * printer's temporaries, and the registers a run-time call changes. */
bool anvil_m68k_annotate_printer(anvil_mir_func_t *mir)
{
    anvil_mir_isel_facts_t facts;
    if (!anvil_mir_isel_facts_build(&facts, mir, m68k_takes_immediate, m68k_takes_symbol, NULL, mir))
        return false;
    bool ok = true;
    for (size_t index = 0; ok && index < anvil_mir_num_instrs(mir); index++)
        ok = m68k_annotate_instr(mir, &facts, index);
    anvil_mir_isel_facts_destroy(&facts);
    return ok;
}

static bool m68k_uses_fpr(const anvil_mir_func_t *mir)
{
    for (size_t i = 0; i < anvil_mir_num_vregs(mir); i++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, (anvil_mir_vreg_t)i);
        if (info && info->reg_class == ANVIL_MIR_REG_FPR)
            return true;
    }
    return false;
}

static bool m68k_prepare_frame(m68k_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    if (!anvil_mir_outgoing_area(mir, M68K_WORD_BYTES, 0, emit->abi->stack_alignment, &emit->outgoing_size))
        return false;
    bool needs_pointer = false;
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        needs_pointer |= info.op == ANVIL_MIR_OP_DYN_ALLOCA || info.op == ANVIL_MIR_OP_VA_START || info.op == ANVIL_MIR_OP_STACK_RESTORE;
    }

    int offset = 0;
    int saved[M68K_NUM_GPR];
    emit->realign = anvil_mir_frame_realignment(mir, M68K_WORD_BYTES);
    emit->num_saved_gprs = anvil_mir_isel_saved_registers(mir, &emit->isel, ANVIL_MIR_REG_GPR, emit->abi->alloc_gpr, emit->abi->num_alloc_gpr,
                                                          emit->abi->call_gpr_clobbers, saved);
    /* The realigned frame's base, out of the allocation's pool (MachineIR
     * allocated elsewhere must leave it), is the caller's register. */
    if (emit->realign && (emit->num_saved_gprs >= M68K_NUM_GPR || anvil_mir_isel_writes(mir, &emit->isel, ANVIL_MIR_REG_GPR, emit->abi->realign_base_reg)))
        return false;
    if (emit->realign)
        saved[emit->num_saved_gprs++] = emit->abi->realign_base_reg;
    /* movem stores in register order (d0-d7, a0-a7) upward. */
    for (int reg = 0, n = 0; reg < M68K_NUM_GPR; reg++)
        for (size_t s = 0; s < emit->num_saved_gprs; s++)
            if (saved[s] == reg)
                emit->saved_gprs[n++] = reg;
    offset += (int)M68K_WORD_BYTES * (int)emit->num_saved_gprs;
    emit->gpr_save_offset = offset;

    int saved_fpr[M68K_NUM_FPR];
    emit->num_saved_fprs = anvil_mir_isel_saved_registers(mir, &emit->isel, ANVIL_MIR_REG_FPR, emit->abi->alloc_fpr, emit->abi->num_alloc_fpr,
                                                          emit->abi->call_fpr_clobbers, saved_fpr);
    for (int reg = 0, n = 0; reg < M68K_NUM_FPR; reg++)
        for (size_t s = 0; s < emit->num_saved_fprs; s++)
            if (saved_fpr[s] == reg)
                emit->saved_fprs[n++] = reg;
    offset += (int)(m68k_coldfire(emit->features) ? M68K_COLDFIRE_FPR_SAVE_BYTES : M68K_FPR_SAVE_BYTES) * (int)emit->num_saved_fprs;
    emit->fpr_save_offset = offset;

    emit->round_offset = -1;
    if (!(emit->features & ANVIL_FEATURE_M68K_FPU_ROUNDING) && m68k_uses_fpr(mir)) {
        offset += M68K_ROUND_SLOT_BYTES;
        emit->round_offset = offset;
    }

    /* Spill slots in whole words: a narrow value spills as its register.
     * The incoming arguments sit above the return address and the saved fp.
     * A realigned frame lays its slots out below the end of an area of its
     * own, above the outgoing arguments, a multiple of its alignment. */
    anvil_mir_slot_rules_t rules = {M68K_WORD_BYTES, emit->abi->stack_alignment, M68K_WORD_BYTES, M68K_WORD_BYTES, true, 0, M68K_FRAME_INCOMING_BYTES};
    emit->local_bias = 0;
    if (emit->realign) {
        if (!anvil_mir_layout_realigned_slots(mir, &rules, emit->realign, emit->outgoing_size, &emit->frame_slot_offsets, &emit->num_frame_slot_offsets,
                                              &emit->spill_offsets, &emit->num_spill_offsets, &emit->local_bias) ||
            !anvil_add_align_int(offset, 0, (int)emit->abi->stack_alignment, &emit->frame_size))
            return false;
    } else if (!anvil_mir_layout_slots(mir, offset, &rules, &emit->frame_slot_offsets, &emit->num_frame_slot_offsets, &emit->spill_offsets,
                                       &emit->num_spill_offsets, &offset) ||
               !anvil_add_align_int(offset, 0, (int)emit->abi->stack_alignment, &offset) ||
               !anvil_add_align_int(offset, emit->outgoing_size, 1, &emit->frame_size)) {
        return false;
    }
    emit->has_frame = emit->frame_size > 0 || needs_pointer || emit->realign;
    return true;
}

static void m68k_register_list(const int *regs, size_t count, const char *const *names, char *out, size_t out_size)
{
    size_t length = 0;
    out[0] = '\0';
    for (size_t i = 0; i < count && length < out_size; i++)
        length += (size_t)snprintf(out + length, out_size - length, "%s%s", i ? "/" : "", names[regs[i]]);
}

static void m68k_frame_entry(m68k_emit_t *emit)
{
    if (anvil_mir_isel_fits_int16(-(int64_t)emit->frame_size)) {
        m68k_line(emit, "link.w %%fp,#%d", -emit->frame_size);
    } else {
        m68k_line(emit, "link.w %%fp,#0");
        m68k_line(emit, "sub.l #%d,%%sp", emit->frame_size);
    }
    char list[128];
    if (emit->num_saved_gprs) {
        char slot[M68K_OPERAND];
        m68k_register_list(emit->saved_gprs, emit->num_saved_gprs, m68k_gpr_names, list, sizeof(list));
        m68k_slot_operand(emit, emit->gpr_save_offset, 0, slot);
        m68k_line(emit, "movem.l %s,%s", list, slot);
    }
    if (emit->num_saved_fprs) {
        char slot[M68K_OPERAND];
        m68k_register_list(emit->saved_fprs, emit->num_saved_fprs, m68k_fpr_names, list, sizeof(list));
        m68k_slot_operand(emit, emit->fpr_save_offset, 0, slot);
        m68k_line(emit, "fmovem.%s %s,%s", m68k_fp_reg_size(emit), list, slot);
    }
    if (emit->realign) {
        /* The base <- the stack pointer less the slots' area, rounded
         * down; and works in a data register only, d0 kept across it in a
         * word of the area, above the base (a wrapped frame enters with
         * values live). */
        const char *base = m68k_gpr_names[emit->abi->realign_base_reg];
        if (anvil_mir_isel_fits_int16(-(int64_t)emit->local_bias))
            m68k_line(emit, "lea %d(%%sp),%%sp", -emit->local_bias);
        else
            m68k_line(emit, "sub.l #%d,%%sp", emit->local_bias);
        m68k_line(emit, "move.l %%d0,-(%%sp)");
        m68k_line(emit, "move.l %%sp,%%d0");
        m68k_line(emit, "and.l #%d,%%d0", -(int)emit->realign);
        m68k_line(emit, "move.l %%d0,%s", base);
        m68k_line(emit, "move.l (%%sp),%%d0");
        m68k_line(emit, "move.l %s,%%sp", base);
    }
}

/* The epilogue, leaving through `exit`: a return, or a sibling call's
 * jump. */
static void m68k_epilogue(m68k_emit_t *emit, const char *exit)
{
    bool frameless = !emit->has_frame || (emit->wrapped && emit->block < anvil_mir_frame_block(emit->mir));
    if (!frameless) {
        char list[128];
        if (emit->num_saved_fprs) {
            char slot[M68K_OPERAND];
            m68k_register_list(emit->saved_fprs, emit->num_saved_fprs, m68k_fpr_names, list, sizeof(list));
            m68k_slot_operand(emit, emit->fpr_save_offset, 0, slot);
            m68k_line(emit, "fmovem.%s %s,%s", m68k_fp_reg_size(emit), slot, list);
        }
        if (emit->num_saved_gprs) {
            char slot[M68K_OPERAND];
            m68k_register_list(emit->saved_gprs, emit->num_saved_gprs, m68k_gpr_names, list, sizeof(list));
            m68k_slot_operand(emit, emit->gpr_save_offset, 0, slot);
            m68k_line(emit, "movem.l %s,%s", slot, list);
        }
        m68k_line(emit, "unlk %%fp");
    }
    m68k_line(emit, "%s", exit);
}

/* move.l `source`,`dst` unless the source is that register. */
static void m68k_copy_into(m68k_emit_t *emit, const char *source, const char *dst)
{
    if (strcmp(source, dst) != 0)
        m68k_line(emit, "move.l %s,%s", source, dst);
}

static void m68k_move_gpr(m68k_emit_t *emit, int dst, int src)
{
    m68k_copy_into(emit, m68k_gpr_names[src], m68k_gpr_names[dst]);
}

static const char *m68k_size_suffix(uint16_t bits)
{
    return bits <= 8 ? "b" : bits <= 16 ? "w" : "l";
}

static void m68k_move_fpr(m68k_emit_t *emit, int dst, int src)
{
    if (dst != src)
        m68k_line(emit, "fmove.%s %s,%s", m68k_fp_reg_size(emit), m68k_fpr_names[src], m68k_fpr_names[dst]);
}

/* A 32-bit constant into general register `reg`. */
static void m68k_load_constant(m68k_emit_t *emit, int reg, int64_t value)
{
    int32_t word = (int32_t)(uint32_t)value;
    if (m68k_is_data_reg(reg) && word >= INT8_MIN && word <= INT8_MAX)
        m68k_line(emit, "moveq #%" PRId32 ",%s", word, m68k_gpr_names[reg]);
    else if (!m68k_is_data_reg(reg) && word == 0)
        m68k_line(emit, "sub.l %s,%s", m68k_gpr_names[reg], m68k_gpr_names[reg]);
    else
        m68k_line(emit, "move.l #%" PRId32 ",%s", word, m68k_gpr_names[reg]);
}

static void m68k_emit_mov(m68k_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    if (!def || !info->has_imm) {
        emit->failed = true;
        return;
    }
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    int reg = m68k_phys(emit, info->def);
    if (emit->failed)
        return;
    if (def->reg_class == ANVIL_MIR_REG_FPR) {
        unsigned size = def->size_bits > 32 ? 8 : 4;
        uint64_t bits = size == 8 ? (uint64_t)info->imm : (uint64_t)info->imm & UINT64_C(0xffffffff);
        char operand[M68K_OPERAND];
        m68k_constant_operand(emit, bits, size, operand);
        m68k_line(emit, "fmove.%s %s,%s", m68k_fp_mem_size(def->size_bits), operand, m68k_fpr_names[reg]);
        return;
    }
    m68k_load_constant(emit, reg, info->imm);
}

static void m68k_emit_copy(m68k_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = m68k_info(emit, dst), *src_info = m68k_info(emit, src);
    int dst_reg = m68k_phys(emit, dst), src_reg = m68k_phys(emit, src);
    if (!dst_info || !src_info || emit->failed)
        return;
    if (dst_info->reg_class != src_info->reg_class) {
        emit->failed = true;
        return;
    }
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR) {
        m68k_move_fpr(emit, dst_reg, src_reg);
        return;
    }
    m68k_move_gpr(emit, dst_reg, src_reg);
    if (dst_reg != src_reg && m68k_is_data_reg(dst_reg))
        anvil_print_flags_set(&emit->flags, dst_reg, 4);
}

static void m68k_push(m68k_emit_t *emit, const char *operand)
{
    m68k_line(emit, "move.l %s,-(%%sp)", operand);
}

/* `mnemonic` source,dst where the source must be a data register,
 * immediate or memory: an address register goes through the stack.  A
 * word form reads the low word of an immediate or register. */
static void m68k_data_op(m68k_emit_t *emit, const char *mnemonic, anvil_mir_vreg_t source, int dst)
{
    char operand[M68K_OPERAND];
    bool word = strcmp(mnemonic + strlen(mnemonic) - 2, ".w") == 0;
    int64_t value;
    if (word && m68k_fold_constant(emit, source, &value))
        snprintf(operand, sizeof(operand), "#%d", (int)(int16_t)(uint16_t)value);
    else
        m68k_source(emit, source, operand);
    if (emit->failed)
        return;
    if (!m68k_use_is_data(emit, source)) {
        m68k_line(emit, "move.%s %s,-(%%sp)", word ? "w" : "l", operand);
        snprintf(operand, sizeof(operand), "(%%sp)+");
    }
    m68k_line(emit, "%s %s,%s", mnemonic, operand, m68k_gpr_names[dst]);
}

/* eor reads its register source only from a data register. */
static void m68k_xor(m68k_emit_t *emit, anvil_mir_vreg_t source, int dst)
{
    int64_t value;
    if (m68k_fold_constant(emit, source, &value)) {
        m68k_line(emit, "eor.l #%" PRId32 ",%s", (int32_t)(uint32_t)value, m68k_gpr_names[dst]);
        return;
    }
    int reg = m68k_phys(emit, source);
    if (emit->failed)
        return;
    if (m68k_is_data_reg(reg)) {
        m68k_line(emit, "eor.l %s,%s", m68k_gpr_names[reg], m68k_gpr_names[dst]);
        return;
    }
    m68k_push(emit, m68k_gpr_names[reg]);
    m68k_line(emit, "eor.l %s,(%%sp)", m68k_gpr_names[dst]);
    m68k_line(emit, "move.l (%%sp)+,%s", m68k_gpr_names[dst]);
}

static void m68k_add_constant(m68k_emit_t *emit, const char *base, int32_t value, int dst)
{
    if (value == 0)
        return;
    if (value >= 1 && value <= M68K_QUICK_MAX)
        m68k_line(emit, "%s.l #%" PRId32 ",%s", base[0] == 'a' ? "addq" : "subq", value, m68k_gpr_names[dst]);
    else if (value >= -M68K_QUICK_MAX && value <= -1)
        m68k_line(emit, "%s.l #%" PRId32 ",%s", base[0] == 'a' ? "subq" : "addq", -value, m68k_gpr_names[dst]);
    else
        m68k_line(emit, "%s.l #%" PRId32 ",%s", base, value, m68k_gpr_names[dst]);
}

/* Whether the printer calls a run-time routine for `info`: the facts are
 * built again after allocation, so a call the annotation did not see (and
 * whose clobbers the allocator therefore did not respect) fails. */
static bool m68k_prints_helper_call(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    if (!m68k_calls_helper(emit->features, &emit->isel, emit->mir, index, info))
        return false;
    uint64_t clobbers = emit->abi->call_gpr_clobbers;
    if ((info->clobbers[ANVIL_MIR_REG_GPR] & clobbers) != clobbers)
        emit->failed = true;
    return true;
}

/* A run-time routine of two word arguments into `dst`: d0 holds its
 * result. */
static void m68k_call_helper(m68k_emit_t *emit, const char *name, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs, int dst)
{
    char a[M68K_OPERAND], b[M68K_OPERAND];
    m68k_source(emit, rhs, b);
    m68k_push(emit, b);
    m68k_source(emit, lhs, a);
    m68k_push(emit, a);
    m68k_line(emit, "jsr %s", name);
    m68k_line(emit, "addq.l #%u,%%sp", 2 * M68K_WORD_BYTES);
    m68k_move_gpr(emit, dst, M68K_D0);
}

static const char *m68k_helper_name(const m68k_emit_t *emit, anvil_mir_opcode_t op)
{
    const anvil_runtime_helpers_t *helpers = emit->abi->runtime_helpers;
    switch (op) {
    case ANVIL_MIR_OP_MUL:
        return helpers->mul32;
    case ANVIL_MIR_OP_SDIV:
        return helpers->sdiv32;
    case ANVIL_MIR_OP_UDIV:
        return helpers->udiv32;
    case ANVIL_MIR_OP_SMOD:
        return helpers->smod32;
    default:
        return helpers->umod32;
    }
}

/* reg <<= shift, in steps of the immediate counts. */
static void m68k_shift_left(m68k_emit_t *emit, unsigned shift, const char *reg)
{
    while (shift > 0) {
        unsigned step = shift < M68K_QUICK_MAX ? shift : M68K_QUICK_MAX;
        m68k_line(emit, "lsl.l #%u,%s", step, reg);
        shift -= step;
    }
}

/* dst = lhs (shift) count.  A word's sign shifted down by 31 where shifts
 * take a cycle a bit (m68k_sign_shift): add.l moves it into the extend
 * bit, subx.l spreads it (0 or -1), neg.l makes the logical shift's 0 or
 * 1. */
static void m68k_shift(m68k_emit_t *emit, const char *mnemonic, anvil_mir_vreg_t lhs, anvil_mir_vreg_t count, int dst)
{
    int64_t value;
    char a[M68K_OPERAND];
    if (m68k_fold_constant(emit, count, &value)) {
        m68k_source(emit, lhs, a);
        m68k_copy_into(emit, a, m68k_gpr_names[dst]);
        if (m68k_sign_shift(emit->mir, emit->info, value)) {
            const char *reg = m68k_gpr_names[dst];
            m68k_line(emit, "add.l %s,%s", reg, reg);
            m68k_line(emit, "subx.l %s,%s", reg, reg);
            if (emit->info->op == ANVIL_MIR_OP_SHR)
                m68k_line(emit, "neg.l %s", reg);
            return;
        }
        if (value > 0)
            m68k_line(emit, "%s.l #%" PRId64 ",%s", mnemonic, value, m68k_gpr_names[dst]);
        return;
    }
    int count_reg = m68k_phys(emit, count);
    if (emit->failed)
        return;
    if (count_reg != dst && m68k_is_data_reg(count_reg)) {
        m68k_source(emit, lhs, a);
        m68k_copy_into(emit, a, m68k_gpr_names[dst]);
        m68k_line(emit, "%s.l %s,%s", mnemonic, m68k_gpr_names[count_reg], m68k_gpr_names[dst]);
        return;
    }
    /* The count in the result's register or an address register: kept on
     * the stack, shifted through a data register saved around it. */
    int temp = dst == M68K_D0 ? M68K_D1 : M68K_D0;
    m68k_push(emit, m68k_gpr_names[count_reg]);
    m68k_source(emit, lhs, a);
    m68k_copy_into(emit, a, m68k_gpr_names[dst]);
    m68k_push(emit, m68k_gpr_names[temp]);
    m68k_line(emit, "move.l %u(%%sp),%s", M68K_WORD_BYTES, m68k_gpr_names[temp]);
    m68k_line(emit, "%s.l %s,%s", mnemonic, m68k_gpr_names[temp], m68k_gpr_names[dst]);
    m68k_line(emit, "move.l (%%sp)+,%s", m68k_gpr_names[temp]);
    m68k_line(emit, "addq.l #%u,%%sp", M68K_WORD_BYTES);
}

static void m68k_emit_fp_binary(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info);

/* divsl.l/divul.l (rems.l/remu.l on ColdFire): the remainder into the
 * first register of the pair, the quotient into the second. */
static const char *m68k_remainder_op(const m68k_emit_t *emit, anvil_mir_opcode_t op)
{
    bool coldfire = m68k_coldfire(emit->features);
    if (op == ANVIL_MIR_OP_SMOD)
        return coldfire ? "rems.l" : "divsl.l";
    return coldfire ? "remu.l" : "divul.l";
}

/* The other operand of the reader of a folded load, in the result's
 * register first. */
static anvil_mir_vreg_t m68k_folded_other(m68k_emit_t *emit, size_t index)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    emit->fold_target = SIZE_MAX;
    return rhs == emit->fold_value ? lhs : rhs;
}

/* anvil_mir_keeps_flags_fn for an FPU compare, whose condition lives in
 * the FPU's status register: every instruction leaves it but the FPU's own
 * (a floating register defined or read) and calls. */
static bool m68k_keeps_fp_condition(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    if (info->op == ANVIL_MIR_OP_CALL || info->clobbers[ANVIL_MIR_REG_FPR])
        return false;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    if (def && def->reg_class == ANVIL_MIR_REG_FPR)
        return false;
    for (size_t use = 0; use < info->num_uses; use++) {
        anvil_mir_vreg_t value = anvil_mir_get_instr_use(mir, index, use);
        const anvil_mir_vreg_info_t *read = value == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, value);
        if (read && read->reg_class == ANVIL_MIR_REG_FPR)
            return false;
    }
    return true;
}

static unsigned m68k_unextended(const m68k_emit_t *emit, anvil_mir_vreg_t vreg);

/* x & c tested against zero (anvil_mir_isel_and_test) with c one bit of a
 * data register's value: btst sets Z from that bit and writes no register;
 * the compare then prints nothing. */
static bool m68k_and_test(m68k_emit_t *emit, size_t index, anvil_mir_vreg_t value)
{
    int64_t mask;
    if (index == emit->fold_target)
        return false;
    size_t compare = anvil_mir_isel_and_test(emit->mir, &emit->isel, index, m68k_keeps_flags, NULL, &mask);
    unsigned bit;
    if (compare == SIZE_MAX || mask < INT32_MIN || mask > (int64_t)UINT32_MAX ||
        anvil_mir_isel_mul_form((int64_t)(uint32_t)mask, 32, &bit) != ANVIL_MIR_MUL_SHIFT)
        return false;
    const anvil_regalloc_assignment_t *at = anvil_mir_get_assignment(emit->mir, value);
    unsigned narrow = m68k_unextended(emit, value);
    if (!at || at->spilled || !m68k_is_data_reg(at->phys_reg) || (narrow && bit >= narrow * 8))
        return false;
    m68k_line(emit, "btst #%u,%s", bit, m68k_gpr_names[at->phys_reg]);
    emit->test_at = compare;
    return true;
}

static void m68k_emit_binary(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    if (!def || lhs == ANVIL_MIR_NO_VREG || rhs == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    if (def->reg_class == ANVIL_MIR_REG_FPR) {
        m68k_emit_fp_binary(emit, index, info);
        return;
    }
    if (info->op == ANVIL_MIR_OP_AND && m68k_and_test(emit, index, lhs))
        return;
    int dst = m68k_phys(emit, info->def);
    if (emit->failed)
        return;
    const char *dst_name = m68k_gpr_names[dst];
    if (m68k_prints_helper_call(emit, index, info)) {
        m68k_call_helper(emit, m68k_helper_name(emit, info->op), lhs, rhs, dst);
        return;
    }
    bool data_only = info->op != ANVIL_MIR_OP_ADD && info->op != ANVIL_MIR_OP_SUB;
    if (data_only && !m68k_is_data_reg(dst)) {
        emit->failed = true;
        return;
    }
    if (index == emit->fold_target) {
        anvil_mir_vreg_t other = m68k_folded_other(emit, index);
        char a[M68K_OPERAND];
        if (m68k_phys(emit, other) != dst) {
            m68k_source(emit, other, a);
            m68k_copy_into(emit, a, dst_name);
        }
        const char *op = info->op == ANVIL_MIR_OP_ADD ? "add" : info->op == ANVIL_MIR_OP_SUB ? "sub" : info->op == ANVIL_MIR_OP_AND ? "and" : "or";
        m68k_line(emit, "%s.l %s,%s", op, emit->fold_memory, dst_name);
        if (m68k_is_data_reg(dst))
            anvil_print_flags_set(&emit->flags, dst, 4);
        return;
    }
    switch (info->op) {
    case ANVIL_MIR_OP_SHL:
        m68k_shift(emit, "lsl", lhs, rhs, dst);
        return;
    case ANVIL_MIR_OP_SHR:
        m68k_shift(emit, "lsr", lhs, rhs, dst);
        return;
    case ANVIL_MIR_OP_SAR:
        m68k_shift(emit, "asr", lhs, rhs, dst);
        return;
    default:
        break;
    }

    bool rhs_in_dst = !m68k_folded(emit, rhs) && m68k_phys(emit, rhs) == dst;
    bool lhs_in_dst = !m68k_folded(emit, lhs) && m68k_phys(emit, lhs) == dst;
    char a[M68K_OPERAND];
    if (rhs_in_dst && !lhs_in_dst) {
        if (anvil_mir_op_commutes(info->op)) {
            /* dst = rhs op lhs. */
            anvil_mir_vreg_t swapped = lhs;
            lhs = rhs;
            rhs = swapped;
        } else if (info->op == ANVIL_MIR_OP_SUB && m68k_is_data_reg(dst)) {
            m68k_line(emit, "neg.l %s", dst_name);
            m68k_source(emit, lhs, a);
            m68k_line(emit, "add.l %s,%s", a, dst_name);
            return;
        } else {
            /* The right operand moves to the stack before the left one
             * takes its register. */
            m68k_push(emit, dst_name);
            m68k_source(emit, lhs, a);
            m68k_copy_into(emit, a, dst_name);
            switch (info->op) {
            case ANVIL_MIR_OP_SUB:
                m68k_line(emit, "sub.l (%%sp)+,%s", dst_name);
                return;
            case ANVIL_MIR_OP_SDIV:
                m68k_line(emit, "divs.l (%%sp)+,%s", dst_name);
                return;
            case ANVIL_MIR_OP_UDIV:
                m68k_line(emit, "divu.l (%%sp)+,%s", dst_name);
                return;
            case ANVIL_MIR_OP_SMOD:
            case ANVIL_MIR_OP_UMOD: {
                const char *op = m68k_remainder_op(emit, info->op);
                m68k_line(emit, "move.l %s,%s", dst_name, m68k_gpr_names[M68K_PAIR_TEMP]);
                m68k_line(emit, "%s (%%sp)+,%s:%s", op, dst_name, m68k_gpr_names[M68K_PAIR_TEMP]);
                return;
            }
            default:
                emit->failed = true;
                return;
            }
        }
    }
    lhs_in_dst = !m68k_folded(emit, lhs) && m68k_phys(emit, lhs) == dst;
    size_t printed = emit->code.len;

    if (info->op == ANVIL_MIR_OP_SMOD || info->op == ANVIL_MIR_OP_UMOD) {
        /* divsl.l/divul.l (rems.l/remu.l on ColdFire) leave the remainder
         * in dst, the quotient in the temporary that held the dividend. */
        const char *op = m68k_remainder_op(emit, info->op);
        m68k_source(emit, lhs, a);
        m68k_line(emit, "move.l %s,%s", a, m68k_gpr_names[M68K_PAIR_TEMP]);
        char b[M68K_OPERAND];
        m68k_source(emit, rhs, b);
        if (!m68k_use_is_data(emit, rhs)) {
            m68k_push(emit, b);
            snprintf(b, sizeof(b), "(%%sp)+");
        }
        m68k_line(emit, "%s %s,%s:%s", op, b, dst_name, m68k_gpr_names[M68K_PAIR_TEMP]);
        return;
    }
    if (!lhs_in_dst) {
        m68k_source(emit, lhs, a);
        m68k_copy_into(emit, a, dst_name);
    }
    int64_t value;
    bool constant = m68k_fold_constant(emit, rhs, &value);
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
        if (constant) {
            m68k_add_constant(emit, info->op == ANVIL_MIR_OP_ADD ? "add" : "sub", (int32_t)(uint32_t)value, dst);
        } else {
            char b[M68K_OPERAND];
            m68k_source(emit, rhs, b);
            m68k_line(emit, "%s.l %s,%s", info->op == ANVIL_MIR_OP_ADD ? "add" : "sub", b, dst_name);
        }
        break;
    case ANVIL_MIR_OP_AND:
        m68k_data_op(emit, "and.l", rhs, dst);
        break;
    case ANVIL_MIR_OP_OR:
        m68k_data_op(emit, "or.l", rhs, dst);
        break;
    case ANVIL_MIR_OP_XOR:
        m68k_xor(emit, rhs, dst);
        break;
    case ANVIL_MIR_OP_MUL: {
        unsigned shift;
        if (m68k_folded_mul_shift(&emit->isel, emit->mir, index, info, &shift)) {
            m68k_shift_left(emit, shift, dst_name);
            return;
        }
        /* A product of at most 16 bits: the 16 x 16 -> 32 form. */
        m68k_data_op(emit, (emit->features & ANVIL_FEATURE_M68K_MUL32) ? "muls.l" : "muls.w", rhs, dst);
        return;
    }
    case ANVIL_MIR_OP_SDIV:
        m68k_data_op(emit, "divs.l", rhs, dst);
        return;
    case ANVIL_MIR_OP_UDIV:
        m68k_data_op(emit, "divu.l", rhs, dst);
        return;
    default:
        emit->failed = true;
        return;
    }
    if (emit->code.len != printed && m68k_is_data_reg(dst))
        anvil_print_flags_set(&emit->flags, dst, 4);
}

/* The rounding prefix of an FPU operation: fsadd/fdadd (68040, 68060,
 * ColdFire) round to the result's width; the 68881's fadd rounds to
 * extended (m68k_round). */
static const char *m68k_fp_precision(const m68k_emit_t *emit, uint16_t bits)
{
    return !(emit->features & ANVIL_FEATURE_M68K_FPU_ROUNDING) ? "" : bits > 32 ? "d" : "s";
}

/* A result an instruction left at the FPU's own precision (a converted
 * integer: extended on the 680x0, double on ColdFire) rounded to its width:
 * fsmove/fdmove where the FPU has them, else through the rounding slot. */
static void m68k_round_converted(m68k_emit_t *emit, int reg, uint16_t bits)
{
    if (!(emit->features & ANVIL_FEATURE_M68K_FPU_ROUNDING)) {
        m68k_round(emit, reg, bits);
        return;
    }
    m68k_line(emit, "f%smove.%s %s,%s", m68k_fp_precision(emit, bits), m68k_fp_reg_size(emit), m68k_fpr_names[reg], m68k_fpr_names[reg]);
}

static void m68k_emit_fp_binary(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    int dst = m68k_phys(emit, info->def);
    int lhs = m68k_phys(emit, anvil_mir_get_instr_use(emit->mir, index, 0));
    int rhs = m68k_phys(emit, anvil_mir_get_instr_use(emit->mir, index, 1));
    if (!def || emit->failed)
        return;
    const char *base;
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
        base = "add";
        break;
    case ANVIL_MIR_OP_SUB:
        base = "sub";
        break;
    case ANVIL_MIR_OP_MUL:
        base = "mul";
        break;
    case ANVIL_MIR_OP_FDIV:
        base = "div";
        break;
    default:
        emit->failed = true;
        return;
    }
    char mnemonic[16];
    if (index == emit->fold_target) {
        int other = m68k_phys(emit, m68k_folded_other(emit, index));
        if (emit->failed)
            return;
        m68k_move_fpr(emit, dst, other);
        m68k_line(emit, "f%s%s.%s %s,%s", m68k_fp_precision(emit, def->size_bits), base, m68k_fp_mem_size(def->size_bits), emit->fold_memory,
                  m68k_fpr_names[dst]);
        m68k_round(emit, dst, def->size_bits);
        return;
    }
    snprintf(mnemonic, sizeof(mnemonic), "f%s%s.%s", m68k_fp_precision(emit, def->size_bits), base, m68k_fp_reg_size(emit));
    if (rhs == dst && lhs != dst) {
        if (anvil_mir_op_commutes(info->op)) {
            rhs = lhs;
        } else if (info->op == ANVIL_MIR_OP_SUB) {
            /* x - y is x + (-y) (IEEE 754), the negation exact. */
            m68k_line(emit, "fneg.%s %s", m68k_fp_reg_size(emit), m68k_fpr_names[dst]);
            m68k_line(emit, "f%sadd.%s %s,%s", m68k_fp_precision(emit, def->size_bits), m68k_fp_reg_size(emit), m68k_fpr_names[lhs], m68k_fpr_names[dst]);
            m68k_round(emit, dst, def->size_bits);
            return;
        } else {
            m68k_line(emit, "fmove.%s %s,-(%%sp)", m68k_fp_reg_size(emit), m68k_fpr_names[rhs]);
            m68k_move_fpr(emit, dst, lhs);
            m68k_line(emit, "%s (%%sp)+,%s", mnemonic, m68k_fpr_names[dst]);
            m68k_round(emit, dst, def->size_bits);
            return;
        }
    } else {
        m68k_move_fpr(emit, dst, lhs);
    }
    m68k_line(emit, "%s %s,%s", mnemonic, m68k_fpr_names[rhs], m68k_fpr_names[dst]);
    m68k_round(emit, dst, def->size_bits);
}

/* The operations of m68k_scalar_isa: a square root, or a product's high
 * word from mulu.l/muls.l <ea>,Dh:Dl, its low word in the pair temporary. */
static void m68k_emit_scalar(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(m68k_scalar_isa, m68k_scalar_isa_count, emit->mir, index, info, emit->features);
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(emit->mir, index, 0);
    int dst = m68k_phys(emit, info->def);
    if (!isa || !def || a == ANVIL_MIR_NO_VREG || emit->failed) {
        emit->failed = true;
        return;
    }
    if (!m68k_high_product(info)) {
        m68k_line(emit, "f%s%s.%s %s,%s", m68k_fp_precision(emit, def->size_bits), isa->mnemonic, m68k_fp_reg_size(emit), m68k_reg(emit, a),
                  m68k_fpr_names[dst]);
        m68k_round(emit, dst, def->size_bits);
        return;
    }
    anvil_mir_vreg_t b = anvil_mir_get_instr_use(emit->mir, index, 1);
    if (b == ANVIL_MIR_NO_VREG || !m68k_is_data_reg(dst)) {
        emit->failed = true;
        return;
    }
    char factor[M68K_OPERAND];
    m68k_source(emit, a, factor);
    m68k_line(emit, "move.l %s,%s", factor, m68k_gpr_names[M68K_PAIR_TEMP]);
    m68k_source(emit, b, factor);
    if (!m68k_use_is_data(emit, b)) {
        m68k_push(emit, factor);
        snprintf(factor, sizeof(factor), "(%%sp)+");
    }
    m68k_line(emit, "%s %s,%s:%s", isa->mnemonic, factor, m68k_gpr_names[dst], m68k_gpr_names[M68K_PAIR_TEMP]);
}

static void m68k_emit_unary(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, index, 0);
    int dst = m68k_phys(emit, info->def);
    if (!def || src == ANVIL_MIR_NO_VREG || emit->failed)
        return;
    if (def->reg_class == ANVIL_MIR_REG_FPR) {
        const char *op = info->op == ANVIL_MIR_OP_FABS ? "fabs" : info->op == ANVIL_MIR_OP_NEG ? "fneg" : NULL;
        if (!op) {
            emit->failed = true;
            return;
        }
        m68k_line(emit, "%s.%s %s,%s", op, m68k_fp_reg_size(emit), m68k_reg(emit, src), m68k_fpr_names[dst]);
        return;
    }
    if (!m68k_is_data_reg(dst) || info->op == ANVIL_MIR_OP_FABS) {
        emit->failed = true;
        return;
    }
    char a[M68K_OPERAND];
    m68k_source(emit, src, a);
    m68k_copy_into(emit, a, m68k_gpr_names[dst]);
    m68k_line(emit, "%s.l %s", info->op == ANVIL_MIR_OP_NEG ? "neg" : "not", m68k_gpr_names[dst]);
}

/* The conditions: Bcc's of the integer compares in their signed and
 * unsigned orders, FBcc's of the IEEE predicates (every set of outcomes is
 * one; value 1, printed fj). */
static const anvil_mir_cond_code_t m68k_condition_codes[] = {
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 0},          {"ne", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_INTEGER, 0},
    {"lt", MIR_LT, ANVIL_MIR_ORDERS_SIGNED, 0},           {"le", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"gt", MIR_GT, ANVIL_MIR_ORDERS_SIGNED, 0},           {"ge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_SIGNED, 0},
    {"cs", MIR_LT, ANVIL_MIR_ORDERS_UNSIGNED, 0},         {"ls", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"hi", MIR_GT, ANVIL_MIR_ORDERS_UNSIGNED, 0},         {"cc", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_UNSIGNED, 0},
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_FP, 1},               {"ne", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"ogt", MIR_GT, ANVIL_MIR_ORDERS_FP, 1},              {"ule", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"oge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1},     {"ult", MIR_LT | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"olt", MIR_LT, ANVIL_MIR_ORDERS_FP, 1},              {"uge", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"ole", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1},     {"ugt", MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"ogl", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_FP, 1},     {"ueq", MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"or", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1}, {"un", MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
};

static const anvil_mir_cond_table_t m68k_conditions = {m68k_condition_codes, sizeof(m68k_condition_codes) / sizeof(m68k_condition_codes[0])};

static bool m68k_block_label(m68k_emit_t *emit, anvil_mir_block_t block, char out[M68K_OPERAND])
{
    anvil_strbuf_t label;
    anvil_strbuf_init(&label);
    bool ok = anvil_obj_emit_block_label(&label, emit->abi->format->local_label_prefix, emit->mir, anvil_mir_layout_target(&emit->layout, block));
    ok = ok && !label.failed && label.len < M68K_OPERAND;
    if (ok)
        snprintf(out, M68K_OPERAND, "%s", label.data);
    anvil_strbuf_destroy(&label);
    if (!ok)
        emit->failed = true;
    return ok;
}

static void m68k_jump(m68k_emit_t *emit, anvil_mir_block_t target)
{
    char label[M68K_OPERAND];
    if (anvil_mir_layout_falls_into(&emit->layout, emit->block, target) || !m68k_block_label(emit, target, label))
        return;
    m68k_line(emit, "jra %s", label);
}

/* A branch on `cond` to the true block, the false block otherwise
 * (anvil_mir_cond_branch_plan). */
static void m68k_branch(m68k_emit_t *emit, anvil_mir_cond_t cond, anvil_mir_block_t true_block, anvil_mir_block_t false_block)
{
    anvil_mir_branch_plan_t plan;
    if (!anvil_mir_cond_branch_plan(&m68k_conditions, cond, &emit->layout, emit->block, true_block, false_block, &plan)) {
        emit->failed = true;
        return;
    }
    for (size_t i = 0; i < plan.steps; i++) {
        char label[M68K_OPERAND];
        if (!m68k_block_label(emit, plan.target[i], label))
            return;
        m68k_line(emit, "%s%s %s", plan.code[i]->value ? "fj" : "j", plan.code[i]->name, label);
    }
    if (plan.jump != ANVIL_MIR_NO_BLOCK)
        m68k_jump(emit, plan.jump);
}

/* m68k_emit_t.unextended: a narrow load whose readers need only its own
 * bits (anvil_mir_isel_low_bits_only) is printed without its extension, and
 * an extension of one whose readers only test it with zero
 * (anvil_mir_isel_zero_tested_only) is a copy, its tests reading the
 * load's bytes alone. */
static bool m68k_unextended_values(m68k_emit_t *emit)
{
    size_t count = emit->isel.num_vregs, instrs = anvil_mir_num_instrs(emit->mir);
    emit->unextended = calloc(count ? count : 1, sizeof(*emit->unextended));
    if (!emit->unextended)
        return false;
    for (size_t v = 0; v < count; v++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, (anvil_mir_vreg_t)v);
        if (info && info->reg_class == ANVIL_MIR_REG_GPR && (info->size_bits == 8 || info->size_bits == 16) &&
            anvil_mir_isel_def_op(&emit->isel, (anvil_mir_vreg_t)v) == ANVIL_MIR_OP_LOAD && anvil_mir_isel_low_bits_only(&emit->isel, (anvil_mir_vreg_t)v))
            emit->unextended[v] = (uint8_t)anvil_mir_size_bytes(info->size_bits);
    }
    /* An extension stands for its source only as the value's one
     * definition. */
    uint8_t *definitions = calloc(count ? count : 1, sizeof(*definitions));
    if (!definitions)
        return false;
    for (size_t i = 0; i < instrs; i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(emit->mir, i, &info) && info.def < count && definitions[info.def] < UINT8_MAX)
            definitions[info.def]++;
    }
    for (bool grown = true; grown;) {
        grown = false;
        for (size_t i = 0; i < instrs; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(emit->mir, i, &info) || (info.op != ANVIL_MIR_OP_ZEXT && info.op != ANVIL_MIR_OP_SEXT) || info.num_uses != 1 ||
                info.def >= count || emit->unextended[info.def] || definitions[info.def] != 1 || !anvil_mir_isel_zero_tested_only(&emit->isel, info.def))
                continue;
            anvil_mir_vreg_t source = anvil_mir_get_instr_use(emit->mir, i, 0);
            if (source < count && emit->unextended[source]) {
                emit->unextended[info.def] = emit->unextended[source];
                grown = true;
            }
        }
    }
    free(definitions);
    return true;
}

/* The bytes of a value m68k_unextended_values left unextended (0: none). */
static unsigned m68k_unextended(const m68k_emit_t *emit, anvil_mir_vreg_t vreg)
{
    return emit->unextended && vreg < emit->isel.num_vregs ? emit->unextended[vreg] : 0;
}

static void m68k_emit_cmp(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    if (lhs == ANVIL_MIR_NO_VREG || rhs == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    anvil_mir_cond_t cond;
    if (!anvil_mir_cond_of_instr(emit->mir, index, info, &cond)) {
        emit->failed = true;
        return;
    }
    bool fp = cond.order == ANVIL_MIR_ORDER_FP;
    size_t last = anvil_mir_isel_flag_readers(emit->mir, &emit->isel, index, fp ? m68k_keeps_fp_condition : m68k_keeps_flags, NULL);
    if (index == emit->test_at) {
        /* The btst before it set Z (m68k_and_test, which found these
         * readers with the same facts and hook). */
        emit->test_at = SIZE_MAX;
        emit->failed |= last == SIZE_MAX;
    } else if (fp) {
        m68k_line(emit, "fcmp.%s %s,%s", m68k_fp_reg_size(emit), m68k_reg(emit, rhs), m68k_reg(emit, lhs));
    } else {
        bool equality = info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE;
        if (equality && m68k_unextended(emit, rhs)) {
            anvil_mir_vreg_t swapped = lhs;
            lhs = rhs;
            rhs = swapped;
        }
        /* A narrow load left unextended (m68k_unextended_values): only its
         * bytes, its other operand zero. */
        unsigned bytes = equality && m68k_unextended(emit, lhs) ? m68k_unextended(emit, lhs) : 4;
        int64_t value;
        bool zero = bytes < 4 || (m68k_fold_constant(emit, rhs, &value) && value == 0);
        int reg = m68k_phys(emit, lhs);
        if (!emit->failed && bytes < 4 && !m68k_is_data_reg(reg))
            emit->failed = true;
        if (emit->failed)
            return;
        if (zero && m68k_is_data_reg(reg)) {
            if (!equality || !anvil_print_flags_take(&emit->flags, &emit->code, reg, (int)bytes))
                m68k_line(emit, "tst.%s %s", m68k_size_suffix(bytes * 8), m68k_gpr_names[reg]);
        } else {
            char b[M68K_OPERAND];
            m68k_source(emit, rhs, b);
            m68k_line(emit, "cmp.l %s,%s", b, m68k_reg(emit, lhs));
        }
    }
    if (emit->failed)
        return;
    /* Read by the branches after it (a registerless compare's only reader
     * is the branch right after); the ZEXT readers among them read the
     * result too. */
    size_t extension;
    if (last != SIZE_MAX) {
        emit->fused = cond;
        emit->fused_def = info->def;
        emit->fused_last = last;
        if (!anvil_mir_isel_flag_extensions(emit->mir, index, last, &extension))
            return;
    }
    int dst = m68k_phys(emit, info->def);
    if (emit->failed || !m68k_is_data_reg(dst) || m68k_registerless(emit->mir, info->def)) {
        emit->failed = true;
        return;
    }
    const char *name = m68k_gpr_names[dst];
    const anvil_mir_cond_code_t *code = anvil_mir_cond_code(&m68k_conditions, cond);
    if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        m68k_line(emit, "moveq #%d,%s", anvil_mir_cond_always(cond) ? 1 : 0, name);
    } else if (!code || (!fp && last != SIZE_MAX)) {
        /* and.l would change the condition codes its readers read
         * (m68k_keeps_flags keeps no ZEXT). */
        emit->failed = true;
    } else if (!fp) {
        m68k_line(emit, "s%s %s", code->name, name);
        m68k_line(emit, "and.l #1,%s", name);
    } else {
        /* fScc traps on the 68060 and ColdFire has none: a branch, which
         * keeps the FPU's condition for the readers after. */
        char label[M68K_OPERAND];
        m68k_new_label(emit, label);
        m68k_line(emit, "moveq #1,%s", name);
        m68k_line(emit, "fj%s %s", code->name, label);
        m68k_line(emit, "moveq #0,%s", name);
        m68k_place_label(emit, label);
    }
}

static void m68k_emit_cond_branch(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    if (value == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    if (value == emit->fused_def && index <= emit->fused_last) {
        m68k_branch(emit, emit->fused, info->true_block, info->false_block);
        return;
    }
    int reg = m68k_phys(emit, value);
    if (emit->failed)
        return;
    if (m68k_is_data_reg(reg))
        m68k_line(emit, "tst.b %s", m68k_gpr_names[reg]);
    else
        m68k_line(emit, "cmpa.l #0,%s", m68k_gpr_names[reg]);
    m68k_branch(emit, anvil_mir_cond_nonzero(), info->true_block, info->false_block);
}

/* Extends the narrow value just loaded into data register `reg` by its
 * signedness (ColdFire ISA_B loads extend themselves). */
static void m68k_extend_loaded(m68k_emit_t *emit, int reg, uint16_t bits, bool is_signed)
{
    const char *name = m68k_gpr_names[reg];
    if (!is_signed) {
        m68k_line(emit, "and.l #%u,%s", bits <= 8 ? 0xffu : 0xffffu, name);
        return;
    }
    if (bits <= 8) {
        if (emit->features & ANVIL_FEATURE_M68K_EXTB) {
            m68k_line(emit, "extb.l %s", name);
            return;
        }
        m68k_line(emit, "ext.w %s", name);
    }
    m68k_line(emit, "ext.l %s", name);
}

/* `memory` as an FPU operand: ColdFire's FPU takes no indexed address
 * (GCC never gives it one), so its address goes to a0 first. */
static const char *m68k_fpu_memory(m68k_emit_t *emit, const char *memory)
{
    if (!m68k_coldfire(emit->features) || !strchr(memory, ','))
        return memory;
    m68k_line(emit, "lea %s,%%a0", memory);
    return "(%a0)";
}

/* A general or floating register loaded from `memory`. */
static void m68k_load_from(m68k_emit_t *emit, const anvil_mir_vreg_info_t *info, int reg, const char *memory)
{
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        m68k_line(emit, "fmove.%s %s,%s", m68k_fp_mem_size(info->size_bits), m68k_fpu_memory(emit, memory), m68k_fpr_names[reg]);
        return;
    }
    if (info->size_bits >= 32) {
        m68k_line(emit, "move.l %s,%s", memory, m68k_gpr_names[reg]);
        return;
    }
    if (!m68k_is_data_reg(reg)) {
        emit->failed = true;
        return;
    }
    if (emit->features & ANVIL_FEATURE_M68K_ISA_B) {
        m68k_line(emit, "%s.%s %s,%s", info->is_signed ? "mvs" : "mvz", m68k_size_suffix(info->size_bits), memory, m68k_gpr_names[reg]);
        return;
    }
    m68k_line(emit, "move.%s %s,%s", m68k_size_suffix(info->size_bits), memory, m68k_gpr_names[reg]);
    m68k_extend_loaded(emit, reg, info->size_bits, info->is_signed);
}

/* `value` stored to `memory`; a zero is a clr, except to a volatile location:
 * the 68000's clr reads its operand before writing it. */
static void m68k_store_to(m68k_emit_t *emit, anvil_mir_vreg_t value, const anvil_mir_vreg_info_t *info, const char *memory, bool is_volatile)
{
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        m68k_line(emit, "fmove.%s %s,%s", m68k_fp_mem_size(info->size_bits), m68k_reg(emit, value), m68k_fpu_memory(emit, memory));
        return;
    }
    char operand[M68K_OPERAND];
    int64_t constant;
    if (!is_volatile && m68k_fold_constant(emit, value, &constant) && constant == 0) {
        m68k_line(emit, "clr.%s %s", m68k_size_suffix(info->size_bits), memory);
        return;
    }
    m68k_source(emit, value, operand);
    m68k_line(emit, "move.%s %s,%s", m68k_size_suffix(info->size_bits), operand, memory);
    /* The move sets the condition codes from the value it stores. */
    if (!m68k_folded(emit, value) && m68k_is_data_reg(m68k_phys(emit, value)))
        anvil_print_flags_set(&emit->flags, m68k_phys(emit, value), anvil_mir_size_bytes(info->size_bits));
}

/* Whether general register `reg` holds `vreg`. */
static bool m68k_holds(const m68k_emit_t *emit, anvil_mir_vreg_t vreg, int reg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, vreg);
    return info && assignment && info->reg_class == ANVIL_MIR_REG_GPR && !assignment->spilled && assignment->phys_reg == reg;
}

/* An access at `memory`, (An) with no displacement, of `bytes` bytes and
 * through `base`, printed at instruction `index` (a load's reader when it
 * is folded there), whose `written` register (its loaded or stored value,
 * or the reader's result) is not An: when the next instruction of the
 * block that reads or writes An is an in-place add of `bytes` to it, the
 * access advances An itself, (An)+, and the add prints nothing. */
static void m68k_post_increment(m68k_emit_t *emit, size_t index, anvil_mir_vreg_t base, int written, unsigned bytes, char memory[M68K_OPERAND])
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, base);
    int reg = assignment && !assignment->spilled ? assignment->phys_reg : -1;
    char plain[M68K_OPERAND];
    if (emit->failed || !emit->skip || !anvil_mir_isel_materialize(&emit->isel, base) || !m68k_holds(emit, base, reg) || reg < M68K_A0 || reg == written)
        return;
    snprintf(plain, sizeof(plain), "0(%s)", m68k_gpr_names[reg]);
    if (strcmp(memory, plain) != 0)
        return;
    bool writes;
    anvil_mir_instr_info_t next;
    size_t at = anvil_mir_isel_next_gpr_access(emit->mir, index, reg, &writes);
    if (at == SIZE_MAX || emit->skip[at] || !anvil_mir_get_instr_info(emit->mir, at, &next))
        return;
    int64_t step;
    anvil_mir_vreg_t from = next.num_uses == 2 ? anvil_mir_get_instr_use(emit->mir, at, 0) : ANVIL_MIR_NO_VREG;
    if (next.op != ANVIL_MIR_OP_ADD || from == ANVIL_MIR_NO_VREG || !m68k_holds(emit, from, reg) || !m68k_holds(emit, next.def, reg) ||
        !anvil_mir_isel_constant(&emit->isel, anvil_mir_get_instr_use(emit->mir, at, 1), &step) || step != (int64_t)bytes)
        return;
    emit->skip[at] = true;
    snprintf(memory, M68K_OPERAND, "(%s)+", m68k_gpr_names[reg]);
}

/* A load whose only reader, shortly after, can take it as its source
 * operand (anvil_mir_isel_load_operand): a floating operation, or a 32-bit
 * add or subtract, or an and or or into a data register.  Its memory operand
 * waits for the reader when it needs no address computed first, nor (on
 * ColdFire, whose FPU takes none) an index for the FPU. */
static bool m68k_fold_load(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    bool fpr = def->reg_class == ANVIL_MIR_REG_FPR;
    if (emit->fold_target != SIZE_MAX || (fpr ? !(emit->features & ANVIL_FEATURE_M68K_FPU) : def->size_bits != 32))
        return false;
    anvil_mir_vreg_t other;
    anvil_mir_instr_info_t next;
    size_t reader = anvil_mir_isel_load_operand(emit->mir, &emit->isel, index, &other);
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, reader, &next))
        return false;
    if (!fpr) {
        bool logical = next.op == ANVIL_MIR_OP_AND || next.op == ANVIL_MIR_OP_OR;
        int dst = m68k_phys(emit, next.def);
        if (emit->failed || !(next.op == ANVIL_MIR_OP_ADD || next.op == ANVIL_MIR_OP_SUB || logical) || (logical && !m68k_is_data_reg(dst)))
            return false;
    }
    size_t printed = emit->code.len;
    m68k_memory(emit, index, info, 0, emit->fold_memory);
    if (emit->failed || emit->code.failed || emit->code.len != printed || (fpr && m68k_coldfire(emit->features) && strchr(emit->fold_memory, ','))) {
        emit->code.len = printed;
        if (emit->code.data)
            emit->code.data[printed] = '\0';
        return false;
    }
    const anvil_regalloc_assignment_t *result = anvil_mir_get_assignment(emit->mir, next.def);
    m68k_post_increment(emit, reader, anvil_mir_get_instr_use(emit->mir, index, 0), !fpr && result && !result->spilled ? result->phys_reg : -1,
                        anvil_mir_size_bytes(def->size_bits), emit->fold_memory);
    emit->fold_target = reader;
    emit->fold_value = info->def;
    return true;
}

static void m68k_emit_load(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    int reg = m68k_phys(emit, info->def);
    if (!def || emit->failed || m68k_fold_load(emit, index, info, def))
        return;
    char memory[M68K_OPERAND];
    m68k_memory(emit, index, info, 0, memory);
    m68k_post_increment(emit, index, anvil_mir_get_instr_use(emit->mir, index, 0), def->reg_class == ANVIL_MIR_REG_GPR ? reg : -1, anvil_mir_size_bytes(def->size_bits), memory);
    if (emit->failed)
        return;
    if (m68k_unextended(emit, info->def) && m68k_is_data_reg(reg)) {
        m68k_line(emit, "move.%s %s,%s", m68k_size_suffix(def->size_bits), memory, m68k_gpr_names[reg]);
        anvil_print_flags_set(&emit->flags, reg, (int)m68k_unextended(emit, info->def));
        return;
    }
    m68k_load_from(emit, def, reg, memory);
    /* Its last instruction (a move, extension or mask) leaves the flags
     * telling the whole register. */
    if (def->reg_class == ANVIL_MIR_REG_GPR && m68k_is_data_reg(reg))
        anvil_print_flags_set(&emit->flags, reg, 4);
}

static void m68k_emit_store(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *value_info = value != ANVIL_MIR_NO_VREG ? m68k_info(emit, value) : NULL;
    if (!value_info) {
        emit->failed = true;
        return;
    }
    char memory[M68K_OPERAND];
    m68k_memory(emit, index, info, 1, memory);
    bool in_register = value_info->reg_class == ANVIL_MIR_REG_GPR && anvil_mir_isel_materialize(&emit->isel, value);
    m68k_post_increment(emit, index, anvil_mir_get_instr_use(emit->mir, index, 1), in_register ? m68k_phys(emit, value) : -1, anvil_mir_size_bytes(value_info->size_bits),
                        memory);
    if (!emit->failed)
        m68k_store_to(emit, value, value_info, memory, info->memory_access.is_volatile);
}

/* Atomic operations (anvil_m68k_annotate_printer clobbers d0, d1 and a1):
 * the operands pass through the stack into a1 (the pointer), d1 (the
 * value or the desired one) and d0 (the expected one); the previous value
 * comes back in d0.  A read-modify-write retries cas until no other writer
 * came between its load and its store, its operand on the stack. */
static void m68k_emit_atomic(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    if (info->ir_op == ANVIL_OP_ATOMIC_FENCE)
        return;
    anvil_mir_vreg_t value = info->def != ANVIL_MIR_NO_VREG ? info->def : anvil_mir_get_instr_use(emit->mir, index, 1);
    const anvil_mir_vreg_info_t *type = value != ANVIL_MIR_NO_VREG ? m68k_info(emit, value) : NULL;
    if (!type || info->num_uses == 0 || info->num_uses > 3) {
        emit->failed = true;
        return;
    }
    static const int compare_exchange[] = {M68K_A1, M68K_D0, M68K_D1};
    static const int other[] = {M68K_A1, M68K_D1};
    const int *targets = info->ir_op == ANVIL_OP_ATOMIC_CMPXCHG ? compare_exchange : other;
    char operand[M68K_OPERAND];
    for (size_t use = 0; use < info->num_uses; use++) {
        m68k_source(emit, anvil_mir_get_instr_use(emit->mir, index, use), operand);
        m68k_push(emit, operand);
    }
    for (size_t use = info->num_uses; use-- > 0;)
        m68k_line(emit, "move.l (%%sp)+,%s", m68k_gpr_names[targets[use]]);

    const char *size = m68k_size_suffix(type->size_bits);
    switch (info->ir_op) {
    case ANVIL_OP_ATOMIC_LOAD:
        m68k_line(emit, "move.%s (%%a1),%%d0", size);
        break;
    case ANVIL_OP_ATOMIC_STORE:
        m68k_line(emit, "move.%s %%d1,(%%a1)", size);
        return;
    case ANVIL_OP_ATOMIC_CMPXCHG:
        m68k_line(emit, "cas.%s %%d0,%%d1,(%%a1)", size);
        break;
    case ANVIL_OP_ATOMIC_RMW: {
        char retry[M68K_OPERAND];
        m68k_new_label(emit, retry);
        m68k_line(emit, "move.%s (%%a1),%%d0", size);
        if (info->atomic.rmw == ANVIL_ATOMIC_EXCHANGE) {
            m68k_place_label(emit, retry);
            m68k_line(emit, "cas.%s %%d0,%%d1,(%%a1)", size);
            m68k_line(emit, "jne %s", retry);
            break;
        }
        m68k_push(emit, "%d1");
        m68k_place_label(emit, retry);
        switch (info->atomic.rmw) {
        case ANVIL_ATOMIC_ADD:
            m68k_line(emit, "move.l (%%sp),%%d1");
            m68k_line(emit, "add.l %%d0,%%d1");
            break;
        case ANVIL_ATOMIC_SUB:
            m68k_line(emit, "move.l %%d0,%%d1");
            m68k_line(emit, "sub.l (%%sp),%%d1");
            break;
        case ANVIL_ATOMIC_AND:
            m68k_line(emit, "move.l (%%sp),%%d1");
            m68k_line(emit, "and.l %%d0,%%d1");
            break;
        case ANVIL_ATOMIC_OR:
            m68k_line(emit, "move.l (%%sp),%%d1");
            m68k_line(emit, "or.l %%d0,%%d1");
            break;
        case ANVIL_ATOMIC_XOR:
            m68k_line(emit, "move.l (%%sp),%%d1");
            m68k_line(emit, "eor.l %%d0,%%d1");
            break;
        default:
            emit->failed = true;
            return;
        }
        m68k_line(emit, "cas.%s %%d0,%%d1,(%%a1)", size);
        m68k_line(emit, "jne %s", retry);
        m68k_line(emit, "addq.l #%u,%%sp", M68K_WORD_BYTES);
        break;
    }
    default:
        emit->failed = true;
        return;
    }
    if (info->def == ANVIL_MIR_NO_VREG)
        return;
    int def = m68k_phys(emit, info->def);
    if (emit->failed)
        return;
    if (type->size_bits < 32)
        m68k_extend_loaded(emit, M68K_D0, type->size_bits, type->is_signed);
    if (def != M68K_D0)
        m68k_line(emit, "move.l %%d0,%s", m68k_gpr_names[def]);
}

static void m68k_emit_spill(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, bool load)
{
    anvil_mir_spill_slot_info_t slot;
    if (info->spill_slot < 0 || (size_t)info->spill_slot >= emit->num_spill_offsets || !anvil_mir_get_spill_slot_info(emit->mir, info->spill_slot, &slot)) {
        emit->failed = true;
        return;
    }
    anvil_mir_vreg_t vreg = load ? info->def : anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *vinfo = m68k_info(emit, vreg);
    int reg = m68k_phys(emit, vreg);
    if (!vinfo || emit->failed)
        return;
    char memory[M68K_OPERAND];
    m68k_local_operand(emit, -1, emit->spill_offsets[info->spill_slot], 0, memory);
    if (vinfo->reg_class == ANVIL_MIR_REG_FPR) {
        const char *size = m68k_fp_mem_size(slot.size_bits);
        if (load)
            m68k_line(emit, "fmove.%s %s,%s", size, memory, m68k_fpr_names[reg]);
        else
            m68k_line(emit, "fmove.%s %s,%s", size, m68k_fpr_names[reg], memory);
        return;
    }
    if (load)
        m68k_line(emit, "move.l %s,%s", memory, m68k_gpr_names[reg]);
    else
        m68k_line(emit, "move.l %s,%s", m68k_gpr_names[reg], memory);
    /* A reload into a data register, or a store of one, sets the flags from
     * it (a reload into an address register leaves them). */
    if (m68k_is_data_reg(reg))
        anvil_print_flags_set(&emit->flags, reg, 4);
}

/* The incoming stack argument `offset` bytes into the caller's area:
 * above the return address, and the saved frame pointer with a frame. */
static void m68k_incoming_operand(m68k_emit_t *emit, int64_t offset, char memory[M68K_OPERAND])
{
    if (emit->has_frame)
        m68k_frame_operand(emit, M68K_FRAME_INCOMING_BYTES + offset, memory);
    else
        m68k_based_operand(emit, "%sp", M68K_WORD_BYTES + offset, memory);
}

static void m68k_emit_incoming(m68k_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    int reg = m68k_phys(emit, info->def);
    if (!def || !info->has_imm || info->imm < 0 || emit->failed) {
        emit->failed = true;
        return;
    }
    char memory[M68K_OPERAND];
    m68k_incoming_operand(emit, info->imm, memory);
    m68k_load_from(emit, def, reg, memory);
}

static void m68k_emit_call_stack_arg(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *value_info = value != ANVIL_MIR_NO_VREG ? m68k_info(emit, value) : NULL;
    if (!value_info || !info->has_imm || info->imm < 0 || info->imm > INT32_MAX) {
        emit->failed = true;
        return;
    }
    /* A sibling call's argument goes where the function's own arrived (one
     * there already was dropped before allocation). */
    char memory[M68K_OPERAND];
    if (info->tail)
        m68k_incoming_operand(emit, info->imm, memory);
    else
        m68k_based_operand(emit, "%sp", info->imm, memory);
    if (value_info->reg_class == ANVIL_MIR_REG_FPR) {
        m68k_store_to(emit, value, value_info, memory, false);
        return;
    }
    char operand[M68K_OPERAND];
    m68k_source(emit, value, operand);
    m68k_line(emit, "move.l %s,%s", operand, memory);
}

/* The address of memory operand `memory` into general register `reg`. */
static void m68k_load_address(m68k_emit_t *emit, const char *memory, int reg)
{
    if (m68k_is_data_reg(reg)) {
        m68k_line(emit, "lea %s,%%a0", memory);
        m68k_move_gpr(emit, reg, M68K_A0);
    } else {
        m68k_line(emit, "lea %s,%s", memory, m68k_gpr_names[reg]);
    }
}

/* The address `disp`(%fp) into general register `reg`. */
static void m68k_frame_address(m68k_emit_t *emit, int64_t disp, int reg)
{
    char memory[M68K_OPERAND];
    m68k_frame_operand(emit, disp, memory);
    m68k_load_address(emit, memory, reg);
}

static void m68k_emit_frame_addr(m68k_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    int offset;
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    int reg = m68k_phys(emit, info->def);
    char memory[M68K_OPERAND];
    if (emit->failed || !m68k_frame_slot_offset(emit, info->frame_slot, &offset))
        return;
    m68k_local_operand(emit, info->frame_slot, offset, info->has_imm ? info->imm : 0, memory);
    m68k_load_address(emit, memory, reg);
}

static void m68k_emit_symbol_addr(m68k_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    int reg = m68k_phys(emit, info->def);
    if (emit->failed || !info->symbol || info->symbol_got) {
        emit->failed = true;
        return;
    }
    char addend[ANVIL_ASM_ADDEND_SIZE], symbol[M68K_OPERAND];
    if (!m68k_symbol(emit, info->symbol, symbol))
        return;
    anvil_asm_addend(addend, info->has_imm ? info->imm : 0);
    if (m68k_is_data_reg(reg))
        m68k_line(emit, "move.l #%s%s,%s", symbol, addend, m68k_gpr_names[reg]);
    else
        m68k_line(emit, "lea %s%s,%s", symbol, addend, m68k_gpr_names[reg]);
}

/* sp copied out, or set back (movea.l into sp); the frame is released
 * through fp (unlk), wherever sp then is. */
static void m68k_emit_stack_extent(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    bool save = info->op == ANVIL_MIR_OP_STACK_SAVE;
    int reg = m68k_phys(emit, save ? info->def : anvil_mir_get_instr_use(emit->mir, index, 0));
    if (emit->failed || reg < 0)
        return;
    if (save)
        m68k_line(emit, "move.l %%sp,%s", m68k_gpr_names[reg]);
    else
        m68k_line(emit, "move.l %s,%%sp", m68k_gpr_names[reg]);
}

static void m68k_emit_dyn_alloca(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t count = anvil_mir_get_instr_use(emit->mir, index, 0);
    int dst = m68k_phys(emit, info->def);
    if (count == ANVIL_MIR_NO_VREG || !info->has_imm || info->imm <= 0 || info->imm > INT32_MAX || emit->failed) {
        emit->failed = true;
        return;
    }
    const char *temp = m68k_gpr_names[M68K_PAIR_TEMP];
    char operand[M68K_OPERAND];
    m68k_source(emit, count, operand);
    int64_t size = info->imm;
    if (m68k_prints_helper_call(emit, index, info)) {
        m68k_line(emit, "move.l #%" PRId64 ",-(%%sp)", size);
        m68k_push(emit, operand);
        m68k_line(emit, "jsr %s", emit->abi->runtime_helpers->mul32);
        m68k_line(emit, "addq.l #%u,%%sp", 2 * M68K_WORD_BYTES);
        m68k_line(emit, "move.l %%d0,%s", temp);
    } else {
        m68k_line(emit, "move.l %s,%s", operand, temp);
        unsigned shift;
        if (anvil_mir_isel_mul_form(size, 32, &shift) == ANVIL_MIR_MUL_SHIFT) {
            m68k_shift_left(emit, shift, temp);
        } else if (m68k_coldfire(emit->features)) {
            m68k_line(emit, "move.l #%" PRId64 ",-(%%sp)", size);
            m68k_line(emit, "muls.l (%%sp)+,%s", temp);
        } else {
            m68k_line(emit, "muls.l #%" PRId64 ",%s", size, temp);
        }
    }
    m68k_line(emit, "addq.l #%u,%s", M68K_STACK_ALIGNMENT - 1, temp);
    m68k_line(emit, "and.l #-%u,%s", M68K_STACK_ALIGNMENT, temp);
    m68k_line(emit, "sub.l %s,%%sp", temp);
    m68k_line(emit, "move.l %%sp,%s", m68k_gpr_names[dst]);
    m68k_add_constant(emit, "add", emit->outgoing_size, dst);
}

static void m68k_fp_from_gpr(m68k_emit_t *emit, const char *format, anvil_mir_vreg_t src, int dst)
{
    int reg = m68k_phys(emit, src);
    if (emit->failed)
        return;
    if (m68k_is_data_reg(reg)) {
        m68k_line(emit, "fmove.%s %s,%s", format, m68k_gpr_names[reg], m68k_fpr_names[dst]);
        return;
    }
    m68k_push(emit, m68k_gpr_names[reg]);
    m68k_line(emit, "fmove.%s (%%sp)+,%s", format, m68k_fpr_names[dst]);
}

static void m68k_emit_cast(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *def = m68k_info(emit, info->def);
    const anvil_mir_vreg_info_t *src_info = src != ANVIL_MIR_NO_VREG ? m68k_info(emit, src) : NULL;
    int dst = m68k_phys(emit, info->def);
    if (!def || !src_info || emit->failed) {
        emit->failed = true;
        return;
    }
    const char *dst_name = def->reg_class == ANVIL_MIR_REG_FPR ? m68k_fpr_names[dst] : m68k_gpr_names[dst];
    switch (info->op) {
    case ANVIL_MIR_OP_TRUNC:
        m68k_emit_copy(emit, info->def, src);
        return;
    case ANVIL_MIR_OP_BITCAST:
        if (def->reg_class == src_info->reg_class) {
            m68k_emit_copy(emit, info->def, src);
        } else if (def->reg_class == ANVIL_MIR_REG_FPR && def->size_bits == 32) {
            m68k_fp_from_gpr(emit, "s", src, dst);
        } else if (src_info->reg_class == ANVIL_MIR_REG_FPR && src_info->size_bits == 32 && m68k_is_data_reg(dst)) {
            m68k_line(emit, "fmove.s %s,%s", m68k_reg(emit, src), dst_name);
        } else {
            emit->failed = true;
        }
        return;
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT: {
        bool sign = info->op == ANVIL_MIR_OP_SEXT;
        int src_reg = m68k_phys(emit, src);
        if (emit->failed || !m68k_is_data_reg(dst)) {
            emit->failed = true;
            return;
        }
        if (m68k_unextended(emit, info->def) ||
            (!m68k_unextended(emit, src) &&
             anvil_mir_isel_already_extended(&emit->isel, src, src_info, anvil_mir_size_bytes(src_info->size_bits), anvil_mir_size_bytes(def->size_bits), sign, 4))) {
            m68k_move_gpr(emit, dst, src_reg);
            return;
        }
        if ((emit->features & ANVIL_FEATURE_M68K_ISA_B) && src_info->size_bits <= 16 && m68k_is_data_reg(src_reg)) {
            m68k_line(emit, "%s.%s %s,%s", sign ? "mvs" : "mvz", m68k_size_suffix(src_info->size_bits), m68k_gpr_names[src_reg], dst_name);
            return;
        }
        m68k_move_gpr(emit, dst, src_reg);
        if (sign && src_info->size_bits <= 8 && def->size_bits <= 16) {
            m68k_line(emit, "ext.w %s", dst_name);
            return;
        }
        if (src_info->size_bits < 32)
            m68k_extend_loaded(emit, dst, src_info->size_bits, sign);
        return;
    }
    case ANVIL_MIR_OP_SITOFP:
        /* Every word is a double. */
        m68k_fp_from_gpr(emit, "l", src, dst);
        if (def->size_bits == 32)
            m68k_round_converted(emit, dst, def->size_bits);
        return;
    case ANVIL_MIR_OP_UITOFP: {
        /* As signed, then 2^32 more for a word with its top bit set. */
        char label[M68K_OPERAND], two32[M68K_OPERAND];
        m68k_fp_from_gpr(emit, "l", src, dst);
        m68k_new_label(emit, label);
        m68k_line(emit, "tst.l %s", m68k_reg(emit, src));
        m68k_line(emit, "jpl %s", label);
        m68k_constant_operand(emit, M68K_DOUBLE_2_POW_32, 8, two32);
        m68k_line(emit, "fadd.d %s,%s", two32, dst_name);
        m68k_place_label(emit, label);
        /* Exact as a double. */
        if (def->size_bits == 32)
            m68k_round_converted(emit, dst, def->size_bits);
        return;
    }
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI: {
        if (!m68k_is_data_reg(dst)) {
            emit->failed = true;
            return;
        }
        const char *temp = m68k_fpr_names[M68K_FP_TEMP];
        m68k_line(emit, "fintrz.%s %s,%s", m68k_fp_reg_size(emit), m68k_reg(emit, src), temp);
        if (info->op == ANVIL_MIR_OP_FPTOSI || def->size_bits < 32) {
            m68k_line(emit, "fmove.l %s,%s", temp, dst_name);
            return;
        }
        /* At or above 2^31: 2^31 less, then the top bit set. */
        char two31[M68K_OPERAND], high[M68K_OPERAND], done[M68K_OPERAND];
        m68k_new_label(emit, high);
        m68k_new_label(emit, done);
        m68k_constant_operand(emit, M68K_DOUBLE_2_POW_31, 8, two31);
        m68k_line(emit, "fcmp.d %s,%s", two31, temp);
        m68k_line(emit, "fjoge %s", high);
        m68k_line(emit, "fmove.l %s,%s", temp, dst_name);
        m68k_line(emit, "jra %s", done);
        m68k_place_label(emit, high);
        m68k_constant_operand(emit, M68K_DOUBLE_2_POW_31, 8, two31);
        m68k_line(emit, "fsub.d %s,%s", two31, temp);
        m68k_line(emit, "fmove.l %s,%s", temp, dst_name);
        m68k_line(emit, "bchg #31,%s", dst_name);
        m68k_place_label(emit, done);
        return;
    }
    case ANVIL_MIR_OP_FPEXT:
        m68k_emit_copy(emit, info->def, src);
        return;
    case ANVIL_MIR_OP_FPTRUNC:
        if (emit->features & ANVIL_FEATURE_M68K_FPU_ROUNDING) {
            m68k_line(emit, "fsmove.%s %s,%s", m68k_fp_reg_size(emit), m68k_reg(emit, src), dst_name);
            return;
        }
        m68k_emit_copy(emit, info->def, src);
        m68k_round(emit, dst, 32);
        return;
    default:
        emit->failed = true;
        return;
    }
}

static bool m68k_returns_pointer(const m68k_emit_t *emit)
{
    const anvil_func_t *func = emit->func;
    if (!func || !func->type || func->type->kind != ANVIL_TYPE_FUNC)
        return false;
    anvil_type_t *ret = func->type->data.func.ret;
    if (ret && ret->kind == ANVIL_TYPE_PTR)
        return true;
    for (size_t i = 0; i < func->type->data.func.num_params && i < func->num_params; i++) {
        if (anvil_type_func_param_attr(func->type, i) != ANVIL_PARAM_SRET)
            continue;
        /* A result returned in d0 (d0:d1) leaves no pointer to return. */
        m68k_agg_plan_t plan;
        const anvil_value_t *param = func->params[i];
        return param && anvil_m68k_classify_aggregate(param->type->data.pointee, true, emit->features, &plan) &&
               plan.placement == M68K_AGG_INDIRECT;
    }
    return false;
}

/* A call, or a sibling call: the epilogue, then a jump.  A sibling call's
 * indirect target moves to a1 first, a register the epilogue does not
 * restore (the convention lets a call change it). */
static void m68k_emit_call(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    char exit[M68K_OPERAND + 16];
    if (info->symbol && info->symbol[0]) {
        char symbol[M68K_OPERAND];
        if (info->symbol_got || !m68k_symbol(emit, info->symbol, symbol)) {
            emit->failed = true;
            return;
        }
        snprintf(exit, sizeof(exit), "%s %s", info->tail ? "jmp" : "jsr", symbol);
    } else {
        anvil_mir_vreg_t target = anvil_mir_get_instr_use(emit->mir, index, 0);
        int reg = m68k_phys(emit, target);
        if (target == ANVIL_MIR_NO_VREG || emit->failed) {
            emit->failed = true;
            return;
        }
        int through = info->tail ? M68K_A1 : m68k_is_data_reg(reg) ? M68K_A0 : reg;
        m68k_move_gpr(emit, through, reg);
        snprintf(exit, sizeof(exit), "%s (%s)", info->tail ? "jmp" : "jsr", m68k_gpr_names[through]);
    }
    if (info->tail) {
        m68k_epilogue(emit, exit);
        return;
    }
    m68k_line(emit, "%s", exit);
    /* A floating result comes back in fp0 at the callee's precision: GCC's
     * 68881 code (libgcc's __floatdidf included) returns it in extended
     * precision, so it is rounded to its width as every FPU result is. */
    const anvil_mir_vreg_info_t *result = info->def == ANVIL_MIR_NO_VREG ? NULL : m68k_info(emit, info->def);
    if (result && result->reg_class == ANVIL_MIR_REG_FPR)
        m68k_round_converted(emit, m68k_phys(emit, info->def), result->size_bits);
}

static void m68k_emit_ret(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_sibling_return(emit->mir, index))
        return;
    if (info->num_uses > 0) {
        /* Lowering copied the value into its fixed result register. */
        anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
        const anvil_mir_vreg_info_t *value_info = m68k_info(emit, value);
        int reg = m68k_phys(emit, value);
        if (!value_info || emit->failed)
            return;
        if (value_info->reg_class == ANVIL_MIR_REG_GPR && reg == M68K_D0 && m68k_returns_pointer(emit))
            m68k_line(emit, "move.l %%d0,%%a0");
    }
    m68k_epilogue(emit, "rts");
}

bool m68k_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)index;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    bool sets = info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB || info->op == ANVIL_MIR_OP_AND || info->op == ANVIL_MIR_OP_OR ||
                info->op == ANVIL_MIR_OP_XOR;
    return sets && def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits == 32;
}

/* Whether the code printed since `printed` is one add, subtract, load
 * of an effective address or move into an address register (adda, addq,
 * suba, subq, lea, movea), which leave the condition codes alone. */
static bool m68k_printed_keeps_flags(const m68k_emit_t *emit, size_t printed)
{
    static const char *const forms[] = {"\tadd", "\tsub", "\tlea ", "\tmove."};
    const char *line = emit->code.data + printed;
    size_t length = emit->code.len - printed;
    const char *end = memchr(line, '\n', length);
    if (emit->code.failed || !end || (size_t)(end - line) + 1 != length || length < 5 || memcmp(end - 4, ",%a", 3) != 0 || end[-1] < '0' || end[-1] > '5')
        return false;
    for (size_t form = 0; form < sizeof(forms) / sizeof(forms[0]); form++)
        if (strncmp(line, forms[form], strlen(forms[form])) == 0)
            return true;
    return false;
}

/* anvil_mir_keeps_flags_fn: whether instruction `index` prints code that
 * leaves the condition codes.  A move sets N and Z from the data it moves
 * (and clears V and C), into a data register or memory alike, unless it
 * writes an address register (movea); the FPU's moves change only its own
 * status register.  Every other instruction is taken to change them (what
 * the printer knows it printed, an add or lea into an address register,
 * m68k_printed_keeps_flags tells).  Before allocation (gathering the flag
 * readers) no move has an address register yet: only the FPU's keep them. */
bool m68k_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    if (!anvil_mir_isel_moves_data(info->op))
        return false;
    anvil_mir_vreg_t moved = info->op == ANVIL_MIR_OP_SPILL_STORE ? anvil_mir_get_instr_use(mir, index, 0) : info->def;
    const anvil_mir_vreg_info_t *value = moved == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, moved);
    if (value && value->reg_class == ANVIL_MIR_REG_FPR)
        return true;
    const anvil_regalloc_assignment_t *to = info->op == ANVIL_MIR_OP_SPILL_STORE ? NULL : anvil_mir_get_assignment(mir, info->def);
    return value && to && !to->spilled && !m68k_is_data_reg(to->phys_reg);
}

static void m68k_emit_instr(m68k_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    if (!anvil_mir_isel_registerless_ok(emit->mir, &emit->isel, index, info)) {
        emit->failed = true;
        return;
    }
    emit->index = index;
    emit->info = info;
    if (emit->skip && emit->skip[index])
        return;
    switch (info->op) {
    case ANVIL_MIR_OP_MOV:
        m68k_emit_mov(emit, info);
        return;
    case ANVIL_MIR_OP_COPY: {
        anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, index, 0);
        if (src == ANVIL_MIR_NO_VREG)
            emit->failed = true;
        else
            m68k_emit_copy(emit, info->def, src);
        return;
    }
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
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
        m68k_emit_binary(emit, index, info);
        return;
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_FABS:
        m68k_emit_unary(emit, index, info);
        return;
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
        m68k_emit_cast(emit, index, info);
        return;
    case ANVIL_MIR_OP_FCMP:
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
        m68k_emit_cmp(emit, index, info);
        return;
    case ANVIL_MIR_OP_LOAD:
        m68k_emit_load(emit, index, info);
        return;
    case ANVIL_MIR_OP_STORE:
        m68k_emit_store(emit, index, info);
        return;
    case ANVIL_MIR_OP_ATOMIC:
        m68k_emit_atomic(emit, index, info);
        return;
    case ANVIL_MIR_OP_SCALAR:
        m68k_emit_scalar(emit, index, info);
        return;
    case ANVIL_MIR_OP_FRAME_ADDR:
        m68k_emit_frame_addr(emit, info);
        return;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        m68k_emit_symbol_addr(emit, info);
        return;
    case ANVIL_MIR_OP_DYN_ALLOCA:
        m68k_emit_dyn_alloca(emit, index, info);
        return;
    case ANVIL_MIR_OP_STACK_SAVE:
    case ANVIL_MIR_OP_STACK_RESTORE:
        m68k_emit_stack_extent(emit, index, info);
        return;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        m68k_emit_incoming(emit, info);
        return;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        m68k_emit_call_stack_arg(emit, index, info);
        return;
    case ANVIL_MIR_OP_VA_START: {
        int reg = m68k_phys(emit, info->def);
        if (!emit->failed && emit->has_frame)
            m68k_frame_address(emit, M68K_FRAME_INCOMING_BYTES + info->imm, reg);
        else
            emit->failed = true;
        return;
    }
    case ANVIL_MIR_OP_CALL:
        m68k_emit_call(emit, index, info);
        return;
    case ANVIL_MIR_OP_CALL_RESULT:
    case ANVIL_MIR_OP_RET_VALUE_PART:
    case ANVIL_MIR_OP_KEEPALIVE:
        /* Fixed registers the call or the return already use. */
        return;
    case ANVIL_MIR_OP_RET:
        m68k_emit_ret(emit, index, info);
        return;
    case ANVIL_MIR_OP_BR:
        m68k_jump(emit, info->true_block);
        return;
    case ANVIL_MIR_OP_BR_COND:
        m68k_emit_cond_branch(emit, index, info);
        return;
    case ANVIL_MIR_OP_SPILL_LOAD:
        m68k_emit_spill(emit, index, info, true);
        return;
    case ANVIL_MIR_OP_SPILL_STORE:
        m68k_emit_spill(emit, index, info, false);
        return;
    default:
        emit->failed = true;
        return;
    }
}

static void m68k_emit_header(m68k_emit_t *emit)
{
    char name[M68K_OPERAND];
    if (!m68k_symbol(emit, anvil_mir_func_name(emit->mir), name))
        return;
    const anvil_obj_format_t *format = emit->abi->format;
    anvil_strbuf_append(&emit->code, format->text_section);
    anvil_obj_emit_binding(&emit->code, format, anvil_mir_func_linkage(emit->mir), name);
    anvil_strbuf_append(&emit->code, "\t.p2align 1\n");
    anvil_strbuf_appendf(&emit->code, "\t.type %s, @function\n%s:\n", name, name);
}

static void m68k_emit_rodata(m68k_emit_t *emit)
{
    const anvil_obj_format_t *format = emit->abi->format;
    if (!anvil_gnu_emit_mir_strings(&emit->code, emit->mir, format, 1)) {
        emit->failed = true;
        return;
    }
    if (!emit->num_constants)
        return;
    anvil_strbuf_append(&emit->code, format->rodata_section);
    anvil_obj_emit_align(&emit->code, 4);
    for (size_t i = 0; i < emit->num_constants; i++) {
        uint64_t bits = emit->constants[i].bits;
        anvil_strbuf_appendf(&emit->code, "%s%s_fpc%zu:\n", format->local_label_prefix, anvil_mir_func_name(emit->mir), i);
        if (emit->constants[i].size == 8)
            anvil_strbuf_appendf(&emit->code, "\t.long %u, %u\n", (unsigned)(uint32_t)(bits >> 32), (unsigned)(uint32_t)bits);
        else
            anvil_strbuf_appendf(&emit->code, "\t.long %u\n", (unsigned)(uint32_t)bits);
    }
}

bool anvil_m68k_emit_mir(const anvil_mir_func_t *mir, const anvil_func_t *func, char **output, size_t *len)
{
    if (!mir || !output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;
    if (!anvil_m68k_verify_mir_legal(mir, NULL, 0))
        return false;

    m68k_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.mir = mir;
    emit.func = func;
    emit.abi = &anvil_m68k_sysv_abi;
    emit.features = anvil_mir_func_cpu_features(mir);
    anvil_strbuf_init(&emit.code);
    if (!anvil_mir_isel_facts_build(&emit.isel, mir, m68k_takes_immediate, m68k_takes_symbol, NULL, (void *)mir)) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    if (!m68k_prepare_frame(&emit) || !anvil_mir_layout_build(&emit.layout, mir)) {
        anvil_mir_layout_destroy(&emit.layout);
        anvil_mir_isel_facts_destroy(&emit.isel);
        anvil_strbuf_destroy(&emit.code);
        free(emit.spill_offsets);
        free(emit.frame_slot_offsets);
        return false;
    }

    emit.skip = calloc(anvil_mir_num_instrs(mir) ? anvil_mir_num_instrs(mir) : 1, sizeof(*emit.skip));
    emit.failed = !emit.skip || !m68k_unextended_values(&emit);
    m68k_emit_header(&emit);
    anvil_dwarf_lines_begin(&emit.lines, &emit.code, emit.abi->format, mir);
    emit.wrapped = emit.has_frame && anvil_mir_isel_frameless_prefix(mir, &emit.isel, anvil_mir_frame_block(mir));
    if (emit.has_frame && !emit.wrapped)
        m68k_frame_entry(&emit);

    size_t num_blocks = anvil_mir_num_blocks(mir);
    for (size_t b = 0; b < num_blocks && !emit.failed && !emit.code.failed; b++) {
        if (emit.layout.skip[b])
            continue;
        if (!anvil_obj_emit_block_label(&emit.code, emit.abi->format->local_label_prefix, mir, (anvil_mir_block_t)b)) {
            emit.failed = true;
            break;
        }
        anvil_strbuf_append(&emit.code, ":\n");
        emit.block = (anvil_mir_block_t)b;
        emit.fused_def = ANVIL_MIR_NO_VREG;
        emit.test_at = SIZE_MAX;
        emit.fold_target = SIZE_MAX;
        anvil_print_flags_reset(&emit.flags);
        bool frame_entry = emit.wrapped && b == anvil_mir_frame_block(mir);
        anvil_dwarf_lines_block(&emit.lines, &emit.code, frame_entry);
        if (frame_entry)
            m68k_frame_entry(&emit);
        for (size_t i = 0; i < anvil_mir_num_instrs(mir) && !emit.failed; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info)) {
                emit.failed = true;
                break;
            }
            if (info.block != (anvil_mir_block_t)b)
                continue;
            anvil_dwarf_lines_instr(&emit.lines, &emit.code, i);
            size_t printed = emit.code.len;
            m68k_emit_instr(&emit, i, &info);
            anvil_print_flags_after(&emit.flags, mir, i, &info, emit.code.len != printed && !m68k_printed_keeps_flags(&emit, printed), m68k_keeps_flags, NULL);
            anvil_dwarf_lines_instr_done(&emit.lines, &emit.code);
        }
    }
    if (!emit.failed) {
        char name[M68K_OPERAND];
        anvil_dwarf_lines_end(&emit.lines, &emit.code, m68k_slot_location, &emit);
        if (m68k_symbol(&emit, anvil_mir_func_name(mir), name))
            anvil_strbuf_appendf(&emit.code, "\t.size %s, .-%s\n", name, name);
        m68k_emit_rodata(&emit);
    }

    free(emit.constants);
    free(emit.skip);
    free(emit.unextended);
    anvil_mir_isel_facts_destroy(&emit.isel);
    anvil_mir_layout_destroy(&emit.layout);
    free(emit.spill_offsets);
    free(emit.frame_slot_offsets);
    if (emit.failed || emit.code.failed) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    return anvil_obj_finish_text(NULL, mir, &emit.code, emit.abi->format, false, output, len) == ANVIL_OK;
}
