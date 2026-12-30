#include "../systemz_internal.h"
#include "../../common/asm_addend.h"
#include "../../common/ir_lower.h"

uint64_t systemz_hfp_constant_bits(double value, size_t size)
{
    uint64_t bits;
    if (anvil_fp_hfp_bits(value, size, &bits))
        return bits;
    /* HFP has no infinities or NaNs, nor magnitudes past 16^63: the
     * largest magnitude, every bit below the sign (NaN as positive). */
    uint64_t sign = UINT64_C(1) << (size * CHAR_BIT - 1);
    uint64_t max = sign - 1;
    return value < 0 ? (max | sign) : max;
}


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
    [SYSTEMZ_ADD_LOGICAL_IMMEDIATE_DISTINCT] = {"ALHSIK", "ALGHSIK", NULL},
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
    [SYSTEMZ_LOAD] = {"L", "LG", NULL},
    [SYSTEMZ_XOR_STORAGE] = {"X", "XG", "XY"},
    [SYSTEMZ_OR_STORAGE] = {"O", "OG", "OY"},
    [SYSTEMZ_ADD_STORAGE] = {"AL", "ALG", "ALY"},
    [SYSTEMZ_SUB_STORAGE] = {"SL", "SLG", "SLY"},
    [SYSTEMZ_AND_STORAGE] = {"N", "NG", "NY"},
    [SYSTEMZ_COMPARE_STORAGE] = {"C", "CG", "CY"},
    [SYSTEMZ_COMPARE_LOGICAL_STORAGE] = {"CL", "CLG", "CLY"},
};

const char *systemz_form(systemz_form_t form, bool wide)
{
    return systemz_forms[form][wide];
}

const char *systemz_register_form(const systemz_emit_t *emit, systemz_form_t form)
{
    return systemz_form(form, emit->desc->has_64bit_gprs);
}

/* Whether the linkage keeps the fixed-point-overflow mask off, so the
 * arithmetic forms (AHI, LCR, AGFR...) wrap instead of interrupting. */
static bool systemz_overflow_masked(const systemz_emit_t *emit)
{
    return emit->desc->abi_ops->overflow_masked;
}

/* dst = src + addend, wrapping: a nonzero addend systemz_adds_immediate
 * takes (a signed halfword with src, for the distinct-operands forms; src
 * NULL: dst itself).  Where the linkage keeps the fixed-point-overflow
 * mask off (systemz_overflow_masked) AHI/AHIK, or AFI/AGFI's fullword,
 * whose condition code 0 means a zero result (but for a word's -2^31,
 * which sums to zero only overflowing: code 3); elsewhere a logical form,
 * which never interrupts (ALHSIK with distinct operands, ALFI/SLFI with
 * the extended immediates, else the halfword in R0 and ALR: no literal, of
 * which a long function or a far branch's form takes none), whose zero
 * result sets code 2 (a nonzero addend sums to zero only with a carry, and
 * subtracts to it without a borrow).  dst is not R0; LHI needs the
 * immediate-and-relative facility, as the immediates the printer takes do.
 * The mask of the code that means zero (0: none). */
static unsigned systemz_add_constant(systemz_emit_t *emit, const char *dst, const char *src, int64_t addend, bool wide)
{
    bool halfword = systemz_simm16(addend);
    if (systemz_overflow_masked(emit)) {
        if (src)
            systemz_op(emit, systemz_form(SYSTEMZ_ADD_IMMEDIATE_DISTINCT, wide), "%s,%s,%lld", dst, src, (long long)addend);
        else
            systemz_op(emit, systemz_form(halfword ? SYSTEMZ_ADD_IMMEDIATE : SYSTEMZ_ADD_FULLWORD_IMMEDIATE, wide), "%s,%lld", dst, (long long)addend);
        return wide || addend != INT32_MIN ? SYSTEMZ_CC_ZERO : 0;
    }
    if (src) {
        systemz_op(emit, systemz_form(SYSTEMZ_ADD_LOGICAL_IMMEDIATE_DISTINCT, wide), "%s,%s,%lld", dst, src, (long long)addend);
    } else if (emit->features & ANVIL_FEATURE_ZARCH_EIMM) {
        uint64_t magnitude = addend < 0 ? (uint64_t)0 - (uint64_t)addend : (uint64_t)addend;
        systemz_op(emit, systemz_form(addend < 0 ? SYSTEMZ_SUB_LOGICAL_IMMEDIATE : SYSTEMZ_ADD_LOGICAL_IMMEDIATE, wide), "%s,%llu", dst,
                   (unsigned long long)magnitude);
    } else {
        const char *r0 = systemz_temp(emit, 0);
        systemz_op(emit, systemz_form(SYSTEMZ_LOAD_IMMEDIATE, wide), "%s,%lld", r0, (long long)addend);
        systemz_op(emit, systemz_form(SYSTEMZ_ADD, wide), "%s,%s", dst, r0);
    }
    return SYSTEMZ_CC_HIGH;
}

/* reg = ~reg: X of a literal of ones. */
static void systemz_complement(systemz_emit_t *emit, const char *reg, bool wide)
{
    systemz_op(emit, systemz_form(SYSTEMZ_XOR_STORAGE, wide), "%s,%s", reg, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, wide ? 8 : 4, -1, NULL));
}

/* reg = -src (src NULL: reg itself), wrapping: LCR from src where the
 * linkage keeps the fixed-point-overflow mask off, else src copied, then
 * the complement plus one (LCR of the most negative value would
 * interrupt), from literals without the extended
 * immediates (reg may be R0), then LTR, which leaves LCR's condition code
 * (0 for zero, 1 negative, 2 positive) for a zero test that reads it. */
static void systemz_negate(systemz_emit_t *emit, const char *reg, const char *src, bool wide)
{
    if (systemz_overflow_masked(emit)) {
        systemz_op(emit, systemz_form(SYSTEMZ_NEGATE, wide), "%s,%s", reg, src ? src : reg);
        return;
    }
    if (src && strcmp(src, reg) != 0)
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", reg, src);
    systemz_complement(emit, reg, wide);
    if (emit->features & ANVIL_FEATURE_ZARCH_EIMM)
        systemz_op(emit, systemz_form(SYSTEMZ_ADD_LOGICAL_IMMEDIATE, wide), "%s,1", reg);
    else
        systemz_op(emit, systemz_form(SYSTEMZ_ADD_STORAGE, wide), "%s,%s", reg, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, wide ? 8 : 4, 1, NULL));
    systemz_op(emit, systemz_form(SYSTEMZ_TEST, wide), "%s,%s", reg, reg);
}

/* A storage form, the word's RXY spelling for a 20-bit displacement. */
static const char *systemz_storage_form(systemz_form_t form, bool wide, bool long_displacement)
{
    return !wide && long_displacement ? systemz_forms[form][2] : systemz_forms[form][wide];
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

const char *systemz_vreg_reg_name(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, vreg);
    int reg = systemz_phys_reg(emit, vreg);
    if (info && info->reg_class == ANVIL_MIR_REG_VECTOR)
        return systemz_vr(emit, reg);
    return info && info->reg_class == ANVIL_MIR_REG_FPR ? systemz_fpr(emit, reg) : systemz_gpr(emit, reg);
}

bool systemz_images_through_memory(const systemz_emit_t *emit)
{
    if (systemz_moves_image(emit->features))
        return false;
    for (size_t i = 0; i < anvil_mir_num_instrs(emit->mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->mir, i, &info) || info.op != ANVIL_MIR_OP_BITCAST || info.num_uses != 1)
            continue;
        const anvil_mir_vreg_info_t *to = anvil_mir_get_vreg_info(emit->mir, info.def);
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(emit->mir, anvil_mir_get_instr_use(emit->mir, i, 0));
        if (to && from && to->reg_class != from->reg_class)
            return true;
    }
    return false;
}

/* The arena frame: slots and spills from the local area, then the values
 * and the address list of the widest call; R11 is its base, the save area
 * R13 names at the entry or, in a frame that realigns, that address
 * rounded up to the frame's alignment (frame_size then covers the
 * distance). */
bool systemz_mvs_prepare_frame(systemz_emit_t *emit)
{
    emit->frame_reg = SYSTEMZ_MVS_FRAME_BASE;
    emit->entry_reg = -1;
    emit->realign = anvil_mir_frame_realignment(emit->mir, 1);
    emit->fpr_save_offset = -1;
    emit->image_temp_offset = (int)emit->desc->fp_temp_offset;
    size_t num_instrs = anvil_mir_num_instrs(emit->mir), num_frame, num_spills;
    int offset;
    uint32_t align = emit->realign ? emit->realign : emit->desc->stack_alignment;
    anvil_mir_slot_rules_t rules = {1, align, 0, emit->desc->stack_alignment, false, 0, 0};
    if (!anvil_mir_layout_slots(emit->mir, (int)emit->desc->local_area_offset, &rules, &emit->frame_offsets, &num_frame, &emit->spill_offsets, &num_spills, &offset))
        return false;
    emit->num_frame_offsets = num_frame;
    size_t entries = num_instrs ? num_instrs : 1;
    emit->call_arg_value_offsets = anvil_ctx_malloc(emit->ctx, entries * sizeof(*emit->call_arg_value_offsets));
    emit->call_arg_is_last = anvil_ctx_calloc(emit->ctx, entries, sizeof(*emit->call_arg_is_last));
    emit->call_arg_counts = anvil_ctx_calloc(emit->ctx, entries, sizeof(*emit->call_arg_counts));
    if (!emit->call_arg_value_offsets || !emit->call_arg_is_last || !emit->call_arg_counts)
        return false;
    for (size_t i = 0; i < num_instrs; i++)
        emit->call_arg_value_offsets[i] = -1;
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
            if (!anvil_add_align_int(value_bytes, 0, align, &value_bytes))
                return false;
            emit->call_arg_value_offsets[i] = value_bytes;
            if (!anvil_add_align_int(value_bytes, size, 1, &value_bytes))
                return false;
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

    emit->outgoing_values_offset = -1;
    emit->outgoing_param_list_offset = -1;
    if (emit->max_call_args > 0 &&
        (emit->max_call_args > (size_t)INT_MAX / emit->desc->ptr_size || !anvil_add_align_int(offset, 0, (int)emit->desc->word_size, &emit->outgoing_values_offset) ||
         !anvil_add_align_int(emit->outgoing_values_offset, max_call_value_bytes, (int)emit->desc->ptr_size, &emit->outgoing_param_list_offset) ||
         !anvil_add_align_int(emit->outgoing_param_list_offset, (int)(emit->max_call_args * emit->desc->ptr_size), 1, &offset)))
        return false;
    if (emit->realign && !anvil_add_align_int(offset, (int)(emit->realign - emit->desc->stack_alignment), 1, &offset))
        return false;
    return anvil_add_align_int(offset, 0, (int)emit->desc->stack_alignment, &emit->frame_size);
}

/* MHI/MGHI is one instruction: only a power of two becomes a shift. */
static int systemz_pow2_shift(int64_t value, bool wide)
{
    unsigned shift;
    return anvil_mir_isel_mul_form(value, wide ? 64 : 32, &shift) == ANVIL_MIR_MUL_SHIFT ? (int)shift : -1;
}

void systemz_mvs_emit_frame_base(systemz_emit_t *emit)
{
    const char *r11 = systemz_gpr(emit, SYSTEMZ_MVS_FRAME_BASE);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", r11, systemz_gpr(emit, SYSTEMZ_MVS_SAVE_AREA));
    if (!emit->realign)
        return;
    int bits = systemz_pow2_shift(emit->realign, false);
    systemz_load_address(emit, r11, (int)emit->realign - 1, NULL, r11);
    if (emit->desc->has_64bit_gprs) {
        systemz_op(emit, "SRLG", "%s,%s,%d", r11, r11, bits);
        systemz_op(emit, "SLLG", "%s,%s,%d", r11, r11, bits);
    } else {
        systemz_op(emit, "SRL", "%s,%d", r11, bits);
        systemz_op(emit, "SLL", "%s,%d", r11, bits);
    }
}

int systemz_mvs_save_area(systemz_emit_t *emit)
{
    if (!emit->realign)
        return SYSTEMZ_MVS_FRAME_BASE;
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_LOAD), "%s,%u(%s%s)", systemz_temp(emit, SYSTEMZ_MVS_RETURN_ADDRESS), (unsigned)emit->desc->ptr_size,
               systemz_no_index(emit), systemz_gpr(emit, SYSTEMZ_MVS_SAVE_AREA));
    return SYSTEMZ_MVS_RETURN_ADDRESS;
}

const char *systemz_load_immediate_on_condition(const systemz_emit_t *emit)
{
    return systemz_register_form(emit, SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION);
}

void systemz_emit_load_imm(systemz_emit_t *emit, int reg, int64_t imm)
{
    if (emit->desc->has_64bit_gprs) {
        if (systemz_simm16(imm)) {
            systemz_op(emit, "LGHI", "%s,%lld", systemz_temp(emit, reg), (long long)imm);
        } else if (anvil_mir_isel_fits_int32(imm) && (emit->features & ANVIL_FEATURE_ZARCH_EIMM)) {
            systemz_op(emit, "LGFI", "%s,%lld", systemz_temp(emit, reg), (long long)imm);
        } else if (anvil_mir_isel_fits_int32(imm)) {
            /* No extended immediates before the z9-109. */
            systemz_op(emit, "LGF", "%s,%s", systemz_temp(emit, reg), systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, imm, NULL));
        } else {
            systemz_op(emit, "LG", "%s,%s", systemz_temp(emit, reg), systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 8, imm, NULL));
        }
        return;
    }

    if (imm >= 0 && imm <= 4095) {
        systemz_op(emit, "LA", "%s,%lld", systemz_temp(emit, reg), (long long)imm);
    } else if ((emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(imm)) {
        systemz_op(emit, "LHI", "%s,%lld", systemz_temp(emit, reg), (long long)imm);
    } else {
        systemz_op(emit, "L", "%s,%s", systemz_temp(emit, reg), systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, imm, NULL));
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
    if (!systemz_use_ieee_fp(emit))
        bits = systemz_hfp_constant_bits(anvil_fp_ieee_value(bits, size), size);
    if (single)
        systemz_op(emit, "LE", "%s,%s", systemz_fpr(emit, reg), systemz_literal(emit, SYSTEMZ_LITERAL_BITS, (unsigned)size, (int64_t)(uint32_t)bits, NULL));
    else
        systemz_op(emit, "LD", "%s,%s", systemz_fpr(emit, reg), systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 8, (int64_t)bits, NULL));
}

/* Block labels: the function's local prefix and the block index (source
 * block names can be long or collide once uppercased). */
static void systemz_block_label(systemz_emit_t *emit, anvil_mir_block_t block, char *out, size_t out_len)
{
    systemz_local_label(emit, out, out_len, "B%u", (unsigned)block);
}

/* The label a branch to `block` takes: where the layout lands it. */
static void systemz_branch_label(systemz_emit_t *emit, anvil_mir_block_t block, char *out, size_t out_len)
{
    systemz_block_label(emit, anvil_mir_layout_target(&emit->layout, block), out, out_len);
}

/* `long_disp`: a displacement outside the RX forms' range, in their RXY
 * forms (LG/STG are RXY already).  VL and VST (VRX) have none: a vector's
 * access never takes one (systemz_access_displacement_fits). */
const char *systemz_load_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp)
{
    if (reg_class == ANVIL_MIR_REG_VECTOR)
        return "VL";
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

const char *systemz_store_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp)
{
    if (reg_class == ANVIL_MIR_REG_VECTOR)
        return "VST";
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

void systemz_emit_narrow_load_prefix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    /* IC inserts the byte: the rest of the register is cleared first. */
    if (!systemz_narrow_needs_extension(emit, info, dst) || info->size_bits > 8)
        return;
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_XOR), "%s,%s", systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, dst));
}

/* The one instruction extending a `bits`-wide value in any register into
 * a whole 64-bit register: LGFR/LLGFR for a word, and with the
 * extended-immediate facility LGBR/LLGCR/LGHR/LLGHR for a byte or a
 * halfword (none changes the condition code); NULL where there
 * is none. */
