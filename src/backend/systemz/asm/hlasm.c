#include "../systemz_internal.h"
#include "../../common/asm_addend.h"
#include "../../common/ir_lower.h"

/* The general-register forms of one operation on a word and on a
 * doubleword (a storage form also has the word's RXY spelling, for a 20-bit
 * displacement): logical adds and subtracts (never an overflow interrupt),
 * the distinct-operands forms (K; the 64-bit shifts name their source on
 * every z/Architecture model) and the storage-operand forms. */
typedef enum {
    SYSTEMZ_COPY,
    SYSTEMZ_XOR,
    SYSTEMZ_OR,
    SYSTEMZ_AND,
    SYSTEMZ_ADD,
    SYSTEMZ_SUB,
    SYSTEMZ_ADD_DISTINCT,
    SYSTEMZ_SUB_DISTINCT,
    SYSTEMZ_AND_DISTINCT,
    SYSTEMZ_OR_DISTINCT,
    SYSTEMZ_XOR_DISTINCT,
    SYSTEMZ_AND_COMPLEMENT,
    SYSTEMZ_OR_COMPLEMENT,
    SYSTEMZ_NOT_XOR,
    SYSTEMZ_NOT_AND,
    SYSTEMZ_NOT_OR,
    SYSTEMZ_SHL,
    SYSTEMZ_SHR,
    SYSTEMZ_SAR,
    SYSTEMZ_SHL_DISTINCT,
    SYSTEMZ_SHR_DISTINCT,
    SYSTEMZ_SAR_DISTINCT,
    SYSTEMZ_ADD_IMMEDIATE,
    SYSTEMZ_ADD_IMMEDIATE_DISTINCT,
    SYSTEMZ_ADD_FULLWORD_IMMEDIATE,
    SYSTEMZ_ADD_LOGICAL_IMMEDIATE,
    SYSTEMZ_SUB_LOGICAL_IMMEDIATE,
    SYSTEMZ_MUL_IMMEDIATE,
    SYSTEMZ_COMPARE,
    SYSTEMZ_COMPARE_LOGICAL,
    SYSTEMZ_COMPARE_IMMEDIATE,
    SYSTEMZ_COMPARE_FULLWORD_IMMEDIATE,
    SYSTEMZ_COMPARE_LOGICAL_FULLWORD_IMMEDIATE,
    SYSTEMZ_LOAD_IMMEDIATE,
    SYSTEMZ_LOAD_ON_CONDITION,
    SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION,
    SYSTEMZ_NEGATE,
    SYSTEMZ_TEST,
    SYSTEMZ_ADD_CARRY,
    SYSTEMZ_SUB_BORROW,
    SYSTEMZ_DIVIDE_LOGICAL,
    SYSTEMZ_BRANCH_COUNT,
    SYSTEMZ_BRANCH_COUNT_RX,
    SYSTEMZ_STORE,
    SYSTEMZ_XOR_STORAGE,
    SYSTEMZ_OR_STORAGE,
    SYSTEMZ_ADD_STORAGE,
    SYSTEMZ_SUB_STORAGE,
    SYSTEMZ_AND_STORAGE,
    SYSTEMZ_COMPARE_STORAGE,
    SYSTEMZ_COMPARE_LOGICAL_STORAGE,
    SYSTEMZ_FORM_COUNT
} systemz_form_t;

static const char *const systemz_forms[SYSTEMZ_FORM_COUNT][3] = {
    [SYSTEMZ_COPY] = {"LR", "LGR", NULL},
    [SYSTEMZ_XOR] = {"XR", "XGR", NULL},
    [SYSTEMZ_OR] = {"OR", "OGR", NULL},
    [SYSTEMZ_AND] = {"NR", "NGR", NULL},
    [SYSTEMZ_ADD] = {"ALR", "ALGR", NULL},
    [SYSTEMZ_SUB] = {"SLR", "SLGR", NULL},
    [SYSTEMZ_ADD_DISTINCT] = {"ALRK", "ALGRK", NULL},
    [SYSTEMZ_SUB_DISTINCT] = {"SLRK", "SLGRK", NULL},
    [SYSTEMZ_AND_DISTINCT] = {"NRK", "NGRK", NULL},
    [SYSTEMZ_OR_DISTINCT] = {"ORK", "OGRK", NULL},
    [SYSTEMZ_XOR_DISTINCT] = {"XRK", "XGRK", NULL},
    [SYSTEMZ_AND_COMPLEMENT] = {"NCRK", "NCGRK", NULL},
    [SYSTEMZ_OR_COMPLEMENT] = {"OCRK", "OCGRK", NULL},
    [SYSTEMZ_NOT_XOR] = {"NXRK", "NXGRK", NULL},
    [SYSTEMZ_NOT_AND] = {"NNRK", "NNGRK", NULL},
    [SYSTEMZ_NOT_OR] = {"NORK", "NOGRK", NULL},
    [SYSTEMZ_SHL] = {"SLL", "SLLG", NULL},
    [SYSTEMZ_SHR] = {"SRL", "SRLG", NULL},
    [SYSTEMZ_SAR] = {"SRA", "SRAG", NULL},
    [SYSTEMZ_SHL_DISTINCT] = {"SLLK", "SLLG", NULL},
    [SYSTEMZ_SHR_DISTINCT] = {"SRLK", "SRLG", NULL},
    [SYSTEMZ_SAR_DISTINCT] = {"SRAK", "SRAG", NULL},
    [SYSTEMZ_ADD_IMMEDIATE] = {"AHI", "AGHI", NULL},
    [SYSTEMZ_ADD_IMMEDIATE_DISTINCT] = {"AHIK", "AGHIK", NULL},
    [SYSTEMZ_ADD_FULLWORD_IMMEDIATE] = {"AFI", "AGFI", NULL},
    [SYSTEMZ_ADD_LOGICAL_IMMEDIATE] = {"ALFI", "ALGFI", NULL},
    [SYSTEMZ_SUB_LOGICAL_IMMEDIATE] = {"SLFI", "SLGFI", NULL},
    [SYSTEMZ_MUL_IMMEDIATE] = {"MHI", "MGHI", NULL},
    [SYSTEMZ_COMPARE] = {"CR", "CGR", NULL},
    [SYSTEMZ_COMPARE_LOGICAL] = {"CLR", "CLGR", NULL},
    [SYSTEMZ_COMPARE_IMMEDIATE] = {"CHI", "CGHI", NULL},
    [SYSTEMZ_COMPARE_FULLWORD_IMMEDIATE] = {"CFI", "CGFI", NULL},
    [SYSTEMZ_COMPARE_LOGICAL_FULLWORD_IMMEDIATE] = {"CLFI", "CLGFI", NULL},
    [SYSTEMZ_LOAD_IMMEDIATE] = {"LHI", "LGHI", NULL},
    [SYSTEMZ_LOAD_ON_CONDITION] = {"LOCR", "LOCGR", NULL},
    [SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION] = {"LOCHI", "LOCGHI", NULL},
    [SYSTEMZ_NEGATE] = {"LCR", "LCGR", NULL},
    [SYSTEMZ_TEST] = {"LTR", "LTGR", NULL},
    [SYSTEMZ_ADD_CARRY] = {"ALCR", "ALCGR", NULL},
    [SYSTEMZ_SUB_BORROW] = {"SLBR", "SLBGR", NULL},
    [SYSTEMZ_DIVIDE_LOGICAL] = {"DLR", "DLGR", NULL},
    [SYSTEMZ_BRANCH_COUNT] = {"BRCT", "BRCTG", NULL},
    [SYSTEMZ_BRANCH_COUNT_RX] = {"BCT", "BCTG", NULL},
    [SYSTEMZ_STORE] = {"ST", "STG", NULL},
    [SYSTEMZ_XOR_STORAGE] = {"X", "XG", "XY"},
    [SYSTEMZ_OR_STORAGE] = {"O", "OG", "OY"},
    [SYSTEMZ_ADD_STORAGE] = {"AL", "ALG", "ALY"},
    [SYSTEMZ_SUB_STORAGE] = {"SL", "SLG", "SLY"},
    [SYSTEMZ_AND_STORAGE] = {"N", "NG", "NY"},
    [SYSTEMZ_COMPARE_STORAGE] = {"C", "CG", "CY"},
    [SYSTEMZ_COMPARE_LOGICAL_STORAGE] = {"CL", "CLG", "CLY"},
};

static const char *systemz_form(systemz_form_t form, bool wide)
{
    return systemz_forms[form][wide];
}

/* The form for the variant's whole general register. */
static const char *systemz_register_form(const systemz_emit_t *emit, systemz_form_t form)
{
    return systemz_form(form, emit->desc->has_64bit_gprs);
}

/* A storage form, the word's RXY spelling for a 20-bit displacement. */
static const char *systemz_storage_form(systemz_form_t form, bool wide, bool long_displacement)
{
    return !wide && long_displacement ? systemz_forms[form][2] : systemz_forms[form][wide];
}

const char *systemz_gpr_name(int reg)
{
    static const char *names[] = {"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"};
    if (reg < 0 || reg > 15)
        return "R?";
    return names[reg];
}

static const char *systemz_fpr_name(int reg)
{
    static const char *names[] = {"F0", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "F13", "F14", "F15"};
    if (reg < 0 || reg > 15)
        return "F?";
    return names[reg];
}

static const anvil_mir_vreg_info_t *systemz_emit_vreg_info(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    return anvil_mir_get_vreg_info(emit->mir, vreg);
}

static const anvil_regalloc_assignment_t *systemz_assignment(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    return anvil_mir_get_assignment(emit->mir, vreg);
}

int systemz_phys_reg(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *a = systemz_assignment(emit, vreg);
    return a ? a->phys_reg : 0;
}

static const char *systemz_vreg_reg_name(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, vreg);
    int reg = systemz_phys_reg(emit, vreg);
    return info && info->reg_class == ANVIL_MIR_REG_FPR ? systemz_fpr_name(reg) : systemz_gpr_name(reg);
}

static bool systemz_prepare_frame(systemz_emit_t *emit)
{
    size_t num_instrs = anvil_mir_num_instrs(emit->mir), num_frame, num_spills;
    int offset;
    anvil_mir_slot_rules_t rules = {1, emit->desc->stack_alignment, 0, emit->desc->stack_alignment, false, 0, 0};
    if (!anvil_mir_layout_slots(emit->mir, (int)emit->desc->local_area_offset, &rules, &emit->frame_offsets, &num_frame, &emit->spill_offsets, &num_spills, &offset))
        return false;
    emit->call_arg_value_offsets = malloc((num_instrs ? num_instrs : 1) * sizeof(*emit->call_arg_value_offsets));
    emit->call_arg_is_last = calloc(num_instrs ? num_instrs : 1, sizeof(*emit->call_arg_is_last));
    emit->call_arg_counts = calloc(num_instrs ? num_instrs : 1, sizeof(*emit->call_arg_counts));
    if (!emit->call_arg_value_offsets || !emit->call_arg_is_last || !emit->call_arg_counts) {
        return false;
    }
    for (size_t i = 0; i < num_instrs; i++) {
        emit->call_arg_value_offsets[i] = -1;
    }


    emit->max_call_args = 0;
    int max_call_value_bytes = 0;
    for (size_t i = 0; i < num_instrs; i++) {
        anvil_mir_instr_info_t instr;
        if (!anvil_mir_get_instr_info(emit->mir, i, &instr))
            return false;
        if (instr.op != ANVIL_MIR_OP_CALL_STACK_ARG)
            continue;

        size_t count = 0;
        int value_bytes = 0;
        anvil_mir_block_t block = instr.block;
        size_t last_arg_index = SIZE_MAX;
        for (;;) {
            if (instr.op != ANVIL_MIR_OP_CALL_STACK_ARG || instr.block != block)
                return false;
            if (!instr.has_imm || instr.imm != (int64_t)count || instr.num_uses != 1) {
                return false;
            }
            anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, i, 0);
            const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, value);
            if (!info)
                return false;
            int size = anvil_mir_size_bytes(info->size_bits);
            int align = size > 8 ? 8 : size;
            value_bytes = anvil_align_int(value_bytes, align);
            emit->call_arg_value_offsets[i] = value_bytes;
            value_bytes += size;
            count++;
            last_arg_index = i;
            i++;
            /* Use the same preparation classification as bundle verification. */
            while (i < num_instrs) {
                if (!anvil_mir_get_instr_info(emit->mir, i, &instr))
                    return false;
                if (instr.block != block || !systemz_is_call_preparation(emit->mir, i, &instr))
                    break;
                i++;
            }
            if (i >= num_instrs || !anvil_mir_get_instr_info(emit->mir, i, &instr))
                return false;
            if (instr.op != ANVIL_MIR_OP_CALL_STACK_ARG || instr.block != block)
                break;
        }
        if (instr.block != block || instr.op != ANVIL_MIR_OP_CALL || last_arg_index == SIZE_MAX) {
            return false;
        }
        emit->call_arg_is_last[last_arg_index] = true;
        emit->call_arg_counts[i] = count;
        if (count > emit->max_call_args)
            emit->max_call_args = count;
        if (value_bytes > max_call_value_bytes) {
            max_call_value_bytes = value_bytes;
        }
    }

    if (emit->max_call_args > 0) {
        offset = anvil_align_int(offset, (int)emit->desc->word_size);
        emit->outgoing_values_offset = offset;
        offset += max_call_value_bytes;
        offset = anvil_align_int(offset, (int)emit->desc->ptr_size);
        emit->outgoing_param_list_offset = offset;
        offset += (int)(emit->max_call_args * emit->desc->ptr_size);
    } else {
        emit->outgoing_values_offset = -1;
        emit->outgoing_param_list_offset = -1;
    }

    emit->frame_size = anvil_align_int(offset, emit->desc->ptr_size == 8 ? 16 : 8);
    return true;
}

void systemz_emit_load_imm(systemz_emit_t *emit, int reg, int64_t imm)
{
    if (emit->desc->has_64bit_gprs) {
        if (systemz_simm16(imm)) {
            anvil_strbuf_appendf(&emit->code, "         LGHI  %s,%lld\n", systemz_gpr_name(reg), (long long)imm);
        } else if (anvil_mir_isel_fits_int32(imm) && (emit->features & ANVIL_FEATURE_ZARCH_EIMM)) {
            anvil_strbuf_appendf(&emit->code, "         LGFI  %s,%lld\n", systemz_gpr_name(reg), (long long)imm);
        } else if (anvil_mir_isel_fits_int32(imm)) {
            /* No extended immediates before the z9-109. */
            anvil_strbuf_appendf(&emit->code, "         LGF   %s,=F'%lld'\n", systemz_gpr_name(reg), (long long)imm);
        } else {
            anvil_strbuf_appendf(&emit->code, "         LG    %s,=FD'%lld'\n", systemz_gpr_name(reg), (long long)imm);
        }
        return;
    }

    if (imm >= 0 && imm <= 4095) {
        anvil_strbuf_appendf(&emit->code, "         LA    %s,%lld\n", systemz_gpr_name(reg), (long long)imm);
    } else if ((emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(imm)) {
        anvil_strbuf_appendf(&emit->code, "         LHI   %s,%lld\n", systemz_gpr_name(reg), (long long)imm);
    } else {
        anvil_strbuf_appendf(&emit->code, "         L     %s,=F'%lld'\n", systemz_gpr_name(reg), (long long)imm);
    }
}

static bool systemz_use_ieee_fp(systemz_emit_t *emit)
{
    return anvil_fp_format_is_ieee(emit->fp_format);
}

static bool systemz_use_ieee_fp(systemz_emit_t *emit);

/* FP constants as exact bit patterns: the immediate holds the IEEE image,
 * re-encoded for HFP targets (no decimal round trip, NaN/Inf intact). */
static void systemz_emit_load_fp_imm(systemz_emit_t *emit, int reg, uint16_t size_bits, int64_t imm)
{
    uint64_t bits = anvil_mir_isel_fp_bits(size_bits, imm);
    size_t size = (size_t)anvil_mir_size_bytes(size_bits);
    bool single = size == sizeof(float);
    if (!systemz_use_ieee_fp(emit)) {
        double value = anvil_fp_ieee_value(bits, size);
        if (!anvil_fp_hfp_bits(value, size, &bits)) {
            /* HFP has no infinities or NaNs: saturate to the largest
             * magnitude, every bit below the sign (NaN as positive). */
            uint64_t sign = anvil_opt_sign_bit(size_bits);
            uint64_t max = sign - 1;
            bits = value < 0 ? (max | sign) : max;
        }
    }
    if (single)
        anvil_strbuf_appendf(&emit->code, "         LE    %s,=X'%08X'\n", systemz_fpr_name(reg), (unsigned)(uint32_t)bits);
    else
        anvil_strbuf_appendf(&emit->code, "         LD    %s,=XL8'%016llX'\n", systemz_fpr_name(reg), (unsigned long long)bits);
}

static void systemz_emit_header(systemz_emit_t *emit)
{
    /* The module's control section, equates and bindings come from
     * emit_module_begin. */
    anvil_strbuf_appendf(&emit->code, "*        FUNCTION %s (%s)\n", emit->func_label, emit->desc->name);
}

/* Block labels: the function's name, '#', the block index (source block
 * names can be long or collide once uppercased). */
static void systemz_block_label(systemz_emit_t *emit, anvil_mir_block_t block, char *out, size_t out_len)
{
    snprintf(out, out_len, "%s#B%u", emit->func_label, (unsigned)block);
}

/* `long_disp`: a displacement outside the RX forms' range, in their RXY
 * forms (LG/STG are RXY already). */
static const char *systemz_load_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp)
{
    if (reg_class == ANVIL_MIR_REG_FPR)
        return size_bits == 32 ? (long_disp ? "LEY" : "LE") : (long_disp ? "LDY" : "LD");
    if (size_bits <= 8)
        return long_disp ? "ICY" : "IC";
    if (size_bits <= 16)
        return long_disp ? "LHY" : "LH";
    if (size_bits <= 32 || !emit->desc->has_64bit_gprs)
        return long_disp ? "LY" : "L";
    return "LG";
}

static const char *systemz_store_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp)
{
    if (reg_class == ANVIL_MIR_REG_FPR)
        return size_bits == 32 ? (long_disp ? "STEY" : "STE") : (long_disp ? "STDY" : "STD");
    if (size_bits <= 8)
        return long_disp ? "STCY" : "STC";
    if (size_bits <= 16)
        return long_disp ? "STHY" : "STH";
    if (size_bits <= 32 || !emit->desc->has_64bit_gprs)
        return long_disp ? "STY" : "ST";
    return "STG";
}

static bool systemz_long_disp(anvil_mir_instr_info_t instr)
{
    return instr.has_imm && !systemz_short_displacement(instr.imm);
}

/* Narrow loads leave the register extended by the value's signedness (the
 * isel facts' convention), unless every reader needs only the value's own
 * bits (anvil_mir_isel_low_bits_only). */
static bool systemz_narrow_needs_extension(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    return info && info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits <= 16 && !anvil_mir_isel_low_bits_only(&emit->isel, dst);
}

static void systemz_emit_narrow_load_prefix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    /* IC inserts the byte: the rest of the register is cleared first. */
    if (!systemz_narrow_needs_extension(emit, info, dst) || info->size_bits > 8)
        return;
    anvil_strbuf_appendf(&emit->code, "         %s    %s,%s\n", systemz_register_form(emit, SYSTEMZ_XOR), systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, dst));
}

/* The one instruction extending a `bits`-wide value in any register into
 * a whole 64-bit register: LGFR/LLGFR for a word, and with the
 * extended-immediate facility LGBR/LLGCR/LGHR/LLGHR for a byte or a
 * halfword (none changes the condition code); NULL where there
 * is none. */
static const char *systemz_extend_mnemonic(const systemz_emit_t *emit, uint16_t bits, bool is_signed)
{
    static const char *const forms[2][3] = { { "LLGCR", "LLGHR", "LLGFR" }, { "LGBR ", "LGHR ", "LGFR " } };
    if (!emit->desc->has_64bit_gprs || (bits != 8 && bits != 16 && bits != 32) || (bits < 32 && !(emit->features & ANVIL_FEATURE_ZARCH_EIMM)))
        return NULL;
    return forms[is_signed][bits == 8 ? 0 : bits == 16 ? 1 : 2];
}

static void systemz_emit_integer_normalize(systemz_emit_t *emit, const char *reg, uint16_t bits, bool is_signed)
{
    const char *extend = bits < 32 ? systemz_extend_mnemonic(emit, bits, is_signed) : NULL;
    if (extend) {
        anvil_strbuf_appendf(&emit->code, "         %s %s,%s\n", extend, reg, reg);
        return;
    }
    if (bits <= 8) {
        if (is_signed) {
            anvil_strbuf_appendf(&emit->code, "         SLL   %s,24\n         SRA   %s,24\n", reg, reg);
        } else {
            anvil_strbuf_appendf(&emit->code, "         N     %s,=X'000000FF'\n", reg);
        }
    } else if (bits <= 16) {
        if (is_signed) {
            anvil_strbuf_appendf(&emit->code, "         SLL   %s,16\n         SRA   %s,16\n", reg, reg);
        } else {
            anvil_strbuf_appendf(&emit->code, "         N     %s,=X'0000FFFF'\n", reg);
        }
    }
    if (emit->desc->has_64bit_gprs && bits <= 32) {
        anvil_strbuf_appendf(&emit->code, "         %s %s,%s\n", systemz_extend_mnemonic(emit, 32, is_signed), reg, reg);
    }
}

static void systemz_emit_narrow_load_suffix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    if (!systemz_narrow_needs_extension(emit, info, dst))
        return;
    if (info->size_bits <= 8 && !info->is_signed)
        return;  /* inserted into a cleared register: zero above already */
    /* LH extends a signed halfword through the word; the 32-bit forms
     * leave the upper half of a 64-bit register. */
    uint16_t bits = info->is_signed && info->size_bits > 8 ? 32 : info->size_bits;
    systemz_emit_integer_normalize(emit, systemz_vreg_reg_name(emit, dst), bits, info->is_signed);
}

static int systemz_spill_offset(const systemz_emit_t *emit, const anvil_mir_instr_info_t *instr)
{
    return instr->spill_slot >= 0 ? emit->spill_offsets[instr->spill_slot] : 0;
}

/* Whether LA or LAY reaches the frame slot at `offset`
 * (systemz_emit_frame_address): no add, which would set the condition
 * code. */
static bool systemz_frame_slot_direct(const systemz_emit_t *emit, int offset)
{
    return systemz_displacement_fits(offset, emit->features);
}