static const char *systemz_extend_mnemonic(const systemz_emit_t *emit, uint16_t bits, bool is_signed)
{
    static const char *const forms[2][3] = { { "LLGCR", "LLGHR", "LLGFR" }, { "LGBR", "LGHR", "LGFR" } };
    if (!emit->desc->has_64bit_gprs || (bits != 8 && bits != 16 && bits != 32) || (bits < 32 && !(emit->features & ANVIL_FEATURE_ZARCH_EIMM)))
        return NULL;
    return forms[is_signed][bits == 8 ? 0 : bits == 16 ? 1 : 2];
}

void systemz_emit_integer_normalize(systemz_emit_t *emit, const char *reg, uint16_t bits, bool is_signed)
{
    const char *extend = bits < 32 ? systemz_extend_mnemonic(emit, bits, is_signed) : NULL;
    if (extend) {
        systemz_op(emit, extend, "%s,%s", reg, reg);
        return;
    }
    if (bits <= 8) {
        if (is_signed) {
            systemz_op(emit, "SLL", "%s,24", reg);
            systemz_op(emit, "SRA", "%s,24", reg);
        } else {
            systemz_op(emit, "N", "%s,%s", reg, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, 0x000000FF, NULL));
        }
    } else if (bits <= 16) {
        if (is_signed) {
            systemz_op(emit, "SLL", "%s,16", reg);
            systemz_op(emit, "SRA", "%s,16", reg);
        } else {
            systemz_op(emit, "N", "%s,%s", reg, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, 0x0000FFFF, NULL));
        }
    }
    if (emit->desc->has_64bit_gprs && bits <= 32)
        systemz_op(emit, systemz_extend_mnemonic(emit, 32, is_signed), "%s,%s", reg, reg);
}

void systemz_emit_narrow_load_suffix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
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

bool systemz_emit_narrow_load(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t def, const char *address, bool overlaps,
                              bool long_displacement)
{
    const char *extending = systemz_extending_load(emit, info);
    if (extending) {
        systemz_op(emit, extending, "%s,%s", systemz_vreg_reg_name(emit, def), address);
        return true;
    }
    if (info->reg_class != ANVIL_MIR_REG_GPR || info->size_bits > 8 || !overlaps || !systemz_narrow_needs_extension(emit, info, def))
        return false;
    /* IC inserts into a cleared register; when the destination is an
     * address register, clear R1 instead and move the byte over. */
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_XOR), "%s,%s", systemz_temp(emit, 1), systemz_temp(emit, 1));
    systemz_op(emit, long_displacement ? "ICY" : "IC", "%s,%s", systemz_temp(emit, 1), address);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_vreg_reg_name(emit, def), systemz_temp(emit, 1));
    systemz_emit_narrow_load_suffix(emit, info, def);
    return true;
}

/* Whether the narrow load or atomic result `info` of `dst` is extended
 * through the whole register: by an extending load, or where a reader
 * needs more than the value's bits. */
static bool systemz_narrow_result_extended(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    return systemz_extending_load(emit, info) || systemz_narrow_needs_extension(emit, info, dst);
}

void systemz_emit_narrow_result_extension(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst)
{
    if (systemz_narrow_result_extended(emit, info, dst))
        systemz_emit_integer_normalize(emit, systemz_vreg_reg_name(emit, dst), 32, info->is_signed);
}

/* A narrow load or atomic result printed without its extension (IC into
 * an uncleared register, LH alone: every reader needs only the value's
 * bits); the facts claim no width for it (systemz_load_zero_extends). */
static bool systemz_load_left_unextended(systemz_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    anvil_mir_opcode_t op = anvil_mir_isel_def_op(&emit->isel, vreg);
    return info && (op == ANVIL_MIR_OP_LOAD || op == ANVIL_MIR_OP_ATOMIC) && info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits <= 16 &&
           !systemz_narrow_result_extended(emit, info, vreg);
}

static void systemz_emit_copy(systemz_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, dst);
    if (!info)
        return;
    /* Into its own register: nothing moves. */
    if (strcmp(systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src)) == 0)
        return;
    const anvil_mir_vreg_info_t *from = systemz_emit_vreg_info(emit, src);
    /* A general register's copy stays among the general registers (an
     * image between them and the floating ones moves by systemz_emit_image):
     * a register name of the other file is a register number to the
     * assembler, a wrong copy. */
    if (!from || (from->reg_class == ANVIL_MIR_REG_GPR) != (info->reg_class == ANVIL_MIR_REG_GPR)) {
        emit->code.failed = true;
        return;
    }
    if (info->reg_class == ANVIL_MIR_REG_VECTOR) {
        systemz_op(emit, "VLR", "%s,%s", systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src));
    } else if (info->reg_class == ANVIL_MIR_REG_FPR) {
        systemz_op(emit, info->size_bits == 32 ? "LER" : "LDR", "%s,%s", systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src));
    } else {
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_vreg_reg_name(emit, dst), systemz_vreg_reg_name(emit, src));
    }
}

/* dst = src's image: a copy within one register file; between a floating
 * register and a general one LGDR or LDGR where the CPU has them in
 * z/Architecture code (systemz_moves_image), a short float's image being
 * the high word of its floating register (SRLG after, SLLG into R0 before),
 * and a store and a load through the frame's floating temporary elsewhere.
 * A 64-bit value on the 31-bit targets is a word pair, which the shared
 * pair lowering moves through a frame object. */
static void systemz_emit_image(systemz_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *to = systemz_emit_vreg_info(emit, dst), *from = systemz_emit_vreg_info(emit, src);
    if (!to || !from)
        return;
    if (to->reg_class == from->reg_class) {
        systemz_emit_copy(emit, dst, src);
        return;
    }
    if ((to->reg_class != ANVIL_MIR_REG_FPR && from->reg_class != ANVIL_MIR_REG_FPR) ||
        (to->reg_class != ANVIL_MIR_REG_GPR && from->reg_class != ANVIL_MIR_REG_GPR)) {
        emit->code.failed = true;
        return;
    }
    const char *to_name = systemz_vreg_reg_name(emit, dst), *from_name = systemz_vreg_reg_name(emit, src);
    bool word = to->size_bits <= 32;
    if (!systemz_moves_image(emit->features)) {
        /* Through the linkage's image temporary (prepare_frame): a short
         * floating value is the left word of its FPR, where LE puts it and
         * STE takes it. */
        bool into_fpr = to->reg_class == ANVIL_MIR_REG_FPR;
        const char *store = into_fpr ? (word ? "ST" : "STG") : (word ? "STE" : "STD");
        const char *load = into_fpr ? (word ? "LE" : "LD") : (word ? "L" : "LG");
        if (emit->image_temp_offset < 0) {
            emit->code.failed = true;
            return;
        }
        /* Past a displacement's reach (a Linux frame over 4 KiB keeps the
         * slot at its end), R1 addresses it: no allocatable register. */
        char operand[64];
        const char *mem = systemz_frame_operand(emit, emit->image_temp_offset, 1, operand, sizeof(operand));
        systemz_op(emit, store, "%s,%s", from_name, mem);
        systemz_op(emit, load, "%s,%s", to_name, mem);
        return;
    }
    if (to->reg_class == ANVIL_MIR_REG_GPR) {
        systemz_op(emit, "LGDR", "%s,%s", to_name, from_name);
        if (word)
            systemz_op(emit, "SRLG", "%s,%s,32", to_name, to_name);
        return;
    }
    if (word) {
        const char *r0 = systemz_temp(emit, 0);
        systemz_op(emit, "SLLG", "%s,%s,32", r0, from_name);
        from_name = r0;
    }
    systemz_op(emit, "LDGR", "%s,%s", to_name, from_name);
}

static void systemz_emit_unsigned_divmod(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs, bool wide)
{
    const char *divisor = systemz_vreg_reg_name(emit, rhs);
    const char *dividend = systemz_vreg_reg_name(emit, lhs);
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", systemz_temp(emit, 1), dividend);
    systemz_op(emit, systemz_form(SYSTEMZ_XOR, wide), "%s,%s", systemz_temp(emit, 0), systemz_temp(emit, 0));
    /* z/Architecture divides the R0:R1 pair logically (DLR, DLGR): the
     * remainder to R0, the quotient to R1.  Earlier models shift and
     * subtract one bit at a time. */
    if (emit->desc->has_64bit_gprs) {
        systemz_op(emit, systemz_form(SYSTEMZ_DIVIDE_LOGICAL, wide), "%s,%s", systemz_temp(emit, 0), divisor);
        systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", dst, instr.op == ANVIL_MIR_OP_UMOD ? systemz_temp(emit, 0) : systemz_temp(emit, 1));
        return;
    }

    unsigned bits = wide ? 64u : 32u;
    for (unsigned bit = 0; bit < bits; bit++) {
        char carry_done[SYSTEMZ_INTERNAL_LABEL_CAP];
        char no_input[SYSTEMZ_INTERNAL_LABEL_CAP];
        char do_subtract[SYSTEMZ_INTERNAL_LABEL_CAP];
        char no_subtract[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_local_label(emit, carry_done, sizeof(carry_done), "UDIV_C_%u_%u", emit->label_counter, bit);
        systemz_local_label(emit, no_input, sizeof(no_input), "UDIV_I_%u_%u", emit->label_counter, bit);
        systemz_local_label(emit, do_subtract, sizeof(do_subtract), "UDIV_D_%u_%u", emit->label_counter, bit);
        systemz_local_label(emit, no_subtract, sizeof(no_subtract), "UDIV_S_%u_%u", emit->label_counter, bit);
        if (wide) {
            systemz_op(emit, "XGR", "%s,%s", systemz_temp(emit, 14), systemz_temp(emit, 14));
            systemz_op(emit, "LTGR", "%s,%s", systemz_temp(emit, 0), systemz_temp(emit, 0));
            systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, carry_done);
            systemz_op(emit, "AGHI", "%s,1", systemz_temp(emit, 14));
            systemz_label(emit, carry_done);
            systemz_op(emit, "TMHH", "%s,32768", systemz_temp(emit, 1));
            systemz_op(emit, "SLLG", "%s,%s,1", systemz_temp(emit, 0), systemz_temp(emit, 0));
            systemz_branch(emit, SYSTEMZ_CC_ZERO, no_input);
            systemz_op(emit, "AGHI", "%s,1", systemz_temp(emit, 0));
            systemz_label(emit, no_input);
            systemz_op(emit, "SLLG", "%s,%s,1", systemz_temp(emit, 1), systemz_temp(emit, 1));
            systemz_op(emit, "LTGR", "%s,%s", systemz_temp(emit, 14), systemz_temp(emit, 14));
            systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_ZERO, do_subtract);
            systemz_op(emit, "CLGR", "%s,%s", systemz_temp(emit, 0), divisor);
            systemz_branch(emit, SYSTEMZ_CC_LOW, no_subtract);
            systemz_label(emit, do_subtract);
            systemz_op(emit, "SLGR", "%s,%s", systemz_temp(emit, 0), divisor);
            systemz_op(emit, "AGHI", "%s,1", systemz_temp(emit, 1));
        } else {
            systemz_op(emit, "XR", "%s,%s", systemz_temp(emit, 14), systemz_temp(emit, 14));
            systemz_op(emit, "LTR", "%s,%s", systemz_temp(emit, 0), systemz_temp(emit, 0));
            systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, carry_done);
            systemz_op(emit, "LA", "%s,1", systemz_temp(emit, 14));
            systemz_label(emit, carry_done);
            systemz_op(emit, "SLDL", "%s,1", systemz_temp(emit, 0));
            systemz_op(emit, "LTR", "%s,%s", systemz_temp(emit, 14), systemz_temp(emit, 14));
            systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_ZERO, do_subtract);
            systemz_op(emit, "CLR", "%s,%s", systemz_temp(emit, 0), divisor);
            systemz_branch(emit, SYSTEMZ_CC_LOW, no_subtract);
            systemz_label(emit, do_subtract);
            systemz_op(emit, "SLR", "%s,%s", systemz_temp(emit, 0), divisor);
            /* Bit 0 is free after the shift; LA would clear the high bits
             * in 24/31-bit mode. */
            systemz_op(emit, "O", "%s,%s", systemz_temp(emit, 1), systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 1, NULL));
        }
        systemz_label(emit, no_subtract);
    }
    emit->label_counter++;
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", dst, instr.op == ANVIL_MIR_OP_UMOD ? systemz_temp(emit, 0) : systemz_temp(emit, 1));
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
    char upper[SYSTEMZ_SYMBOL_CAP];
    char addend[ANVIL_ASM_ADDEND_SIZE];
    int written = 0;
    if (systemz_emit_symbol_name(emit, upper, sizeof(upper), symbol))
        written = snprintf(out, len, "%s%s", upper, anvil_asm_addend(addend, offset + (instr.has_imm ? instr.imm : 0)));
    /* The base was never materialized: no other operand stands for it. */
    if (written <= 0 || (size_t)written >= len)
        emit->code.failed = true;
    return true;
}

/* Mirrors the forms chosen by systemz_emit_binary, systemz_emit_cmp,
 * systemz_emit_store and systemz_emit_vector. */
static bool systemz_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const systemz_emit_t *emit = ctx;
    if (info->op == ANVIL_MIR_OP_ATOMIC)
        return systemz_atomic_takes_immediate(emit, index, info, use);
    if (info->op == ANVIL_MIR_OP_VECTOR)
        return systemz_vector_takes_immediate(emit, index, info, use, value);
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
    systemz_op(emit, "RISBG", "%s,%s,%u,%u,%u", systemz_vreg_reg_name(emit, def), systemz_vreg_reg_name(emit, source), begin, end + 128, rm->rotate);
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
    systemz_op(emit, "MSGFR", "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, emit->widening_word));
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
    systemz_op(emit, systemz_form((systemz_form_t)emit->complement_form, wide), "%s,%s,%s", systemz_vreg_reg_name(emit, instr.def),
               systemz_vreg_reg_name(emit, emit->complement_operands[0]), systemz_vreg_reg_name(emit, emit->complement_operands[1]));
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
        systemz_op(emit, "LGR", "%s,%s", dst, systemz_vreg_reg_name(emit, insert.base));
    systemz_op(emit, "RISBG", "%s,%s,%u,%u,%u", dst, systemz_vreg_reg_name(emit, insert.field), begin, end, insert.rm.rotate);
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

/* Whether LA and LAY write the whole 64-bit register: in AMODE 64 the
 * address they compute is the 64-bit sum, wrapping, and they leave the
 * condition code alone (no overflow interrupts either). */
static bool systemz_address_fills(const systemz_emit_t *emit)
{
    return emit->desc->has_64bit_gprs && strcmp(emit->desc->amode, "64") == 0;
}

void systemz_load_address(systemz_emit_t *emit, const char *dst, int64_t disp, const char *index, const char *base)
{
    const char *op = systemz_short_displacement(disp) ? "LA" : "LAY";
    if (index)
        systemz_op(emit, op, "%s,%lld(%s,%s)", dst, (long long)disp, index, base);
    else
        systemz_op(emit, op, "%s,%lld(%s%s)", dst, (long long)disp, systemz_no_index(emit), base);
}

/* dst = src + addend or src + index (index ANVIL_MIR_NO_VREG: none), 64
 * bits, by LA or LAY (systemz_address_fills): the add into another
 * register of the models before the distinct-operands facility.  False
 * where the addend is no displacement or a register is R0, which as a base
 * or index means none, and for a carry chain's add, whose carry the chain
 * reads from the condition code. */
static bool systemz_add_address(systemz_emit_t *emit, size_t at, anvil_mir_vreg_t def, anvil_mir_vreg_t src, int64_t addend, anvil_mir_vreg_t index)
{
    if (!systemz_address_fills(emit) || anvil_mir_isel_carry_claims(&emit->carry, at) || !systemz_displacement_fits(addend, emit->features) ||
        systemz_phys_reg(emit, src) == 0 || (index != ANVIL_MIR_NO_VREG && systemz_phys_reg(emit, index) == 0))
        return false;
    systemz_load_address(emit, systemz_vreg_reg_name(emit, def), addend, index != ANVIL_MIR_NO_VREG ? systemz_vreg_reg_name(emit, index) : NULL,
                         systemz_vreg_reg_name(emit, src));
    return true;
}

/* dst = lhs OP rhs with dst not lhs's register, without copying lhs
 * first: the distinct-operands forms (z196: ALRK, AHIK or ALHSIK, NRK,
 * SLLK...), the 64-bit shifts, which name their source on every
 * z/Architecture model, and before that facility a 64-bit add as LA or
 * LAY (systemz_add_address). */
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
            systemz_op(emit, shift_op, "%s,%s,%d", dst, src, (int)(imm & (wide ? 63 : 31)));
            return true;
        }
        /* A multiply by 2^k: the left shift. */
        int power = instr.op == ANVIL_MIR_OP_MUL ? systemz_pow2_shift(imm, wide) : -1;
        if (power > 0 && (wide || distinct)) {
            systemz_op(emit, systemz_form(SYSTEMZ_SHL_DISTINCT, wide), "%s,%s,%d", dst, src, power);
            return true;
        }
        if ((instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB) && imm != INT64_MIN) {
            int64_t addend = instr.op == ANVIL_MIR_OP_ADD ? imm : -imm;
            if (!distinct)
                return wide && systemz_add_address(emit, index, instr.def, lhs, addend, ANVIL_MIR_NO_VREG);
            if (!systemz_simm16(addend))
                return false;
            /* An add of 0 is the copy; as AHI, a nonzero immediate cannot
             * overflow to zero. */
            if (addend == 0)
                systemz_emit_copy(emit, instr.def, lhs);
            else if (systemz_add_constant(emit, dst, src, addend, wide) == SYSTEMZ_CC_ZERO)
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
        systemz_op(emit, shift_op, "%s,%s,0(%s)", dst, src, count);
        return true;
    }
    if (!distinct)
        return instr.op == ANVIL_MIR_OP_ADD && wide && systemz_add_address(emit, index, instr.def, lhs, 0, rhs);
    const char *op = instr.op == ANVIL_MIR_OP_ADD ? (systemz_form(SYSTEMZ_ADD_DISTINCT, wide)) : instr.op == ANVIL_MIR_OP_SUB ? (systemz_form(SYSTEMZ_SUB_DISTINCT, wide))
                   : instr.op == ANVIL_MIR_OP_AND ? (systemz_form(SYSTEMZ_AND_DISTINCT, wide))   : instr.op == ANVIL_MIR_OP_OR  ? (systemz_form(SYSTEMZ_OR_DISTINCT, wide))
                   : instr.op == ANVIL_MIR_OP_XOR ? (systemz_form(SYSTEMZ_XOR_DISTINCT, wide))
                                                  : NULL;
    if (!op)
        return false;
    systemz_op(emit, op, "%s,%s,%s", dst, src, count);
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
    bool la_fills = !emit->desc->has_64bit_gprs || systemz_address_fills(emit);
    if (op == ANVIL_MIR_OP_ZEXT && la_fills && anvil_mir_op_is_any_compare(anvil_mir_isel_def_op(&emit->isel, src)) &&
        !anvil_mir_isel_low_bits_only(&emit->isel, src))
        return SYSTEMZ_EXTEND_COPY;
    /* A narrow load or atomic result printed extended by its signedness
     * (an extending load, or its suffix: to the whole register) needs no
     * other. */
    anvil_mir_opcode_t src_op = anvil_mir_isel_def_op(&emit->isel, src);
    if (src_info->size_bits <= 16 && src_info->is_signed == (op == ANVIL_MIR_OP_SEXT) && (src_op == ANVIL_MIR_OP_LOAD || src_op == ANVIL_MIR_OP_ATOMIC) &&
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
            systemz_op(emit, low ? "TMLL" : "TMLH", "%s,%llu", systemz_vreg_reg_name(emit, lhs), (unsigned long long)(low ? bits : bits >> 16));
            emit->tm_at = reader;
            return true;
        }
    }
    bool adds = instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB;
    int64_t addend = instr.op == ANVIL_MIR_OP_SUB ? -imm : imm;
    if (adds && !systemz_adds_immediate(emit->features, addend))
        return false;
    /* Where the overflow mask may be on and no logical immediate form
     * exists (before the z9), a 64-bit add is one LA or LAY, and a
     * decrement BCTR or BCTGR with no branch (R0 as the target means none),
     * rather than the halfword loaded into R0 and ALR or ALGR; neither sets
     * the condition code, which no carry chain may then read. */
    bool counts_down = false;
    if (adds && addend != 0 && !systemz_overflow_masked(emit) && !(emit->features & ANVIL_FEATURE_ZARCH_EIMM)) {
        if (wide && systemz_add_address(emit, index, instr.def, lhs, addend, ANVIL_MIR_NO_VREG))
            return true;
        counts_down = addend == -1 && !anvil_mir_isel_carry_claims(&emit->carry, index);
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, lhs))
        systemz_emit_copy(emit, instr.def, lhs);
    switch (instr.op) {
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
        /* Condition code 0 exactly when the result is zero, where the
         * form says so (systemz_add_constant). */
        if (counts_down)
            systemz_op(emit, wide ? "BCTGR" : "BCTR", "%s,0", dst);
        else if (addend != 0 && systemz_add_constant(emit, dst, NULL, addend, wide) == SYSTEMZ_CC_ZERO)
            anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), wide ? 8 : 4);
        break;
    case ANVIL_MIR_OP_MUL: {
        int shift = systemz_pow2_shift(imm, wide);
        if (shift > 0)
        {
            if (wide)
                systemz_op(emit, "SLLG", "%s,%s,%d", dst, dst, shift);
            else
                systemz_op(emit, "SLL", "%s,%d", dst, shift);
        }
        else if (shift < 0)
            systemz_op(emit, systemz_form(SYSTEMZ_MUL_IMMEDIATE, wide), "%s,%lld", dst, (long long)imm);
        break;
    }
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR: {
        const char *eimm = instr.op == ANVIL_MIR_OP_AND ? "NILF" : instr.op == ANVIL_MIR_OP_OR ? "OILF" : "XILF";
        const char *literal = instr.op == ANVIL_MIR_OP_AND ? "N" : instr.op == ANVIL_MIR_OP_OR ? "O" : "X";
        if (emit->features & ANVIL_FEATURE_ZARCH_EIMM)
            systemz_op(emit, eimm, "%s,%lld", dst, (long long)(uint32_t)imm);
        else
            systemz_op(emit, literal, "%s,%s", dst, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, imm, NULL));
        /* Condition code 0: the 32-bit result is zero, 1: it is not. */
        anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), 4);
        break;
    }
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR: {
        int count = (int)(imm & (wide ? 63 : 31));
        const char *op = systemz_form(instr.op == ANVIL_MIR_OP_SHL ? SYSTEMZ_SHL : instr.op == ANVIL_MIR_OP_SHR ? SYSTEMZ_SHR : SYSTEMZ_SAR, wide);
        if (wide)
            systemz_op(emit, op, "%s,%s,%d", dst, dst, count);
        else
            systemz_op(emit, op, "%s,%d", dst, count);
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
     * lhs.  Division, and a multiply on S/370 and S/390, work in the R0:R1
     * pair instead. */
    bool fpr = info->reg_class == ANVIL_MIR_REG_FPR;
    bool shift = instr.op == ANVIL_MIR_OP_SHL || instr.op == ANVIL_MIR_OP_SHR || instr.op == ANVIL_MIR_OP_SAR;
    bool commutative = anvil_mir_op_commutes(instr.op);
    bool in_place = fpr || shift || instr.op == ANVIL_MIR_OP_ADD || instr.op == ANVIL_MIR_OP_SUB ||
                    instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR ||
                    (instr.op == ANVIL_MIR_OP_MUL && emit->desc->has_64bit_gprs);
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
                systemz_op(emit, info->size_bits == 32 ? "LER" : "LDR", "%s,%s", systemz_fpr(emit, 0), rhs_name);
                rhs_name = systemz_fpr(emit, 0);
            } else {
                /* Shift counts are base registers, where R0 means none. */
                const char *temp = shift ? systemz_temp(emit, 1) : systemz_temp(emit, 0);
                systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", temp, rhs_name);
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
        systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), rhs_name);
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
        /* MULTIPLY SINGLE keeps the product's low half in place
         * (z/Architecture); S/370 and S/390 multiply in the R0:R1 pair. */
        if (emit->desc->has_64bit_gprs) {
            op = wide ? "MSGR" : "MSR";
            break;
        }
        systemz_op(emit, "LR", "%s,%s", systemz_temp(emit, 1), systemz_vreg_reg_name(emit, lhs));
        systemz_op(emit, "MR", "%s,%s", systemz_temp(emit, 0), systemz_vreg_reg_name(emit, rhs));
        systemz_op(emit, "LR", "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_temp(emit, 1));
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
            systemz_op(emit, "LGR", "%s,%s", systemz_temp(emit, 1), systemz_vreg_reg_name(emit, lhs));
            systemz_op(emit, "DSGR", "%s,%s", systemz_temp(emit, 0), systemz_vreg_reg_name(emit, rhs));
            bool remainder = instr.op == ANVIL_MIR_OP_SMOD || instr.op == ANVIL_MIR_OP_UMOD;
            systemz_op(emit, "LGR", "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_temp(emit, remainder ? 0 : 1));
        } else {
            systemz_op(emit, "LR", "%s,%s", systemz_temp(emit, 0), systemz_vreg_reg_name(emit, lhs));
            systemz_op(emit, "SRDA", "%s,32", systemz_temp(emit, 0));
            systemz_op(emit, "DR", "%s,%s", systemz_temp(emit, 0), systemz_vreg_reg_name(emit, rhs));
            bool remainder = instr.op == ANVIL_MIR_OP_SMOD || instr.op == ANVIL_MIR_OP_UMOD;
            systemz_op(emit, "LR", "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_temp(emit, remainder ? 0 : 1));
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
        systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), rhs_name);
        /* The logical operations set condition code 0 for a zero result
         * (adds and subtracts can overflow to zero: not here). */
        if (instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR)
            anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), wide ? 8 : 4);
        return;
    }

    if (instr.op == ANVIL_MIR_OP_SHL || instr.op == ANVIL_MIR_OP_SHR || instr.op == ANVIL_MIR_OP_SAR) {
        const char *shift_op = systemz_form(instr.op == ANVIL_MIR_OP_SHL ? SYSTEMZ_SHL : instr.op == ANVIL_MIR_OP_SHR ? SYSTEMZ_SHR : SYSTEMZ_SAR, wide);
        const char *dst = systemz_vreg_reg_name(emit, instr.def);
        /* The 64-bit shifts (RSY) name their source register too. */
        if (wide)
            systemz_op(emit, shift_op, "%s,%s,0(%s)", dst, dst, rhs_name);
        else
            systemz_op(emit, shift_op, "%s,0(%s)", dst, rhs_name);
    }
}

/* A compare leaves condition code 0 equal, 1 low, 2 high, 3 unordered (an
 * FP compare's; HFP compares never set it): the mask takes code c where
 * its bit 8 >> c is set.  An integer condition takes code 3 as well where
 * that gives an extended mnemonic (NE, NL, NH). */
static unsigned systemz_cond_mask(anvil_mir_cond_t cond)
{
    unsigned mask = (cond.outcomes & ANVIL_MIR_OUTCOME_EQ ? SYSTEMZ_CC_ZERO : 0u) | (cond.outcomes & ANVIL_MIR_OUTCOME_LT ? SYSTEMZ_CC_LOW : 0u) |
                    (cond.outcomes & ANVIL_MIR_OUTCOME_GT ? SYSTEMZ_CC_HIGH : 0u) | (cond.outcomes & ANVIL_MIR_OUTCOME_UN ? SYSTEMZ_CC_THREE : 0u);
    if (cond.order != ANVIL_MIR_ORDER_FP && !systemz_condition_suffix(mask) && systemz_condition_suffix(mask | SYSTEMZ_CC_THREE))
        mask |= SYSTEMZ_CC_THREE;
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

/* The leftmost bit of a byte (TM's mask for a sign). */
enum { SYSTEMZ_BYTE_SIGN = 0x80 };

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
        systemz_op(emit, "LA", "%s,0", dst);
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_LOAD_IMMEDIATE_ON_CONDITION), "%s,1,%u", dst, mask);
        return;
    }
    if (emit->features & ANVIL_FEATURE_ZARCH_LOADSTORE) {
        systemz_op(emit, "LA", "%s,0", dst);
        systemz_op(emit, "LA", "%s,1", systemz_temp(emit, 1));
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_LOAD_ON_CONDITION), "%s,%s,%u", dst, systemz_temp(emit, 1), mask);
        return;
    }
    char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_local_label(emit, end_label, sizeof(end_label), "CMP_E_%u", emit->label_counter++);
    systemz_op(emit, "LA", "%s,1", dst);
    if (mask)
        systemz_branch(emit, mask, end_label);
    systemz_op(emit, "LA", "%s,0", dst);
    systemz_label(emit, end_label);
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
 * which leaves it (AHI's and AFI's arithmetic condition code tells none,
 * and systemz_add_constant's forms are not planned as chains); at a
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
        systemz_op(emit, systemz_form(SYSTEMZ_COMPARE_LOGICAL, wide), "%s,%s", high, low);
        return;
    }
    const char *scratch = systemz_temp(emit, 0);
    if (emit->features & ANVIL_FEATURE_ZARCH_DISTINCT) {
        systemz_op(emit, systemz_form(SYSTEMZ_SUB_DISTINCT, wide), "%s,%s,%s", scratch, low, high);
        return;
    }
    systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", scratch, low);
    systemz_op(emit, systemz_form(SYSTEMZ_SUB, wide), "%s,%s", scratch, high);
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
    const char *operand = systemz_temp(emit, 0);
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
                systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, def), systemz_vreg_reg_name(emit, carry.incoming));
                return;
            }
            systemz_op(emit, systemz_form(SYSTEMZ_COPY, wide), "%s,%s", operand, systemz_vreg_reg_name(emit, carry.addend));
        } else if (!immediate) {
            operand = systemz_vreg_reg_name(emit, carry.addend);
        } else {
            systemz_op(emit, systemz_form(SYSTEMZ_LOAD_IMMEDIATE, wide), "%s,%lld", operand, (long long)y);
        }
    } else {
        systemz_op(emit, systemz_form(SYSTEMZ_LOAD_IMMEDIATE, wide), "%s,0", operand);
    }
    systemz_emit_copy(emit, def, carry.incoming);
    systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, def), operand);
}

/* With the general-instructions-extension facility (z10), a compare only
 * the next branch reads becomes one COMPARE AND BRANCH RELATIVE, which the
 * branch prints: CRJ/CGRJ/CLRJ/CLGRJ, or CIJ/CGIJ with a signed byte and
 * CLIJ/CLGIJ with an unsigned one.  It leaves the condition code alone.
 * Its 16-bit offset reaches what BRC reaches; past it the compare prints
 * apart (CLFI/CLGFI for an unsigned immediate, with the extended
 * immediates) before a far branch. */