/* Whether a move leaves the condition code (systemz_keeps_flags, the
 * target's anvil_mir_keeps_flags_fn): a register copy does; a spill or
 * reload does unless its slot's address is added first
 * (systemz_frame_slot_direct) or the reload extends a narrow value (XR,
 * SRA or N; LLGHR and LGBR, which keep it, counted with them). */
static bool systemz_move_keeps_cc(systemz_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (info->op == ANVIL_MIR_OP_COPY)
        return true;
    if (!systemz_frame_slot_direct(emit, systemz_spill_offset(emit, info)))
        return false;
    return info->op != ANVIL_MIR_OP_SPILL_LOAD || !systemz_narrow_needs_extension(emit, systemz_emit_vreg_info(emit, info->def), info->def);
}

/* The z/Architecture load that extends a narrow value to 64 bits itself,
 * or NULL: LLGC, LGH and LLGH on every model, LGB with the
 * long-displacement facility (z990). */
static const char *systemz_narrow_extending_load(systemz_emit_t *emit, unsigned bits, bool is_signed)
{
    if (bits > 16 || !emit->desc->has_64bit_gprs)
        return NULL;
    if (bits <= 8 && is_signed)
        return emit->features & ANVIL_FEATURE_ZARCH_LONGDISP ? "LGB" : NULL;
    if (bits <= 8)
        return "LLGC";
    return is_signed ? "LGH" : "LLGH";
}

static const char *systemz_extending_load(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info)
{
    return info && info->reg_class == ANVIL_MIR_REG_GPR ? systemz_narrow_extending_load(emit, info->size_bits, info->is_signed) : NULL;
}

/* anvil_mir_isel_load_zero_extends_fn (`ctx` the printer): an unsigned
 * load or reload of a word or wider (the facts' widths here count within
 * the low 32 bits, systemz_extend_form), an unsigned narrow load with an
 * extending form (LLGC, LLGH), and otherwise IC into a cleared register or
 * LH then N, which systemz_emit_narrow_load_prefix and _suffix print unless
 * every reader needs only the value's bits. */
static bool systemz_load_zero_extends(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    systemz_emit_t *emit = ctx;
    if (def->is_signed)
        return false;
    if (def->size_bits > 16 || (info->op == ANVIL_MIR_OP_LOAD && systemz_extending_load(emit, def)))
        return true;
    return systemz_narrow_needs_extension(emit, def, info->def);
}

/* A narrow load printed without its extension (IC into an uncleared
 * register, LH alone: every reader needs only the value's bits); the
 * facts claim no width for it (systemz_load_zero_extends). */
static bool systemz_load_left_unextended(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    return info && anvil_mir_isel_def_op(&emit->isel, vreg) == ANVIL_MIR_OP_LOAD && !systemz_extending_load(emit, info) &&
           info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits <= 16 && anvil_mir_isel_low_bits_only(&emit->isel, vreg);
}

static void systemz_emit_copy(systemz_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, dst);
    if (!info)
        return;
    const anvil_mir_vreg_info_t *from = systemz_emit_vreg_info(emit, src);
    /* Between the general and floating registers (a bitcast) the bits go
     * through the frame's floating temporary: the models before the z9
     * have no direct move.  A short floating value is the left word of its
     * FPR, where LE puts it and STE takes it. */
    if (from && from->reg_class != info->reg_class) {
        bool wide = info->size_bits == 64;
        bool into_fpr = info->reg_class == ANVIL_MIR_REG_FPR;
        const char *store = into_fpr ? (wide ? "STG" : "ST") : (wide ? "STD" : "STE");
        const char *load = into_fpr ? (wide ? "LD" : "LE") : (wide ? "LG" : "L");
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%u(,R11)\n         %-5s %s,%u(,R11)\n", store, systemz_vreg_reg_name(emit, src),
                             emit->desc->fp_temp_offset, load, systemz_vreg_reg_name(emit, dst), emit->desc->fp_temp_offset);
        return;
    }
    /* Into its own register: nothing moves. */
    if (strcmp(systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src)) == 0)
        return;
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "         %s   %s,%s\n", info->size_bits == 32 ? "LER" : "LDR", systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src));
    } else {
        anvil_strbuf_appendf(&emit->code, "         %s    %s,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src));
    }
}

static void systemz_emit_unsigned_divmod(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs, bool wide)
{
    const char *divisor = systemz_vreg_reg_name(emit, rhs);
    const char *dividend = systemz_vreg_reg_name(emit, lhs);
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    anvil_strbuf_appendf(&emit->code, "         %-5s R1,%s\n", systemz_form(SYSTEMZ_COPY, wide), dividend);
    anvil_strbuf_appendf(&emit->code, "         %-5s R0,R0\n", systemz_form(SYSTEMZ_XOR, wide));
    /* z/Architecture divides the R0:R1 pair logically (DLR, DLGR): the
     * remainder to R0, the quotient to R1.  Earlier models shift and
     * subtract one bit at a time. */
    if (emit->desc->has_64bit_gprs) {
        anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", systemz_form(SYSTEMZ_DIVIDE_LOGICAL, wide), divisor);
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_COPY, wide), dst, instr.op == ANVIL_MIR_OP_UMOD ? "R0" : "R1");
        return;
    }

    unsigned bits = wide ? 64u : 32u;
    for (unsigned bit = 0; bit < bits; bit++) {
        char carry_done[SYSTEMZ_INTERNAL_LABEL_CAP];
        char no_input[SYSTEMZ_INTERNAL_LABEL_CAP];
        char do_subtract[SYSTEMZ_INTERNAL_LABEL_CAP];
        char no_subtract[SYSTEMZ_INTERNAL_LABEL_CAP];
        snprintf(carry_done, sizeof(carry_done), "%s#UDIV_C_%u_%u", emit->func_label, emit->label_counter, bit);
        snprintf(no_input, sizeof(no_input), "%s#UDIV_I_%u_%u", emit->func_label, emit->label_counter, bit);
        snprintf(do_subtract, sizeof(do_subtract), "%s#UDIV_D_%u_%u", emit->func_label, emit->label_counter, bit);
        snprintf(no_subtract, sizeof(no_subtract), "%s#UDIV_S_%u_%u", emit->func_label, emit->label_counter, bit);
        if (wide) {
            anvil_strbuf_append(&emit->code, "         XGR   R14,R14\n"
                                             "         LTGR  R0,R0\n");
            anvil_strbuf_appendf(&emit->code, "         BNM   %s\n", carry_done);
            anvil_strbuf_append(&emit->code, "         AGHI  R14,1\n");
            anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", carry_done);
            anvil_strbuf_append(&emit->code, "         TMHH  R1,X'8000'\n"
                                             "         SLLG  R0,R0,1\n");
            anvil_strbuf_appendf(&emit->code, "         BZ    %s\n", no_input);
            anvil_strbuf_append(&emit->code, "         AGHI  R0,1\n");
            anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", no_input);
            anvil_strbuf_append(&emit->code, "         SLLG  R1,R1,1\n");
            anvil_strbuf_append(&emit->code, "         LTGR  R14,R14\n");
            anvil_strbuf_appendf(&emit->code, "         BNZ   %s\n", do_subtract);
            anvil_strbuf_appendf(&emit->code, "         CLGR  R0,%s\n", divisor);
            anvil_strbuf_appendf(&emit->code, "         BL    %s\n", no_subtract);
            anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", do_subtract);
            anvil_strbuf_appendf(&emit->code, "         SLGR  R0,%s\n", divisor);
            anvil_strbuf_append(&emit->code, "         AGHI  R1,1\n");
        } else {
            anvil_strbuf_append(&emit->code, "         XR    R14,R14\n"
                                             "         LTR   R0,R0\n");
            anvil_strbuf_appendf(&emit->code, "         BNM   %s\n", carry_done);
            anvil_strbuf_append(&emit->code, "         LA    R14,1\n");
            anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", carry_done);
            anvil_strbuf_append(&emit->code, "         SLDL  R0,1\n");
            anvil_strbuf_append(&emit->code, "         LTR   R14,R14\n");
            anvil_strbuf_appendf(&emit->code, "         BNZ   %s\n", do_subtract);
            anvil_strbuf_appendf(&emit->code, "         CLR   R0,%s\n", divisor);
            anvil_strbuf_appendf(&emit->code, "         BL    %s\n", no_subtract);
            anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", do_subtract);
            anvil_strbuf_appendf(&emit->code, "         SR    R0,%s\n", divisor);
            /* Bit 0 is free after the shift; LA would clear the high bits
             * in 24/31-bit mode. */
            anvil_strbuf_append(&emit->code, "         O     R1,=F'1'\n");
        }
        anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", no_subtract);
    }
    emit->label_counter++;
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_COPY, wide), dst, instr.op == ANVIL_MIR_OP_UMOD ? "R0" : "R1");
}

/* Immediate operand forms, by CPU facility: AHI/MHI/CHI need the
 * relative-and-immediate instructions (S/390 G1+), AFI/AGFI and
 * NILF/OILF/XILF the extended immediates (z9); literal-pool operands
 * (=F'n') and displacement shift counts work on every model. */
static bool systemz_operand_wide(const systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    return info && info->size_bits > 32 && emit->desc->has_64bit_gprs;
}

/* MHI/MGHI is one instruction: only a power of two becomes a shift. */
static int systemz_pow2_shift(int64_t value, bool wide)
{
    unsigned shift;
    return anvil_mir_isel_mul_form(value, wide ? 64 : 32, &shift) == ANVIL_MIR_MUL_SHIFT ? (int)shift : -1;
}

/* Whether the CPU has RISBG (rotate then insert selected bits, z10's
 * general-instructions extension) and it computes `rm` (one run of mask
 * bits, wrapping from bit 63 to bit 0 when begin > end; the others are
 * zeroed). */
static bool systemz_mask_run(anvil_cpu_features_t features, bool has_64bit_gprs, const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end)
{
    return (features & ANVIL_FEATURE_ZARCH_GIE) && has_64bit_gprs && rm->width == 64 && anvil_rotate_mask_range(rm, begin, end);
}

static bool systemz_rotate_mask_form(const systemz_emit_t *emit, const anvil_rotate_mask_t *rm, unsigned *begin, unsigned *end)
{
    return systemz_mask_run(emit->features, emit->desc->has_64bit_gprs, rm, begin, end);
}

/* An add of `addend` as one instruction: AHI's halfword (S/390 G1+) or
 * AFI's fullword (z9). */
static bool systemz_add_immediate_form(anvil_cpu_features_t features, int64_t addend, systemz_form_t *form)
{
    if ((features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(addend))
        *form = SYSTEMZ_ADD_IMMEDIATE;
    else if ((features & ANVIL_FEATURE_ZARCH_EIMM) && anvil_mir_isel_fits_int32(addend))
        *form = SYSTEMZ_ADD_FULLWORD_IMMEDIATE;
    else
        return false;
    return true;
}

static bool systemz_adds_immediate(anvil_cpu_features_t features, int64_t addend)
{
    systemz_form_t form;
    return systemz_add_immediate_form(features, addend, &form);
}

/* The right operand of binary `op` on 32-bit or `wide` 64-bit operands
 * without a register (`value` in that width): AHI or AFI, negated for a
 * subtraction, MHI or a shift, a 32-bit logical operation's literal or a contiguous 64-bit
 * mask (RISBG), any shift count. */
static bool systemz_binary_immediate(anvil_mir_opcode_t op, int64_t value, bool wide, anvil_cpu_features_t features, bool has_64bit_gprs)
{
    bool immrel = (features & ANVIL_FEATURE_ZARCH_IMMREL) != 0;
    switch (op) {
    case ANVIL_MIR_OP_ADD:
        return systemz_adds_immediate(features, value);
    case ANVIL_MIR_OP_SUB:
        return value != INT64_MIN && systemz_adds_immediate(features, -value);
    case ANVIL_MIR_OP_MUL:
        return systemz_pow2_shift(value, wide) >= 0 || (immrel && systemz_simm16(value));
    case ANVIL_MIR_OP_AND: {
        anvil_rotate_mask_t rm;
        unsigned begin, end;
        return !wide || (anvil_rotate_mask_of(op, value, 64, 64, &rm) && systemz_mask_run(features, has_64bit_gprs, &rm, &begin, &end));
    }
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        return !wide;
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return true;
    default:
        return false;
    }
}

bool systemz_operation_immediate(anvil_op_t op, int64_t value, bool wide, anvil_cpu_features_t features, bool has_64bit_gprs)
{
    anvil_mir_opcode_t mir_op;
    return anvil_ir_binary_op(op, &mir_op) && systemz_binary_immediate(mir_op, systemz_imm_in_width(value, wide), wide, features, has_64bit_gprs);
}

/* A constant `bits` wide (`value`, sign-extended from its width) that a
 * storage-immediate store writes: MVI any byte on every model, MVHHI,
 * MVHI and MVGHI a sign-extended halfword with the general-instructions
 * extension. */
static bool systemz_stores_immediate(const systemz_emit_t *emit, unsigned bits, int64_t value)
{
    if (bits <= 8)
        return true;
    int64_t v = bits <= 16 ? (int16_t)value : bits <= 32 ? (int32_t)value : value;
    return bits <= 64 && (emit->features & ANVIL_FEATURE_ZARCH_GIE) && systemz_simm16(v);
}

/* The relative-long loads and stores of the general-instructions-extension
 * facility (z10) address a symbol from the instruction itself, as x86's
 * RIP-relative operands do: a 16-, 32- or 64-bit general-register access
 * with no index, its address a multiple of the access size (a
 * specification exception otherwise).  LRV and STRV have no such form. */
static bool systemz_takes_symbol(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                                 uint32_t address_align)
{
    const systemz_emit_t *emit = ctx;
    (void)offset;
    if (!symbol || !(emit->features & ANVIL_FEATURE_ZARCH_GIE) || !emit->desc->has_64bit_gprs || info->index_scale || info->byte_reversed ||
        info->memory_update != ANVIL_MIR_OP_INVALID)
        return false;
    const anvil_mir_vreg_info_t *value = anvil_mir_get_vreg_info(emit->mir, anvil_mir_isel_accessed_value(emit->mir, index, info, use));
    return value && value->reg_class == ANVIL_MIR_REG_GPR && (value->size_bits == 16 || value->size_bits == 32 || value->size_bits == 64) &&
           address_align >= (uint32_t)anvil_mir_size_bytes(value->size_bits);
}

/* The relative-long form of a storage load or store (NULL: none). */
static const char *systemz_relative_form(const char *op)
{
    static const char *const forms[][2] = {
        {"L", "LRL"},     {"LG", "LGRL"},   {"LGF", "LGFRL"}, {"LLGF", "LLGFRL"}, {"LH", "LHRL"},  {"LGH", "LGHRL"},
        {"LLH", "LLHRL"}, {"LLGH", "LLGHRL"}, {"ST", "STRL"}, {"STG", "STGRL"},   {"STH", "STHRL"},
    };
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++)
        if (strcmp(forms[i][0], op) == 0)
            return forms[i][1];
    return NULL;
}

/* Whether use `base_use` of the access at `index` is a symbol the access
 * reads in place (systemz_takes_symbol accepted every use of it): its
 * value in `symbol` and `offset`. */
static bool systemz_symbol_base(const systemz_emit_t *emit, size_t index, size_t base_use, const char **symbol, int64_t *offset)
{
    anvil_mir_vreg_t base = anvil_mir_get_instr_use(emit->mir, index, base_use);
    return !anvil_mir_isel_materialize(&emit->isel, base) && anvil_mir_isel_symbol(&emit->isel, base, symbol, offset);
}

/* That symbol (systemz_symbol_base), with the access's displacement, as an
 * HLASM operand. */
static bool systemz_relative_operand(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, size_t base_use, char *out, size_t len)
{
    const char *symbol;
    int64_t offset;
    if (!systemz_symbol_base(emit, index, base_use, &symbol, &offset))
        return false;
    char upper[96];
    systemz_symbol_name(upper, sizeof(upper), symbol);
    char addend[ANVIL_ASM_ADDEND_SIZE];
    snprintf(out, len, "%s%s", upper, anvil_asm_addend(addend, offset + (instr.has_imm ? instr.imm : 0)));
    return true;
}

/* Mirrors the forms chosen by systemz_emit_binary, systemz_emit_cmp and
 * systemz_emit_store. */
static bool systemz_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const systemz_emit_t *emit = ctx;
    if (info->op == ANVIL_MIR_OP_STORE) {
        const anvil_mir_vreg_info_t *stored =
            use == 0 && !info->byte_reversed ? anvil_mir_get_vreg_info(emit->mir, anvil_mir_get_instr_use(emit->mir, index, 0)) : NULL;
        int64_t operand;
        if (stored && info->memory_update != ANVIL_MIR_OP_INVALID)
            return systemz_storage_update(info->memory_update, stored->size_bits, value, info->has_imm ? info->imm : 0, emit->features, &operand) != NULL;
        return stored && stored->reg_class == ANVIL_MIR_REG_GPR && systemz_stores_immediate(emit, stored->size_bits, value);
    }
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(emit->mir, info->def) : NULL;
    /* A select's 16-bit arm: LOCGHI or LOCHI under the condition (load on
     * condition 2, on the select printer's path of load on condition: both
     * tested, as a MachineIR feature mask need not close the implication),
     * its other arm loaded or copied first. */
    anvil_cpu_features_t on_condition = ANVIL_FEATURE_ZARCH_LOADSTORE | ANVIL_FEATURE_ZARCH_LOADSTORE2;
    if (info->op == ANVIL_MIR_OP_SELECT)
        return def && def->reg_class == ANVIL_MIR_REG_GPR && info->num_uses == 3 && (use == 1 || use == 2) &&
               (emit->features & on_condition) == on_condition && systemz_simm16(value);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || info->num_uses != 2 || use != 1)
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    bool wide = systemz_operand_wide(emit, lhs);
    int64_t v = systemz_imm_in_width(value, wide);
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
        return systemz_binary_immediate(info->op, v, wide, emit->features, emit->desc->has_64bit_gprs);
    case ANVIL_MIR_OP_SCALAR:
        /* RLL's count is a displacement. */
        return info->ir_op == ANVIL_OP_ROTL;
    default: {
        const anvil_mir_vreg_info_t *lhs_info = anvil_mir_get_vreg_info(emit->mir, lhs);
        if (!anvil_mir_op_is_compare(info->op) || !lhs_info || lhs_info->reg_class != ANVIL_MIR_REG_GPR)
            return false;
        return !wide || systemz_compare_immediate(v, wide, anvil_mir_op_is_unsigned_compare(info->op), emit->features);
    }
    }
}

static bool systemz_rhs_immediate(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, int64_t *out)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    anvil_mir_vreg_t rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    int64_t value;
    if (!anvil_mir_isel_constant(&emit->isel, rhs, &value) || !systemz_takes_immediate((void *)emit, index, info, 1, value))
        return false;
    *out = systemz_imm_in_width(value, systemz_operand_wide(emit, lhs));
    return true;
}

static void systemz_emit_risbg(systemz_emit_t *emit, anvil_mir_vreg_t def, anvil_mir_vreg_t source, const anvil_rotate_mask_t *rm, unsigned begin,
                               unsigned end)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, def);
    /* I4 + 128: the bits outside the run become zero. */
    anvil_strbuf_appendf(&emit->code, "         RISBG %s,%s,%u,%u,%u\n", systemz_vreg_reg_name(emit, def), systemz_vreg_reg_name(emit, source), begin,
                         end + 128, rm->rotate);
    /* Condition code 0 exactly when the (zero-extended) result is zero. */
    anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, def), info && info->size_bits > 32 ? 8 : 4);
}

/* Whether a pending fold, a carry chain or the loop counter already
 * claims instruction `index`: one printing there, or one printing it as
 * part of another.  SIZE_MAX is none. */
static bool systemz_claimed(const systemz_emit_t *emit, size_t index)
{
    if (index == SIZE_MAX)
        return false;
    size_t pending[] = {emit->rotate_target, emit->rotate_skip, emit->extension_skip, emit->load_target, emit->widen_target, emit->tm_at,
                        emit->insert.insert, emit->complement_at, emit->widening_at};
    for (size_t p = 0; p < sizeof(pending) / sizeof(pending[0]); p++)
        if (pending[p] == index)
            return true;
    return anvil_bitfield_insert_member(&emit->insert, index) || (emit->counter_roles && emit->counter_roles[index] != ANVIL_MIR_COUNTER_NONE) ||
           anvil_mir_isel_carry_claims(&emit->carry, index);
}

/* A shift or mask whose only reader shortly after is another such: both
 * print as one RISBG at the reader. */
static bool systemz_start_rotate_pair(systemz_emit_t *emit, size_t index)
{
    size_t reader, between;
    anvil_mir_vreg_t source;
    anvil_rotate_mask_t rm;
    unsigned begin, end;
    bool counter = emit->counter_roles && emit->counter_roles[index] != ANVIL_MIR_COUNTER_NONE;
    if (emit->rotate_target != SIZE_MAX || counter || !anvil_mir_rotate_mask_pair(emit->mir, &emit->isel, index, 64, &rm, &reader, &between, &source) ||
        !systemz_rotate_mask_form(emit, &rm, &begin, &end) || systemz_claimed(emit, reader) || (between != SIZE_MAX && systemz_claimed(emit, between)))
        return false;
    emit->rotate_target = reader;
    emit->rotate_skip = between;
    emit->rotate_source = source;
    emit->rotate = rm;
    return true;
}

static bool systemz_spells_insert(void *ctx, const anvil_rotate_mask_t *rm)
{
    unsigned begin, end;
    return systemz_rotate_mask_form(ctx, rm, &begin, &end);
}

/* The first instruction of a bit-field insert (anvil_mir_bitfield_insert)
 * no pending fold reads: the others print nothing, the OR one RISBG that
 * keeps the bits outside the field (I4 without the zero bit). */
static bool systemz_start_insert(systemz_emit_t *emit, size_t index)
{
    anvil_bitfield_insert_t found;
    if (emit->insert.insert != SIZE_MAX || !anvil_mir_bitfield_insert(emit->mir, &emit->isel, index, 64, systemz_spells_insert, emit, &found))
        return false;
    for (size_t m = 0; m <= found.count; m++)
        if (systemz_claimed(emit, m < found.count ? found.members[m] : found.insert))
            return false;
    emit->insert = found;
    return true;
}

/* A sign extension of a word read only by a 64-bit MUL (anvil_mir_isel_widening_multiply,
 * the right operand taken first): prints nothing, the MUL MSGFR, which
 * multiplies by the word sign-extended.  Not with a factor not printed in
 * its register (anvil_mir_isel_in_place: a constant the MUL
 * takes as an immediate), nor when the product's register holds the word
 * but not the other factor (copying the factor there first would lose
 * it). */