static bool systemz_fuse_compare_branch(systemz_emit_t *emit, bool wide, bool unsigned_cmp, const char *lhs, bool immediate, int64_t imm,
                                        anvil_mir_vreg_t rhs)
{
    static const char *const forms[2][2][2] = {{{"CRJ", "CGRJ"}, {"CLRJ", "CLGRJ"}}, {{"CIJ", "CGIJ"}, {"CLIJ", "CLGIJ"}}};
    static const char *const far_forms[2][2][2] = {{{"CR", "CGR"}, {"CLR", "CLGR"}}, {{"CHI", "CGHI"}, {"CLFI", "CLGFI"}}};
    if (!(emit->features & ANVIL_FEATURE_ZARCH_GIE) || emit->far_branches ||
        (immediate && unsigned_cmp && !(emit->features & ANVIL_FEATURE_ZARCH_EIMM)))
        return false;
    uint64_t logical = wide ? (uint64_t)imm : (uint32_t)imm;
    if (immediate && (unsigned_cmp ? logical > UINT8_MAX : imm < INT8_MIN || imm > INT8_MAX))
        return false;
    emit->fused_compare = forms[immediate][unsigned_cmp][wide];
    emit->fused_far_compare = far_forms[immediate][unsigned_cmp][wide];
    if (immediate)
        snprintf(emit->fused_compare_operands, sizeof(emit->fused_compare_operands), "%s,%lld", lhs,
                 unsigned_cmp ? (long long)logical : (long long)imm);
    else
        snprintf(emit->fused_compare_operands, sizeof(emit->fused_compare_operands), "%s,%s", lhs, systemz_vreg_reg_name(emit, rhs));
    return true;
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
    const char *mnemonic = plan->max ? (def->size_bits == 32 ? "WFMAXSB" : "WFMAXDB") : (def->size_bits == 32 ? "WFMINSB" : "WFMINDB");
    systemz_op(emit, mnemonic, "%s,%s,%s,%d", systemz_vreg_reg_name(emit, select->def), systemz_vreg_reg_name(emit, plan->left),
               systemz_vreg_reg_name(emit, plan->right), SYSTEMZ_FP_BOUND_C_MODE);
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
        const char *compare = lhs_info->size_bits == 32 ? (ieee ? "CEBR" : "CER") : (ieee ? "CDBR" : "CDR");
        systemz_op(emit, compare, "%s,%s", systemz_vreg_reg_name(emit, lhs), systemz_vreg_reg_name(emit, rhs));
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
        if (fusable && anvil_mir_isel_feeds_next_branch(&emit->isel, index, &instr) && !storage && !(zero_test && lhs_info->size_bits <= 16) &&
            systemz_fuse_compare_branch(emit, wide, unsigned_cmp, a, immediate, imm, rhs)) {
            emit->fused = true;
            emit->fused_mask = systemz_compare_mask(emit, index, &instr);
            emit->fused_last = index + 1;
            return;
        }
        if (storage && emit->load_compare_op) {
            /* The loaded operand, the first, from storage and the constant
             * in the instruction (systemz_fold_compare_immediate). */
            emit->load_target = SIZE_MAX;
            systemz_op(emit, emit->load_compare_op, "%s,%lld", emit->load_address, (long long)emit->load_compare_immediate);
            emit->load_compare_op = NULL;
        } else if (storage) {
            /* The loaded operand from storage (systemz_fold_load), the
             * other in its register as the first operand. */
            emit->load_target = SIZE_MAX;
            systemz_form_t form = unsigned_cmp ? SYSTEMZ_COMPARE_LOGICAL_STORAGE : SYSTEMZ_COMPARE_STORAGE;
            systemz_op(emit, systemz_storage_form(form, wide, emit->load_long), "%s,%s", systemz_vreg_reg_name(emit, emit->load_other), emit->load_address);
            if (emit->load_is_lhs)
                instr.op = anvil_mir_isel_swapped_compare(instr.op);
        } else if (zero_test && lhs_info->size_bits <= 16) {
            bool byte = lhs_info->size_bits <= 8;
            /* TMLL: the low byte or halfword; CLM: its last byte or two
             * (mask 1 or 3) against zero. */
            if (emit->features & ANVIL_FEATURE_ZARCH_IMMREL)
                systemz_op(emit, "TMLL", "%s,%u", a, byte ? UINT8_MAX : UINT16_MAX);
            else
                systemz_op(emit, "CLM", "%s,%u,%s", a, byte ? 1u : 3u, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, byte ? 1 : 2, 0, NULL));
        } else if (immediate) {
            systemz_form_t full = unsigned_cmp ? SYSTEMZ_COMPARE_LOGICAL_FULLWORD_IMMEDIATE : SYSTEMZ_COMPARE_FULLWORD_IMMEDIATE;
            if (!unsigned_cmp && (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(imm))
                systemz_op(emit, systemz_form(SYSTEMZ_COMPARE_IMMEDIATE, wide), "%s,%lld", a, (long long)imm);
            else if (emit->features & ANVIL_FEATURE_ZARCH_EIMM)
                systemz_op(emit, systemz_form(full, wide), "%s,%lld", a, unsigned_cmp ? (long long)(uint32_t)imm : (long long)imm);
            else
                systemz_op(emit, unsigned_cmp ? "CL" : "C", "%s,%s", a, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, imm, NULL));
        } else {
            systemz_op(emit, cmp, "%s,%s", a, systemz_vreg_reg_name(emit, rhs));
        }
        if (systemz_fuse(emit, index, &instr))
            return;
    }
    systemz_emit_compare_value(emit, index, &instr);
}

/* Relative branches to blocks are relaxed one by one (systemz_site_t);
 * without relative branches a function either fits its base or branches
 * far throughout (far_branches). */
static bool systemz_relaxes(const systemz_emit_t *emit)
{
    return (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) != 0;
}

/* A branch under `mask` to `block`, or `compare` and branch (the
 * compare-and-branch form, whose mnemonic takes the condition's suffix:
 * CGRJNH; `far_compare` prints apart before a far branch). */
static void systemz_block_branch(systemz_emit_t *emit, unsigned mask, anvil_mir_block_t block, const char *compare, const char *far_compare)
{
    /* Under no condition (an ordered compare's FALSE flipped): nothing. */
    if (!compare && !(mask & SYSTEMZ_CC_ANY))
        return;
    char label[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_branch_label(emit, block, label, sizeof(label));
    char mnemonic[SYSTEMZ_MNEMONIC_CAP];
    if (compare) {
        const char *suffix = systemz_condition_suffix(mask);
        int written = suffix && suffix[0] ? snprintf(mnemonic, sizeof(mnemonic), "%s%s", compare, suffix) : -1;
        if (written < 0 || (size_t)written >= sizeof(mnemonic)) {
            emit->code.failed = true;
            return;
        }
    }
    systemz_site_t site;
    systemz_site_begin(emit, &site);
    if (compare)
        systemz_op_to_label(emit, mnemonic, label, "%s", emit->fused_compare_operands);
    else
        systemz_branch(emit, mask, label);
    if (!systemz_relaxes(emit))
        return;
    systemz_site_far(emit, &site);
    if (compare)
        systemz_op(emit, far_compare, "%s", emit->fused_compare_operands);
    systemz_far_branch(emit, mask, label);
    systemz_site_end(emit, &site, anvil_mir_layout_target(&emit->layout, block));
}

/* Branch where the condition code is under `mask`, or compare and branch
 * (fused_compare); a target that is the next block falls through, the
 * branch then taken under the complement. */
static void systemz_emit_cond_branch(systemz_emit_t *emit, unsigned mask, anvil_mir_block_t true_block, anvil_mir_block_t false_block)
{
    const char *compare = emit->fused_compare;
    emit->fused_compare = NULL;
    anvil_mir_layout_branch_t branch;
    anvil_mir_layout_branch(&emit->layout, emit->block, true_block, false_block, &branch);
    unsigned taken = branch.inverted ? SYSTEMZ_CC_ANY ^ mask : mask;
    anvil_mir_block_t jump = branch.jump;
    if (!compare && taken == SYSTEMZ_CC_ANY)
        jump = branch.target;
    else
        systemz_block_branch(emit, taken, branch.target, compare, emit->fused_far_compare);
    if (jump != ANVIL_MIR_NO_BLOCK && !anvil_mir_layout_falls_into(&emit->layout, emit->block, jump))
        systemz_block_branch(emit, SYSTEMZ_CC_ANY, jump, NULL, NULL);
}

static void systemz_emit_unary(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, instr.def);
    if (!info)
        return;
    /* The sign operations and LCR name their source; X of the ones and the
     * complement plus one work in the result's register. */
    bool sign = instr.op == ANVIL_MIR_OP_NEG || instr.op == ANVIL_MIR_OP_FABS;
    bool from_source = info->reg_class == ANVIL_MIR_REG_FPR ? sign : instr.op == ANVIL_MIR_OP_NEG && systemz_overflow_masked(emit);
    if (instr.def != src && !from_source)
        systemz_emit_copy(emit, instr.def, src);
    const char *source = systemz_vreg_reg_name(emit, from_source ? src : instr.def);

    if (info->reg_class == ANVIL_MIR_REG_FPR) {
        /* The sign alone changes, NaNs included, in either format; the
         * BFP forms for IEEE values. */
        static const char *const sign_ops[2][2][2] = {{{"LCER", "LCDR"}, {"LPER", "LPDR"}}, {{"LCEBR", "LCDBR"}, {"LPEBR", "LPDBR"}}};
        if (sign) {
            const char *op = sign_ops[systemz_use_ieee_fp(emit)][instr.op == ANVIL_MIR_OP_FABS][info->size_bits != 32];
            systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), source);
        }
        return;
    }

    switch (instr.op) {
    case ANVIL_MIR_OP_NEG:
        systemz_negate(emit, systemz_vreg_reg_name(emit, instr.def), source, emit->desc->has_64bit_gprs);
        break;
    case ANVIL_MIR_OP_NOT:
        systemz_complement(emit, systemz_vreg_reg_name(emit, instr.def), emit->desc->has_64bit_gprs);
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
        const char *base = systemz_gpr(emit, emit->frame_reg), *index = systemz_no_index(emit);
        const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *r14 = systemz_temp(emit, 14);
        int off = emit->image_temp_offset;
        char positive[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_local_label(emit, positive, sizeof(positive), "IHFP_P_%u", emit->label_counter++);
        if (strcmp(src, r0) != 0)
            systemz_op(emit, "LR", "%s,%s", r0, src);
        /* The magnitude in the low word, the sign and exponent X'4E' (the
         * radix point after the last digit) in the high word. */
        systemz_op(emit, "XR", "%s,%s", r14, r14);
        systemz_op(emit, "LTR", "%s,%s", r0, r0);
        systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, positive);
        systemz_negate(emit, r0, NULL, false);
        systemz_op(emit, "L", "%s,%s", r14, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, INT64_C(0x80000000), NULL));
        systemz_label(emit, positive);
        systemz_op(emit, "L", "%s,%s", r1, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, INT64_C(0x4E000000), NULL));
        systemz_op(emit, "OR", "%s,%s", r1, r14);
        systemz_op(emit, "ST", "%s,%d(%s%s)", r1, off, index, base);
        systemz_op(emit, "ST", "%s,%d(%s%s)", r0, off + 4, index, base);
        systemz_op(emit, "LD", "%s,%d(%s%s)", dst, off, index, base);
        /* The value is unnormalized (exponent X'4E'); a normalizing add of
         * zero fixes it before any rounding to short. */
        systemz_op(emit, "AD", "%s,%s", dst, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 8, 0, NULL));
        if (dst_bits == 32) {
            systemz_op(emit, "LEDR", "%s,%s", dst, dst);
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
    systemz_op(emit, op, "%s,%s", dst, src);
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
        systemz_local_label(emit, less32, sizeof(less32), "HFI_L_%u", label);
        systemz_local_label(emit, zero, sizeof(zero), "HFI_Z_%u", label);
        systemz_local_label(emit, apply_sign, sizeof(apply_sign), "HFI_S_%u", label);
        systemz_local_label(emit, end, sizeof(end), "HFI_E_%u", label);
        /* Shift counts travel in R14: base register 0 would mean no base.
         * The sign is tested in memory at the end. */
        int off = emit->image_temp_offset;
        const char *base = systemz_gpr(emit, emit->frame_reg), *index = systemz_no_index(emit);
        const char *f0 = systemz_fpr(emit, 0), *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *r14 = systemz_temp(emit, 14);
        /* A short value in F0 itself passes through the temporary slot:
         * clearing F0's low half first would clear the value too. */
        if (src_bits == 32 && strcmp(src, f0) == 0) {
            systemz_op(emit, "STE", "%s,%d(%s%s)", f0, off, index, base);
            systemz_op(emit, "SDR", "%s,%s", f0, f0);
            systemz_op(emit, "LE", "%s,%d(%s%s)", f0, off, index, base);
        } else if (src_bits == 32) {
            systemz_op(emit, "SDR", "%s,%s", f0, f0);
            systemz_op(emit, "LER", "%s,%s", f0, src);
        } else if (strcmp(src, f0) != 0) {
            systemz_op(emit, "LDR", "%s,%s", f0, src);
        }
        /* The characteristic c (excess 64) decides the shift of the 56-bit
         * fraction, 4 * (78 - c) bits right: 56 or more leaves zero (a
         * magnitude below one), under 32 shifts across the two words. */
        systemz_op(emit, "STD", "%s,%d(%s%s)", f0, off, index, base);
        systemz_op(emit, "L", "%s,%d(%s%s)", r0, off, index, base);
        systemz_op(emit, "SRL", "%s,24", r0);
        systemz_op(emit, "N", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, 0x7F, NULL));
        systemz_op(emit, "SLL", "%s,2", r0);
        systemz_op(emit, "LCR", "%s,%s", r0, r0);
        systemz_op(emit, "A", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 312, NULL));
        systemz_op(emit, "L", "%s,%d(%s%s)", dst, off, index, base);
        systemz_op(emit, "N", "%s,%s", dst, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, 0x00FFFFFF, NULL));
        systemz_op(emit, "C", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 56, NULL));
        systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, zero);
        systemz_op(emit, "C", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 32, NULL));
        systemz_branch(emit, SYSTEMZ_CC_LOW, less32);
        systemz_op(emit, "S", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 32, NULL));
        systemz_op(emit, "LR", "%s,%s", r14, r0);
        systemz_op(emit, "SRL", "%s,0(%s)", dst, r14);
        systemz_branch(emit, SYSTEMZ_CC_ANY, apply_sign);
        systemz_label(emit, less32);
        systemz_op(emit, "L", "%s,%d(%s%s)", r1, off + 4, index, base);
        systemz_op(emit, "LR", "%s,%s", r14, r0);
        systemz_op(emit, "SRL", "%s,0(%s)", r1, r14);
        systemz_op(emit, "LCR", "%s,%s", r14, r0);
        systemz_op(emit, "A", "%s,%s", r14, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, 32, NULL));
        systemz_op(emit, "SLL", "%s,0(%s)", dst, r14);
        systemz_op(emit, "OR", "%s,%s", dst, r1);
        systemz_branch(emit, SYSTEMZ_CC_ANY, apply_sign);
        systemz_label(emit, zero);
        systemz_op(emit, "XR", "%s,%s", dst, dst);
        systemz_label(emit, apply_sign);
        /* TM of the sign bit, condition code 3 when it is one; an SI
         * operand is D(B), with no index field. */
        systemz_op(emit, "TM", "%d(%s),%u", off, base, SYSTEMZ_BYTE_SIGN);
        systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_THREE, end);
        systemz_negate(emit, dst, NULL, false);
        systemz_label(emit, end);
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
        systemz_op(emit, op, "%s,5,%s", dst, src);
    } else {
        if (dst_bits > 32)
            op = src_bits == 32 ? "CGER" : "CGDR";
        else
            op = src_bits == 32 ? "CFER" : "CFDR";
        systemz_op(emit, op, "%s,5,%s", dst, src);
    }
}

static void systemz_emit_numeric_cast(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *dst_info,
                                      const anvil_mir_vreg_info_t *src_info)
{
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    const char *source = systemz_vreg_reg_name(emit, src);
    bool ieee = systemz_use_ieee_fp(emit);

    if (instr.op == ANVIL_MIR_OP_FPEXT && !ieee && !(emit->features & ANVIL_FEATURE_ZARCH_HFP_EXT)) {
        /* No LOAD LENGTHENED before the HFP extensions: clear the long
         * register, then load the short value into its high half. */
        if (strcmp(dst, source) == 0) {
            systemz_op(emit, "LER", "%s,%s", systemz_fpr(emit, 0), source);
            systemz_op(emit, "SDR", "%s,%s", dst, dst);
            systemz_op(emit, "LER", "%s,%s", dst, systemz_fpr(emit, 0));
        } else {
            systemz_op(emit, "SDR", "%s,%s", dst, dst);
            systemz_op(emit, "LER", "%s,%s", dst, source);
        }
        return;
    }
    if (instr.op == ANVIL_MIR_OP_FPEXT || instr.op == ANVIL_MIR_OP_FPTRUNC) {
        const char *op = instr.op == ANVIL_MIR_OP_FPEXT ? (ieee ? "LDEBR" : "LDER") : (ieee ? "LEDBR" : "LEDR");
        systemz_op(emit, op, "%s,%s", dst, source);
        return;
    }

    if (instr.op == ANVIL_MIR_OP_SITOFP || instr.op == ANVIL_MIR_OP_UITOFP) {
        bool is_unsigned = instr.op == ANVIL_MIR_OP_UITOFP;
        const char *integer = source;
        if (src_info->size_bits < (emit->desc->has_64bit_gprs ? 64 : 32)) {
            systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_temp(emit, 0), source);
            systemz_emit_integer_normalize(emit, systemz_temp(emit, 0), src_info->size_bits, !is_unsigned);
            integer = systemz_temp(emit, 0);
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
        systemz_local_label(emit, low_label, sizeof(low_label), "UIFP_L_%u", emit->label_counter);
        systemz_local_label(emit, end_label, sizeof(end_label), "UIFP_E_%u", emit->label_counter++);
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_TEST), "%s,%s", source, source);
        systemz_branch(emit, SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, low_label);
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_temp(emit, 0), source);
        if (emit->desc->has_64bit_gprs) {
            systemz_op(emit, "SRLG", "%s,%s,1", systemz_temp(emit, 0), systemz_temp(emit, 0));
        } else {
            systemz_op(emit, "SRL", "%s,1", systemz_temp(emit, 0));
        }
        /* R1 = the low bit alone (NILL would keep bits 0-47). */
        if (emit->desc->has_64bit_gprs) {
            systemz_op(emit, "LGHI", "%s,1", systemz_temp(emit, 1));
            systemz_op(emit, "NGR", "%s,%s", systemz_temp(emit, 1), source);
        } else {
            systemz_op(emit, "LR", "%s,%s", systemz_temp(emit, 1), source);
            systemz_op(emit, "N", "%s,%s", systemz_temp(emit, 1), systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, 0x00000001, NULL));
        }
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_OR), "%s,%s", systemz_temp(emit, 0), systemz_temp(emit, 1));
        systemz_emit_signed_int_to_fp(emit, dst, systemz_temp(emit, 0), src_info->size_bits, dst_info->size_bits);
        systemz_op(emit, ieee ? (dst_info->size_bits == 32 ? "AEBR" : "ADBR") : (dst_info->size_bits == 32 ? "AER" : "ADR"), "%s,%s", dst, dst);
        systemz_branch(emit, SYSTEMZ_CC_ANY, end_label);
        systemz_label(emit, low_label);
        systemz_emit_signed_int_to_fp(emit, dst, source, src_info->size_bits, dst_info->size_bits);
        systemz_label(emit, end_label);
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
    systemz_local_label(emit, low_label, sizeof(low_label), "FPUI_L_%u", emit->label_counter);
    systemz_local_label(emit, end_label, sizeof(end_label), "FPUI_E_%u", emit->label_counter++);
    /* 2^31 or 2^63, the least value the signed conversion misses, in the
     * source's format; at least it, the value less it converts and the
     * sign bit adds it back. */
    double limit = dst_info->size_bits > 32 ? 9223372036854775808.0 : 2147483648.0;
    unsigned limit_bytes = src_info->size_bits == 32 ? 4 : 8;
    uint64_t limit_bits;
    if (!ieee) {
        if (!anvil_fp_hfp_bits(limit, limit_bytes, &limit_bits)) {
            emit->code.failed = true;
            return;
        }
    } else if (limit_bytes == 4) {
        float single = (float)limit;
        uint32_t word;
        memcpy(&word, &single, sizeof(word));
        limit_bits = word;
    } else {
        memcpy(&limit_bits, &limit, sizeof(limit_bits));
    }
    systemz_op(emit, limit_bytes == 4 ? "LE" : "LD", "%s,%s", systemz_fpr(emit, 0), systemz_literal(emit, SYSTEMZ_LITERAL_BITS, limit_bytes, (int64_t)limit_bits, NULL));
    systemz_op(emit, ieee ? (src_info->size_bits == 32 ? "CEBR" : "CDBR") : (src_info->size_bits == 32 ? "CER" : "CDR"), "%s,%s", source, systemz_fpr(emit, 0));
    systemz_branch(emit, SYSTEMZ_CC_LOW, low_label);
    systemz_op(emit, ieee ? (src_info->size_bits == 32 ? "SEBR" : "SDBR") : (src_info->size_bits == 32 ? "SER" : "SDR"), "%s,%s", systemz_fpr(emit, 0), source);
    systemz_op(emit, ieee ? (src_info->size_bits == 32 ? "LCEBR" : "LCDBR") : (src_info->size_bits == 32 ? "LCER" : "LCDR"), "%s,%s", systemz_fpr(emit, 0), systemz_fpr(emit, 0));
    systemz_emit_fp_to_signed_int(emit, dst, systemz_fpr(emit, 0), src_info->size_bits, dst_info->size_bits);
    unsigned word = (unsigned)emit->desc->word_size;
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_OR_STORAGE), "%s,%s", dst,
               systemz_literal(emit, SYSTEMZ_LITERAL_BITS, word, (int64_t)(UINT64_C(1) << (8 * word - 1)), NULL));
    systemz_branch(emit, SYSTEMZ_CC_ANY, end_label);
    systemz_label(emit, low_label);
    systemz_emit_fp_to_signed_int(emit, dst, source, src_info->size_bits, dst_info->size_bits);
    systemz_label(emit, end_label);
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

/* A word extended for the 64-bit add or subtract reading it shortly after
 * (either operand of the add, the right one of the subtract):
 * z/Architecture's ALGFR and SLGFR add (subtract) the zero-extended word
 * of their second register, AGFR and SGFR the sign-extended one, so the
 * extension prints nothing.  AGFR and SGFR are arithmetic forms, taken
 * only where the linkage keeps the fixed-point-overflow mask off
 * (systemz_overflow_masked, as systemz_add_constant takes AHI).  Not into an
 * instruction another fold prints or that reads a carry (a step or its
 * chained instruction), nor when the result's register holds the word but
 * not the other operand (receiving that first would destroy the word); a
 * chain's source may take a zero extension, ALGFR and SLGFR leaving the
 * carry as ALGR and SLGR do, but no sign extension. */
static bool systemz_fold_widening(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t source)
{
    const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(emit->mir, source), *to = anvil_mir_get_vreg_info(emit->mir, instr.def);
    bool sign = instr.op == ANVIL_MIR_OP_SEXT;
    if (!emit->desc->has_64bit_gprs || (instr.op != ANVIL_MIR_OP_ZEXT && !(sign && systemz_overflow_masked(emit))) ||
        emit->widen_target != SIZE_MAX || !from || !to || from->reg_class != ANVIL_MIR_REG_GPR || from->size_bits != 32 || to->size_bits != 64)
        return false;
    size_t reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    anvil_mir_instr_info_t next;
    if (reader == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, reader, &next) || (next.op != ANVIL_MIR_OP_ADD && next.op != ANVIL_MIR_OP_SUB) ||
        next.num_uses != 2 || systemz_claimed(emit, reader) || anvil_mir_isel_reads_carry(emit->mir, &emit->isel, reader))
        return false;
    anvil_mir_isel_carry_t chain;
    if (sign && anvil_mir_isel_carry_chain(emit->mir, &emit->isel, reader, &chain))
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
    emit->widen_sign = sign;
    return true;
}

static void systemz_emit_widened(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    emit->widen_target = SIZE_MAX;
    if (systemz_phys_reg(emit, instr.def) != systemz_phys_reg(emit, emit->widen_other))
        systemz_emit_copy(emit, instr.def, emit->widen_other);
    static const char *const forms[2][2] = {{"SLGFR", "ALGFR"}, {"SGFR", "AGFR"}};
    systemz_op(emit, forms[emit->widen_sign][instr.op == ANVIL_MIR_OP_ADD], "%s,%s", systemz_vreg_reg_name(emit, instr.def),
               systemz_vreg_reg_name(emit, emit->widen_source));
}

static void systemz_emit_cast(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = systemz_emit_vreg_info(emit, instr.def);
    const anvil_mir_vreg_info_t *src_info = systemz_emit_vreg_info(emit, src);
    if (!dst_info || !src_info)
        return;
    bool numeric_fp_cast = instr.op == ANVIL_MIR_OP_SITOFP || instr.op == ANVIL_MIR_OP_UITOFP || instr.op == ANVIL_MIR_OP_FPTOSI ||
                           instr.op == ANVIL_MIR_OP_FPTOUI || instr.op == ANVIL_MIR_OP_FPEXT || instr.op == ANVIL_MIR_OP_FPTRUNC;
    if (!numeric_fp_cast && dst_info->reg_class == src_info->reg_class) {
        systemz_extend_form_t form = systemz_extend_form(emit, instr.op, src, src_info, dst_info);
        if (form == SYSTEMZ_EXTEND_WORD || form == SYSTEMZ_EXTEND_NARROW) {
            uint16_t bits = form == SYSTEMZ_EXTEND_WORD ? 32 : src_info->size_bits;
            systemz_op(emit, systemz_extend_mnemonic(emit, bits, instr.op == ANVIL_MIR_OP_SEXT), "%s,%s", systemz_vreg_reg_name(emit, instr.def),
                       systemz_vreg_reg_name(emit, src));
            return;
        }
        systemz_emit_copy(emit, instr.def, src);
        if (form == SYSTEMZ_EXTEND_NORMALIZE) {
            const char *dst = systemz_vreg_reg_name(emit, instr.def);
            bool sign = instr.op == ANVIL_MIR_OP_SEXT;
            if (src_info->size_bits < 32)
                systemz_emit_integer_normalize(emit, dst, src_info->size_bits, sign);
            else if (emit->desc->has_64bit_gprs)
                systemz_op(emit, systemz_extend_mnemonic(emit, 32, sign), "%s,%s", dst, dst);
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

/* A source symbol as the function's syntax spells it; false when the
 * spelling would not fit. */
bool systemz_emit_symbol_name(const systemz_emit_t *emit, char *dest, size_t max_len, const char *src)
{
    return src && emit->desc->asm_ops->symbol_name(dest, max_len, src);
}

/* General register `reg` times a dynamic allocation's element size.  With
 * 32-bit registers `reg` is the odd register of an even-odd pair: M writes
 * the product's high word to the even one. */
void systemz_emit_scaled_count(systemz_emit_t *emit, int reg, long long elem_size)
{
    if (elem_size == 1)
        return;
    const char *name = systemz_temp(emit, reg);
    if (!emit->desc->has_64bit_gprs)
        systemz_op(emit, "M", "%s,%s", systemz_temp(emit, reg - 1), systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, elem_size, NULL));
    else if (emit->features & ANVIL_FEATURE_ZARCH_GIE)
        systemz_op(emit, "MSGFI", "%s,%lld", name, elem_size);
    else
        systemz_op(emit, "MSG", "%s,%s", name, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 8, (int64_t)(elem_size), NULL));
}

static void systemz_emit_symbol_addr(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    /* Every access reads the symbol relative to itself (systemz_takes_symbol). */
    if (!anvil_mir_isel_materialize(&emit->isel, instr.def))
        return;
    char upper[SYSTEMZ_SYMBOL_CAP];
    if (!systemz_emit_symbol_name(emit, upper, sizeof(upper), instr.symbol)) {
        emit->code.failed = true;
        return;
    }
    /* LA reaches only base+4095; an address constant reaches anything
     * (external symbols included).  LARL counts halfwords: an odd addend
     * takes the even address and LA adds the byte. */
    int64_t offset = instr.has_imm ? instr.imm : 0;
    bool larl = systemz_zarch_mode(emit);
    bool odd = larl && (offset & 1);
    offset -= odd ? 1 : 0;
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    char addend[ANVIL_ASM_ADDEND_SIZE];
    if (larl)
        systemz_op(emit, "LARL", "%s,%s%s", dst, upper, anvil_asm_addend(addend, offset));
    else
        systemz_op(emit, "L", "%s,%s", dst, systemz_literal(emit, SYSTEMZ_LITERAL_ADDRESS, (unsigned)emit->desc->ptr_size, offset, upper));
    if (odd)
        systemz_load_address(emit, dst, 1, NULL, dst);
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
    long long displacement = instr.has_imm ? (long long)instr.imm : 0LL;
    if (indexed != ANVIL_MIR_NO_VREG)
        snprintf(out, out_len, "%lld(%s,%s)", displacement, systemz_vreg_reg_name(emit, indexed), systemz_vreg_reg_name(emit, base));
    else
        snprintf(out, out_len, "%lld(%s%s)", displacement, systemz_no_index(emit), systemz_vreg_reg_name(emit, base));
}

/* The address of the incoming argument in the parameter-list entry at byte
 * `slot` (R1 addresses the list on entry), the end-of-list bit cleared,
 * into `reg`.  An entry past the load's displacement (L's 12 bits, LG's
 * 20 with the long-displacement facility) is indexed by R14, which the
 * linkage saved; one past int fails the function. */
static void systemz_emit_parameter_address(systemz_emit_t *emit, int64_t slot, const char *reg)
{
    bool wide = emit->desc->has_64bit_gprs;
    char entry[SYSTEMZ_OPERAND_CAP];
    if (slot < 0 || slot > INT32_MAX) {
        emit->code.failed = true;
        return;
    }
    if (wide ? systemz_displacement_fits(slot, emit->features) : systemz_short_displacement(slot)) {
        snprintf(entry, sizeof(entry), "%lld(%s%s)", (long long)slot, systemz_no_index(emit), systemz_temp(emit, 1));
    } else {
        systemz_emit_load_imm(emit, 14, slot);
        snprintf(entry, sizeof(entry), "0(%s,%s)", systemz_temp(emit, 14), systemz_temp(emit, 1));
    }
    if (wide) {
        systemz_op(emit, "LG", "%s,%s", reg, entry);
        systemz_op(emit, "NIHH", "%s,%u", reg, (unsigned)((SYSTEMZ_LIST_END - 1) >> 16));
    } else {
        systemz_op(emit, "L", "%s,%s", reg, entry);
        systemz_op(emit, "N", "%s,%s", reg, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, SYSTEMZ_LIST_END - 1, NULL));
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
 * already prints (systemz_fold_widening, systemz_claimed), which reads the
 * other operand from its register. */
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
        snprintf(emit->load_address, sizeof(emit->load_address), "0(%s%s)", systemz_no_index(emit), systemz_vreg_reg_name(emit, instr.def));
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
    systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), emit->load_address);
    /* The logical operations set condition code 0 for a zero result. */
    if (instr.op == ANVIL_MIR_OP_AND || instr.op == ANVIL_MIR_OP_OR || instr.op == ANVIL_MIR_OP_XOR)
        anvil_print_flags_set(&emit->flags, systemz_phys_reg(emit, instr.def), info->size_bits > 32 ? 8 : 4);
}

/* LRV, LRVG, STRV or STRVG (RXY: their displacement reaches as far as the
 * long-displacement facility lets LY and STY reach). */
static void systemz_emit_reversed_access(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index, anvil_mir_vreg_t value, size_t base_use)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(table, count, emit->mir, index, &instr, emit->features);
    if (!isa) {
        emit->code.failed = true;
        return;
    }
    char address[SYSTEMZ_OPERAND_CAP];
    bool overlaps;
    systemz_memory_operand(emit, instr, index, base_use, -1, &overlaps, address, sizeof(address));
    systemz_op(emit, isa->mnemonic, "%s,%s", systemz_vreg_reg_name(emit, value), address);
}

/* A word or doubleword load whose value the next printed instruction
 * compares with zero (signed, or for equality) for its flag readers
 * (anvil_mir_isel_flag_readers): LOAD AND TEST (LT/LTG, extended-immediate
 * facility) sets the condition code as that compare would, which then
 * prints nothing (tm_at). */
static bool systemz_load_and_test(systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr, const anvil_mir_vreg_info_t *info)
{
    anvil_mir_instr_info_t next;
    int64_t imm;
    size_t compare = anvil_mir_isel_next_printed(emit->mir, &emit->isel, index);
    if (!(emit->features & ANVIL_FEATURE_ZARCH_EIMM) || !emit->desc->has_64bit_gprs || info->reg_class != ANVIL_MIR_REG_GPR ||
        (info->size_bits != 32 && info->size_bits != 64) || compare == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, compare, &next) ||
        !anvil_mir_op_is_compare(next.op) || next.op == ANVIL_MIR_OP_FCMP || anvil_mir_op_is_unsigned_compare(next.op) ||
        anvil_mir_get_instr_use(emit->mir, compare, 0) != instr->def || !systemz_rhs_immediate(emit, compare, &next, &imm) || imm != 0 ||
        anvil_mir_isel_flag_readers(emit->mir, &emit->isel, compare, systemz_keeps_flags, emit) == SIZE_MAX ||
        (emit->counter_roles && emit->counter_roles[compare] != ANVIL_MIR_COUNTER_NONE))
        return false;
    emit->tm_at = compare;
    return true;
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
    char address[SYSTEMZ_OPERAND_CAP];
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
            systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, extension.def), address);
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
        systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), address);
        return;
    }
    if (systemz_fold_load(emit, instr, index, info))
        return;
    systemz_memory_operand(emit, instr, index, 0, systemz_phys_reg(emit, instr.def), &overlaps, address, sizeof(address));
    if (systemz_emit_narrow_load(emit, info, instr.def, address, overlaps, systemz_long_disp(instr)))
        return;
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    const char *op = systemz_load_and_test(emit, index, &instr, info) ? (info->size_bits == 64 ? "LTG" : "LT")
                                                                      : systemz_load_op(emit, info->size_bits, info->reg_class, systemz_long_disp(instr));
    systemz_op(emit, op, "%s,%s", systemz_vreg_reg_name(emit, instr.def), address);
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
    char address[SYSTEMZ_OPERAND_CAP];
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
        systemz_op(emit, op, "%s,%lld", address, (long long)operand);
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
            systemz_op(emit, op, "%s,%lld", address, operand);
            return;
        }
        systemz_emit_load_imm(emit, 1, systemz_imm_in_width(imm, info->size_bits > 32));
        source = systemz_temp(emit, 1);
    }
    const char *op = systemz_store_op(emit, info->size_bits, info->reg_class, relative ? false : systemz_long_disp(instr));
    if (relative && !(op = systemz_relative_form(op))) {
        emit->code.failed = true;
        return;
    }
    systemz_op(emit, op, "%s,%s", source, address);
}