static bool systemz_start_widening(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    if (info->op != ANVIL_MIR_OP_SEXT || !emit->desc->has_64bit_gprs || emit->widening_at != SIZE_MAX)
        return false;
    size_t at = anvil_mir_isel_widening_reader(emit->mir, &emit->isel, index);
    anvil_mir_widening_t found;
    unsigned side = 2;
    while (side > 0 && (at == SIZE_MAX || !anvil_mir_isel_widening_multiply(emit->mir, &emit->isel, at, ANVIL_MIR_WIDENING_OPERAND(side - 1), &found) ||
                        found.extension[side - 1] != index || !found.is_signed[side - 1]))
        side--;
    if (side == 0)
        return false;
    anvil_mir_instr_info_t mul;
    anvil_mir_vreg_t factor = anvil_mir_get_instr_use(emit->mir, at, 2 - side), word = found.source[side - 1];
    if (!anvil_mir_get_instr_info(emit->mir, at, &mul) || systemz_claimed(emit, index) || systemz_claimed(emit, at) ||
        anvil_mir_isel_in_place(&emit->isel, factor) ||
        (systemz_phys_reg(emit, mul.def) == systemz_phys_reg(emit, word) && systemz_phys_reg(emit, mul.def) != systemz_phys_reg(emit, factor)))
        return false;
    emit->widening_at = at;
    emit->widening_factor = factor;
    emit->widening_word = word;
    return true;
}

static void systemz_emit_widening(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    emit->widening_at = SIZE_MAX;
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, emit->widening_factor))
        systemz_emit_copy(emit, instr.def, emit->widening_factor);
    anvil_strbuf_appendf(&emit->code, "         MSGFR %s,%s\n", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, emit->widening_word));
}

/* With the miscellaneous-instruction-extensions facility 3 (z15), a
 * complement fold (anvil_mir_isel_complement): NCRK, OCRK or NXRK
 * (r2 op ~r3) at the logic operation, NNRK, NORK or NXRK at the complement
 * of one. */
static bool systemz_start_complement(systemz_emit_t *emit, size_t index)
{
    if (!(emit->features & ANVIL_FEATURE_ZARCH_MISCEXT3) || !emit->desc->has_64bit_gprs || emit->complement_at != SIZE_MAX)
        return false;
    static const systemz_form_t forms[2][3] = {{SYSTEMZ_AND_COMPLEMENT, SYSTEMZ_OR_COMPLEMENT, SYSTEMZ_NOT_XOR},
                                               {SYSTEMZ_NOT_AND, SYSTEMZ_NOT_OR, SYSTEMZ_NOT_XOR}};
    anvil_mir_isel_complement_t found;
    if (!anvil_mir_isel_complement(emit->mir, &emit->isel, index, &found) || systemz_claimed(emit, index) || systemz_claimed(emit, found.at))
        return false;
    emit->complement_at = found.at;
    emit->complement_form = forms[found.result][found.logic == ANVIL_MIR_OP_AND ? 0 : found.logic == ANVIL_MIR_OP_OR ? 1 : 2];
    emit->complement_operands[0] = found.operands[0];
    emit->complement_operands[1] = found.operands[1];
    return true;
}

/* Whether a complement fold (systemz_start_complement) prints the logic
 * operation at `reader`, of which `other` is the operand besides a load:
 * the load then stays a register, as NCRK and its kin read two. */
static bool systemz_complement_reads(const systemz_emit_t *emit, size_t reader, anvil_mir_vreg_t other)
{
    if (!(emit->features & ANVIL_FEATURE_ZARCH_MISCEXT3) || !emit->desc->has_64bit_gprs)
        return false;
    anvil_mir_isel_complement_t found;
    if (anvil_mir_isel_complement(emit->mir, &emit->isel, reader, &found))
        return true;
    size_t definition = anvil_mir_isel_definition_before(emit->mir, reader, other, ANVIL_MIR_ISEL_FOLD_WINDOW);
    return definition != SIZE_MAX && anvil_mir_isel_complement(emit->mir, &emit->isel, definition, &found) && found.at == reader;
}

static void systemz_emit_complement(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    emit->complement_at = SIZE_MAX;
    bool wide = systemz_operand_wide(emit, emit->complement_operands[0]);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%s\n", systemz_form((systemz_form_t)emit->complement_form, wide),
                         systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, emit->complement_operands[0]),
                         systemz_vreg_reg_name(emit, emit->complement_operands[1]));
    anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), wide ? 8 : 4);
}

/* The OR of a bit-field insert: base copied into the result unless there,
 * then RISBG moving the field in. */
static void systemz_emit_insert(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    anvil_bitfield_insert_t insert = emit->insert;
    emit->insert.insert = SIZE_MAX;
    unsigned begin, end;
    if (!systemz_rotate_mask_form(emit, &insert.rm, &begin, &end)) {
        emit->code.failed = true;
        return;
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, insert.base))
        anvil_strbuf_appendf(&emit->code, "         LGR   %s,%s\n", dst, systemz_vreg_reg_name(emit, insert.base));
    anvil_strbuf_appendf(&emit->code, "         RISBG %s,%s,%u,%u,%u\n", dst, systemz_vreg_reg_name(emit, insert.field), begin, end, insert.rm.rotate);
}

/* A shift by a constant or an AND with one as RISBG: the one reading
 * another such or a zero extension (which printed nothing), one whose
 * only reader shortly after is such (printing nothing), or one alone
 * (below). */
static bool systemz_emit_rotate_mask(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t lhs)
{
    unsigned begin, end;
    if (index == emit->rotate_target) {
        emit->rotate_target = SIZE_MAX;
        if (!systemz_rotate_mask_form(emit, &emit->rotate, &begin, &end))
            return false;
        systemz_emit_risbg(emit, instr.def, emit->rotate_source, &emit->rotate, begin, end);
        return true;
    }
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, instr.def);
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR || !(emit->features & ANVIL_FEATURE_ZARCH_GIE) || !emit->desc->has_64bit_gprs)
        return false;
    unsigned bits = systemz_operand_wide(emit, lhs) ? 64 : 32;
    anvil_rotate_mask_t rm;
    if (systemz_start_rotate_pair(emit, index))
        return true;
    /* One operation alone: a 64-bit AND with a contiguous mask (no other
     * immediate form), or one writing a register other than its operand's
     * (RISBG needs no copy first). */
    int64_t imm;
    if (systemz_rhs_immediate(emit, index, &instr, &imm) && anvil_rotate_mask_of(instr.op, imm, bits, 64, &rm) &&
        ((instr.op == ANVIL_MIR_OP_AND && bits == 64) || systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, lhs)) &&
        systemz_rotate_mask_form(emit, &rm, &begin, &end)) {
        systemz_emit_risbg(emit, instr.def, lhs, &rm, begin, end);
        return true;
    }
    return false;
}

/* dst = lhs OP rhs with dst not lhs's register, without copying lhs
 * first: the distinct-operands forms (z196: ALRK, AHIK, NRK, SLLK...) and
 * the 64-bit shifts, which name their source on every z/Architecture
 * model. */
static bool systemz_emit_distinct(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, instr.def);
    int def_reg = systemz_phys_reg(emit, instr.def);
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR || def_reg == systemz_phys_reg(emit, lhs))
        return false;
    bool wide = systemz_operand_wide(emit, lhs);
    bool distinct = (emit->features & ANVIL_FEATURE_ZARCH_DISTINCT) != 0;
    bool shift = instr.op == ANVIL_MIR_OP_SHL || instr.op == ANVIL_MIR_OP_SHR || instr.op == ANVIL_MIR_OP_SAR;
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *src = systemz_vreg_reg_name(emit, lhs);
    const char *shift_op = instr.op == ANVIL_MIR_OP_SHL ? (systemz_form(SYSTEMZ_SHL_DISTINCT, wide)) : instr.op == ANVIL_MIR_OP_SHR ? (systemz_form(SYSTEMZ_SHR_DISTINCT, wide))
                                                                                                                    : (systemz_form(SYSTEMZ_SAR_DISTINCT, wide));
    int64_t imm;
    if (systemz_rhs_immediate(emit, index, &instr, &imm)) {
        if (shift && (wide || distinct)) {
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%d\n", shift_op, dst, src, (int)(imm & (wide ? 63 : 31)));
            return true;
        }
        /* A multiply by 2^k: the left shift. */
        int power = instr.op == ANVIL_MIR_OP_MUL ? systemz_pow2_shift(imm, wide) : -1;
        if (power > 0 && (wide || distinct)) {
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%d\n", systemz_form(SYSTEMZ_SHL_DISTINCT, wide), dst, src, power);
            return true;
        }
        if (distinct && (instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB)) {
            int64_t addend = instr.op == ANVIL_MIR_OP_ADD ? imm : -imm;
            if (!systemz_simm16(addend))
                return false;
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%lld\n", systemz_form(SYSTEMZ_ADD_IMMEDIATE_DISTINCT, wide), dst, src, (long long)addend);
            /* As AHI: a nonzero immediate cannot overflow to zero. */
            if (addend != 0)
                anvil_print_flags_set(&emit->flags, def_reg, wide ? 8 : 4);
            return true;
        }
        return false;
    }
    const char *count = systemz_vreg_reg_name(emit, rhs);
    if (shift && (wide || distinct)) {
        /* The count is a base register (R0 would mean none). */
        if (systemz_phys_reg(emit, rhs) == 0)
            return false;
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,0(%s)\n", shift_op, dst, src, count);
        return true;
    }
    if (!distinct)
        return false;
    const char *op = instr.op == ANVIL_MIR_OP_ADD ? (systemz_form(SYSTEMZ_ADD_DISTINCT, wide)) : instr.op == ANVIL_MIR_OP_SUB ? (systemz_form(SYSTEMZ_SUB_DISTINCT, wide))
                   : instr.op == ANVIL_MIR_OP_AND ? (systemz_form(SYSTEMZ_AND_DISTINCT, wide))   : instr.op == ANVIL_MIR_OP_OR  ? (systemz_form(SYSTEMZ_OR_DISTINCT, wide))
                   : instr.op == ANVIL_MIR_OP_XOR ? (systemz_form(SYSTEMZ_XOR_DISTINCT, wide))
                                                  : NULL;
    if (!op)
        return false;
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%s\n", op, dst, src, count);
    if (instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR)
        anvil_print_flags_set(&emit->flags, def_reg, wide ? 8 : 4);
    return true;
}

/* How a conversion between registers of one class prints: a word extended
 * into the 64-bit register by LGFR/LLGFR (from any register), a byte or
 * halfword extended into it by LGBR/LLGCR/LGHR/LLGHR (extended-immediate
 * facility), a copy, or a copy normalized in its destination. */
typedef enum { SYSTEMZ_EXTEND_WORD, SYSTEMZ_EXTEND_NARROW, SYSTEMZ_EXTEND_COPY, SYSTEMZ_EXTEND_NORMALIZE } systemz_extend_form_t;

static systemz_extend_form_t systemz_extend_form(systemz_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info,
                                                 const anvil_mir_vreg_info_t *dst_info)
{
    bool extension = dst_info->reg_class == ANVIL_MIR_REG_GPR && (op == ANVIL_MIR_OP_SEXT || op == ANVIL_MIR_OP_ZEXT);
    if (extension && emit->desc->has_64bit_gprs && src_info->size_bits == 32 && dst_info->size_bits > 32)
        return SYSTEMZ_EXTEND_WORD;
    /* Extensions define every bit of the result (TRUNC needs none: a
     * narrow value's high bits are ignored by its users). */
    if (!extension || src_info->size_bits >= dst_info->size_bits)
        return SYSTEMZ_EXTEND_COPY;
    /* A compare's 0 or 1 fills the register (systemz_emit_compare_value: LA,
     * which writes all 64 bits only in AMODE 64, LOCGHI, LOCGR), and a
     * reload of it is extended where its readers need more than its own
     * bits. */
    bool la_fills = !emit->desc->has_64bit_gprs || strcmp(emit->desc->amode, "64") == 0;
    if (op == ANVIL_MIR_OP_ZEXT && la_fills && anvil_mir_op_is_any_compare(anvil_mir_isel_def_op(&emit->isel, src)) &&
        !anvil_mir_isel_low_bits_only(&emit->isel, src))
        return SYSTEMZ_EXTEND_COPY;
    /* A narrow load printed extended by its signedness (an extending load,
     * or its suffix: to the whole register) needs no other. */
    if (src_info->size_bits <= 16 && src_info->is_signed == (op == ANVIL_MIR_OP_SEXT) && anvil_mir_isel_def_op(&emit->isel, src) == ANVIL_MIR_OP_LOAD &&
        !systemz_load_left_unextended(emit, src))
        return SYSTEMZ_EXTEND_COPY;
    /* A value already zero above its width needs no mask: a copy within
     * the 32 bits whose operations here leave the rest zero, LLGFR alone
     * into 64 bits (the 64-bit models' 32-bit forms keep the upper half). */
    if (op == ANVIL_MIR_OP_ZEXT && anvil_mir_isel_zero_extended(&emit->isel, src))
        return !emit->desc->has_64bit_gprs || dst_info->size_bits <= 32 ? SYSTEMZ_EXTEND_COPY : SYSTEMZ_EXTEND_WORD;
    if (src_info->size_bits < 32 && systemz_extend_mnemonic(emit, src_info->size_bits, op == ANVIL_MIR_OP_SEXT))
        return SYSTEMZ_EXTEND_NARROW;
    return SYSTEMZ_EXTEND_NORMALIZE;
}

/* anvil_mir_keeps_flags_fn: stores, loads of constants and addresses, the
 * moves systemz_move_keeps_cc names and general-register extensions
 * printed with no mask or shift (systemz_extend_form: a copy or
 * systemz_extend_mnemonic's one instruction) leave the condition code
 * (most arithmetic sets it).  `user`: the printer, NULL before allocation
 * (no spill exists then). */
bool systemz_tests_result(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)mir;
    (void)index;
    return info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB || info->op == ANVIL_MIR_OP_AND || info->op == ANVIL_MIR_OP_OR ||
           info->op == ANVIL_MIR_OP_XOR;
}

bool systemz_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    systemz_emit_t *emit = user;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    (void)index;
    if (anvil_mir_isel_moves_data(info->op))
        return info->op == ANVIL_MIR_OP_COPY || (emit && systemz_move_keeps_cc(emit, info));
    switch (info->op) {
    case ANVIL_MIR_OP_STORE:
        return info->memory_update == ANVIL_MIR_OP_INVALID;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        return true;
    case ANVIL_MIR_OP_MOV:
        return def && def->reg_class == ANVIL_MIR_REG_GPR;
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT: {
        anvil_mir_vreg_t src = anvil_mir_get_instr_use(mir, index, 0);
        const anvil_mir_vreg_info_t *source = src == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, src);
        return emit && def && source && def->reg_class == ANVIL_MIR_REG_GPR && source->reg_class == ANVIL_MIR_REG_GPR &&
               (source->size_bits >= 32 || systemz_extend_form(emit, info->op, src, source, def) != SYSTEMZ_EXTEND_NORMALIZE);
    }
    default:
        return false;
    }
}

/* dst = lhs OP imm, two-address. */
static bool systemz_emit_binary_imm(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t lhs)
{
    int64_t imm;
    if (!systemz_rhs_immediate(emit, index, &instr, &imm))
        return false;
    bool wide = systemz_operand_wide(emit, lhs);
    /* x & c tested against zero (anvil_mir_isel_and_test), c within one
     * halfword of the low word: test under mask, no copy and no write;
     * condition code 0 when the bits are all zero. */
    uint64_t bits = (uint64_t)imm;
    int64_t mask;
    if (instr.op == ANVIL_MIR_OP_AND && (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && emit->tm_at == SIZE_MAX && bits != 0 &&
        ((bits & ~UINT64_C(0xFFFF)) == 0 || (bits & ~UINT64_C(0xFFFF0000)) == 0)) {
        size_t reader = anvil_mir_isel_and_test(emit->mir, &emit->isel, index, systemz_keeps_flags, emit, &mask);
        if (reader != SIZE_MAX && !systemz_claimed(emit, reader)) {
            bool low = (bits & ~UINT64_C(0xFFFF)) == 0;
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,X'%04llX'\n", low ? "TMLL" : "TMLH", systemz_vreg_reg_name(emit, lhs),
                                 (unsigned long long)(low ? bits : bits >> 16));
            emit->tm_at = reader;
            return true;
        }
    }
    bool adds = instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB;
    int64_t addend = instr.op == ANVIL_MIR_OP_SUB ? -imm : imm;
    systemz_form_t form = SYSTEMZ_ADD_IMMEDIATE;
    if (adds && !systemz_add_immediate_form(emit->features, addend, &form))
        return false;
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, lhs))
        systemz_emit_copy(emit, instr.def, lhs);
    switch (instr.op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB: {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", systemz_form(form, wide), dst, (long long)addend);
        /* Condition code 0 exactly when the result is zero: a nonzero
         * addend overflows to zero only as AFI's -2^31 on a word. */
        if (addend != 0 && (wide || addend != INT32_MIN))
            anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), wide ? 8 : 4);
        break;
    }
    case ANVIL_MIR_OP_MUL: {
        int shift = systemz_pow2_shift(imm, wide);
        if (shift > 0)
        {
            if (wide)
                anvil_strbuf_appendf(&emit->code, "         SLLG  %s,%s,%d\n", dst, dst, shift);
            else
                anvil_strbuf_appendf(&emit->code, "         SLL   %s,%d\n", dst, shift);
        }
        else if (shift < 0)
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", systemz_form(SYSTEMZ_MUL_IMMEDIATE, wide), dst, (long long)imm);
        break;
    }
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR: {
        const char *eimm = instr.op == ANVIL_MIR_OP_AND ? "NILF" : instr.op == ANVIL_MIR_OP_OR ? "OILF" : "XILF";
        const char *literal = instr.op == ANVIL_MIR_OP_AND ? "N" : instr.op == ANVIL_MIR_OP_OR ? "O" : "X";
        if (emit->features & ANVIL_FEATURE_ZARCH_EIMM)
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", eimm, dst, (long long)(uint32_t)imm);
        else
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,=F'%lld'\n", literal, dst, (long long)imm);
        /* Condition code 0: the 32-bit result is zero, 1: it is not. */
        anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), 4);
        break;
    }
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR: {
        int count = (int)(imm & (wide ? 63 : 31));
        const char *op = instr.op == ANVIL_MIR_OP_SHL ? (systemz_form(SYSTEMZ_SHL, wide)) : instr.op == ANVIL_MIR_OP_SHR ? (systemz_form(SYSTEMZ_SHR, wide)) : (systemz_form(SYSTEMZ_SAR, wide));
        if (wide)
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%d\n", op, dst, dst, count);
        else
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%d\n", op, dst, count);
        break;
    }
    default:
        return false;
    }
    return true;
}

static void systemz_emit_binary(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    /* Two-address forms compute in the destination, which first receives
     * lhs.  32-bit multiply and division work in the R0:R1 pair instead. */
    bool fpr = info->reg_class == ANVIL_MIR_REG_FPR;
    bool wide_gpr = !fpr && info->size_bits > 32 && emit->desc->has_64bit_gprs;
    bool shift = instr.op == ANVIL_MIR_OP_SHL || instr.op == ANVIL_MIR_OP_SHR || instr.op == ANVIL_MIR_OP_SAR;
    bool commutative = anvil_mir_op_commutes(instr.op);
    bool in_place = fpr || shift || instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB ||
                    instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR ||
                    (instr.op == ANVIL_MIR_OP_MUL && wide_gpr);
    const char *rhs_name = systemz_vreg_reg_name(emit, rhs);
    if (in_place) {
        int def_reg = systemz_phys_reg(emit, instr.def);
        if (def_reg == systemz_phys_reg(emit, rhs) && def_reg != systemz_phys_reg(emit, lhs)) {
            /* Copying lhs into the destination would destroy rhs. */
            if (commutative) {
                anvil_mir_vreg_t other = lhs;
                lhs = rhs;
                rhs = other;
                rhs_name = systemz_vreg_reg_name(emit, rhs);
            } else if (fpr) {
                anvil_strbuf_appendf(&emit->code, "         %s   F0,%s\n", info->size_bits == 32 ? "LER" : "LDR", rhs_name);
                rhs_name = "F0";
            } else {
                /* Shift counts are base registers, where R0 means none. */
                const char *temp = shift ? "R1" : "R0";
                anvil_strbuf_appendf(&emit->code, "         %s    %s,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), temp, rhs_name);
                rhs_name = temp;
            }
        }
        if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, lhs))
            systemz_emit_copy(emit, instr.def, lhs);
    }

    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        bool f32 = info->size_bits == 32;
        bool ieee = systemz_use_ieee_fp(emit);
        const char *op = NULL;
        switch (instr.op) {
        case ANVIL_MIR_OP_ADD:
            op = ieee ? (f32 ? "AEBR" : "ADBR") : (f32 ? "AER" : "ADR");
            break;
        case ANVIL_MIR_OP_SUB:
            op = ieee ? (f32 ? "SEBR" : "SDBR") : (f32 ? "SER" : "SDR");
            break;
        case ANVIL_MIR_OP_MUL:
            op = ieee ? (f32 ? "MEEBR" : "MDBR") : (f32 ? "MER" : "MDR");
            break;
        case ANVIL_MIR_OP_DIV:
        case ANVIL_MIR_OP_FDIV:
            op = ieee ? (f32 ? "DEBR" : "DDBR") : (f32 ? "DER" : "DDR");
            break;
        default:
            op = "ADR";
            break;
        }
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, instr.def), rhs_name);
        return;
    }

    bool wide = info->size_bits > 32 && emit->desc->has_64bit_gprs;
    const char *op = NULL;
    switch (instr.op) {
    case ANVIL_MIR_OP_ADD:
        /* Logical forms: same result modulo 2^n, never a fixed-point
         * overflow interrupt (word-pair arithmetic relies on wrapping). */
        op = systemz_form(SYSTEMZ_ADD, wide);
        break;
    case ANVIL_MIR_OP_SUB:
        op = systemz_form(SYSTEMZ_SUB, wide);
        break;
    case ANVIL_MIR_OP_MUL:
        if (wide) {
            op = "MSGR";
            break;
        }
        anvil_strbuf_appendf(&emit->code, "         LR    R1,%s\n", systemz_vreg_reg_name(emit, lhs));
        anvil_strbuf_appendf(&emit->code, "         MR    R0,%s\n", systemz_vreg_reg_name(emit, rhs));
        anvil_strbuf_appendf(&emit->code, "         LR    %s,R1\n", systemz_vreg_reg_name(emit, instr.def));
        return;
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        if (instr.op == ANVIL_MIR_OP_UDIV || instr.op == ANVIL_MIR_OP_UMOD) {
            systemz_emit_unsigned_divmod(emit, instr, lhs, rhs, wide);
            return;
        }
        if (wide) {
            /* DSGR divides the odd register of the pair. */
            anvil_strbuf_appendf(&emit->code, "         LGR   R1,%s\n", systemz_vreg_reg_name(emit, lhs));
            anvil_strbuf_appendf(&emit->code, "         DSGR  R0,%s\n", systemz_vreg_reg_name(emit, rhs));
            anvil_strbuf_appendf(&emit->code, "         LGR   %s,%s\n", systemz_vreg_reg_name(emit, instr.def), (instr.op == ANVIL_MIR_OP_SMOD || instr.op == ANVIL_MIR_OP_UMOD) ? "R0" : "R1");
        } else {
            anvil_strbuf_appendf(&emit->code, "         LR    R0,%s\n", systemz_vreg_reg_name(emit, lhs));
            anvil_strbuf_append(&emit->code, "         SRDA  R0,32\n");
            anvil_strbuf_appendf(&emit->code, "         DR    R0,%s\n", systemz_vreg_reg_name(emit, rhs));
            anvil_strbuf_appendf(&emit->code, "         LR    %s,%s\n", systemz_vreg_reg_name(emit, instr.def), (instr.op == ANVIL_MIR_OP_SMOD || instr.op == ANVIL_MIR_OP_UMOD) ? "R0" : "R1");
        }
        return;
    case ANVIL_MIR_OP_AND:
        op = systemz_form(SYSTEMZ_AND, wide);
        break;
    case ANVIL_MIR_OP_OR:
        op = systemz_form(SYSTEMZ_OR, wide);
        break;
    case ANVIL_MIR_OP_XOR:
        op = systemz_form(SYSTEMZ_XOR, wide);
        break;
    default:
        break;
    }
    if (op) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, instr.def), rhs_name);
        /* The logical operations set condition code 0 for a zero result
         * (adds and subtracts can overflow to zero: not here). */
        if (instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR)
            anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), wide ? 8 : 4);
        return;
    }

    if (instr.op == ANVIL_MIR_OP_SHL || instr.op == ANVIL_MIR_OP_SHR || instr.op == ANVIL_MIR_OP_SAR) {
        const char *shift_op = instr.op == ANVIL_MIR_OP_SHL ? (systemz_form(SYSTEMZ_SHL, wide)) : instr.op == ANVIL_MIR_OP_SHR ? (systemz_form(SYSTEMZ_SHR, wide)) : (systemz_form(SYSTEMZ_SAR, wide));
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,0(%s)\n", shift_op, systemz_vreg_reg_name(emit, instr.def), rhs_name);
    }
}

/* Every condition code: a mask's complement is SYSTEMZ_CC_ANY ^ mask. */
enum { SYSTEMZ_CC_ANY = 15 };

/* The branches on a condition-code mask that have an extended mnemonic. */
static const char *const systemz_branch_names[SYSTEMZ_CC_ANY + 1] = {
    [1] = "BO", [2] = "BH", [4] = "BL", [7] = "BNE", [8] = "BE", [11] = "BNL", [13] = "BNH", [14] = "BNO",
};

/* A compare leaves condition code 0 equal, 1 low, 2 high, 3 unordered (an
 * FP compare's; HFP compares never set it): the mask takes code c where
 * its bit 8 >> c is set.  An integer condition takes code 3 as well where
 * that gives an extended mnemonic (BNE, BNL, BNH). */
static unsigned systemz_cond_mask(anvil_mir_cond_t cond)
{
    unsigned mask = (cond.outcomes & ANVIL_MIR_OUTCOME_EQ ? 8u : 0u) | (cond.outcomes & ANVIL_MIR_OUTCOME_LT ? 4u : 0u) |
                    (cond.outcomes & ANVIL_MIR_OUTCOME_GT ? 2u : 0u) | (cond.outcomes & ANVIL_MIR_OUTCOME_UN ? 1u : 0u);
    if (cond.order != ANVIL_MIR_ORDER_FP && !systemz_branch_names[mask] && systemz_branch_names[mask | 1])
        mask |= 1;
    return mask;
}

/* The mask of compare `instr` (at `index`; its opcode may have been swapped). */
static unsigned systemz_compare_mask(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr)
{
    anvil_mir_cond_t cond;
    if (!anvil_mir_cond_of_instr(emit->mir, index, instr, &cond)) {
        emit->code.failed = true;
        return 0;
    }
    return systemz_cond_mask(cond);
}

/* The result of the compare at `index` (`instr`) from the condition code,
 * which it keeps (LA, LOCGR and LOCGHI leave it): 1 where the compare's
 * mask holds, else 0. */
static void systemz_emit_compare_value(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr)
{
    const char *dst = systemz_vreg_reg_name(emit, instr->def);
    unsigned mask = systemz_compare_mask(emit, index, instr);
    /* With load on condition, no branch: 0, then 1 where the condition
     * holds (the branch's mask), loaded by LOCGHI (load on condition 2)
     * or from R1. */
    if (emit->features & ANVIL_FEATURE_ZARCH_LOADSTORE2) {
        anvil_strbuf_appendf(&emit->code, "         LA    %s,0\n         %-5s %s,1,%u\n", dst, systemz_register_form(emit, SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION), dst,
                             mask);
        return;
    }
    if (emit->features & ANVIL_FEATURE_ZARCH_LOADSTORE) {
        anvil_strbuf_appendf(&emit->code, "         LA    %s,0\n         LA    R1,1\n         %-5s %s,R1,%u\n", dst,
                             systemz_register_form(emit, SYSTEMZ_LOAD_ON_CONDITION), dst, mask);
        return;
    }
    char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
    snprintf(end_label, sizeof(end_label), "%s#CMP_E_%u", emit->func_label, emit->label_counter++);
    anvil_strbuf_appendf(&emit->code, "         LA    %s,1\n", dst);
    if (systemz_branch_names[mask])
        anvil_strbuf_appendf(&emit->code, "         %-5s %s\n", systemz_branch_names[mask], end_label);
    else if (mask)
        anvil_strbuf_appendf(&emit->code, "         BC    %u,%s\n", mask, end_label);
    anvil_strbuf_appendf(&emit->code, "         LA    %s,0\n", dst);
    anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", end_label);
}

/* The compare at `index` (`instr`) leaves the condition code for every
 * reader of its result (anvil_mir_isel_flag_readers), which then reads it
 * under its mask: false when they do not all.  For ZEXT readers its result
 * is set from it too. */
static bool systemz_fuse(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr)
{
    size_t last = anvil_mir_isel_flag_readers(emit->mir, &emit->isel, index, systemz_keeps_flags, emit), extension;
    if (last == SIZE_MAX)
        return false;
    emit->fused = true;
    emit->fused_mask = systemz_compare_mask(emit, index, instr);
    emit->fused_last = last;
    if (anvil_mir_isel_flag_extensions(emit->mir, index, last, &extension))
        systemz_emit_compare_value(emit, index, instr);
    return true;
}

/* A chain's add or subtract of a constant with the extended-immediate
 * facility: ALFI/ALGFI add, SLFI/SLGFI subtract an unsigned 32-bit
 * magnitude, so x + c is SLFI x,-c for a negative c (and x - c ALFI x,-c).
 * For c != 0 the add's carry is the subtract's no borrow, which is what
 * the condition code holds after either; zero carries nothing but leaves
 * no borrow, so it starts no chain. */
static bool systemz_carry_immediate(const systemz_emit_t *emit, const anvil_mir_instr_info_t *info, bool wide, int64_t imm, systemz_form_t *form,
                                    uint64_t *magnitude)
{
    if (!(emit->features & ANVIL_FEATURE_ZARCH_EIMM) || (info->op != ANVIL_MIR_OP_ADD && info->op != ANVIL_MIR_OP_SUB))
        return false;
    int64_t value = wide ? imm : anvil_opt_sign_extend((uint64_t)imm, 32);
    if (value == 0 || value < -(int64_t)UINT32_MAX || value > (int64_t)UINT32_MAX)
        return false;
    bool adds = (info->op == ANVIL_MIR_OP_ADD) == (value > 0);
    if (form)
        *form = adds ? SYSTEMZ_ADD_LOGICAL_IMMEDIATE : SYSTEMZ_SUB_LOGICAL_IMMEDIATE;
    if (magnitude)
        *magnitude = value > 0 ? (uint64_t)value : (uint64_t)-value;
    return true;
}

/* What prints a chain found at `source` (anvil_mir_isel_carry_next) on
 * z/Architecture, whose ALCR and SLBR read the carry (a subtract's: no
 * borrow) from the condition code: at a chain, the logical add or subtract
 * of registers, of storage or of a constant (systemz_carry_immediate),
 * which leaves it (AHI's and AFI's arithmetic condition code tells none); at a
 * step's compare of registers, a logical compare for an add of the
 * condition (CLR b,a: condition code 2, the carry, when a u< b) and a
 * logical subtract into R0 for a subtract (SLR: a borrow exactly when
 * a u< b).  The instructions involved count no loop and fold into nothing
 * else, but for a load into a chain's add or subtract (`AL`, `ALG`), and
 * x, what the step adds the carry to, is in a register. */
static bool systemz_carry_accept(void *printer, anvil_mir_isel_carry_kind_t kind, size_t source, const anvil_mir_isel_carry_t *carry)
{
    const systemz_emit_t *emit = printer;
    anvil_mir_instr_info_t info;
    int64_t imm;
    if (!emit->desc->has_64bit_gprs || !anvil_mir_get_instr_info(emit->mir, source, &info))
        return false;
    if (systemz_rhs_immediate(emit, source, &info, &imm) &&
        (kind != ANVIL_MIR_CARRY_CHAIN || !systemz_carry_immediate(emit, &info, systemz_operand_wide(emit, info.def), imm, NULL, NULL)))
        return false;
    anvil_mir_vreg_t operand = kind == ANVIL_MIR_CARRY_CHAIN ? info.def : anvil_mir_get_instr_use(emit->mir, source, 0);
    const anvil_mir_vreg_info_t *sized = anvil_mir_get_vreg_info(emit->mir, operand), *incoming = anvil_mir_get_vreg_info(emit->mir, carry->incoming);
    if (!sized || sized->reg_class != ANVIL_MIR_REG_GPR || (sized->size_bits != 32 && sized->size_bits != 64) || !incoming ||
        anvil_mir_isel_in_place(&emit->isel, carry->incoming))
        return false;
    size_t involved[] = {source, carry->compare, carry->extension, carry->step, carry->chained, carry->constant};
    for (size_t i = 0; i < sizeof(involved) / sizeof(involved[0]); i++) {
        size_t at = involved[i];
        bool storage = at == source && kind == ANVIL_MIR_CARRY_CHAIN && at == emit->load_target;
        if (!storage && systemz_claimed(emit, at))
            return false;
    }
    return kind == ANVIL_MIR_CARRY_CHAIN || info.op == ANVIL_MIR_OP_CMP_ULT || info.op == ANVIL_MIR_OP_CMP_UGT;
}

/* The compare of a step (a u< b, b u> a): CLR b,a for an add, a - b into
 * R0 for a subtract (systemz_carry_accept). */
static void systemz_emit_carry_flags(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    anvil_mir_vreg_t below = instr.op == ANVIL_MIR_OP_CMP_UGT ? rhs : lhs, above = below == lhs ? rhs : lhs;
    bool wide = systemz_operand_wide(emit, lhs);
    const char *low = systemz_vreg_reg_name(emit, below), *high = systemz_vreg_reg_name(emit, above);
    if (!emit->carry.carry.subtract) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_COMPARE_LOGICAL, wide), high, low);
        return;
    }
    if (emit->features & ANVIL_FEATURE_ZARCH_DISTINCT) {
        anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s,%s\n", systemz_form(SYSTEMZ_SUB_DISTINCT, wide), low, high);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", systemz_form(SYSTEMZ_COPY, wide), low);
    anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", systemz_form(SYSTEMZ_SUB, wide), high);
}

/* x + carry, x - borrow, and y added (subtracted) as well when chained,
 * into the chained instruction's register; ALCR and SLBR add (subtract)
 * their second register and the carry (borrow) to the first.  Neither
 * LHI nor a copy changes the condition code. */
static void systemz_emit_carry_step(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    anvil_mir_isel_carry_t carry = emit->carry.carry;
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    bool wide = info->size_bits > 32;
    const char *op = systemz_form(carry.subtract ? SYSTEMZ_SUB_BORROW : SYSTEMZ_ADD_CARRY, wide);
    anvil_mir_vreg_t def = instr.def;
    const char *operand = "R0";
    anvil_mir_instr_info_t chained;
    int64_t y = 0;
    bool immediate = anvil_mir_isel_constant(&emit->isel, carry.addend, &y) && !anvil_mir_isel_materialize(&emit->isel, carry.addend);
    if (carry.chained != SIZE_MAX && (!immediate || systemz_simm16(y)) && anvil_mir_get_instr_info(emit->mir, carry.chained, &chained)) {
        def = chained.def;
        anvil_mir_isel_carry_took_chained(&emit->carry);
        int to = systemz_phys_reg(emit, def), x = systemz_phys_reg(emit, carry.incoming);
        if (!immediate && to == systemz_phys_reg(emit, carry.addend) && to != x) {
            if (!carry.subtract) {
                /* y + x + carry, in y's register. */
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, def), systemz_vreg_reg_name(emit, carry.incoming));
                return;
            }
            anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", systemz_form(SYSTEMZ_COPY, wide), systemz_vreg_reg_name(emit, carry.addend));
        } else if (!immediate) {
            operand = systemz_vreg_reg_name(emit, carry.addend);
        } else {
            anvil_strbuf_appendf(&emit->code, "         %-5s R0,%lld\n", systemz_form(SYSTEMZ_LOAD_IMMEDIATE, wide), (long long)y);
        }
    } else {
        anvil_strbuf_appendf(&emit->code, "         %-5s R0,0\n", systemz_form(SYSTEMZ_LOAD_IMMEDIATE, wide));
    }
    systemz_emit_copy(emit, def, carry.incoming);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, def), operand);
}

/* VFMAX and VFMIN's M6 mode C's left > right ? left : right (left <
 * right for the minimum), the mode clang prints for that select on z14. */
enum { SYSTEMZ_FP_BOUND_C_MODE = 2 };

/* The FP compare at `index` read by the select after it as a bound
 * (anvil_mir_fp_select): with vector enhancements 1 (z14) the select is
 * WFMAXDB or WFMINDB (SB for 32 bits) of left and right in the C mode, on
 * the FPRs, which are V0 to V15's leftmost doublewords.  Binary FP only,
 * and taken by a nonzero constant only, as on PowerPC, until the Principles
 * of Operation's table of the mode is read for two zeros (clang takes it
 * beside 0.0 too).  Not where the function reads the FP environment: the
 * exceptions the mode raises on a NaN are not confirmed to be the
 * compare's (clang keeps the compare under strict exception behaviour). */
static bool systemz_fp_bound(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr)
{
    if (!(emit->features & ANVIL_FEATURE_ZARCH_VECTOR_ENH1) || !systemz_use_ieee_fp(emit) || anvil_mir_func_fp_environment_kept(emit->mir) ||
        !anvil_mir_fp_select(&emit->isel, index, instr, false, &emit->fp_bound) || !emit->fp_bound.bound)
        return false;
    emit->fp_bound_at = index;
    return true;
}

static void systemz_emit_fp_bound(systemz_emit_t *emit, const anvil_mir_instr_info_t *select)
{
    const anvil_mir_vreg_info_t *def = systemz_emit_vreg_info(emit, select->def);
    const anvil_mir_fp_select_t *plan = &emit->fp_bound;
    emit->fp_bound_at = SIZE_MAX;
    if (!def) {
        emit->code.failed = true;
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%s,%d\n", plan->max ? (def->size_bits == 32 ? "WFMAXSB" : "WFMAXDB") : (def->size_bits == 32 ? "WFMINSB" : "WFMINDB"),
                         systemz_vreg_reg_name(emit, select->def), systemz_vreg_reg_name(emit, plan->left), systemz_vreg_reg_name(emit, plan->right),
                         SYSTEMZ_FP_BOUND_C_MODE);
}

static void systemz_emit_cmp(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs)
{
    if (index == emit->tm_at) {
        /* The test under mask before it set the condition code.
         * anvil_mir_isel_and_test found these flag readers with the same
         * facts and hook: systemz_fuse finds them again. */
        emit->tm_at = SIZE_MAX;
        emit->code.failed |= !systemz_fuse(emit, index, &instr);
        return;
    }
    const anvil_mir_vreg_info_t *lhs_info = systemz_emit_vreg_info(emit, lhs);
    const anvil_mir_vreg_info_t *dst_info = systemz_emit_vreg_info(emit, instr.def);
    if (!lhs_info || !dst_info)
        return;
    if (lhs_info->reg_class == ANVIL_MIR_REG_FPR && systemz_fp_bound(emit, index, &instr))
        return;

    /* Compare before writing the result, which may share a register with an
     * operand; LA leaves the condition code alone. */
    if (lhs_info->reg_class == ANVIL_MIR_REG_FPR) {
        bool ieee = systemz_use_ieee_fp(emit);
        anvil_strbuf_appendf(&emit->code, "         %s   %s,%s\n", lhs_info->size_bits == 32 ? (ieee ? "CEBR" : "CER") : (ieee ? "CDBR" : "CDR"), systemz_vreg_reg_name(emit, lhs),
                             systemz_vreg_reg_name(emit, rhs));
        if (systemz_fuse(emit, index, &instr))
            return;
    } else {
        bool wide = lhs_info->size_bits > 32 && emit->desc->has_64bit_gprs;
        bool unsigned_cmp = anvil_mir_op_is_unsigned_compare(instr.op);
        const char *cmp = unsigned_cmp ? (systemz_form(SYSTEMZ_COMPARE_LOGICAL, wide)) : (systemz_form(SYSTEMZ_COMPARE, wide));
        int64_t imm;
        const char *a = systemz_vreg_reg_name(emit, lhs);
        bool immediate = systemz_rhs_immediate(emit, index, &instr, &imm);
        /* == 0 or != 0 of the value just computed: its condition code
         * tells. */
        bool fusable = anvil_mir_isel_flag_readers(emit->mir, &emit->isel, index, systemz_keeps_flags, emit) != SIZE_MAX;
        bool storage = index == emit->load_target;
        if (!storage && immediate && imm == 0 && (instr.op == ANVIL_MIR_OP_CMP_EQ || instr.op == ANVIL_MIR_OP_CMP_NE) && fusable &&
            anvil_print_flags_take(&emit->flags, &emit->code, systemz_phys_reg(emit, lhs), wide ? 8 : 4)) {
            systemz_fuse(emit, index, &instr);
            return;
        }
        /* A narrow value tested against zero: its own bits alone, which a
         * narrow load may leave all a reader sees (IC inserts the byte,
         * anvil_mir_isel_low_bits_only).  Condition code 0 exactly when
         * they are zero, as a compare's equal. */
        bool zero_test = immediate && imm == 0 && (instr.op == ANVIL_MIR_OP_CMP_EQ || instr.op == ANVIL_MIR_OP_CMP_NE);
        if (storage && emit->load_compare_op) {
            /* The loaded operand, the first, from storage and the constant
             * in the instruction (systemz_fold_compare_immediate). */
            emit->load_target = SIZE_MAX;
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", emit->load_compare_op, emit->load_address, (long long)emit->load_compare_immediate);
            emit->load_compare_op = NULL;
        } else if (storage) {
            /* The loaded operand from storage (systemz_fold_load), the
             * other in its register as the first operand. */
            emit->load_target = SIZE_MAX;
            systemz_form_t form = unsigned_cmp ? SYSTEMZ_COMPARE_LOGICAL_STORAGE : SYSTEMZ_COMPARE_STORAGE;
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_storage_form(form, wide, emit->load_long),
                                 systemz_vreg_reg_name(emit, emit->load_other), emit->load_address);
            if (emit->load_is_lhs)
                instr.op = anvil_mir_isel_swapped_compare(instr.op);
        } else if (zero_test && lhs_info->size_bits <= 16) {
            bool byte = lhs_info->size_bits <= 8;
            if (emit->features & ANVIL_FEATURE_ZARCH_IMMREL)
                anvil_strbuf_appendf(&emit->code, "         TMLL  %s,X'%s'\n", a, byte ? "00FF" : "FFFF");
            else
                anvil_strbuf_appendf(&emit->code, "         CLM   %s,B'%s',=X'%s'\n", a, byte ? "0001" : "0011", byte ? "00" : "0000");
        } else if (immediate) {
            if (!unsigned_cmp && (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(imm))
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", systemz_form(SYSTEMZ_COMPARE_IMMEDIATE, wide), a, (long long)imm);
            else if (emit->features & ANVIL_FEATURE_ZARCH_EIMM)
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n",
                                     systemz_form(unsigned_cmp ? SYSTEMZ_COMPARE_LOGICAL_FULLWORD_IMMEDIATE : SYSTEMZ_COMPARE_FULLWORD_IMMEDIATE, wide), a,
                                     unsigned_cmp ? (long long)(uint32_t)imm : (long long)imm);
            else
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,=F'%lld'\n", unsigned_cmp ? "CL" : "C", a, (long long)imm);
        } else {
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", cmp, a, systemz_vreg_reg_name(emit, rhs));
        }
        if (systemz_fuse(emit, index, &instr))
            return;
    }
    systemz_emit_compare_value(emit, index, &instr);
}

static void systemz_emit_branch_target(systemz_emit_t *emit, anvil_mir_block_t block);

/* A branch on condition-code mask `mask` to `block`. */
static void systemz_emit_mask_branch(systemz_emit_t *emit, unsigned mask, anvil_mir_block_t block)
{
    if (systemz_branch_names[mask])
        anvil_strbuf_appendf(&emit->code, "         %-5s ", systemz_branch_names[mask]);
    else
        anvil_strbuf_appendf(&emit->code, "         BC    %u,", mask);
    systemz_emit_branch_target(emit, block);
    anvil_strbuf_append(&emit->code, "\n");
}

/* Branch on the condition code under `mask`; a target that is the next
 * block falls through. */