/* Register `reg` = frame base + offset, any offset: LA within its 12-bit
 * displacement, LAY within the signed 20-bit one of the long-displacement
 * facility (neither touches the condition code), otherwise the offset
 * loaded and added with ALR or ALGR (which sets it). */
void systemz_emit_base_address(systemz_emit_t *emit, int reg, int base, int offset)
{
    if (systemz_frame_slot_direct(emit, offset)) {
        systemz_load_address(emit, systemz_temp(emit, reg), offset, NULL, systemz_gpr(emit, base));
        return;
    }
    systemz_emit_load_imm(emit, reg, offset);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_ADD), "%s,%s", systemz_temp(emit, reg), systemz_gpr(emit, base));
}

void systemz_emit_frame_address(systemz_emit_t *emit, int reg, int offset)
{
    systemz_emit_base_address(emit, reg, emit->frame_reg, offset);
}

const char *systemz_base_operand(systemz_emit_t *emit, int base, int offset, int temp, char *buf, size_t len)
{
    if (systemz_short_displacement(offset)) {
        snprintf(buf, len, "%d(%s%s)", offset, systemz_no_index(emit), systemz_gpr(emit, base));
        return buf;
    }
    systemz_emit_base_address(emit, temp, base, offset);
    snprintf(buf, len, "0(%s%s)", systemz_no_index(emit), systemz_temp(emit, temp));
    return buf;
}

const char *systemz_frame_operand(systemz_emit_t *emit, int offset, int temp, char *buf, size_t len)
{
    return systemz_base_operand(emit, emit->frame_reg, offset, temp, buf, len);
}

static void systemz_emit_frame_addr(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    int off = instr.frame_slot >= 0 ? emit->frame_offsets[instr.frame_slot] : 0;
    systemz_emit_frame_address(emit, systemz_phys_reg(emit, instr.def), off + (int)(instr.has_imm ? instr.imm : 0));
}

void systemz_mvs_emit_incoming_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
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
    systemz_emit_parameter_address(emit, instr.imm, systemz_temp(emit, 14));
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    const char *load = systemz_load_op(emit, info->size_bits, info->reg_class, false);
    systemz_op(emit, load, "%s,0(%s%s)", systemz_vreg_reg_name(emit, instr.def), systemz_no_index(emit), systemz_temp(emit, 14));
    systemz_emit_narrow_load_suffix(emit, info, instr.def);
}

void systemz_mvs_emit_call_stack_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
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
    systemz_op(emit, systemz_store_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, value), value_mem);
    systemz_emit_frame_address(emit, 0, value_off);
    if (emit->call_arg_is_last && emit->call_arg_is_last[index]) {
        if (emit->desc->has_64bit_gprs) {
            systemz_op(emit, "OIHH", "%s,%u", systemz_temp(emit, 0), (unsigned)(SYSTEMZ_LIST_END >> 16));
        } else {
            systemz_op(emit, "O", "%s,%s", systemz_temp(emit, 0), systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, SYSTEMZ_LIST_END, NULL));
        }
    }
    const char *list_mem = systemz_frame_operand(emit, list_off, 14, operand, sizeof(operand));
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_STORE), "%s,%s", systemz_temp(emit, 0), list_mem);
}

/* Whether `symbol` names an internal function `module` defines. */
static bool systemz_internal_function(const anvil_module_t *module, const char *symbol)
{
    const anvil_value_t *value = anvil_module_lookup_symbol(module, symbol);
    const anvil_func_t *func = value && value->kind == ANVIL_VAL_FUNC ? value->data.func : NULL;
    return func && !func->is_declaration && func->linkage == ANVIL_LINK_INTERNAL;
}

void systemz_mvs_emit_call(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    if (emit->outgoing_param_list_offset >= 0 && emit->call_arg_counts && emit->call_arg_counts[index] > 0) {
        systemz_emit_frame_address(emit, 1, emit->outgoing_param_list_offset);
    } else {
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_XOR), "%s,%s", systemz_temp(emit, 1), systemz_temp(emit, 1));
    }
    if (instr.symbol) {
        char upper[SYSTEMZ_SYMBOL_CAP];
        if (!systemz_emit_symbol_name(emit, upper, sizeof(upper), instr.symbol)) {
            emit->code.failed = true;
            return;
        }
        if (systemz_zarch_mode(emit)) {
            systemz_op(emit, "LARL", "%s,%s", systemz_gpr(emit, 15), upper);
        } else {
            /* The linkage editor resolves a V-type constant only against
             * an entry point: an internal function, which has none, is
             * addressed by an A-type constant. */
            systemz_literal_kind_t kind = systemz_internal_function(emit->module, instr.symbol) ? SYSTEMZ_LITERAL_ADDRESS : SYSTEMZ_LITERAL_EXTERNAL;
            systemz_op(emit, "L", "%s,%s", systemz_gpr(emit, 15), systemz_literal(emit, kind, 4, 0, upper));
        }
    } else if (instr.num_uses > 0) {
        anvil_mir_vreg_t callee = anvil_mir_get_instr_use(emit->mir, index, 0);
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_gpr(emit, 15), systemz_vreg_reg_name(emit, callee));
    }
    systemz_op(emit, "BALR", "%s,%s", systemz_temp(emit, 14), systemz_gpr(emit, 15));
}

static void systemz_emit_ret(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    /* A sibling call returned already (its epilogue precedes the jump). */
    if (anvil_mir_isel_sibling_return(emit->mir, index))
        return;
    /* A word pair: neither result register is allocatable, so the moves
     * cannot clobber each other's source. */
    if (emit->ret_low_word != ANVIL_MIR_NO_VREG)
        systemz_op(emit, "LR", "%s,%s", systemz_gpr(emit, emit->desc->abi_ops->pair_low_gpr), systemz_vreg_reg_name(emit, emit->ret_low_word));
    if (instr.num_uses > 0) {
        anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
        const anvil_mir_vreg_info_t *info = systemz_emit_vreg_info(emit, value);
        if (info && info->reg_class == ANVIL_MIR_REG_GPR && systemz_phys_reg(emit, value) != emit->desc->return_gpr) {
            systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", systemz_gpr(emit, emit->desc->return_gpr), systemz_vreg_reg_name(emit, value));
        }
    }
    emit->desc->abi_ops->emit_epilogue(emit);
}


void systemz_mvs_emit_return(systemz_emit_t *emit)
{
    const systemz_save_area_t *area = emit->desc->abi_ops->save_area;
    bool wide = emit->desc->has_64bit_gprs;
    const char *load = wide ? "LG" : "L";
    systemz_op(emit, load, "%s,%d(%s%s)", systemz_gpr(emit, 13), area->back, systemz_no_index(emit), systemz_gpr(emit, 13));
    systemz_op(emit, load, "%s,%d(%s%s)", systemz_temp(emit, 14), area->r14, systemz_no_index(emit), systemz_gpr(emit, 13));
    /* R0 carries the low word of a pair result: the restore starts past
     * it, at R1's slot. */
    bool pair = emit->ret_low_word != ANVIL_MIR_NO_VREG;
    int r1 = area->r0 + (int)emit->desc->ptr_size;
    systemz_op(emit, wide ? "LMG" : "LM", "%s,%s,%d(%s)", systemz_temp(emit, pair ? 1 : 0), systemz_gpr(emit, 12), pair ? r1 : area->r0,
               systemz_gpr(emit, 13));
    systemz_op(emit, "BR", "%s", systemz_gpr(emit, 14));
}

void systemz_emit_saved_fprs(systemz_emit_t *emit, const char *op, int temp, int cfa)
{
    int offset = emit->fpr_save_offset;
    int base = emit->entry_reg >= 0 ? emit->entry_reg : emit->frame_reg;
    for (int reg = SYSTEMZ_FIRST_KEPT_FPR; reg <= SYSTEMZ_LAST_REG; reg++) {
        if (!(emit->saved_fprs & (1u << reg)))
            continue;
        char operand[SYSTEMZ_OPERAND_CAP];
        const char *mem = systemz_base_operand(emit, base, offset, temp, operand, sizeof(operand));
        systemz_op(emit, op, "%s,%s", systemz_fpr(emit, reg), mem);
        if (cfa)
            systemz_cfi(emit, "offset %s, %d", systemz_fpr(emit, reg), offset - cfa);
        offset += SYSTEMZ_FPR_BITS / 8;
    }
}

bool systemz_layout_saved_fprs(systemz_emit_t *emit, int *end)
{
    const anvil_mainframe_target_desc_t *desc = emit->desc;
    int saved[SYSTEMZ_LAST_REG + 1];
    size_t count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_FPR, desc->alloc_fpr_regs, desc->num_alloc_fpr_regs,
                                                  desc->abi_ops->call_fpr_clobbers, saved);
    int fpr_bytes = SYSTEMZ_FPR_BITS / 8;
    emit->saved_fprs = 0;
    for (size_t i = 0; i < count; i++)
        emit->saved_fprs |= (uint16_t)(1u << saved[i]);
    emit->fpr_save_offset = -1;
    /* A realigned frame keeps them just below the entry's stack pointer. */
    if (count && emit->entry_reg >= 0) {
        emit->fpr_save_offset = -(int)count * fpr_bytes;
        return true;
    }
    return !count || (anvil_add_align_int(*end, 0, fpr_bytes, &emit->fpr_save_offset) &&
                      anvil_add_align_int(emit->fpr_save_offset, (int)count * fpr_bytes, 1, end));
}

void systemz_mvs_emit_chain(systemz_emit_t *emit, int frame, int area, bool back)
{
    const char *store = systemz_register_form(emit, SYSTEMZ_STORE), *index = systemz_no_index(emit);
    const systemz_save_area_t *layout = emit->desc->abi_ops->save_area;
    if (back)
        systemz_op(emit, store, "%s,%d(%s%s)", systemz_gpr(emit, frame), layout->back, index, systemz_gpr(emit, area));
    systemz_op(emit, store, "%s,%d(%s%s)", systemz_gpr(emit, area), layout->forward, index, systemz_gpr(emit, frame));
}

void systemz_mvs_emit_dynamic_alloca(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count)
{
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    const char *src = systemz_vreg_reg_name(emit, count);
    long long elem_size = (long long)instr.imm;
    unsigned local = emit->desc->local_area_offset;

    /* The storage starts on 16 bytes past the arena's local area; the
     * arena's next frame starts past it, its save-area chain links stored
     * as the prologue stores them. */
    enum { ARENA_ALIGN = 16 };
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *r13 = systemz_gpr(emit, 13);
    unsigned align_mask = ARENA_ALIGN - 1;
    if (emit->desc->has_64bit_gprs) {
        unsigned low_mask = UINT16_MAX & ~align_mask;
        systemz_op(emit, "LGR", "%s,%s", r0, src);
        systemz_emit_scaled_count(emit, 0, elem_size);
        systemz_op(emit, "LGR", "%s,%s", dst, r13);
        systemz_op(emit, "AGHI", "%s,%u", dst, local);
        systemz_op(emit, "AGHI", "%s,%u", dst, align_mask);
        systemz_op(emit, "NILL", "%s,%u", dst, low_mask);
        systemz_op(emit, "AGR", "%s,%s", r0, dst);
        systemz_op(emit, "LGR", "%s,%s", r1, r0);
        systemz_op(emit, "AGHI", "%s,%u", r1, align_mask);
        systemz_op(emit, "NILL", "%s,%u", r1, low_mask);
    } else {
        const char *mask = systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, (int64_t)(UINT32_MAX & ~align_mask), NULL);
        char align_operand[SYSTEMZ_OPERAND_CAP];
        snprintf(align_operand, sizeof(align_operand), "%s", mask);
        systemz_op(emit, "LR", "%s,%s", r1, src);
        systemz_emit_scaled_count(emit, 1, elem_size);
        systemz_op(emit, "LR", "%s,%s", r0, r1);
        systemz_op(emit, "LR", "%s,%s", dst, r13);
        systemz_load_address(emit, dst, local, NULL, dst);
        systemz_load_address(emit, dst, align_mask, NULL, dst);
        systemz_op(emit, "N", "%s,%s", dst, align_operand);
        systemz_op(emit, "AR", "%s,%s", r0, dst);
        systemz_op(emit, "LR", "%s,%s", r1, r0);
        systemz_load_address(emit, r1, align_mask, NULL, r1);
        systemz_op(emit, "N", "%s,%s", r1, align_operand);
    }
    systemz_mvs_emit_chain(emit, systemz_mvs_save_area(emit), 1, true);
    systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", r13, r1);
}

/* R13, the next save area, above which a dynamic allocation lies, copied
 * out or set back.  Set back, the frame's forward chain names it again, as
 * after an allocation; its back chain still names the frame (the
 * allocations made since lie above that word). */
void systemz_mvs_emit_stack_extent(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent)
{
    const char *reg = systemz_vreg_reg_name(emit, extent), *r13 = systemz_gpr(emit, 13);
    const char *copy = systemz_register_form(emit, SYSTEMZ_COPY);
    if (instr.op == ANVIL_MIR_OP_STACK_SAVE) {
        systemz_op(emit, copy, "%s,%s", reg, r13);
        return;
    }
    systemz_op(emit, copy, "%s,%s", r13, reg);
    systemz_mvs_emit_chain(emit, systemz_mvs_save_area(emit), 13, false);
}

static void systemz_emit_instr_body(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);