static void systemz_emit_cond_branch(systemz_emit_t *emit, unsigned mask, anvil_mir_block_t true_block, anvil_mir_block_t false_block)
{
    anvil_mir_layout_branch_t branch;
    anvil_mir_layout_branch(&emit->layout, emit->block, true_block, false_block, &branch);
    unsigned taken = branch.inverted ? SYSTEMZ_CC_ANY ^ mask : mask;
    anvil_mir_block_t jump = branch.jump;
    if (taken == SYSTEMZ_CC_ANY)
        jump = branch.target;
    else if (taken != 0)
        systemz_emit_mask_branch(emit, taken, branch.target);
    if (jump != ANVIL_MIR_NO_BLOCK && !anvil_mir_layout_falls_into(&emit->layout, emit->block, jump)) {
        anvil_strbuf_append(&emit->code, "         B     ");
        systemz_emit_branch_target(emit, jump);
        anvil_strbuf_append(&emit->code, "\n");
    }
}

static void systemz_emit_unary(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    if (instr.def != src)
        systemz_emit_copy(emit, instr.def, src);

    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        if (instr.op == ANVIL_MIR_OP_NEG) {
            anvil_strbuf_appendf(&emit->code, "         %s   %s,%s\n", info->size_bits == 32 ? "LCER" : "LCDR", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, instr.def));
        } else if (instr.op == ANVIL_MIR_OP_FABS) {
            anvil_strbuf_appendf(&emit->code, "         %s   %s,%s\n", info->size_bits == 32 ? "LPER" : "LPDR", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, instr.def));
        }
        return;
    }

    switch (instr.op) {
    case ANVIL_MIR_OP_NEG:
        anvil_strbuf_appendf(&emit->code, "         %s    %s,%s\n", systemz_register_form(emit, SYSTEMZ_NEGATE), systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, instr.def));
        break;
    case ANVIL_MIR_OP_NOT:
        anvil_strbuf_appendf(&emit->code, "         %s    %s,=X'%s'\n", systemz_register_form(emit, SYSTEMZ_XOR_STORAGE), systemz_vreg_reg_name(emit, instr.def),
                             emit->desc->has_64bit_gprs ? "FFFFFFFFFFFFFFFF" : "FFFFFFFF");
        break;
    default:
        break;
    }
}

static void systemz_emit_signed_int_to_fp(systemz_emit_t *emit, const char *dst, const char *src, uint16_t src_bits, uint16_t dst_bits)
{
    /* Without the HFP-extension facility (S/370, S/390 G1-G4) HFP and
     * fixed point convert through the classic unnormalized-add sequence. */
    if (!systemz_use_ieee_fp(emit) && !(emit->features & ANVIL_FEATURE_ZARCH_HFP_EXT)) {
        char positive[SYSTEMZ_INTERNAL_LABEL_CAP];
        snprintf(positive, sizeof(positive), "%s#IHFP_P_%u", emit->func_label, emit->label_counter++);
        if (strcmp(src, "R0") != 0)
            anvil_strbuf_appendf(&emit->code, "         LR    R0,%s\n", src);
        anvil_strbuf_appendf(&emit->code,
                             "         XR    R14,R14\n"
                             "         LTR   R0,R0\n"
                             "         BNM   %s\n"
                             "         LCR   R0,R0\n"
                             "         L     R14,=X'80000000'\n"
                             "%-8s DS    0H\n"
                             "         L     R1,=X'4E000000'\n"
                             "         OR    R1,R14\n"
                             "         ST    R1,%u(,R11)\n"
                             "         ST    R0,%u(,R11)\n"
                             "         LD    %s,%u(,R11)\n",
                             positive, positive, emit->desc->fp_temp_offset, emit->desc->fp_temp_offset + 4, dst, emit->desc->fp_temp_offset);
        /* The value is unnormalized (exponent X'4E'); a normalizing add of
         * zero fixes it before any rounding to short. */
        anvil_strbuf_appendf(&emit->code, "         AD    %s,=XL8'0000000000000000'\n", dst);
        if (dst_bits == 32) {
            anvil_strbuf_appendf(&emit->code, "         LEDR  %s,%s\n", dst, dst);
        }
        return;
    }
    const char *op;
    if (systemz_use_ieee_fp(emit)) {
        if (src_bits > 32)
            op = dst_bits == 32 ? "CEGBR" : "CDGBR";
        else
            op = dst_bits == 32 ? "CEFBR" : "CDFBR";
    } else {
        if (src_bits > 32)
            op = dst_bits == 32 ? "CEGR" : "CDGR";
        else
            op = dst_bits == 32 ? "CEFR" : "CDFR";
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, dst, src);
}

static void systemz_emit_fp_to_signed_int(systemz_emit_t *emit, const char *dst, const char *src, uint16_t src_bits, uint16_t dst_bits)
{
    /* Without the HFP-extension facility (S/370, S/390 G1-G4) HFP and
     * fixed point convert through the classic unnormalized-add sequence. */
    if (!systemz_use_ieee_fp(emit) && !(emit->features & ANVIL_FEATURE_ZARCH_HFP_EXT)) {
        char less32[SYSTEMZ_INTERNAL_LABEL_CAP];
        char zero[SYSTEMZ_INTERNAL_LABEL_CAP];
        char apply_sign[SYSTEMZ_INTERNAL_LABEL_CAP];
        char end[SYSTEMZ_INTERNAL_LABEL_CAP];
        unsigned label = emit->label_counter++;
        snprintf(less32, sizeof(less32), "%s#HFI_L_%u", emit->func_label, label);
        snprintf(zero, sizeof(zero), "%s#HFI_Z_%u", emit->func_label, label);
        snprintf(apply_sign, sizeof(apply_sign), "%s#HFI_S_%u", emit->func_label, label);
        snprintf(end, sizeof(end), "%s#HFI_E_%u", emit->func_label, label);
        /* Shift counts travel in R14: base register 0 would mean no base.
         * The sign is tested in memory at the end. */
        unsigned off = emit->desc->fp_temp_offset;
        /* A short value in F0 itself passes through the temporary slot:
         * clearing F0's low half first would clear the value too. */
        if (src_bits == 32 && strcmp(src, "F0") == 0)
            anvil_strbuf_appendf(&emit->code, "         STE   F0,%u(,R11)\n         SDR   F0,F0\n         LE    F0,%u(,R11)\n", off, off);
        else if (src_bits == 32)
            anvil_strbuf_appendf(&emit->code, "         SDR   F0,F0\n         LER   F0,%s\n", src);
        else if (strcmp(src, "F0") != 0)
            anvil_strbuf_appendf(&emit->code, "         LDR   F0,%s\n", src);
        anvil_strbuf_appendf(&emit->code,
                             "         STD   F0,%u(,R11)\n"
                             "         L     R0,%u(,R11)\n"
                             "         SRL   R0,24\n"
                             "         N     R0,=X'0000007F'\n"
                             "         SLL   R0,2\n"
                             "         LCR   R0,R0\n"
                             "         A     R0,=F'312'\n"
                             "         L     %s,%u(,R11)\n"
                             "         N     %s,=X'00FFFFFF'\n"
                             "         C     R0,=F'56'\n"
                             "         BNL   %s\n"
                             "         C     R0,=F'32'\n"
                             "         BL    %s\n"
                             "         S     R0,=F'32'\n"
                             "         LR    R14,R0\n"
                             "         SRL   %s,0(R14)\n"
                             "         B     %s\n",
                             off, off, dst, off, dst, zero, less32, dst, apply_sign);
        anvil_strbuf_appendf(&emit->code,
                             "%-8s DS    0H\n"
                             "         L     R1,%u(,R11)\n"
                             "         LR    R14,R0\n"
                             "         SRL   R1,0(R14)\n"
                             "         LCR   R14,R0\n"
                             "         A     R14,=F'32'\n"
                             "         SLL   %s,0(R14)\n"
                             "         OR    %s,R1\n"
                             "         B     %s\n"
                             "%-8s DS    0H\n"
                             "         XR    %s,%s\n"
                             "%-8s DS    0H\n"
                             "         TM    %u(,R11),X'80'\n"
                             "         BNO   %s\n"
                             "         LCR   %s,%s\n"
                             "%-8s DS    0H\n",
                             less32, off + 4, dst, dst, apply_sign, zero, dst, dst, apply_sign, off, end, dst, dst, end);
        (void)dst_bits;
        return;
    }
    const char *op;
    if (systemz_use_ieee_fp(emit)) {
        if (dst_bits > 32)
            op = src_bits == 32 ? "CGEBR" : "CGDBR";
        else
            op = src_bits == 32 ? "CFEBR" : "CFDBR";
        /* M3=5 is round toward zero.  The optional M4 field is omitted,
           selecting the architectural default exception behavior. */
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,5,%s\n", op, dst, src);
    } else {
        if (dst_bits > 32)
            op = src_bits == 32 ? "CGER" : "CGDR";
        else
            op = src_bits == 32 ? "CFER" : "CFDR";
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,5,%s\n", op, dst, src);
    }
}

static void systemz_emit_numeric_cast(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *dst_info, const anvil_mir_vreg_info_t *src_info)
{
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    const char *source = systemz_vreg_reg_name(emit, src);
    bool ieee = systemz_use_ieee_fp(emit);

    if (instr.op == ANVIL_MIR_OP_FPEXT && !ieee && !(emit->features & ANVIL_FEATURE_ZARCH_HFP_EXT)) {
        /* No LOAD LENGTHENED before the HFP extensions: clear the long
         * register, then load the short value into its high half. */
        if (strcmp(dst, source) == 0) {
            anvil_strbuf_appendf(&emit->code, "         LER   F0,%s\n         SDR   %s,%s\n         LER   %s,F0\n", source, dst, dst, dst);
        } else {
            anvil_strbuf_appendf(&emit->code, "         SDR   %s,%s\n         LER   %s,%s\n", dst, dst, dst, source);
        }
        return;
    }
    if (instr.op == ANVIL_MIR_OP_FPEXT || instr.op == ANVIL_MIR_OP_FPTRUNC) {
        const char *op = instr.op == ANVIL_MIR_OP_FPEXT ? (ieee ? "LDEBR" : "LDER") : (ieee ? "LEDBR" : "LEDR");
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, dst, source);
        return;
    }

    if (instr.op == ANVIL_MIR_OP_SITOFP || instr.op == ANVIL_MIR_OP_UITOFP) {
        bool is_unsigned = instr.op == ANVIL_MIR_OP_UITOFP;
        const char *integer = source;
        if (src_info->size_bits < (emit->desc->has_64bit_gprs ? 64 : 32)) {
            anvil_strbuf_appendf(&emit->code, "         %s    R0,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), source);
            systemz_emit_integer_normalize(emit, "R0", src_info->size_bits, !is_unsigned);
            integer = "R0";
            /* A zero-extended u8/u16/u32 fits the wider signed domain:
             * convert it at that width. */
            is_unsigned = false;
            systemz_emit_signed_int_to_fp(emit, dst, integer, emit->desc->has_64bit_gprs ? 64 : 32, dst_info->size_bits);
            return;
        }
        if (!is_unsigned) {
            systemz_emit_signed_int_to_fp(emit, dst, integer, src_info->size_bits, dst_info->size_bits);
            return;
        }

        char low_label[SYSTEMZ_INTERNAL_LABEL_CAP];
        char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
        snprintf(low_label, sizeof(low_label), "%s#UIFP_L_%u", emit->func_label, emit->label_counter);
        snprintf(end_label, sizeof(end_label), "%s#UIFP_E_%u", emit->func_label, emit->label_counter++);
        anvil_strbuf_appendf(&emit->code, "         %s  %s,%s\n", systemz_register_form(emit, SYSTEMZ_TEST), source, source);
        anvil_strbuf_appendf(&emit->code, "         BNM   %s\n", low_label);
        anvil_strbuf_appendf(&emit->code, "         %s    R0,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), source);
        if (emit->desc->has_64bit_gprs) {
            anvil_strbuf_append(&emit->code, "         SRLG  R0,R0,1\n");
        } else {
            anvil_strbuf_append(&emit->code, "         SRL   R0,1\n");
        }
        anvil_strbuf_appendf(&emit->code, "         %s    R1,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), source);
        anvil_strbuf_append(&emit->code, emit->desc->has_64bit_gprs ? "         NILL  R1,X'0001'\n" : "         N     R1,=X'00000001'\n");
        anvil_strbuf_appendf(&emit->code, "         %s    R0,R1\n", systemz_register_form(emit, SYSTEMZ_OR));
        systemz_emit_signed_int_to_fp(emit, dst, "R0", src_info->size_bits, dst_info->size_bits);
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", ieee ? (dst_info->size_bits == 32 ? "AEBR" : "ADBR") : (dst_info->size_bits == 32 ? "AER" : "ADR"), dst, dst);
        anvil_strbuf_appendf(&emit->code, "         B     %s\n", end_label);
        anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", low_label);
        systemz_emit_signed_int_to_fp(emit, dst, source, src_info->size_bits, dst_info->size_bits);
        anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", end_label);
        return;
    }

    bool is_unsigned = instr.op == ANVIL_MIR_OP_FPTOUI;
    if (is_unsigned && emit->desc->has_64bit_gprs && dst_info->size_bits <= 32) {
        /* Every u32 value fits the 64-bit signed conversion. */
        systemz_emit_fp_to_signed_int(emit, dst, source, src_info->size_bits, 64);
        systemz_emit_integer_normalize(emit, dst, dst_info->size_bits, false);
        return;
    }
    if (!is_unsigned || dst_info->size_bits < (emit->desc->has_64bit_gprs ? 64 : 32)) {
        systemz_emit_fp_to_signed_int(emit, dst, source, src_info->size_bits, dst_info->size_bits);
        systemz_emit_integer_normalize(emit, dst, dst_info->size_bits, !is_unsigned);
        return;
    }

    char low_label[SYSTEMZ_INTERNAL_LABEL_CAP];
    char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
    snprintf(low_label, sizeof(low_label), "%s#FPUI_L_%u", emit->func_label, emit->label_counter);
    snprintf(end_label, sizeof(end_label), "%s#FPUI_E_%u", emit->func_label, emit->label_counter++);
    const char *literal;
    if (src_info->size_bits == 32) {
        literal = ieee ? (dst_info->size_bits > 32 ? "=EB'9223372036854775808'" : "=EB'2147483648'") : (dst_info->size_bits > 32 ? "=E'9223372036854775808'" : "=E'2147483648'");
    } else {
        literal = ieee ? (dst_info->size_bits > 32 ? "=DB'9223372036854775808'" : "=DB'2147483648'") : (dst_info->size_bits > 32 ? "=D'9223372036854775808'" : "=D'2147483648'");
    }
    anvil_strbuf_appendf(&emit->code, "         %s    F0,%s\n", src_info->size_bits == 32 ? "LE" : "LD", literal);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,F0\n", ieee ? (src_info->size_bits == 32 ? "CEBR" : "CDBR") : (src_info->size_bits == 32 ? "CER" : "CDR"), source);
    anvil_strbuf_appendf(&emit->code, "         BL    %s\n", low_label);
    anvil_strbuf_appendf(&emit->code, "         %-5s F0,%s\n", ieee ? (src_info->size_bits == 32 ? "SEBR" : "SDBR") : (src_info->size_bits == 32 ? "SER" : "SDR"), source);
    anvil_strbuf_appendf(&emit->code, "         %-5s F0,F0\n", ieee ? (src_info->size_bits == 32 ? "LCEBR" : "LCDBR") : (src_info->size_bits == 32 ? "LCER" : "LCDR"));
    systemz_emit_fp_to_signed_int(emit, dst, "F0", src_info->size_bits, dst_info->size_bits);
    anvil_strbuf_appendf(&emit->code, "         %s    %s,=X'%s'\n", systemz_register_form(emit, SYSTEMZ_OR_STORAGE), dst, emit->desc->has_64bit_gprs ? "8000000000000000" : "80000000");
    anvil_strbuf_appendf(&emit->code, "         B     %s\n", end_label);
    anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", low_label);
    systemz_emit_fp_to_signed_int(emit, dst, source, src_info->size_bits, dst_info->size_bits);
    anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", end_label);
}

/* Before allocation (anvil_mir_isel_mark_registerless): whether the
 * extension `op` of `src` prints as a copy.  The rule reads the facts
 * through the printer state, which must hold them. */
static bool systemz_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                     const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info)
{
    systemz_emit_t *emit = ctx;
    (void)index;
    return facts == &emit->isel && systemz_extend_form(emit, op, src, src_info, dst_info) == SYSTEMZ_EXTEND_COPY;
}

/* A word zero-extended for the 64-bit add or subtract reading it shortly
 * after (either operand of the add, the right one of the subtract):
 * z/Architecture's ALGFR and SLGFR add (subtract) the zero-extended word
 * of their second register, so the extension prints nothing (a sign
 * extension's AGFR and SGFR are arithmetic forms, which the printer
 * avoids).  Not into an instruction another fold prints or that reads a
 * carry (a step or its chained instruction), nor when the result's
 * register holds the word but not the other operand (receiving that first
 * would destroy the word); a chain's source may take it, ALGFR and SLGFR
 * leaving the carry as ALGR and SLGR do. */
static bool systemz_fold_widening(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t source)
{
    const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(emit->mir, source), *to = anvil_mir_get_vreg_info(emit->mir, instr.def);
    if (!emit->desc->has_64bit_gprs || instr.op != ANVIL_MIR_OP_ZEXT || emit->widen_target != SIZE_MAX || !from || !to ||
        from->reg_class != ANVIL_MIR_REG_GPR || from->size_bits != 32 || to->size_bits != 64)
        return false;
    size_t reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, reader, &next) || (next.op != ANVIL_MIR_OP_ADD && next.op != ANVIL_MIR_OP_SUB) ||
        next.num_uses != 2 || systemz_claimed(emit, reader) || anvil_mir_isel_reads_carry(emit->mir, &emit->isel, reader))
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, reader, 0), rhs = anvil_mir_get_instr_use(emit->mir, reader, 1);
    if (lhs == rhs || (rhs != instr.def && !(next.op == ANVIL_MIR_OP_ADD && lhs == instr.def)))
        return false;
    anvil_mir_vreg_t other = rhs == instr.def ? lhs : rhs;
    const anvil_mir_vreg_info_t *result = anvil_mir_get_vreg_info(emit->mir, next.def), *kept = anvil_mir_get_vreg_info(emit->mir, other);
    if (!result || !kept || result->reg_class != ANVIL_MIR_REG_GPR || result->size_bits != 64 || anvil_mir_isel_in_place(&emit->isel, other))
        return false;
    int dst = systemz_phys_reg(emit, next.def);
    if (dst == systemz_phys_reg(emit, source) && dst != systemz_phys_reg(emit, other))
        return false;
    emit->widen_target = reader;
    emit->widen_other = other;
    emit->widen_source = source;
    return true;
}

static void systemz_emit_widened(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    emit->widen_target = SIZE_MAX;
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, emit->widen_other))
        systemz_emit_copy(emit, instr.def, emit->widen_other);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", instr.op == ANVIL_MIR_OP_ADD ? "ALGFR" : "SLGFR", systemz_vreg_reg_name(emit, instr.def),
                         systemz_vreg_reg_name(emit, emit->widen_source));
}

static void systemz_emit_cast(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = systemz_emit_vreg_info(emit, instr.def);
    const anvil_mir_vreg_info_t *src_info = systemz_emit_vreg_info(emit, src);
    if (!dst_info || !src_info)
        return;
    bool numeric_fp_cast = instr.op == ANVIL_MIR_OP_SITOFP || instr.op == ANVIL_MIR_OP_UITOFP || instr.op == ANVIL_MIR_OP_FPTOSI || instr.op == ANVIL_MIR_OP_FPTOUI || instr.op == ANVIL_MIR_OP_FPEXT ||
                           instr.op == ANVIL_MIR_OP_FPTRUNC;
    if (!numeric_fp_cast && dst_info->reg_class == src_info->reg_class) {
        systemz_extend_form_t form = systemz_extend_form(emit, instr.op, src, src_info, dst_info);
        if (form == SYSTEMZ_EXTEND_WORD || form == SYSTEMZ_EXTEND_NARROW) {
            uint16_t bits = form == SYSTEMZ_EXTEND_WORD ? 32 : src_info->size_bits;
            anvil_strbuf_appendf(&emit->code, "         %s %s,%s\n", systemz_extend_mnemonic(emit, bits, instr.op == ANVIL_MIR_OP_SEXT),
                                 systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, src));
            return;
        }
        systemz_emit_copy(emit, instr.def, src);
        if (form == SYSTEMZ_EXTEND_NORMALIZE) {
            const char *dst = systemz_vreg_reg_name(emit, instr.def);
            bool sign = instr.op == ANVIL_MIR_OP_SEXT;
            if (src_info->size_bits < 32)
                systemz_emit_integer_normalize(emit, dst, src_info->size_bits, sign);
            else if (emit->desc->has_64bit_gprs)
                anvil_strbuf_appendf(&emit->code, "         %s %s,%s\n", systemz_extend_mnemonic(emit, 32, sign), dst, dst);
        }
        return;
    }
    if (numeric_fp_cast) {
        systemz_emit_numeric_cast(emit, instr, src, dst_info, src_info);
    }
}

static void systemz_emit_mov(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info || !instr.has_imm)
        return;
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        systemz_emit_load_fp_imm(emit, systemz_phys_reg(emit, instr.def), info->size_bits, instr.imm);
    } else if (anvil_mir_isel_materialize(&emit->isel, instr.def)) {
        systemz_emit_load_imm(emit, systemz_phys_reg(emit, instr.def), instr.imm);
    }
}

static void systemz_emit_symbol_addr(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    /* Every access reads the symbol relative to itself (systemz_takes_symbol). */
    if (!anvil_mir_isel_materialize(&emit->isel, instr.def))
        return;
    char upper[96];
    systemz_symbol_name(upper, sizeof(upper), instr.symbol);
    /* LA reaches only base+4095; an address constant reaches anything
     * (external symbols included). */
    char text[ANVIL_ASM_ADDEND_SIZE];
    const char *addend = anvil_asm_addend(text, instr.has_imm ? instr.imm : 0);
    if (emit->desc->has_64bit_gprs)
        anvil_strbuf_appendf(&emit->code, "         LARL  %s,%s%s\n", systemz_vreg_reg_name(emit, instr.def), upper, addend);
    else
        anvil_strbuf_appendf(&emit->code, "         L     %s,=A(%s%s)\n", systemz_vreg_reg_name(emit, instr.def), upper, addend);
}