/* Before allocation: constants every reader takes as an immediate, and
 * integer compares only the next branch reads, need no register. */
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
        anvil_mir_block_t at_zero = ANVIL_MIR_NO_BLOCK;
        anvil_mir_block_t left = anvil_mir_counter_targets(emit->counter_test, &instr, &at_zero);
        char label[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_branch_label(emit, left, label, sizeof(label));
        systemz_site_t site;
        systemz_site_begin(emit, &site);
        if (!emit->far_branches) {
            const char *op = immrel ? systemz_form(SYSTEMZ_BRANCH_COUNT, wide) : systemz_form(SYSTEMZ_BRANCH_COUNT_RX, wide);
            systemz_op_to_label(emit, op, label, "%s", emit->counter_branch);
        }
        if (emit->far_branches || immrel) {
            if (immrel)
                systemz_site_far(emit, &site);
            if (systemz_far_branch_long(emit)) {
                /* The decrement sets the condition code for BRCL. */
                unsigned zero = systemz_add_constant(emit, emit->counter_branch, NULL, -1, wide);
                systemz_far_branch(emit, SYSTEMZ_CC_ANY ^ zero, label);
            } else {
                /* BCTR through the target's address, from the pool. */
                const char *target = systemz_temp(emit, SYSTEMZ_FAR_BRANCH_REG);
                systemz_op(emit, "L", "%s,%s", target, systemz_literal(emit, SYSTEMZ_LITERAL_ADDRESS, (unsigned)emit->desc->ptr_size, 0, label));
                systemz_op(emit, "BCTR", "%s,%s", emit->counter_branch, target);
            }
            if (immrel)
                systemz_site_end(emit, &site, anvil_mir_layout_target(&emit->layout, left));
        }
        if (!anvil_mir_layout_falls_into(&emit->layout, emit->block, at_zero))
            systemz_block_branch(emit, SYSTEMZ_CC_ANY, at_zero, NULL, NULL);
        emit->counter_branch = NULL;
        emit->fused = false;
        emit->fused_compare = NULL;
        return;
    }
    /* j = -x, negated in place to count down: j takes x. */
    anvil_mir_vreg_t negated = role == ANVIL_MIR_COUNTER_INIT ? anvil_mir_counter_negated(emit->mir, index, &instr) : ANVIL_MIR_NO_VREG;
    if (negated != ANVIL_MIR_NO_VREG) {
        const char *reg = systemz_vreg_reg_name(emit, instr.def), *source = systemz_vreg_reg_name(emit, negated);
        if (strcmp(reg, source) != 0)
            systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", reg, source);
        return;
    }
    systemz_emit_instr_body(emit, instr, index);
    if (role == ANVIL_MIR_COUNTER_INIT) {
        const char *reg = systemz_vreg_reg_name(emit, instr.def);
        systemz_negate(emit, reg, NULL, emit->desc->has_64bit_gprs);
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
        systemz_op(emit, isa->mnemonic, "%s,%s", systemz_temp(emit, 0), src);
        systemz_op(emit, "LGR", "%s,%s", dst, systemz_temp(emit, 0));
        return;
    }
    if (instr.ir_op != ANVIL_OP_CTPOP) {
        systemz_op(emit, isa->mnemonic, "%s,%s", dst, src);
        return;
    }
    if (isa->features & ANVIL_FEATURE_ZARCH_MISCEXT3) {
        if (!wide)
            systemz_op(emit, systemz_extend_mnemonic(emit, 32, false), "%s,%s", systemz_temp(emit, 1), src);
        systemz_op(emit, isa->mnemonic, "%s,%s,8", dst, wide ? src : systemz_temp(emit, 1));
        return;
    }
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1);
    systemz_op(emit, isa->mnemonic, "%s,%s", r0, src);
    if (wide) {
        for (int shift = 32; shift >= 8; shift /= 2) {
            systemz_op(emit, "SLLG", "%s,%s,%d", r1, r0, shift);
            systemz_op(emit, "AGR", "%s,%s", r0, r1);
        }
        systemz_op(emit, "SRLG", "%s,%s,56", dst, r0);
        return;
    }
    for (int shift = 16; shift >= 8; shift /= 2) {
        systemz_op(emit, "LR", "%s,%s", r1, r0);
        systemz_op(emit, "SRL", "%s,%d", r1, shift);
        systemz_op(emit, "AR", "%s,%s", r0, r1);
    }
    const char *extend = systemz_extend_mnemonic(emit, 8, false);
    if (extend) {
        systemz_op(emit, extend, "%s,%s", dst, r0);
        return;
    }
    systemz_op(emit, "LR", "%s,%s", dst, r0);
    systemz_emit_integer_normalize(emit, dst, 8, false);
}

/* The high half in R0 of the other signedness than the pair's product (a
 * signed word's MR, an unsigned doubleword's MLGR), corrected by each factor
 * where the other is negative: unsigned high = signed high + (a < 0 ? b : 0)
 * + (b < 0 ? a : 0) modulo 2^bits, and the signed one the unsigned minus the
 * same terms; R1 is free after the multiply.  A constant sign leaves the
 * whole factor or nothing. */
static void systemz_emit_high_correction(systemz_emit_t *emit, anvil_mir_vreg_t a, anvil_mir_vreg_t b, unsigned bits, bool to_unsigned)
{
    bool wide = bits == 64;
    const char *fold = to_unsigned ? (wide ? "ALGR" : "ALR") : (wide ? "SLGR" : "SLR");
    anvil_mir_vreg_t factors[2][2] = {{a, b}, {b, a}};
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1);
    for (size_t term = 0; term < 2; term++) {
        const char *sign = systemz_vreg_reg_name(emit, factors[term][0]), *other = systemz_vreg_reg_name(emit, factors[term][1]);
        int64_t value;
        if (anvil_mir_isel_constant(&emit->isel, factors[term][0], &value)) {
            if (wide ? value < 0 : (int32_t)value < 0)
                systemz_op(emit, fold, "%s,%s", r0, other);
            continue;
        }
        if (wide) {
            systemz_op(emit, "SRAG", "%s,%s,%u", r1, sign, bits - 1);
        } else {
            systemz_op(emit, "LR", "%s,%s", r1, sign);
            systemz_op(emit, "SRA", "%s,%u", r1, bits - 1);
        }
        systemz_op(emit, wide ? "NGR" : "NR", "%s,%s", r1, other);
        systemz_op(emit, fold, "%s,%s", r0, r1);
    }
}

/* BFP a * b + c (MAEBR/MADBR accumulate into their first operand, which
 * receives c; through F0 when the result shares a factor's register) and
 * square roots. */
static void systemz_emit_scalar_fp(systemz_emit_t *emit, const anvil_vector_isa_t *isa, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_mir_vreg_t a = anvil_mir_get_instr_use(emit->mir, index, 0);
    if (!systemz_use_ieee_fp(emit) || a == ANVIL_MIR_NO_VREG) {
        emit->code.failed = true;
        return;
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def);
    if (instr.ir_op == ANVIL_OP_FSQRT) {
        systemz_op(emit, isa->mnemonic, "%s,%s", dst, systemz_vreg_reg_name(emit, a));
        return;
    }
    anvil_mir_vreg_t b = anvil_mir_get_instr_use(emit->mir, index, 1), c = anvil_mir_get_instr_use(emit->mir, index, 2);
    if (b == ANVIL_MIR_NO_VREG || c == ANVIL_MIR_NO_VREG) {
        emit->code.failed = true;
        return;
    }
    int d = systemz_phys_reg(emit, instr.def);
    bool in_addend = d == systemz_phys_reg(emit, c);
    bool clash = !in_addend && (d == systemz_phys_reg(emit, a) || d == systemz_phys_reg(emit, b));
    const char *copy = isa->lane_bits == 32 ? "LER" : "LDR";
    const char *accumulator = clash ? systemz_fpr(emit, 0) : dst;
    if (!in_addend)
        systemz_op(emit, copy, "%s,%s", accumulator, systemz_vreg_reg_name(emit, c));
    systemz_op(emit, isa->mnemonic, "%s,%s,%s", accumulator, systemz_vreg_reg_name(emit, a), systemz_vreg_reg_name(emit, b));
    if (clash)
        systemz_op(emit, copy, "%s,%s", dst, systemz_fpr(emit, 0));
}

/* A SCALAR operation of the variant's table: LPR/LPGR; RLL/RLLG, the count
 * an immediate displacement or a base register (never R0, outside the
 * pools); the bit counts and byte swaps; a multiply's high half from the
 * R0/R1 pair (systemz_isa.c); BFP multiply-adds and square roots. */
static void systemz_emit_scalar(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    const anvil_vector_isa_t *isa = anvil_vector_isa_for_mir(table, count, emit->mir, index, &instr, emit->features);
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0), amount = anvil_mir_get_instr_use(emit->mir, index, 1);
    if (isa && instr.ir_op == ANVIL_OP_ABS && value != ANVIL_MIR_NO_VREG) {
        systemz_op(emit, isa->mnemonic, "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, value));
        return;
    }
    if (isa && (instr.ir_op == ANVIL_OP_FMA || instr.ir_op == ANVIL_OP_FSQRT)) {
        systemz_emit_scalar_fp(emit, isa, instr, index);
        return;
    }
    bool high = instr.ir_op == ANVIL_OP_UMULH || instr.ir_op == ANVIL_OP_SMULH;
    bool binary = high || instr.ir_op == ANVIL_OP_ROTL;
    if (!isa || value == ANVIL_MIR_NO_VREG || (binary && amount == ANVIL_MIR_NO_VREG)) {
        emit->code.failed = true;
        return;
    }
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *src = systemz_vreg_reg_name(emit, value);
    if (!binary) {
        systemz_emit_bit_operation(emit, isa, instr, dst, src);
        return;
    }
    if (high) {
        const char *copy = isa->lane_bits == 64 ? "LGR" : "LR", *other = systemz_vreg_reg_name(emit, amount);
        if (isa->form == SYSTEMZ_FORM_HIGH_DISTINCT) {
            systemz_op(emit, isa->mnemonic, "%s,%s,%s", systemz_temp(emit, 0), src, other);
        } else {
            systemz_op(emit, copy, "%s,%s", systemz_temp(emit, 1), src);
            systemz_op(emit, isa->mnemonic, "%s,%s", systemz_temp(emit, 0), other);
        }
        if (isa->form == SYSTEMZ_FORM_HIGH_PAIR_CORRECTED)
            systemz_emit_high_correction(emit, value, amount, isa->lane_bits, instr.ir_op == ANVIL_OP_UMULH);
        systemz_op(emit, copy, "%s,%s", dst, systemz_temp(emit, 0));
        return;
    }
    int64_t imm;
    if (systemz_rhs_immediate(emit, index, &instr, &imm)) {
        systemz_op(emit, isa->mnemonic, "%s,%s,%d", dst, src, (int)(imm & (instr.imm == 64 ? 63 : 31)));
        return;
    }
    if (systemz_phys_reg(emit, amount) == 0) {
        emit->code.failed = true;
        return;
    }
    systemz_op(emit, isa->mnemonic, "%s,%s,0(%s)", dst, src, systemz_vreg_reg_name(emit, amount));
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
            systemz_op(emit, systemz_form(form, systemz_operand_wide(emit, instr.def)), "%s,%llu", systemz_vreg_reg_name(emit, instr.def),
                       (unsigned long long)magnitude);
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
        systemz_emit_copy(emit, instr.def, u0);
        break;
    case ANVIL_MIR_OP_BITCAST:
        systemz_emit_image(emit, instr.def, u0);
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
        emit->desc->abi_ops->emit_incoming_arg(emit, instr, index);
        break;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        emit->desc->abi_ops->emit_call_stack_arg(emit, instr, index);
        break;
    case ANVIL_MIR_OP_CALL:
        emit->desc->abi_ops->emit_call(emit, instr, index);
        break;
    case ANVIL_MIR_OP_BR:
        if (!anvil_mir_layout_falls_into(&emit->layout, emit->block, instr.true_block))
            systemz_block_branch(emit, SYSTEMZ_CC_ANY, instr.true_block, NULL, NULL);
        break;
    case ANVIL_MIR_OP_BR_COND: {
        unsigned mask = emit->fused_mask;
        if (!emit->fused) {
            const char *cond = systemz_vreg_reg_name(emit, u0);
            systemz_op(emit, systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), "%s,%s", cond, cond);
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
            systemz_op(emit, systemz_load_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, instr.def), mem);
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
            systemz_op(emit, systemz_store_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, u0), mem);
            /* A far slot's address is added: the condition code changes. */
            if (!systemz_frame_slot_direct(emit, off))
                anvil_print_flags_reset(&emit->flags);
        }
        break;
    }
    case ANVIL_MIR_OP_DYN_ALLOCA:
        emit->desc->abi_ops->emit_dynamic_alloca(emit, instr, u0);
        break;
    case ANVIL_MIR_OP_STACK_SAVE:
    case ANVIL_MIR_OP_STACK_RESTORE:
        emit->desc->abi_ops->emit_stack_extent(emit, instr, instr.op == ANVIL_MIR_OP_STACK_SAVE ? instr.def : u0);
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
                systemz_op(emit, systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), "%s,%s", systemz_vreg_reg_name(emit, u0), systemz_vreg_reg_name(emit, u0));
            int dst = systemz_phys_reg(emit, instr.def);
            int64_t then_constant = 0, else_constant = 0;
            /* Arms taken as immediates (systemz_takes_immediate). */
            bool constant_then = anvil_mir_isel_unheld_constant(&emit->isel, u1, &then_constant);
            bool constant_else = anvil_mir_isel_unheld_constant(&emit->isel, u2, &else_constant);
            if (constant_else && !constant_then) {
                if (dst != systemz_phys_reg(emit, u1))
                    systemz_emit_copy(emit, instr.def, u1);
                systemz_op(emit, load_immediate, "%s,%lld,%u", systemz_vreg_reg_name(emit, instr.def), (long long)else_constant, SYSTEMZ_CC_ANY ^ mask);
                break;
            }
            if (constant_then) {
                /* LHI, LGHI and copies keep the condition code. */
                if (constant_else)
                    systemz_emit_load_imm(emit, dst, else_constant);
                else if (dst != systemz_phys_reg(emit, u2))
                    systemz_emit_copy(emit, instr.def, u2);
                systemz_op(emit, load_immediate, "%s,%lld,%u", systemz_vreg_reg_name(emit, instr.def), (long long)then_constant, mask);
                break;
            }
            if (dst == systemz_phys_reg(emit, u1)) {
                systemz_op(emit, load, "%s,%s,%u", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, u2), SYSTEMZ_CC_ANY ^ mask);
                break;
            }
            if (dst != systemz_phys_reg(emit, u2))
                systemz_emit_copy(emit, instr.def, u2);
            systemz_op(emit, load, "%s,%s,%u", systemz_vreg_reg_name(emit, instr.def), systemz_vreg_reg_name(emit, u1), mask);
            break;
        }
        char end_label[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_local_label(emit, end_label, sizeof(end_label), "SEL_E_%u", emit->label_counter++);
        /* Test the condition at its width (no copy needed: LTR leaves it). */
        if (!fused)
            systemz_op(emit, systemz_form(SYSTEMZ_TEST, systemz_operand_wide(emit, u0)), "%s,%s", systemz_vreg_reg_name(emit, u0), systemz_vreg_reg_name(emit, u0));
        /* One branch around one copy (copies keep the condition code): the
         * destination already holding `then` takes `else` where the
         * condition fails; otherwise it takes `else` first and `then`
         * where the condition holds. */
        int dst = systemz_phys_reg(emit, instr.def);
        bool keep_then = dst == systemz_phys_reg(emit, u1) && dst != systemz_phys_reg(emit, u2);
        if (!keep_then && dst != systemz_phys_reg(emit, u2))
            systemz_emit_copy(emit, instr.def, u2);
        systemz_branch(emit, keep_then ? mask : SYSTEMZ_CC_ANY ^ mask, end_label);
        systemz_emit_copy(emit, instr.def, keep_then ? u2 : u1);
        systemz_label(emit, end_label);
        break;
    }
    case ANVIL_MIR_OP_KEEPALIVE:
        break;
    case ANVIL_MIR_OP_CALL_RESULT:
        /* The low word of a pair result, right after its call. */
        systemz_op(emit, "LR", "%s,%s", systemz_vreg_reg_name(emit, instr.def), systemz_gpr(emit, emit->desc->abi_ops->pair_low_gpr));
        break;
    case ANVIL_MIR_OP_VA_START:
        if (emit->desc->abi_ops->emit_va_start)
            emit->desc->abi_ops->emit_va_start(emit, instr);
        else
            emit->code.failed = true;
        break;
    case ANVIL_MIR_OP_INVALID:
    case ANVIL_MIR_OP_SCALAR:
        systemz_emit_scalar(emit, instr, index);
        break;
    case ANVIL_MIR_OP_DECIMAL:
        systemz_emit_decimal(emit, instr, index);
        break;
    case ANVIL_MIR_OP_VECTOR:
        systemz_emit_vector(emit, instr, index);
        break;
    case ANVIL_MIR_OP_ATOMIC:
        systemz_emit_atomic(emit, instr, index);
        break;
    }
}

/* The literal base: R12 (the descriptor's base_reg).  With relative
 * branches (IMMREL) nothing else is base-addressed, so it points at the
 * pool itself (`<prefix>LIT`) and the function may be as long as relative
 * branches reach; without them code and literals share one 4 KB base at
 * the entry point, or past that reach (far_branches) the base addresses
 * the pool alone, loaded from an address constant after BAL (R15 being
 * the entry address). */