static bool systemz_get_uses(const anvil_mir_func_t *mir, size_t index, anvil_mir_vreg_t *u0, anvil_mir_vreg_t *u1, anvil_mir_vreg_t *u2)
{
    anvil_mir_instr_info_t info;
    if (!anvil_mir_get_instr_info(mir, index, &info))
        return false;
    if (info.num_uses > 0 && u0)
        *u0 = anvil_mir_get_instr_use(mir, index, 0);
    if (info.num_uses > 1 && u1)
        *u1 = anvil_mir_get_instr_use(mir, index, 1);
    if (info.num_uses > 2 && u2)
        *u2 = anvil_mir_get_instr_use(mir, index, 2);
    return true;
}

/* D(X,B) of a LOAD/STORE whose base is use `base_use` (an index, when
 * present, follows it); sets *uses_reg when `reg` is the base or index. */
static void systemz_memory_operand(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, size_t base_use, int reg, bool *uses_reg,
                                   char *out, size_t out_len)
{
    anvil_mir_vreg_t base = anvil_mir_get_instr_use(emit->mir, index, base_use);
    anvil_mir_vreg_t indexed = instr.index_scale ? anvil_mir_get_instr_use(emit->mir, index, base_use + 1) : ANVIL_MIR_NO_VREG;
    *uses_reg = systemz_phys_reg(emit, base) == reg || (indexed != ANVIL_MIR_NO_VREG && systemz_phys_reg(emit, indexed) == reg);
    snprintf(out, out_len, "%lld(%s,%s)", instr.has_imm ? (long long)instr.imm : 0LL, indexed != ANVIL_MIR_NO_VREG ? systemz_vreg_reg_name(emit, indexed) : "",
             systemz_vreg_reg_name(emit, base));
}

/* The address of the incoming argument in parameter-list entry `slot`
 * (R1 addresses the list on entry), the end-of-list bit cleared, into `reg`. */
static void systemz_emit_parameter_address(systemz_emit_t *emit, int64_t slot, const char *reg)
{
    if (emit->desc->has_64bit_gprs) {
        anvil_strbuf_appendf(&emit->code, "         LG    %s,%lld(,R1)\n", reg, (long long)slot);
        anvil_strbuf_appendf(&emit->code, "         NIHH  %s,X'7FFF'\n", reg);
    } else {
        anvil_strbuf_appendf(&emit->code, "         L     %s,%lld(,R1)\n", reg, (long long)slot);
        anvil_strbuf_appendf(&emit->code, "         N     %s,=X'7FFFFFFF'\n", reg);
    }
}

/* Whether the incoming argument `instr` (INCOMING_STACK_ARG) may be read in
 * place by `reader`, its own register then holding the argument's address
 * (systemz_emit_parameter_address) instead of its value: a GPR other than R0
 * (a zero base field means no base), and not the result register of a reader
 * that is no compare (an operation receives its other operand there before
 * it reads the storage; a compare writes its result after it). */
static bool systemz_parameter_in_place(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t reader)
{
    int reg = systemz_phys_reg(emit, instr.def);
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    anvil_mir_instr_info_t next;
    return reg > 0 && info && info->reg_class == ANVIL_MIR_REG_GPR && anvil_mir_get_instr_info(emit->mir, reader, &next) &&
           (anvil_mir_op_is_compare(next.op) || systemz_phys_reg(emit, next.def) != reg);
}

/* A load (or an incoming argument, systemz_parameter_in_place) whose only
 * reader takes it as a storage operand (RX/RXY forms:
 * AL, SL, N, O, X, C, CL on 32 bits, with long displacements their Y
 * forms; ALG, SLG, NG, OG, XG, MSG, CG, CLG on 64; the FP arithmetic, BFP
 * RXE forms with short displacements only).  The reader prints it
 * (systemz_emit_load_operation, systemz_emit_cmp).  Not a compare with a
 * constant, which has its immediate forms, nor one whose condition code
 * carries into an add (systemz_carry_accept), nor an add a widened word
 * already prints (systemz_fold_widening). */
static bool systemz_fold_load(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, const anvil_mir_vreg_info_t *info)
{
    anvil_mir_vreg_t other;
    int64_t value;
    bool incoming = instr.op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
    bool fpr = info->reg_class == ANVIL_MIR_REG_FPR && !incoming;
    bool gpr = info->reg_class == ANVIL_MIR_REG_GPR && (info->size_bits == 32 || (info->size_bits == 64 && emit->desc->has_64bit_gprs));
    if (emit->load_target != SIZE_MAX || !(gpr || (fpr && !systemz_long_disp(instr))))
        return false;
    bool load_is_lhs = false;
    anvil_mir_isel_carry_t step;
    size_t reader = gpr && !instr.memory_access.is_volatile ? anvil_mir_isel_fold_reader(emit->mir, &emit->isel, index, ANVIL_MIR_ISEL_FOLD_WINDOW, true) : SIZE_MAX;
    if (reader == SIZE_MAX || !anvil_mir_isel_compare_reads(emit->mir, reader, instr.def, info->size_bits, &load_is_lhs, &other) ||
        anvil_mir_isel_carry_step(emit->mir, &emit->isel, reader, false, &step) || anvil_mir_isel_carry_step(emit->mir, &emit->isel, reader, true, &step))
        reader = anvil_mir_isel_load_operand(emit->mir, &emit->isel, index, &other);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, reader, &next) ||
        systemz_claimed(emit, reader) || (gpr && systemz_complement_reads(emit, reader, other)) ||
        (gpr && next.op == ANVIL_MIR_OP_MUL && info->size_bits != 64) || (gpr && anvil_mir_isel_constant(&emit->isel, other, &value)) ||
        (incoming && !systemz_parameter_in_place(emit, instr, reader)))
        return false;
    bool overlaps;
    if (incoming)
        snprintf(emit->load_address, sizeof(emit->load_address), "0(,%s)", systemz_vreg_reg_name(emit, instr.def));
    else
        systemz_memory_operand(emit, instr, index, 0, -1, &overlaps, emit->load_address, sizeof(emit->load_address));
    emit->load_target = reader;
    emit->load_other = other;
    emit->load_is_lhs = load_is_lhs;
    emit->load_long = !incoming && systemz_long_disp(instr);
    return true;
}

/* D(B) of a storage-immediate (SI, SIL) form: the access's displacement and
 * its base, use `base_use` (the forms take no index). */
static void systemz_storage_immediate_operand(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, size_t base_use, char *out, size_t out_len)
{
    snprintf(out, out_len, "%lld(%s)", instr.has_imm ? (long long)instr.imm : 0LL, systemz_vreg_reg_name(emit, anvil_mir_get_instr_use(emit->mir, index, base_use)));
}

/* Whether a storage-immediate form reaches the address of `instr`, the
 * access at `index` whose base is use `base_use`: a base register and a
 * 12-bit unsigned displacement (SI, SIL), or for a byte a 20-bit signed one
 * with the long-displacement facility (MVIY, CLIY); no index, no symbol
 * read relative-long (systemz_symbol_base). */
static bool systemz_storage_immediate_reaches(const systemz_emit_t *emit, const anvil_mir_instr_info_t *instr, size_t index, size_t base_use, unsigned bits)
{
    int64_t disp = instr->has_imm ? instr->imm : 0;
    const char *symbol;
    int64_t offset;
    return !instr->index_scale && !systemz_symbol_base(emit, index, base_use, &symbol, &offset) &&
           (systemz_short_displacement(disp) || (bits <= 8 && systemz_displacement_fits(disp, emit->features)));
}

/* The storage-immediate compare of a `bits`-wide load, read by the compare
 * as it is or through its extension (`extension`: SEXT, ZEXT or ANVIL_MIR_OP_INVALID), with
 * `value`, the compare's constant at its `compare_bits` width, for `op`:
 * CLI any byte on every model (CLIY with a long displacement), and with
 * the general-instructions extension CHHSI/CHSI/CGHSI a signed halfword,
 * CLHHSI/CLFHSI/CLGHSI an unsigned one.  The forms compare the storage as
 * it is, signed or logical, as the storage's order says
 * (anvil_mir_isel_storage_compare; equality takes either form on the
 * storage's bits), at an address the forms reach
 * (systemz_storage_immediate_reaches).  NULL when none applies; *operand:
 * the immediate. */
static const char *systemz_compare_storage_immediate(const systemz_emit_t *emit, const anvil_mir_instr_info_t *load, size_t index, unsigned bits,
                                                     anvil_mir_opcode_t extension, anvil_mir_opcode_t op, unsigned compare_bits, int64_t value, int64_t *operand)
{
    static const char *const logical[] = {"CLI", "CLHHSI", "CLFHSI", "CLGHSI"}, *const arithmetic[] = {NULL, "CHHSI", "CHSI", "CGHSI"};
    int64_t disp = load->has_imm ? load->imm : 0, storage;
    bool general = (emit->features & ANVIL_FEATURE_ZARCH_GIE) != 0, equality = op == ANVIL_MIR_OP_CMP_EQ || op == ANVIL_MIR_OP_CMP_NE;
    anvil_mir_opcode_t storage_op;
    size_t size = bits == 8 ? 0 : bits == 16 ? 1 : bits == 32 ? 2 : 3;
    if ((bits != 8 && bits != 16 && bits != 32 && bits != 64) || !systemz_storage_immediate_reaches(emit, load, index, 0, bits) ||
        !anvil_mir_isel_storage_compare(bits, extension, op, compare_bits, value, &storage, &storage_op))
        return NULL;
    bool storage_unsigned = anvil_mir_op_is_unsigned_compare(storage_op);
    /* The condition code tells high, low or equal alike for the logical and
     * the arithmetic forms: the storage's reading picks the form.  Equality
     * takes either on the storage's bits, the signed form for a halfword
     * immediate. */
    uint64_t storage_bits = (uint64_t)storage & anvil_opt_width_mask(bits);
    int64_t storage_signed = anvil_opt_sign_extend((uint64_t)storage, bits);
    const char *mnemonic = NULL;
    if ((equality || !storage_unsigned) && bits >= 16 && general && systemz_simm16(storage_signed)) {
        mnemonic = arithmetic[size];
        *operand = storage_signed;
    } else if ((equality || storage_unsigned) && (bits == 8 || (general && storage_bits <= UINT16_MAX))) {
        mnemonic = logical[size];
        *operand = (int64_t)storage_bits;
    }
    if (mnemonic && bits == 8 && !systemz_short_displacement(disp))
        mnemonic = "CLIY";
    return mnemonic;
}

/* A load (or an incoming argument, systemz_parameter_in_place), or its
 * extension, read only by a compare with a constant on the right
 * (anvil_mir_isel_storage_compare_reader), folded into the compare's
 * storage-immediate form (systemz_compare_storage_immediate): the compare
 * prints it, the load and the extension nothing, and nothing prints
 * between the extension and the compare. */
static bool systemz_fold_compare_immediate(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, const anvil_mir_vreg_info_t *info)
{
    if (emit->load_target != SIZE_MAX || emit->extension_skip != SIZE_MAX)
        return false;
    size_t reader;
    anvil_mir_vreg_t other;
    anvil_mir_instr_info_t next, widened = {.op = ANVIL_MIR_OP_INVALID, .def = instr.def};
    size_t compare = anvil_mir_isel_storage_compare_reader(emit->mir, &emit->isel, index, &reader, &other);
    if (compare == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, compare, &next) ||
        (reader != SIZE_MAX && (anvil_mir_isel_next_printed(emit->mir, &emit->isel, reader) != compare || !anvil_mir_get_instr_info(emit->mir, reader, &widened))))
        return false;
    const anvil_mir_vreg_info_t *compared_info = systemz_emit_vreg_info(emit, widened.def);
    int64_t value, operand;
    bool incoming = instr.op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
    if (!compared_info || (emit->counter_roles && emit->counter_roles[compare] != ANVIL_MIR_COUNTER_NONE) || compare == emit->rotate_target ||
        !systemz_rhs_immediate(emit, compare, &next, &value) || (incoming && !systemz_parameter_in_place(emit, instr, compare)))
        return false;
    /* An incoming argument's storage: displacement 0 from its register, no
     * index (its instruction's immediate is the parameter-list entry). */
    anvil_mir_instr_info_t storage = instr;
    if (incoming) {
        storage.has_imm = false;
        storage.imm = 0;
        storage.index_scale = 0;
    }
    const char *op = systemz_compare_storage_immediate(emit, &storage, index, info->size_bits, widened.op, next.op, compared_info->size_bits, value, &operand);
    if (!op)
        return false;
    if (incoming)
        snprintf(emit->load_address, sizeof(emit->load_address), "0(%s)", systemz_vreg_reg_name(emit, instr.def));
    else
        systemz_storage_immediate_operand(emit, instr, index, 0, emit->load_address, sizeof(emit->load_address));
    emit->load_target = compare;
    emit->load_compare_op = op;
    emit->load_compare_immediate = operand;
    if (reader != SIZE_MAX)
        emit->extension_skip = reader;
    return true;
}

static void systemz_emit_load_operation(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    emit->load_target = SIZE_MAX;
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, emit->load_other))
        systemz_emit_copy(emit, instr.def, emit->load_other);
    const char *op;
    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        bool f32 = info->size_bits == 32, ieee = systemz_use_ieee_fp(emit);
        switch (instr.op) {
        case ANVIL_MIR_OP_ADD:
            op = ieee ? (f32 ? "AEB" : "ADB") : (f32 ? "AE" : "AD");
            break;
        case ANVIL_MIR_OP_SUB:
            op = ieee ? (f32 ? "SEB" : "SDB") : (f32 ? "SE" : "SD");
            break;
        case ANVIL_MIR_OP_MUL:
            op = ieee ? (f32 ? "MEEB" : "MDB") : (f32 ? "ME" : "MD");
            break;
        default:
            op = ieee ? (f32 ? "DEB" : "DDB") : (f32 ? "DE" : "DD");
            break;
        }
    } else {
        bool wide = info->size_bits > 32;
        systemz_form_t form = instr.op == ANVIL_MIR_OP_ADD ? SYSTEMZ_ADD_STORAGE : instr.op == ANVIL_MIR_OP_SUB ? SYSTEMZ_SUB_STORAGE
                            : instr.op == ANVIL_MIR_OP_AND ? SYSTEMZ_AND_STORAGE : instr.op == ANVIL_MIR_OP_OR  ? SYSTEMZ_OR_STORAGE
                            : instr.op == ANVIL_MIR_OP_XOR ? SYSTEMZ_XOR_STORAGE : SYSTEMZ_FORM_COUNT;
        op = form == SYSTEMZ_FORM_COUNT ? "MSG" : systemz_storage_form(form, wide, emit->load_long);
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, instr.def), emit->load_address);
    /* The logical operations set condition code 0 for a zero result. */
    if (instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR)
        anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), info->size_bits > 32 ? 8 : 4);
}

/* LRV, LRVG, STRV or STRVG (RXY: their displacement reaches as far as the
 * long-displacement facility lets LY and STY reach). */
static void systemz_emit_reversed_access(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t value, size_t base_use)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_scalar_table(&count);
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(table, count, emit->mir, index, &instr, emit->features);
    if (!isa) {
        emit->code.failed = true;
        return;
    }
    char address[64];
    bool overlaps;
    systemz_memory_operand(emit, instr, index, base_use, -1, &overlaps, address, sizeof(address));
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", isa->mnemonic, systemz_vreg_reg_name(emit, value), address);
}

static void systemz_emit_load(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    if (instr.byte_reversed) {
        systemz_emit_reversed_access(emit, instr, index, instr.def, 0);
        return;
    }
    char address[128];
    bool overlaps;
    if (systemz_fold_compare_immediate(emit, instr, index, info))
        return;
    bool relative = systemz_relative_operand(emit, instr, index, 0, address, sizeof(address));
    /* Read only by its extension: one load extending into the extension's
     * register (LGF/LLGF for a word, systemz_narrow_extending_load below),
     * unless another fold's extension is pending (the extension a storage
     * compare reads through, systemz_fold_compare_immediate). */
    anvil_mir_instr_info_t extension;
    size_t reader = emit->desc->has_64bit_gprs && emit->extension_skip == SIZE_MAX ? anvil_mir_isel_extending_reader(emit->mir, &emit->isel, index, &extension) : SIZE_MAX;
    if (reader != SIZE_MAX && !systemz_claimed(emit, reader)) {
        bool sign = extension.op == ANVIL_MIR_OP_SEXT;
        const char *op = info->size_bits == 32 ? (sign ? "LGF" : "LLGF") : systemz_narrow_extending_load(emit, info->size_bits, sign);
        if (op && relative)
            op = systemz_relative_form(op);
        if (op) {
            if (!relative)
                systemz_memory_operand(emit, instr, index, 0, systemz_phys_reg(emit, extension.def), &overlaps, address, sizeof(address));
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, extension.def), address);
            emit->extension_skip = reader;
            return;
        }
    }
    if (relative) {
        const char *extending = systemz_extending_load(emit, info);
        const char *op = systemz_relative_form(extending ? extending : systemz_load_op(emit, info->size_bits, info->reg_class, false));
        if (!op) {
            emit->code.failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, systemz_vreg_reg_name(emit, instr.def), address);
        return;
    }
    if (systemz_fold_load(emit, instr, index, info))
        return;
    systemz_memory_operand(emit, instr, index, 0, systemz_phys_reg(emit, instr.def), &overlaps, address, sizeof(address));
    const char *extending = systemz_extending_load(emit, info);
    if (extending) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", extending, systemz_vreg_reg_name(emit, instr.def), address);
        return;
    }
    if (info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits <= 8 && overlaps && systemz_narrow_needs_extension(emit, info, instr.def)) {
        /* IC inserts into a cleared register; when the destination is an
         * address register, clear R1 instead and move the byte over. */
        anvil_strbuf_appendf(&emit->code, "         %s    R1,R1\n         %-5s R1,%s\n         %s    %s,R1\n",
                             systemz_register_form(emit, SYSTEMZ_XOR), systemz_long_disp(instr) ? "ICY" : "IC", address,
                             systemz_register_form(emit, SYSTEMZ_COPY),
                             systemz_vreg_reg_name(emit, instr.def));
        systemz_emit_narrow_load_suffix(emit, info, instr.def);
        return;
    }
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_load_op(emit, info->size_bits, info->reg_class, systemz_long_disp(instr)),
                         systemz_vreg_reg_name(emit, instr.def), address);
    systemz_emit_narrow_load_suffix(emit, info, instr.def);
}

static void systemz_emit_store(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, value);
    if (!info)
        return;
    if (instr.byte_reversed) {
        systemz_emit_reversed_access(emit, instr, index, value, 1);
        return;
    }
    char address[128];
    if (instr.memory_update != ANVIL_MIR_OP_INVALID) {
        /* A memory update (anvil_mir_fold_memory_updates): its
         * storage-and-immediate form at D(B). */
        int64_t imm, operand;
        const char *op = anvil_mir_isel_constant(&emit->isel, value, &imm) && !instr.index_scale
                             ? systemz_storage_update(instr.memory_update, info->size_bits, imm, instr.has_imm ? instr.imm : 0, emit->features, &operand)
                             : NULL;
        if (!op) {
            emit->code.failed = true;
            return;
        }
        systemz_storage_immediate_operand(emit, instr, index, 1, address, sizeof(address));
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", op, address, (long long)operand);
        return;
    }
    bool overlaps;
    bool relative = systemz_relative_operand(emit, instr, index, 1, address, sizeof(address));
    if (!relative)
        systemz_memory_operand(emit, instr, index, 1, -1, &overlaps, address, sizeof(address));
    const char *source = systemz_vreg_reg_name(emit, value);
    int64_t imm;
    if (anvil_mir_isel_unheld_constant(&emit->isel, value, &imm)) {
        /* A constant held in no register: a storage-immediate store when
         * the address is a base and a displacement the form reaches (SI and
         * SIL: 12 bits unsigned; MVIY: 20 bits signed), else through R1. */
        int64_t disp = instr.has_imm ? instr.imm : 0;
        if (systemz_storage_immediate_reaches(emit, &instr, index, 1, info->size_bits) && systemz_stores_immediate(emit, info->size_bits, imm)) {
            const char *op = info->size_bits <= 8 ? (systemz_short_displacement(disp) ? "MVI" : "MVIY") : info->size_bits <= 16 ? "MVHHI"
                           : info->size_bits <= 32                                                    ? "MVHI"
                                                                                                      : "MVGHI";
            long long operand = info->size_bits <= 8 ? (long long)(uint8_t)imm : (long long)(int16_t)imm;
            systemz_storage_immediate_operand(emit, instr, index, 1, address, sizeof(address));
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld\n", op, address, operand);
            return;
        }
        systemz_emit_load_imm(emit, 1, systemz_imm_in_width(imm, info->size_bits > 32));
        source = "R1";
    }
    const char *op = systemz_store_op(emit, info->size_bits, info->reg_class, relative ? false : systemz_long_disp(instr));
    if (relative && !(op = systemz_relative_form(op))) {
        emit->code.failed = true;
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", op, source, address);
}

/* Register `reg` = R11 + offset, any offset: LA within its 12-bit
 * displacement, LAY within the signed 20-bit one of the long-displacement
 * facility (neither touches the condition code), otherwise the offset
 * loaded and added with ALR or ALGR (which sets it). */
void systemz_emit_frame_address(systemz_emit_t *emit, int reg, int offset)
{
    if (systemz_frame_slot_direct(emit, offset)) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%d(,R11)\n", systemz_short_displacement(offset) ? "LA" : "LAY", systemz_gpr_name(reg), offset);
        return;
    }
    systemz_emit_load_imm(emit, reg, offset);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,R11\n", systemz_register_form(emit, SYSTEMZ_ADD), systemz_gpr_name(reg));
}

/* Frame byte `offset` as a storage operand: a displacement from R11 when it
 * fits, otherwise based on emitter temporary `temp` (its address from
 * systemz_emit_frame_address). */
static const char *systemz_frame_operand(systemz_emit_t *emit, int offset, int temp, char *buf, size_t len)
{
    if (systemz_short_displacement(offset)) {
        snprintf(buf, len, "%d(,R11)", offset);
        return buf;
    }
    systemz_emit_frame_address(emit, temp, offset);
    snprintf(buf, len, "0(,%s)", systemz_gpr_name(temp));
    return buf;
}

static void systemz_emit_frame_addr(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    int off = instr.frame_slot >= 0 ? emit->frame_offsets[instr.frame_slot] : 0;
    systemz_emit_frame_address(emit, systemz_phys_reg(emit, instr.def), off + (int)(instr.has_imm ? instr.imm : 0));
}

static void systemz_emit_incoming_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info || !instr.has_imm)
        return;
    /* Read in place by its reader: the argument's register holds its
     * address (systemz_parameter_in_place). */
    if (systemz_fold_compare_immediate(emit, instr, index, info) || systemz_fold_load(emit, instr, index, info)) {
        systemz_emit_parameter_address(emit, instr.imm, systemz_vreg_reg_name(emit, instr.def));
        return;
    }
    /* Otherwise the address goes to R14 (R1 keeps the list; base register 0
     * would mean no base). */
    systemz_emit_parameter_address(emit, instr.imm, "R14");
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,0(,R14)\n", systemz_load_op(emit, info->size_bits, info->reg_class, false), systemz_vreg_reg_name(emit, instr.def));
    systemz_emit_narrow_load_suffix(emit, info, instr.def);
}

static void systemz_emit_call_stack_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    if (!instr.has_imm || instr.imm < 0 || emit->outgoing_values_offset < 0)
        return;
    anvil_mir_vreg_t value = ANVIL_MIR_NO_VREG;
    systemz_get_uses(emit->mir, index, &value, NULL, NULL);
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, value);
    if (!info)
        return;

    if (!emit->call_arg_value_offsets || emit->call_arg_value_offsets[index] < 0)
        return;
    int value_off = emit->outgoing_values_offset + emit->call_arg_value_offsets[index];
    int list_off = emit->outgoing_param_list_offset + (int)instr.imm * (int)emit->desc->ptr_size;

    char operand[32];
    const char *value_mem = systemz_frame_operand(emit, value_off, 14, operand, sizeof(operand));
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_store_op(emit, info->size_bits, info->reg_class, false), systemz_vreg_reg_name(emit, value), value_mem);
    systemz_emit_frame_address(emit, 0, value_off);
    if (emit->call_arg_is_last && emit->call_arg_is_last[index]) {
        if (emit->desc->has_64bit_gprs) {
            anvil_strbuf_append(&emit->code, "         OIHH  R0,X'8000'\n");
        } else {
            anvil_strbuf_append(&emit->code, "         O     R0,=X'80000000'\n");
        }
    }
    const char *list_mem = systemz_frame_operand(emit, list_off, 14, operand, sizeof(operand));
    anvil_strbuf_appendf(&emit->code, "         %s    R0,%s\n", systemz_register_form(emit, SYSTEMZ_STORE), list_mem);
}

static void systemz_emit_call(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    (void)index;
    if (emit->outgoing_param_list_offset >= 0 && emit->call_arg_counts && emit->call_arg_counts[index] > 0) {
        systemz_emit_frame_address(emit, 1, emit->outgoing_param_list_offset);
    } else {
        anvil_strbuf_appendf(&emit->code, "         %s    R1,R1\n", systemz_register_form(emit, SYSTEMZ_XOR));
    }
    if (instr.symbol) {
        char upper[96];
        systemz_symbol_name(upper, sizeof(upper), instr.symbol);
        if (emit->desc->has_64bit_gprs) {
            anvil_strbuf_appendf(&emit->code, "         LARL  R15,%s\n", upper);
        } else {
            anvil_strbuf_appendf(&emit->code, "         L     R15,=V(%s)\n", upper);
        }
    } else if (instr.num_uses > 0) {
        anvil_mir_vreg_t callee = anvil_mir_get_instr_use(emit->mir, index, 0);
        anvil_strbuf_appendf(&emit->code, "         %s    R15,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), systemz_vreg_reg_name(emit, callee));
    }
    anvil_strbuf_append(&emit->code, "         BALR  R14,R15\n");
}

static void systemz_emit_ret(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    /* A word pair: neither result register is allocatable, so the moves
     * cannot clobber each other's source. */
    if (emit->ret_low_word != ANVIL_MIR_NO_VREG)
        anvil_strbuf_appendf(&emit->code, "         LR    R%d,%s\n", emit->desc->abi_ops->pair_low_gpr, systemz_vreg_reg_name(emit, emit->ret_low_word));
    if (instr.num_uses > 0) {
        anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
        const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, value);
        if (info && info->reg_class == ANVIL_MIR_REG_GPR && systemz_phys_reg(emit, value) != emit->desc->return_gpr) {
            anvil_strbuf_appendf(&emit->code, "         %s    R15,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), systemz_vreg_reg_name(emit, value));
        }
    }
    emit->desc->abi_ops->emit_epilogue(emit);
}

static void systemz_emit_dynamic_alloca(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count)
{
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    const char *src = systemz_vreg_reg_name(emit, count);
    long long elem_size = (long long)instr.imm;
    unsigned local = emit->desc->local_area_offset;

    if (emit->desc->has_64bit_gprs) {
        anvil_strbuf_appendf(&emit->code, "         LGR   R0,%s\n", src);
        if (elem_size != 1 && (emit->features & ANVIL_FEATURE_ZARCH_GIE)) {
            anvil_strbuf_appendf(&emit->code, "         MSGFI R0,%lld\n", elem_size);
        } else if (elem_size != 1) {
            /* No MSGFI before the z10. */
            anvil_strbuf_appendf(&emit->code, "         MSG   R0,=FD'%lld'\n", elem_size);
        }
        anvil_strbuf_appendf(&emit->code,
                             "         LGR   %s,R13\n"
                             "         AGHI  %s,%u\n"
                             "         AGHI  %s,15\n"
                             "         NILL  %s,X'FFF0'\n",
                             dst, dst, local, dst, dst);
        anvil_strbuf_appendf(&emit->code,
                             "         AGR   R0,%s\n"
                             "         LGR   R1,R0\n"
                             "         AGHI  R1,15\n"
                             "         NILL  R1,X'FFF0'\n"
                             "         STG   R11,8(,R1)\n"
                             "         STG   R1,16(,R11)\n"
                             "         LGR   R13,R1\n",
                             dst);
    } else {
        anvil_strbuf_appendf(&emit->code, "         LR    R1,%s\n", src);
        if (elem_size != 1) {
            anvil_strbuf_appendf(&emit->code, "         M     R0,=F'%lld'\n", elem_size);
        }
        anvil_strbuf_append(&emit->code, "         LR    R0,R1\n");
        anvil_strbuf_appendf(&emit->code,
                             "         LR    %s,R13\n"
                             "         LA    %s,%u(,%s)\n"
                             "         LA    %s,15(,%s)\n"
                             "         N     %s,=X'FFFFFFF0'\n",
                             dst, dst, local, dst, dst, dst, dst);
        anvil_strbuf_appendf(&emit->code,
                             "         AR    R0,%s\n"
                             "         LR    R1,R0\n"
                             "         LA    R1,15(,R1)\n"
                             "         N     R1,=X'FFFFFFF0'\n"
                             "         ST    R11,4(,R1)\n"
                             "         ST    R1,8(,R11)\n"
                             "         LR    R13,R1\n",
                             dst);
    }
}

static void systemz_emit_branch_target(systemz_emit_t *emit, anvil_mir_block_t block)
{
    block = anvil_mir_layout_target(&emit->layout, block);
    char label[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_block_label(emit, block, label, sizeof(label));
    anvil_strbuf_appendf(&emit->code, "%s", label);
}

static void systemz_emit_instr_body(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);

/* Before allocation: each compare and its flag readers gathered
 * (anvil_mir_gather_flag_readers), then constants every reader takes as an
 * immediate, and integer compares only the next branch reads, need no
 * register. */
bool anvil_systemz_mark_registerless(anvil_mir_func_t *mir, const anvil_mainframe_target_desc_t *desc, anvil_cpu_features_t features)
{
    systemz_emit_t probe;
    memset(&probe, 0, sizeof(probe));
    probe.mir = mir;
    probe.desc = desc;
    probe.features = features;
    return anvil_mir_gather_flag_readers(mir, systemz_keeps_flags, NULL) &&
           anvil_mir_isel_mark_registerless(mir, &probe.isel, systemz_takes_immediate, systemz_takes_symbol, systemz_load_zero_extends, systemz_extension_copies, &probe);
}

/* A counter loop (anvil_mir_counter_loops) counts down in j's own
 * register: -j for a j counting up (negated after j's first value; the
 * zero tests before the loop see the same zero-ness), or j itself; the
 * step and its test become BRCT/BRCTG (BCT or BCTG on based-branch
 * models) to the block taken while the count is not zero. */
static void systemz_emit_instr(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    if (!anvil_mir_isel_registerless_ok(emit->mir, &emit->isel, index, &instr)) {
        emit->code.failed = true;
        return;
    }
    uint8_t role = emit->counter_roles ? emit->counter_roles[index] : ANVIL_MIR_COUNTER_NONE;
    if (role == ANVIL_MIR_COUNTER_STEP)
        return;
    if (index == emit->rotate_skip) {
        /* A zero extension the RISBG after it does. */
        emit->rotate_skip = SIZE_MAX;
        return;
    }
    if (index == emit->extension_skip) {
        emit->extension_skip = SIZE_MAX;
        return;
    }
    if (index == emit->widening_at) {
        systemz_emit_widening(emit, instr);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && systemz_start_widening(emit, index, &instr))
        return;
    if (index == emit->complement_at) {
        systemz_emit_complement(emit, instr);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && systemz_start_complement(emit, index))
        return;
    if (anvil_bitfield_insert_member(&emit->insert, index))
        return;
    if (index == emit->insert.insert) {
        systemz_emit_insert(emit, instr);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && systemz_start_insert(emit, index))
        return;
    if (role == ANVIL_MIR_COUNTER_TEST) {
        emit->counter_vreg = anvil_mir_get_instr_use(emit->mir, index, 0);
        emit->counter_branch = systemz_vreg_reg_name(emit, emit->counter_vreg);
        emit->counter_test = instr.op;
        return;
    }
    if (role == ANVIL_MIR_COUNTER_BRANCH && emit->counter_branch) {
        const anvil_mir_vreg_info_t *counter = systemz_emit_vreg_info(emit, emit->counter_vreg);
        bool wide = emit->desc->has_64bit_gprs && counter && counter->size_bits > 32;
        bool immrel = (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) != 0;
        const char *op = immrel ? (systemz_form(SYSTEMZ_BRANCH_COUNT, wide)) : (systemz_form(SYSTEMZ_BRANCH_COUNT_RX, wide));
        anvil_mir_block_t at_zero = ANVIL_MIR_NO_BLOCK;
        anvil_mir_block_t left = anvil_mir_counter_targets(emit->counter_test, &instr, &at_zero);
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,", op, emit->counter_branch);
        systemz_emit_branch_target(emit, left);
        anvil_strbuf_append(&emit->code, "\n");
        if (!anvil_mir_layout_falls_into(&emit->layout, emit->block, at_zero)) {
            anvil_strbuf_append(&emit->code, "         B     ");
            systemz_emit_branch_target(emit, at_zero);
            anvil_strbuf_append(&emit->code, "\n");
        }
        emit->counter_branch = NULL;
        emit->fused = false;
        return;
    }
    /* j = -x, negated in place to count down: j takes x. */
    anvil_mir_vreg_t negated = role == ANVIL_MIR_COUNTER_INIT ? anvil_mir_counter_negated(emit->mir, index, &instr) : ANVIL_MIR_NO_VREG;
    if (negated != ANVIL_MIR_NO_VREG) {
        const char *reg = systemz_vreg_reg_name(emit, instr.def), *source = systemz_vreg_reg_name(emit, negated);
        if (strcmp(reg, source) != 0)
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_register_form(emit, SYSTEMZ_COPY), reg, source);
        return;
    }
    systemz_emit_instr_body(emit, instr, index);
    if (role == ANVIL_MIR_COUNTER_INIT) {
        const char *reg = systemz_vreg_reg_name(emit, instr.def);
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_register_form(emit, SYSTEMZ_NEGATE), reg, reg);
    }
}

/* A bit count or byte swap: FLOGR into R0:R1, then the count from R0;
 * POPCNT's byte counts summed by shifted adds (R0 and R1) into the top byte
 * of a doubleword, or the low byte of a word; with M3 = 8 POPCNT sums them
 * itself, from a word zero-extended in R1. */
static void systemz_emit_bit_operation(systemz_emit_t *emit, const anvil_vector_isa_t *isa, anvil_mir_instr_info_t instr, const char *dst,
                                       const char *src)
{
    bool wide = instr.imm == 64;
    if (instr.ir_op == ANVIL_OP_CTLZ) {
        anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n         LGR   %s,R0\n", isa->mnemonic, src, dst);
        return;
    }
    if (instr.ir_op != ANVIL_OP_CTPOP) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", isa->mnemonic, dst, src);
        return;
    }
    if (isa->features & ANVIL_FEATURE_ZARCH_MISCEXT3) {
        if (!wide)
            anvil_strbuf_appendf(&emit->code, "         %s R1,%s\n", systemz_extend_mnemonic(emit, 32, false), src);
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,8\n", isa->mnemonic, dst, wide ? src : "R1");
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", isa->mnemonic, src);
    if (wide) {
        for (int shift = 32; shift >= 8; shift /= 2)
            anvil_strbuf_appendf(&emit->code, "         SLLG  R1,R0,%d\n         AGR   R0,R1\n", shift);
        anvil_strbuf_appendf(&emit->code, "         SRLG  %s,R0,56\n", dst);
        return;
    }
    for (int shift = 16; shift >= 8; shift /= 2)
        anvil_strbuf_appendf(&emit->code, "         LR    R1,R0\n         SRL   R1,%d\n         AR    R0,R1\n", shift);
    const char *extend = systemz_extend_mnemonic(emit, 8, false);
    if (extend) {
        anvil_strbuf_appendf(&emit->code, "         %s %s,R0\n", extend, dst);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         LR    %s,R0\n", dst);
    systemz_emit_integer_normalize(emit, dst, 8, false);
}

/* A SCALAR operation of the variant's table: LPR/LPGR; RLL/RLLG, the
 * count an immediate displacement or a base register (never R0, outside
 * the pools); a multiply's high half from the R0/R1 pair
 * (systemz_scalar.c); the bit counts and byte swaps. */
static void systemz_emit_scalar(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_scalar_table(&count);
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(table, count, emit->mir, index, &instr, emit->features);
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0), amount = anvil_mir_get_instr_use(emit->mir, index, 1);
    if (isa && instr.ir_op == ANVIL_OP_ABS && value != ANVIL_MIR_NO_VREG) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", isa->mnemonic, systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, value));
        return;
    }
    bool high = isa && (isa->form == SYSTEMZ_FORM_HIGH_PAIR || isa->form == SYSTEMZ_FORM_HIGH_DISTINCT);
    if (!isa || value == ANVIL_MIR_NO_VREG || ((instr.ir_op == ANVIL_OP_ROTL || high) && amount == ANVIL_MIR_NO_VREG)) {
        emit->code.failed = true;
        return;
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *src = systemz_vreg_reg_name(emit, value);
    if (high) {
        const char *copy = isa->lane_bits == 64 ? "LGR" : "LR", *other = systemz_vreg_reg_name(emit, amount);
        if (isa->form == SYSTEMZ_FORM_HIGH_DISTINCT) {
            anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s,%s\n", isa->mnemonic, src, other);
        } else {
            anvil_strbuf_appendf(&emit->code, "         %-5s R1,%s\n", copy, src);
            anvil_strbuf_appendf(&emit->code, "         %-5s R0,%s\n", isa->mnemonic, other);
        }
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,R0\n", copy, dst);
        return;
    }
    if (instr.ir_op != ANVIL_OP_ROTL) {
        systemz_emit_bit_operation(emit, isa, instr, dst, src);
        return;
    }
    int64_t imm;
    if (systemz_rhs_immediate(emit, index, &instr, &imm)) {
        anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%d\n", isa->mnemonic, dst, src, (int)(imm & (instr.imm == 64 ? 63 : 31)));
        return;
    }
    if (systemz_phys_reg(emit, amount) == 0) {
        emit->code.failed = true;
        return;
    }
    anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,0(%s)\n", isa->mnemonic, dst, src, systemz_vreg_reg_name(emit, amount));
}

static void systemz_emit_instr_body(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    /* A chain's add or subtract prints as itself, from registers or
     * storage. */
    int64_t imm;
    systemz_form_t form;
    uint64_t magnitude;
    switch (anvil_mir_isel_carry_next(&emit->carry, emit->mir, &emit->isel, index, systemz_carry_accept, emit)) {
    case ANVIL_MIR_CARRY_SOURCE:
        if (systemz_rhs_immediate(emit, index, &instr, &imm) &&
            systemz_carry_immediate(emit, &instr, systemz_operand_wide(emit, instr.def), imm, &form, &magnitude)) {
            anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
            if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, lhs))
                systemz_emit_copy(emit, instr.def, lhs);
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%llu\n", systemz_form(form, systemz_operand_wide(emit, instr.def)),
                                 systemz_vreg_reg_name(emit, instr.def), (unsigned long long)magnitude);
            return;
        }
        break;
    case ANVIL_MIR_CARRY_PRINT:
        break;
    case ANVIL_MIR_CARRY_NOTHING:
        return;
    case ANVIL_MIR_CARRY_FLAGS:
        systemz_emit_carry_flags(emit, instr, index);
        return;
    case ANVIL_MIR_CARRY_STEP:
        systemz_emit_carry_step(emit, instr);
        return;
    }
    if (index == emit->load_target && !anvil_mir_op_is_compare(instr.op)) {
        systemz_emit_load_operation(emit, instr);
        return;
    }
    anvil_mir_vreg_t u0 = ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t u1 = ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t u2 = ANVIL_MIR_NO_VREG;
    systemz_get_uses(emit->mir, index, &u0, &u1, &u2);

    switch (instr.op) {
    case ANVIL_MIR_OP_MOV:
        systemz_emit_mov(emit, instr);
        break;
    case ANVIL_MIR_OP_COPY:
    case ANVIL_MIR_OP_BITCAST:
        systemz_emit_copy(emit, instr.def, u0);
        break;
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
    case ANVIL_MIR_OP_FDIV:
        if (index == emit->widen_target)
            systemz_emit_widened(emit, instr);
        else if (!systemz_emit_rotate_mask(emit, instr, index, u0) && !systemz_emit_distinct(emit, instr, index, u0, u1) &&
            !systemz_emit_binary_imm(emit, instr, index, u0))
            systemz_emit_binary(emit, instr, u0, u1);
        break;
    case ANVIL_MIR_OP_CMP:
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
        systemz_emit_cmp(emit, instr, index, u0, u1);
        break;
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_FABS:
        systemz_emit_unary(emit, instr, u0);
        break;
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP:
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI:
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC:
        if (!systemz_fold_widening(emit, instr, index, u0) && !(instr.op == ANVIL_MIR_OP_ZEXT && systemz_emit_rotate_mask(emit, instr, index, u0)))
            systemz_emit_cast(emit, instr, u0);
        break;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        systemz_emit_symbol_addr(emit, instr);
        break;
    case ANVIL_MIR_OP_LOAD:
        systemz_emit_load(emit, instr, index);
        break;
    case ANVIL_MIR_OP_STORE:
        systemz_emit_store(emit, instr, index);
        break;
    case ANVIL_MIR_OP_FRAME_ADDR:
        systemz_emit_frame_addr(emit, instr);
        break;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        systemz_emit_incoming_arg(emit, instr, index);
        break;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        systemz_emit_call_stack_arg(emit, instr, index);
        break;
    case ANVIL_MIR_OP_CALL:
        systemz_emit_call(emit, instr, index);
        break;
    case ANVIL_MIR_OP_BR:
        if (anvil_mir_layout_falls_into(&emit->layout, emit->block, instr.true_block))
            break;
        anvil_strbuf_append(&emit->code, "         B     ");
        systemz_emit_branch_target(emit, instr.true_block);
        anvil_strbuf_append(&emit->code, "\n");
        break;
    case ANVIL_MIR_OP_BR_COND: {
        unsigned mask = emit->fused_mask;
        if (!emit->fused) {
            const char *cond = systemz_vreg_reg_name(emit, u0);
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), cond, cond);
            mask = systemz_cond_mask(anvil_mir_cond_nonzero());
        }
        emit->fused = false;
        systemz_emit_cond_branch(emit, mask, instr.true_block, instr.false_block);
        break;
    }
    case ANVIL_MIR_OP_RET_VALUE_PART:
        emit->ret_low_word = u0;
        break;
    case ANVIL_MIR_OP_RET:
        systemz_emit_ret(emit, instr, index);
        emit->ret_low_word = ANVIL_MIR_NO_VREG;
        break;
    case ANVIL_MIR_OP_SPILL_LOAD: {
        const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
        int off = systemz_spill_offset(emit, &instr);
        if (info) {
            char operand[32];
            const char *mem = systemz_frame_operand(emit, off, 14, operand, sizeof(operand));
            systemz_emit_narrow_load_prefix(emit, info, instr.def);
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_load_op(emit, info->size_bits, info->reg_class, false), systemz_vreg_reg_name(emit, instr.def), mem);
            systemz_emit_narrow_load_suffix(emit, info, instr.def);
            /* The extension's XR, N or SRA and a far slot's add set the
             * condition code (an LLGHR or LGBR extension, which keeps it,
             * is counted with them). */
            if (systemz_narrow_needs_extension(emit, info, instr.def) || !systemz_frame_slot_direct(emit, off))
                anvil_print_flags_reset(&emit->flags);
        }
        break;
    }
    case ANVIL_MIR_OP_SPILL_STORE: {
        const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, u0);
        int off = systemz_spill_offset(emit, &instr);
        if (info) {
            char operand[32];
            const char *mem = systemz_frame_operand(emit, off, 14, operand, sizeof(operand));
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_store_op(emit, info->size_bits, info->reg_class, false), systemz_vreg_reg_name(emit, u0), mem);
            /* A far slot's address is added: the condition code changes. */
            if (!systemz_frame_slot_direct(emit, off))
                anvil_print_flags_reset(&emit->flags);
        }
        break;
    }
    case ANVIL_MIR_OP_DYN_ALLOCA:
        systemz_emit_dynamic_alloca(emit, instr, u0);
        break;
    case ANVIL_MIR_OP_SELECT: {
        if (emit->fp_bound_at != SIZE_MAX && emit->fp_bound.select == index) {
            systemz_emit_fp_bound(emit, &instr);
            break;
        }
        /* `then` where the condition code is under `mask`: the fused
         * compare's, or nonzero after testing the condition.  Load on
         * condition (z196): take `else`, then `then` under the mask; a
         * destination already holding `then` takes `else` under the
         * complement. */
        unsigned mask = emit->fused ? emit->fused_mask : systemz_cond_mask(anvil_mir_cond_nonzero());
        bool fused = emit->fused;
        emit->fused = fused && index < emit->fused_last;
        const anvil_mir_vreg_info_t *def_info = systemz_emit_vreg_info(emit, instr.def);
        if (def_info && def_info->reg_class == ANVIL_MIR_REG_GPR && systemz_loads_on_condition(emit->features)) {
            const char *load = systemz_register_form(emit, SYSTEMZ_LOAD_ON_CONDITION);
            const char *load_immediate = systemz_register_form(emit, SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION);
            if (!fused)
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), systemz_vreg_reg_name(emit, u0),
                                     systemz_vreg_reg_name(emit, u0));
            int dst = systemz_phys_reg(emit, instr.def);
            int64_t then_constant = 0, else_constant = 0;
            /* Arms taken as immediates (systemz_takes_immediate). */
            bool constant_then = anvil_mir_isel_unheld_constant(&emit->isel, u1, &then_constant);
            bool constant_else = anvil_mir_isel_unheld_constant(&emit->isel, u2, &else_constant);
            if (constant_else && !constant_then) {
                if (dst != systemz_phys_reg(emit, u1))
                    systemz_emit_copy(emit, instr.def, u1);
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld,%u\n", load_immediate, systemz_vreg_reg_name(emit, instr.def), (long long)else_constant,
                                     SYSTEMZ_CC_ANY ^ mask);
                break;
            }
            if (constant_then) {
                /* LHI, LGHI and copies keep the condition code. */
                if (constant_else)
                    systemz_emit_load_imm(emit, dst, else_constant);
                else if (dst != systemz_phys_reg(emit, u2))
                    systemz_emit_copy(emit, instr.def, u2);
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%lld,%u\n", load_immediate, systemz_vreg_reg_name(emit, instr.def), (long long)then_constant, mask);
                break;
            }
            if (dst == systemz_phys_reg(emit, u1)) {
                anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%u\n", load, systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, u2),
                                     SYSTEMZ_CC_ANY ^ mask);
                break;
            }
            if (dst != systemz_phys_reg(emit, u2))
                systemz_emit_copy(emit, instr.def, u2);
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s,%u\n", load, systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, u1), mask);
            break;
        }
        char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
        snprintf(end_label, sizeof(end_label), "%s#SEL_E_%u", emit->func_label, emit->label_counter++);
        /* Test the condition at its width (no copy needed: LTR leaves it). */
        if (!fused)
            anvil_strbuf_appendf(&emit->code, "         %-5s %s,%s\n", systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), systemz_vreg_reg_name(emit, u0),
                                 systemz_vreg_reg_name(emit, u0));
        /* One branch around one copy (copies keep the condition code): the
         * destination already holding `then` takes `else` where the
         * condition fails; otherwise it takes `else` first and `then`
         * where the condition holds. */
        int dst = systemz_phys_reg(emit, instr.def);
        bool keep_then = dst == systemz_phys_reg(emit, u1) && dst != systemz_phys_reg(emit, u2);
        if (!keep_then && dst != systemz_phys_reg(emit, u2))
            systemz_emit_copy(emit, instr.def, u2);
        anvil_strbuf_appendf(&emit->code, "         BC    %u,%s\n", keep_then ? mask : SYSTEMZ_CC_ANY ^ mask, end_label);
        systemz_emit_copy(emit, instr.def, keep_then ? u2 : u1);
        anvil_strbuf_appendf(&emit->code, "%-8s DS    0H\n", end_label);
        break;
    }
    case ANVIL_MIR_OP_KEEPALIVE:
        break;
    case ANVIL_MIR_OP_CALL_RESULT:
        /* The low word of a pair result, right after its call. */
        anvil_strbuf_appendf(&emit->code, "         LR    %s,R%d\n", systemz_vreg_reg_name(emit, instr.def), emit->desc->abi_ops->pair_low_gpr);
        break;
    case ANVIL_MIR_OP_INVALID:
    case ANVIL_MIR_OP_VA_START:
    case ANVIL_MIR_OP_SCALAR:
        systemz_emit_scalar(emit, instr, index);
        break;
    case ANVIL_MIR_OP_DECIMAL:
        systemz_emit_decimal(emit, instr, index);
        break;
    case ANVIL_MIR_OP_ATOMIC:
    case ANVIL_MIR_OP_VECTOR:
        emit->code.failed = true;
        break;
    }
}