void systemz_emit_establish_base(systemz_emit_t *emit)
{
    const char *base = systemz_gpr(emit, emit->desc->base_reg), *index = systemz_no_index(emit);
    char pool[SYSTEMZ_INTERNAL_LABEL_CAP], skip[SYSTEMZ_INTERNAL_LABEL_CAP];
    systemz_local_label(emit, pool, sizeof(pool), "LIT");
    if (!(emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && !emit->far_branches) {
        systemz_op(emit, systemz_register_form(emit, SYSTEMZ_COPY), "%s,%s", base, systemz_gpr(emit, SYSTEMZ_FAR_BRANCH_REG));
        emit->syntax->base_register(emit, emit->func_label, emit->desc->base_reg);
        return;
    }
    if (systemz_zarch_mode(emit) && (emit->features & ANVIL_FEATURE_ZARCH_IMMREL)) {
        systemz_op(emit, "LARL", "%s,%s", base, pool);
    } else if (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) {
        /* BRAS leaves the address of the (unaligned) constant in R12. */
        systemz_local_label(emit, skip, sizeof(skip), "LB");
        systemz_op(emit, "BRAS", "%s,%s", base, skip);
        systemz_address_word(emit, pool);
        systemz_label(emit, skip);
        systemz_op(emit, "L", "%s,0(%s%s)", base, index, base);
    } else {
        /* BAL leaves the constant's address and branches past it, both
         * from the entry address. */
        size_t past = emit->code_bytes + systemz_instruction_bytes("BAL") + emit->desc->ptr_size;
        systemz_op(emit, "BAL", "%s,%zu(%s%s)", base, past, index, systemz_gpr(emit, SYSTEMZ_FAR_BRANCH_REG));
        systemz_address_word(emit, pool);
        systemz_op(emit, "L", "%s,0(%s%s)", base, index, base);
    }
    emit->syntax->base_register(emit, pool, emit->desc->base_reg);
}

static bool hlasm_local_prefix(char *dest, size_t len, const char *function_label, const char *source_name)
{
    (void)source_name;
    int written = snprintf(dest, len, "%s#", function_label);
    return written >= 0 && (size_t)written < len;
}

static void hlasm_instruction(anvil_strbuf_t *out, const char *mnemonic, const char *operands)
{
    if (operands[0])
        anvil_strbuf_appendf(out, "         %-5s %s\n", mnemonic, operands);
    else
        anvil_strbuf_appendf(out, "         %s\n", mnemonic);
}

/* Assembler XF knows the S/370 rounding of a long value to short by its
 * first name, LRER, which HLASM also spells LEDR. */
static void xf_instruction(anvil_strbuf_t *out, const char *mnemonic, const char *operands)
{
    hlasm_instruction(out, strcmp(mnemonic, "LEDR") == 0 ? "LRER" : mnemonic, operands);
}

static void hlasm_label(anvil_strbuf_t *out, const char *label, const char *remark)
{
    size_t start = out->len;
    anvil_strbuf_appendf(out, "%-8s DS    0H", label);
    systemz_hlasm_remark(out, start, remark);
}

static bool hlasm_literal_operand(const systemz_emit_t *emit, size_t index, char *dest, size_t len)
{
    return systemz_hlasm_literal_text(&emit->literals[index], dest, len);
}

/* Assembler XF takes an F or H constant within its signed range alone: an
 * integer past it is spelled as the signed value of the same bits. */
static bool xf_literal_operand(const systemz_emit_t *emit, size_t index, char *dest, size_t len)
{
    systemz_literal_t literal = emit->literals[index];
    if (literal.kind == SYSTEMZ_LITERAL_INTEGER && literal.bytes < sizeof(literal.value))
        literal.value = anvil_opt_sign_extend(literal.value, literal.bytes * 8);
    return systemz_hlasm_literal_text(&literal, dest, len);
}

static void hlasm_base_register(systemz_emit_t *emit, const char *label, int reg)
{
    anvil_strbuf_appendf(&emit->code, "         USING %s,%s\n", label, systemz_gpr(emit, reg));
}

static void hlasm_address_constant(systemz_emit_t *emit, const char *label)
{
    anvil_strbuf_appendf(&emit->code, "         DC    AL%u(%s)\n", (unsigned)emit->desc->ptr_size, label);
}

static void hlasm_function_begin(systemz_emit_t *emit)
{
    /* The module's control section, equates and bindings come from
     * emit_module_begin. */
    anvil_strbuf_appendf(&emit->code, "*        FUNCTION %s (%s)\n", emit->func_label, emit->desc->name);
    systemz_label(emit, emit->func_label);
}

/* The string literals after the pool: halfword-aligned for LARL. */
static void hlasm_string_literals(systemz_emit_t *emit)
{
    enum { HLASM_DC_BYTES = 24 };
    for (size_t i = 0; i < anvil_mir_num_string_literals(emit->mir); i++) {
        anvil_mir_string_literal_info_t info;
        if (!anvil_mir_get_string_literal_info(emit->mir, i, &info))
            continue;
        char upper[SYSTEMZ_SYMBOL_CAP];
        if (!systemz_emit_symbol_name(emit, upper, sizeof(upper), info.label)) {
            emit->code.failed = true;
            return;
        }
        anvil_strbuf_append(&emit->code, "         DS    0H\n");
        const unsigned char *bytes = (const unsigned char *)(info.value ? info.value : "");
        size_t length = strlen((const char *)bytes) + 1;
        for (size_t offset = 0; offset < length; offset += HLASM_DC_BYTES) {
            size_t chunk = length - offset < HLASM_DC_BYTES ? length - offset : HLASM_DC_BYTES;
            anvil_strbuf_appendf(&emit->code, "%-8s DC    X'", offset ? "" : upper);
            for (size_t b = 0; b < chunk; b++)
                anvil_strbuf_appendf(&emit->code, "%02X", bytes[offset + b]);
            anvil_strbuf_append(&emit->code, "'\n");
        }
    }
}

/* HLASM lays the literals out at LTORG, grouped by size as
 * systemz_literal_order orders them; the pool's label is the base's when
 * R12 addresses the pool alone.  The frame's size follows as an equate. */
static void hlasm_function_end(systemz_emit_t *emit)
{
    char label[SYSTEMZ_INTERNAL_LABEL_CAP];
    size_t start = emit->code.len;
    if ((emit->features & ANVIL_FEATURE_ZARCH_IMMREL) || emit->far_branches) {
        systemz_local_label(emit, label, sizeof(label), "LIT");
        anvil_strbuf_appendf(&emit->code, "%s LTORG", label);
        systemz_hlasm_remark(&emit->code, start, systemz_local_label_text(emit, label));
    } else {
        anvil_strbuf_append(&emit->code, "         LTORG\n");
    }
    hlasm_string_literals(emit);
    systemz_local_label(emit, label, sizeof(label), "DYN");
    start = emit->code.len;
    anvil_strbuf_appendf(&emit->code, "%s EQU   %d", label, emit->frame_size);
    systemz_hlasm_remark(&emit->code, start, systemz_local_label_text(emit, label));
}

/* HLASM's statements; Assembler XF reads the same with every symbol of at
 * most 8 characters. */
#define SYSTEMZ_HLASM_STATEMENTS \
    .gpr_names = {"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"}, \
    .fpr_names = {"F0", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "F13", "F14", "F15"}, \
    .vr_names = {"V0",  "V1",  "V2",  "V3",  "V4",  "V5",  "V6",  "V7",  "V8",  "V9",  "V10", "V11", "V12", "V13", "V14", "V15", \
    "V16", "V17", "V18", "V19", "V20", "V21", "V22", "V23", "V24", "V25", "V26", "V27", "V28", "V29", "V30", "V31"}, \
    .no_index = ",", \
    .lowercase_mnemonics = false, \
    .long_branch_prefix = "JL", \
    .long_branch = "JLU", \
    .local_prefix = hlasm_local_prefix, \
    .label = hlasm_label, \
    .base_register = hlasm_base_register, \
    .address_constant = hlasm_address_constant, \
    .function_begin = hlasm_function_begin, \
    .function_end = hlasm_function_end

const systemz_syntax_t systemz_hlasm_syntax = {SYSTEMZ_HLASM_STATEMENTS, .instruction = hlasm_instruction, .literal_operand = hlasm_literal_operand};

const systemz_syntax_t systemz_xf_syntax = {SYSTEMZ_HLASM_STATEMENTS, .instruction = xf_instruction, .literal_operand = xf_literal_operand,
                                            .short_local_labels = true};

/* The state one printing of the body sets, cleared for another. */
static void systemz_pass_reset(systemz_emit_t *emit)
{
    anvil_strbuf_destroy(&emit->code);
    anvil_strbuf_init(&emit->code);
    systemz_literals_clear(emit);
    emit->code_bytes = 0;
    emit->clobbered_gprs = 0;
    emit->label_counter = 0;
    systemz_local_labels_clear(emit);
    emit->ret_low_word = ANVIL_MIR_NO_VREG;
    emit->fused = false;
    emit->fused_compare = NULL;
    emit->counter_branch = NULL;
    anvil_dwarf_rewind(emit->mir, emit->debug_mark);
    emit->rotate_target = emit->rotate_skip = emit->extension_skip = emit->load_target = emit->widen_target = emit->tm_at = emit->fp_bound_at = SIZE_MAX;
    emit->insert.insert = emit->complement_at = emit->widening_at = SIZE_MAX;
    emit->load_compare_op = NULL;
    anvil_mir_isel_carry_state_init(&emit->carry);
    anvil_print_flags_reset(&emit->flags);
    anvil_branch_reach_destroy(&emit->reach);
    anvil_branch_reach_init(&emit->reach);
}

/* One printing of the function under the facts assumed so far. */
static bool systemz_print_function(systemz_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    systemz_pass_reset(emit);
    emit->syntax->function_begin(emit);
    anvil_dwarf_lines_begin(&emit->lines, &emit->code, emit->desc->asm_ops->format, mir);
    emit->desc->abi_ops->emit_prologue(emit);
    for (size_t b = 0; b < anvil_mir_num_blocks(mir) && !emit->code.failed; b++) {
        if (emit->layout.skip[b])
            continue;  /* prints only a jump: branches go where it leads */
        /* The entry block's label follows the prologue: a loop may lead
         * back to it. */
        char label[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_block_label(emit, (anvil_mir_block_t)b, label, sizeof(label));
        anvil_branch_reach_add_counted_label(&emit->reach, (anvil_mir_block_t)b, emit->code.len, emit->code_bytes);
        systemz_label(emit, label);
        emit->block = (anvil_mir_block_t)b;
        /* A block may be entered from elsewhere: the condition code tells
         * nothing yet. */
        anvil_print_flags_reset(&emit->flags);
        anvil_dwarf_lines_block(&emit->lines, &emit->code, false);
        for (size_t instr_index = 0; instr_index < anvil_mir_num_instrs(mir) && !emit->code.failed; instr_index++) {
            anvil_mir_instr_info_t instr;
            if (!anvil_mir_get_instr_info(mir, instr_index, &instr))
                return false;
            if (instr.block != (anvil_mir_block_t)b)
                continue;
            anvil_dwarf_lines_instr(&emit->lines, &emit->code, instr_index);
            size_t printed = emit->code.len;
            systemz_emit_instr(emit, instr, instr_index);
            anvil_print_flags_after(&emit->flags, mir, instr_index, &instr, emit->code.len != printed, systemz_keeps_flags, emit);
            anvil_dwarf_lines_instr_done(&emit->lines, &emit->code);
        }
    }
    if (!emit->code.failed && !anvil_branch_reach_apply(&emit->reach, &emit->code, 0))
        emit->code.failed = true;
    /* A far form through R15 loads its target from an address constant. */
    for (size_t site = 0; !systemz_far_branch_long(emit) && site < emit->reach.num_sites && !emit->code.failed; site++) {
        anvil_mir_block_t target;
        if (!anvil_branch_reach_replaced(&emit->reach, site, &target))
            continue;
        char label[SYSTEMZ_INTERNAL_LABEL_CAP];
        systemz_block_label(emit, target, label, sizeof(label));
        (void)systemz_literal(emit, SYSTEMZ_LITERAL_ADDRESS, (unsigned)emit->desc->ptr_size, 0, label);
    }
    if (!emit->code.failed)
        emit->syntax->function_end(emit);
    return !emit->code.failed;
}

/* A pass that changes an assumption prints the function again; each only
 * grows (registers saved, the pool's base, far branches), so a few
 * settle. */
enum { SYSTEMZ_MAX_PASSES = 4 };

/* Base-displacement reach (one base register). */
enum { SYSTEMZ_BASE_REACH = SYSTEMZ_SHORT_DISP_MAX + 1 };

/* Whether the function's layout holds: the pool within its base's reach
 * (with the code, from the entry, under a based function).  A based
 * function past the base's 4 KB turns to far branches for another pass;
 * relative branches were relaxed one by one as the pass printed them. */
static bool systemz_layout_fits(systemz_emit_t *emit, const char **error)
{
    size_t pool = systemz_literal_pool_bytes(emit);
    size_t code = (emit->code_bytes + SYSTEMZ_POOL_ALIGN - 1) & ~(size_t)(SYSTEMZ_POOL_ALIGN - 1);
    if (pool > SYSTEMZ_BASE_REACH) {
        *error = "SystemZ function's literal pool is past one base register's 4 KB reach";
        return false;
    }
    if (!emit->far_branches && !systemz_relaxes(emit) && code + pool > SYSTEMZ_BASE_REACH)
        emit->far_branches = true;
    return true;
}

bool systemz_emit_mir(anvil_ctx_t *ctx, const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_fp_format_t fp_format,
                      anvil_cpu_features_t features, const anvil_module_t *module, unsigned ordinal, char **output, size_t *len)
{
    const anvil_mainframe_target_desc_t *desc = anvil_mainframe_get_target_desc(variant);
    if (!desc || !mir || !output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;
    if (!anvil_mainframe_verify_mir_legal(mir, variant, NULL, 0) || !systemz_features_suffice(desc, features))
        return false;

    systemz_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.ctx = ctx;
    emit.syntax = desc->asm_ops->spelling;
    emit.desc = desc;
    emit.mir = mir;
    emit.fp_format = fp_format;
    emit.features = features;
    emit.ordinal = ordinal;
    emit.module = module;
    anvil_strbuf_init(&emit.code);
    const char *mir_name = anvil_mir_func_name(mir);
    const char *error = NULL;
    bool ok = systemz_emit_symbol_name(&emit, emit.func_label, sizeof(emit.func_label), mir_name ? mir_name : "") &&
              emit.syntax->local_prefix(emit.local_prefix, sizeof(emit.local_prefix), emit.func_label, mir_name && mir_name[0] ? mir_name : "anon");
    size_t num_instrs = anvil_mir_num_instrs(mir);
    emit.counter_roles = ok ? anvil_ctx_malloc(ctx, num_instrs ? num_instrs : 1) : NULL;
    ok = emit.counter_roles && anvil_mir_isel_facts_build(&emit.isel, mir, systemz_takes_immediate, systemz_takes_symbol, systemz_load_zero_extends, &emit) &&
         desc->abi_ops->prepare_frame(&emit) &&
         anvil_mir_counter_loops(mir, &emit.isel, false, true, 0, SYSTEMZ_NARROWEST_COUNTER, emit.counter_roles) && anvil_mir_layout_build(&emit.layout, mir);
    bool settled = false;
    emit.debug_mark = anvil_dwarf_mark(mir);
    for (unsigned pass = 0; ok && !settled && pass < SYSTEMZ_MAX_PASSES; pass++) {
        bool far = emit.far_branches;
        ok = systemz_print_function(&emit) && systemz_layout_fits(&emit, &error);
        settled = ok && far == emit.far_branches && (!desc->abi_ops->settle || desc->abi_ops->settle(&emit));
    }
    if (ok && !settled)
        error = "SystemZ function's prologue did not settle";

    anvil_mir_isel_facts_destroy(&emit.isel);
    anvil_mir_layout_destroy(&emit.layout);
    anvil_branch_reach_destroy(&emit.reach);
    systemz_literals_clear(&emit);
    free(emit.literals);
    free(emit.counter_roles);
    free(emit.frame_offsets);
    free(emit.spill_offsets);
    free(emit.call_arg_value_offsets);
    free(emit.call_arg_is_last);
    free(emit.call_arg_counts);
    systemz_local_labels_clear(&emit);
    free(emit.local_labels);
    free(emit.local_label_slots);
    if (!ok || !settled || emit.code.failed) {
        if (error && ctx)
            anvil_set_error(ctx, ANVIL_ERR_CODEGEN, "%s: %s", error, mir_name ? mir_name : "");
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    if (desc->asm_ops->format)
        return anvil_obj_finish_text(NULL, mir, &emit.code, desc->asm_ops->format, false, output, len) == ANVIL_OK;
    *output = anvil_strbuf_detach(&emit.code, len);
    return *output != NULL;
}