/* R12 is the literal base. With relative branches (IMMREL) nothing else
 * is base-addressed, so R12 points at the pool itself and the function may
 * be as long as relative branches reach; without them code and literals
 * share one 4 KB base at the entry point. */
void systemz_emit_establish_base(systemz_emit_t *emit)
{
    const char *label = emit->func_label;
    if (!(emit->features & ANVIL_FEATURE_ZARCH_IMMREL)) {
        anvil_strbuf_appendf(&emit->code, "         %-5s R12,R15\n", systemz_register_form(emit, SYSTEMZ_COPY));
        anvil_strbuf_appendf(&emit->code, "         USING %s,R12\n", label);
        return;
    }
    if (emit->desc->has_64bit_gprs) {
        anvil_strbuf_appendf(&emit->code, "         LARL  R12,%s#LIT\n", label);
    } else {
        /* BRAS leaves the address of the (unaligned) constant in R12. */
        anvil_strbuf_appendf(&emit->code, "         BRAS  R12,%s#LB\n         DC    AL4(%s#LIT)\n", label, label);
        anvil_strbuf_appendf(&emit->code, "%s#LB L     R12,0(,R12)\n", label);
    }
    anvil_strbuf_appendf(&emit->code, "         USING %s#LIT,R12\n", label);
}

void systemz_emit_literal_pool(systemz_emit_t *emit)
{
    if (emit->features & ANVIL_FEATURE_ZARCH_IMMREL)
        anvil_strbuf_appendf(&emit->code, "%s#LIT LTORG\n", emit->func_label);
    else
        anvil_strbuf_append(&emit->code, "         LTORG\n");
}

static void systemz_emit_string_literals(systemz_emit_t *emit)
{
    for (size_t i = 0; i < anvil_mir_num_string_literals(emit->mir); i++) {
        anvil_mir_string_literal_info_t info;
        if (!anvil_mir_get_string_literal_info(emit->mir, i, &info))
            continue;
        char upper[96];
        systemz_symbol_name(upper, sizeof(upper), info.label);
        /* LARL reaches only halfword boundaries. */
        anvil_strbuf_append(&emit->code, "         DS    0H\n");
        const unsigned char *bytes = (const unsigned char *)(info.value ? info.value : "");
        size_t length = strlen((const char *)bytes) + 1;
        size_t offset = 0;
        bool first = true;
        while (offset < length) {
            size_t chunk = length - offset;
            if (chunk > 24)
                chunk = 24;
            if (first)
                anvil_strbuf_appendf(&emit->code, "%-8s DC    X'", upper);
            else
                anvil_strbuf_append(&emit->code, "         DC    X'");
            for (size_t b = 0; b < chunk; b++)
                anvil_strbuf_appendf(&emit->code, "%02X", bytes[offset + b]);
            anvil_strbuf_append(&emit->code, "'\n");
            first = false;
            offset += chunk;
        }
    }
}

/* With the relative-and-immediate instructions (S/390 G1+), branches to
 * labels become relative (J, Jcc, BRC: +-64 KB), independent of the base
 * register's 4 KB reach.  Rewrites only whole-line based branches whose
 * operand is a label; register branches (BR, BCR, BALR) are untouched. */
static void systemz_use_relative_branches(anvil_strbuf_t *code)
{
    static const char *const based[] = {"B", "BE", "BNE", "BL", "BNL", "BH", "BNH", "BM", "BNM", "BZ", "BNZ", "BO", "BNO", "BP", "BNP"};
    anvil_strbuf_t out;
    anvil_strbuf_init(&out);
    const char *cursor = code->data ? code->data : "";
    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        size_t length = end ? (size_t)(end - cursor) + 1 : strlen(cursor);
        char mnemonic[8] = "";
        const char *operand = NULL;
        if (length > 16 && strncmp(cursor, "         ", 9) == 0) {
            size_t m = 0;
            while (m < 6 && cursor[9 + m] != ' ' && cursor[9 + m] != '\n')
                m++;
            memcpy(mnemonic, cursor + 9, m);
            mnemonic[m] = '\0';
            operand = cursor + 15;
        }
        bool rewritten = false;
        if (operand && !memchr(operand, '(', length - 15)) {
            if (strcmp(mnemonic, "BC") == 0) {
                anvil_strbuf_appendf(&out, "         BRC   %.*s", (int)(length - 15), operand);
                rewritten = true;
            } else {
                for (size_t i = 0; i < sizeof(based) / sizeof(based[0]); i++) {
                    if (strcmp(mnemonic, based[i]) == 0) {
                        anvil_strbuf_appendf(&out, "         J%-4s %.*s", based[i] + 1, (int)(length - 15), operand);
                        rewritten = true;
                        break;
                    }
                }
            }
        }
        if (!rewritten)
            anvil_strbuf_appendf(&out, "%.*s", (int)length, cursor);
        cursor += length;
    }
    if (out.failed) {
        code->failed = true;
        anvil_strbuf_destroy(&out);
        return;
    }
    anvil_strbuf_destroy(code);
    *code = out;
}

/* What one base register addresses, less a margin for the estimate. */
#define SYSTEMZ_BASE_REACH 3800

/* ------------------------------------------------------------------
 * Functions longer than one base register reaches (no relative branches).
 * ------------------------------------------------------------------ */

/* Bytes an HLASM statement assembles to: instruction length from its
 * format (RR 2, SS 6, the rest 4), DC data by its operand, literals in the
 * pool counted once each. A rough upper bound is enough. */
static size_t systemz_statement_bytes(const char *line, size_t length)
{
    static const char *const rr[] = {"LR", "AR", "SR", "MR", "DR", "NR", "OR", "XR", "CR", "CLR", "LTR", "LCR", "LPR", "LNR", "BR", "BCR",
                                     "BALR", "BASR", "ALR", "SLR", "LDR", "LER", "ADR", "AER", "SDR", "SER", "MDR", "MER", "DDR", "DER",
                                     "CDR", "CER", "LTDR", "LTER", "LCDR", "LCER", "LPDR", "LPER", "LNDR", "LNER", "HDR", "HER", "SPM", "BCTR"};
    static const char *const ss[] = {"MVC", "CLC", "NC", "OC", "XC", "MVZ", "MVN", "MVO", "PACK", "UNPK", "ZAP", "AP", "SP", "MP", "DP",
                                     "CP", "ED", "EDMK", "TR", "TRT", "SRP", "MVCK", "MVCP", "MVCS"};
    if (length < 10 || line[0] == '*' || line[9] == ' ')
        return 0;
    char op[8] = "";
    size_t n = 0;
    while (n < 7 && 9 + n < length && line[9 + n] != ' ' && line[9 + n] != '\n')
        op[n] = line[9 + n], n++;
    op[n] = '\0';
    if (!strcmp(op, "DS") || !strcmp(op, "EQU") || !strcmp(op, "USING") || !strcmp(op, "DROP") || !strcmp(op, "LTORG") || !strcmp(op, "ENTRY") ||
        !strcmp(op, "EXTRN") || !strcmp(op, "CSECT") || !strcmp(op, "AMODE") || !strcmp(op, "RMODE") || !strcmp(op, "END"))
        return 2;   /* alignment at most */
    if (!strcmp(op, "DC")) {
        const char *quote = memchr(line, '\'', length);
        const char *end = quote ? memchr(quote + 1, '\'', length - (size_t)(quote + 1 - line)) : NULL;
        return quote && end && quote[-1] == 'X' ? (size_t)(end - quote) / 2 + 1 : 8;
    }
    for (size_t i = 0; i < sizeof(rr) / sizeof(rr[0]); i++)
        if (!strcmp(op, rr[i]))
            return 2;
    for (size_t i = 0; i < sizeof(ss) / sizeof(ss[0]); i++)
        if (!strcmp(op, ss[i]))
            return 6;
    return 4;
}

static int systemz_compare_literals(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Bytes of one literal (=F'..', =A(..), =XL8'..', =X'..', ...). */
static size_t systemz_literal_bytes(const char *literal)
{
    const char *type = literal + 1;
    if (!strncmp(type, "XL8", 3) || !strncmp(type, "D'", 2) || !strncmp(type, "AD(", 3) || !strncmp(type, "FD'", 3))
        return 8;
    if (!strncmp(type, "H'", 2))
        return 2;
    if (type[0] == 'X' && type[1] == '\'') {
        const char *end = strchr(type + 2, '\'');
        return end ? (size_t)(end - type - 2 + 1) / 2 : 8;
    }
    return 4;
}

/* Code bytes and literal-pool bytes (distinct literals, each the last
 * operand of its statement) of one function's text. */
static bool systemz_function_bytes(const anvil_strbuf_t *code, size_t *code_bytes, size_t *pool_bytes)
{
    const char *cursor = code->data ? code->data : "";
    size_t count = 0, capacity = 64;
    char **literals = malloc(capacity * sizeof(*literals));
    bool ok = literals != NULL;
    *code_bytes = 0;
    *pool_bytes = 0;
    while (ok && *cursor) {
        const char *end = strchr(cursor, '\n');
        size_t length = end ? (size_t)(end - cursor) : strlen(cursor);
        *code_bytes += systemz_statement_bytes(cursor, length + 1);
        const char *literal = length > 9 && cursor[0] != '*' ? memchr(cursor, '=', length) : NULL;
        if (literal) {
            if (count == capacity) {
                char **grown = realloc(literals, 2 * capacity * sizeof(*literals));
                ok = grown != NULL;
                literals = ok ? grown : literals;
                capacity *= 2;
            }
            if (ok) {
                size_t literal_length = length - (size_t)(literal - cursor);
                literals[count] = malloc(literal_length + 1);
                ok = literals[count] != NULL;
                if (ok) {
                    memcpy(literals[count], literal, literal_length);
                    literals[count++][literal_length] = '\0';
                }
            }
        }
        cursor += length + (end ? 1 : 0);
    }
    if (ok) {
        qsort(literals, count, sizeof(*literals), systemz_compare_literals);
        for (size_t i = 0; i < count; i++)
            if (i == 0 || strcmp(literals[i], literals[i - 1]))
                *pool_bytes += systemz_literal_bytes(literals[i]);
    }
    for (size_t i = 0; literals && i < count; i++)
        free(literals[i]);
    free(literals);
    return ok;
}

/* R12 addresses the literal pool instead of the entry point (loaded at
 * entry: BAL over an address constant, R15 being the entry address), and
 * every based branch loads its target from the pool and branches through
 * R15, which holds no value at a branch. */
static void systemz_use_far_branches(anvil_strbuf_t *code, const char *label)
{
    static const struct { const char *name; unsigned mask; } based[] = {
        {"B", 15}, {"BE", 8}, {"BZ", 8}, {"BNE", 7}, {"BNZ", 7}, {"BL", 4}, {"BM", 4}, {"BNL", 11}, {"BNM", 11}, {"BH", 2}, {"BP", 2},
        {"BNH", 13}, {"BNP", 13}, {"BO", 1}, {"BNO", 14},
    };
    char entry_base[128], pool[160];
    snprintf(entry_base, sizeof(entry_base), "         USING %s,R12\n", label);
    snprintf(pool, sizeof(pool), "         LTORG\n");
    anvil_strbuf_t out;
    anvil_strbuf_init(&out);
    const char *cursor = code->data ? code->data : "";
    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        size_t length = end ? (size_t)(end - cursor) + 1 : strlen(cursor);
        bool rewritten = false;
        if (length == strlen(entry_base) && !strncmp(cursor, entry_base, length)) {
            /* Replaces "LR R12,R15" (already copied) + USING: drop the LR. */
            size_t lr = strlen("         LR    R12,R15\n");
            if (out.len >= lr && !strncmp(out.data + out.len - lr, "         LR    R12,R15\n", lr))
                out.len -= lr;
            anvil_strbuf_appendf(&out, "         BAL   R12,12(,R15)\n         DC    AL4(%s#LIT)\n         L     R12,0(,R12)\n         USING %s#LIT,R12\n",
                                 label, label);
            rewritten = true;
        } else if (length == strlen(pool) && !strncmp(cursor, pool, length)) {
            anvil_strbuf_appendf(&out, "%s#LIT LTORG\n", label);
            rewritten = true;
        } else if (length > 16 && !strncmp(cursor, "         ", 9)) {
            char op[8] = "";
            size_t n = 0;
            while (n < 6 && cursor[9 + n] != ' ' && cursor[9 + n] != '\n')
                op[n] = cursor[9 + n], n++;
            op[n] = '\0';
            const char *operand = cursor + 15;
            size_t operand_length = length - 16;
            if (!memchr(operand, '(', operand_length)) {
                if (!strcmp(op, "BC")) {
                    const char *comma = memchr(operand, ',', operand_length);
                    if (comma) {
                        anvil_strbuf_appendf(&out, "         L     R15,=A(%.*s)\n         BCR   %.*s,R15\n", (int)(operand_length - (size_t)(comma + 1 - operand)),
                                             comma + 1, (int)(comma - operand), operand);
                        rewritten = true;
                    }
                }
                for (size_t i = 0; !rewritten && i < sizeof(based) / sizeof(based[0]); i++) {
                    if (strcmp(op, based[i].name))
                        continue;
                    anvil_strbuf_appendf(&out, "         L     R15,=A(%.*s)\n         BCR   %u,R15\n", (int)operand_length, operand, based[i].mask);
                    rewritten = true;
                }
            }
        }
        if (!rewritten)
            anvil_strbuf_appendf(&out, "%.*s", (int)length, cursor);
        cursor += length;
    }
    if (out.failed) {
        code->failed = true;
        anvil_strbuf_destroy(&out);
        return;
    }
    anvil_strbuf_destroy(code);
    *code = out;
}

bool systemz_emit_mir_ex(const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_fp_format_t fp_format,
                         anvil_cpu_features_t features, char **output, size_t *len)
{
    const anvil_mainframe_target_desc_t *desc = anvil_mainframe_get_target_desc(variant);
    if (!desc || !mir || !output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;
    if (!anvil_mainframe_verify_mir_legal(mir, variant, NULL, 0))
        return false;

    systemz_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.rotate_target = emit.rotate_skip = emit.extension_skip = emit.load_target = emit.widen_target = emit.tm_at = emit.fp_bound_at = SIZE_MAX;
    emit.insert.insert = emit.complement_at = emit.widening_at = SIZE_MAX;
    anvil_mir_isel_carry_state_init(&emit.carry);
    emit.desc = desc;
    emit.ret_low_word = ANVIL_MIR_NO_VREG;
    emit.mir = mir;
    emit.fp_format = fp_format;
    emit.features = features;
    anvil_strbuf_init(&emit.code);
    const char *mir_name = anvil_mir_func_name(mir);
    if (mir_name && strlen(mir_name) >= sizeof(emit.func_label)) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    systemz_symbol_name(emit.func_label, sizeof(emit.func_label), mir_name);

    emit.counter_roles = malloc(anvil_mir_num_instrs(mir) ? anvil_mir_num_instrs(mir) : 1);
    bool ok = emit.counter_roles && systemz_prepare_frame(&emit) &&
              anvil_mir_isel_facts_build(&emit.isel, mir, systemz_takes_immediate, systemz_takes_symbol, systemz_load_zero_extends, &emit) &&
              anvil_mir_counter_loops(mir, &emit.isel, false, true, 0, SYSTEMZ_NARROWEST_COUNTER, emit.counter_roles) && anvil_mir_layout_build(&emit.layout, mir);
    if (ok) {
        systemz_emit_header(&emit);
        desc->abi_ops->emit_prologue(&emit);
        for (size_t b = 0; b < anvil_mir_num_blocks(mir) && !emit.code.failed; b++) {
            if (emit.layout.skip[b])
                continue;  /* prints only a jump: branches go where it leads */
            if (b != 0) {
                char label[SYSTEMZ_INTERNAL_LABEL_CAP];
                systemz_block_label(&emit, (anvil_mir_block_t)b, label, sizeof(label));
                anvil_strbuf_appendf(&emit.code, "%-8s DS    0H\n", label);
            }
            emit.block = (anvil_mir_block_t)b;
            /* A block may be entered from elsewhere: the condition code
             * tells nothing yet. */
            anvil_print_flags_reset(&emit.flags);
            for (size_t instr_index = 0; instr_index < anvil_mir_num_instrs(mir) && !emit.code.failed; instr_index++) {
                anvil_mir_instr_info_t instr;
                if (!anvil_mir_get_instr_info(mir, instr_index, &instr)) {
                    ok = false;
                    break;
                }
                if (instr.block != (anvil_mir_block_t)b)
                    continue;
                size_t printed = emit.code.len;
                systemz_emit_instr(&emit, instr, instr_index);
                anvil_print_flags_after(&emit.flags, mir, instr_index, &instr, emit.code.len != printed, systemz_keeps_flags, &emit);
            }
            if (!ok || emit.code.failed)
                break;
        }
        if (!emit.code.failed) {
            systemz_emit_literal_pool(&emit);
            systemz_emit_string_literals(&emit);
            anvil_strbuf_appendf(&emit.code, "%s#DYN EQU   %d\n", emit.func_label, emit.frame_size);
            if (features & ANVIL_FEATURE_ZARCH_IMMREL)
                systemz_use_relative_branches(&emit.code);
            else {
                /* Too long for one base: R12 then addresses only the pool,
                 * which must itself stay within its reach. */
                size_t code_bytes = 0, pool_bytes = 0;
                if (!systemz_function_bytes(&emit.code, &code_bytes, &pool_bytes))
                    ok = false;
                else if (code_bytes + pool_bytes > SYSTEMZ_BASE_REACH)
                    systemz_use_far_branches(&emit.code, emit.func_label);
                /* Branch targets join the pool as address constants. */
                if (ok && code_bytes + pool_bytes > SYSTEMZ_BASE_REACH && !systemz_function_bytes(&emit.code, &code_bytes, &pool_bytes))
                    ok = false;
                if (ok && pool_bytes > 4096 - 8)
                    ok = false;   /* literal pool beyond one base register */
            }
        }
    }

    anvil_mir_isel_facts_destroy(&emit.isel);
    anvil_mir_layout_destroy(&emit.layout);
    free(emit.counter_roles);
    free(emit.frame_offsets);
    free(emit.spill_offsets);
    free(emit.call_arg_value_offsets);
    free(emit.call_arg_is_last);
    free(emit.call_arg_counts);
    if (!ok || emit.code.failed) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }

    *output = anvil_strbuf_detach(&emit.code, len);
    return *output != NULL;
}
