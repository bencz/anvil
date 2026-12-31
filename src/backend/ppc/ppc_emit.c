#include "ppc_internal.h"
#include "../common/asm_addend.h"
#include "../common/parallel_move.h"
#include "../common/gnu_data.h"

const char *const ppc_gpr_names[PPC_NUM_REGISTERS] = {
    "%r0", "%r1", "%r2", "%r3", "%r4", "%r5", "%r6", "%r7",
    "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15",
    "%r16", "%r17", "%r18", "%r19", "%r20", "%r21", "%r22", "%r23",
    "%r24", "%r25", "%r26", "%r27", "%r28", "%r29", "%r30", "%r31"
};

const char *const ppc_fpr_names[PPC_NUM_REGISTERS] = {
    "%f0", "%f1", "%f2", "%f3", "%f4", "%f5", "%f6", "%f7",
    "%f8", "%f9", "%f10", "%f11", "%f12", "%f13", "%f14", "%f15",
    "%f16", "%f17", "%f18", "%f19", "%f20", "%f21", "%f22", "%f23",
    "%f24", "%f25", "%f26", "%f27", "%f28", "%f29", "%f30", "%f31"
};

/* The 64 VSX registers: vs0-vs31 widen the FPRs, vs32-vs63 are the
 * AltiVec registers v0-v31 (the vector register class). */
static const char *const ppc_vsr_names[2 * PPC_NUM_REGISTERS] = {
    "%vs0", "%vs1", "%vs2", "%vs3", "%vs4", "%vs5", "%vs6", "%vs7",
    "%vs8", "%vs9", "%vs10", "%vs11", "%vs12", "%vs13", "%vs14", "%vs15",
    "%vs16", "%vs17", "%vs18", "%vs19", "%vs20", "%vs21", "%vs22", "%vs23",
    "%vs24", "%vs25", "%vs26", "%vs27", "%vs28", "%vs29", "%vs30", "%vs31",
    "%vs32", "%vs33", "%vs34", "%vs35", "%vs36", "%vs37", "%vs38", "%vs39",
    "%vs40", "%vs41", "%vs42", "%vs43", "%vs44", "%vs45", "%vs46", "%vs47",
    "%vs48", "%vs49", "%vs50", "%vs51", "%vs52", "%vs53", "%vs54", "%vs55",
    "%vs56", "%vs57", "%vs58", "%vs59", "%vs60", "%vs61", "%vs62", "%vs63"
};
static const char *const ppc_vr_names[PPC_NUM_REGISTERS] = {
    "%v0", "%v1", "%v2", "%v3", "%v4", "%v5", "%v6", "%v7",
    "%v8", "%v9", "%v10", "%v11", "%v12", "%v13", "%v14", "%v15",
    "%v16", "%v17", "%v18", "%v19", "%v20", "%v21", "%v22", "%v23",
    "%v24", "%v25", "%v26", "%v27", "%v28", "%v29", "%v30", "%v31"
};

const char *ppc_vector_vsr(int vr)
{
    return ppc_vsr_names[PPC_NUM_REGISTERS + vr];
}

const char *ppc_vector_vr(int vr)
{
    return ppc_vr_names[vr];
}

const char *ppc_fpr_vsr(int fpr)
{
    return ppc_vsr_names[fpr];
}

/* The general-register forms of one operation on a word and on a
 * doubleword. */
typedef enum {
    PPC_STORE,
    PPC_LOAD,
    PPC_STORE_UPDATE,
    PPC_STORE_UPDATE_INDEXED,
    PPC_MUL,
    PPC_DIV,
    PPC_DIV_UNSIGNED,
    PPC_MOD,
    PPC_MOD_UNSIGNED,
    PPC_SHL,
    PPC_SHR,
    PPC_SAR,
    PPC_SHL_IMMEDIATE,
    PPC_SHR_IMMEDIATE,
    PPC_SAR_IMMEDIATE,
    PPC_COMPARE,
    PPC_COMPARE_LOGICAL,
    PPC_LOAD_RESERVE,
    PPC_STORE_CONDITIONAL,
    PPC_TO_INTEGER,
    PPC_TO_UNSIGNED,
    PPC_FORM_COUNT
} ppc_form_t;

static const char *const ppc_forms[PPC_FORM_COUNT][2] = {
    [PPC_STORE] = {"stw", "std"},
    [PPC_LOAD] = {"lwz", "ld"},
    [PPC_STORE_UPDATE] = {"stwu", "stdu"},
    [PPC_STORE_UPDATE_INDEXED] = {"stwux", "stdux"},
    [PPC_MUL] = {"mullw", "mulld"},
    [PPC_DIV] = {"divw", "divd"},
    [PPC_DIV_UNSIGNED] = {"divwu", "divdu"},
    [PPC_MOD] = {"modsw", "modsd"},
    [PPC_MOD_UNSIGNED] = {"moduw", "modud"},
    [PPC_SHL] = {"slw", "sld"},
    [PPC_SHR] = {"srw", "srd"},
    [PPC_SAR] = {"sraw", "srad"},
    [PPC_SHL_IMMEDIATE] = {"slwi", "sldi"},
    [PPC_SHR_IMMEDIATE] = {"srwi", "srdi"},
    [PPC_SAR_IMMEDIATE] = {"srawi", "sradi"},
    [PPC_COMPARE] = {"cmpw", "cmpd"},
    [PPC_COMPARE_LOGICAL] = {"cmplw", "cmpld"},
    [PPC_LOAD_RESERVE] = {"lwarx", "ldarx"},
    [PPC_STORE_CONDITIONAL] = {"stwcx.", "stdcx."},
    [PPC_TO_INTEGER] = {"fctiwz", "fctidz"},
    [PPC_TO_UNSIGNED] = {"fctiwuz", "fctiduz"},
};

static const char *ppc_form(ppc_form_t form, bool wide)
{
    return ppc_forms[form][wide];
}

static bool ppc_is_64(const ppc_mir_emit_t *emit)
{
    return emit->desc->word_size == 8;
}

/* The form for the variant's whole general register. */
static const char *ppc_register_form(const ppc_mir_emit_t *emit, ppc_form_t form)
{
    return ppc_form(form, ppc_is_64(emit));
}

static const anvil_mir_vreg_info_t *ppc_vreg_info_checked(ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    if (!info)
        emit->failed = true;
    return info;
}

const anvil_regalloc_assignment_t *ppc_assignment_checked(ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, vreg);
    if (!assignment || assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= PPC_NUM_REGISTERS) {
        emit->failed = true;
        return NULL;
    }
    return assignment;
}

static const char *ppc_reg_name(ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = ppc_vreg_info_checked(emit, vreg);
    const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, vreg);
    if (!info || !assignment)
        return "?";
    if (info->reg_class == ANVIL_MIR_REG_VECTOR)
        return ppc_vector_vsr(assignment->phys_reg);
    if (info->reg_class == ANVIL_MIR_REG_FPR)
        return ppc_fpr_names[assignment->phys_reg];
    return ppc_gpr_names[assignment->phys_reg];
}

/* ISA 3.1 prefixed instructions: 8 bytes, a 34-bit signed immediate or
 * displacement.  The assembler keeps each within a 64-byte block (GNU as
 * and LLVM pad with a nop and raise the section's alignment to 64). */
static bool ppc_prefixed(const ppc_mir_emit_t *emit)
{
    return (emit->features & ANVIL_FEATURE_PPC_PREFIXED) != 0;
}

/* D-form instructions with a prefixed twin ('p' before the mnemonic). */
static const char *const ppc_prefixable[] = {"li", "la", "addi", "lbz", "lhz", "lha", "lwz", "lwa", "ld", "stb", "sth", "stw", "std", "lfs", "lfd", "stfs", "stfd"};
/* Prefixed instructions without one. */
static const char *const ppc_prefixed_only[] = {"xxspltidp", "xxsplti32dx"};

static bool ppc_in_list(const char *const *list, size_t count, const char *name, size_t length)
{
    for (size_t i = 0; i < count; i++)
        if (strlen(list[i]) == length && strncmp(list[i], name, length) == 0)
            return true;
    return false;
}

static bool ppc_has_prefixed_form(const char *op)
{
    return ppc_in_list(ppc_prefixable, sizeof(ppc_prefixable) / sizeof(ppc_prefixable[0]), op, strlen(op));
}

/* anvil_branch_reach_t.instruction_bytes: a prefixed instruction is two
 * words, after a nop when it would cross a 64-byte boundary. */
static size_t ppc_instruction_bytes(const char *line, size_t length, unsigned width)
{
    size_t mnemonic = 1;
    while (mnemonic < length && line[mnemonic] != ' ' && line[mnemonic] != '\t')
        mnemonic++;
    const char *name = line + 1;
    size_t name_length = mnemonic - 1;
    bool prefixed = ppc_in_list(ppc_prefixed_only, sizeof(ppc_prefixed_only) / sizeof(ppc_prefixed_only[0]), name, name_length) ||
                    (name_length > 1 && name[0] == 'p' && ppc_in_list(ppc_prefixable, sizeof(ppc_prefixable) / sizeof(ppc_prefixable[0]), name + 1, name_length - 1));
    return prefixed ? (size_t)PPC_PREFIXED_MOST_BYTES : width;
}

/* li/lis/ori/oris/sldi/clrldi building `imm` in register `r`, a doubleword when
 * `word64`: printed into `out` unless NULL; returns how many. */
static int ppc_load_imm_classic(anvil_strbuf_t *out, const char *r, int64_t imm, bool word64)
{
    if (ppc_simm16(imm)) {
        if (out)
            anvil_strbuf_appendf(out, "\tli %s, %lld\n", r, (long long)imm);
        return 1;
    }
    /* A word from 0xffff8000 to 0xffffffff zero-extended: li of its signed
     * value and a clear of the upper word. */
    int64_t word = anvil_opt_sign_extend((uint64_t)imm, 32);
    if (word64 && imm > INT32_MAX && imm <= (int64_t)UINT32_MAX && ppc_simm16(word)) {
        if (out)
            anvil_strbuf_appendf(out, "\tli %s, %lld\n\tclrldi %s, %s, 32\n", r, (long long)word, r, r);
        return 2;
    }
    if (!word64 || anvil_mir_isel_fits_int32(imm)) {
        uint32_t raw = (uint32_t)imm;
        uint32_t hi = (raw >> 16) & 0xffffu;
        uint32_t lo = raw & 0xffffu;
        if (out)
            anvil_strbuf_appendf(out, "\tlis %s, %u\n", r, hi);
        if (lo && out)
            anvil_strbuf_appendf(out, "\tori %s, %s, %u\n", r, r, lo);
        return 1 + (lo != 0);
    }

    /* The high word first (li when it fits 16 signed bits, nothing when
     * zero: li 0 and oris, which does not extend a sign), then the low
     * one's halves. */
    uint64_t raw = (uint64_t)imm;
    int32_t high = (int32_t)(raw >> 32);
    uint16_t c2 = (uint16_t)((raw >> 16) & 0xffffu);
    uint16_t c3 = (uint16_t)(raw & 0xffffu);
    int count = 0;
    if (ppc_simm16(high)) {
        if (out)
            anvil_strbuf_appendf(out, "\tli %s, %d\n", r, (int)high);
        count++;
    } else {
        if (out)
            anvil_strbuf_appendf(out, "\tlis %s, %u\n", r, (unsigned)(((uint32_t)high >> 16) & 0xffffu));
        count++;
        if ((uint32_t)high & 0xffffu) {
            if (out)
                anvil_strbuf_appendf(out, "\tori %s, %s, %u\n", r, r, (unsigned)((uint32_t)high & 0xffffu));
            count++;
        }
    }
    if (high != 0) {
        if (out)
            anvil_strbuf_appendf(out, "\tsldi %s, %s, 32\n", r, r);
        count++;
    }
    if (c2 != 0) {
        if (out)
            anvil_strbuf_appendf(out, "\toris %s, %s, %u\n", r, r, (unsigned)c2);
        count++;
    }
    if (c3 != 0) {
        if (out)
            anvil_strbuf_appendf(out, "\tori %s, %s, %u\n", r, r, (unsigned)c3);
        count++;
    }
    return count;
}

static void ppc_emit_load_imm(ppc_mir_emit_t *emit, int reg, int64_t imm)
{
    if (reg < 0 || reg >= PPC_NUM_REGISTERS) {
        emit->failed = true;
        return;
    }

    const char *r = ppc_gpr_names[reg];
    bool word64 = ppc_is_64(emit);
    if (!word64)
        imm = (int32_t)imm;
    int classic = ppc_load_imm_classic(NULL, r, imm, word64);
    /* pli: one instruction for 34 signed bits; beyond, the high word,
     * shifted, plus the low one (paddi reads r0 as zero). */
    if (ppc_prefixed(emit) && classic > 1) {
        if (ppc_simm34(imm)) {
            anvil_strbuf_appendf(&emit->code, "\tpli %s, %lld\n", r, (long long)imm);
            return;
        }
        uint32_t low = (uint32_t)imm;
        if (reg != PPC_SCRATCH_GPR && classic > 2 + (low != 0)) {
            anvil_strbuf_appendf(&emit->code, "\tpli %s, %d\n\tsldi %s, %s, 32\n", r, (int)(int32_t)((uint64_t)imm >> 32), r, r);
            if (low)
                anvil_strbuf_appendf(&emit->code, "\tpaddi %s, %s, %u\n", r, r, (unsigned)low);
            return;
        }
    }
    ppc_load_imm_classic(&emit->code, r, imm, word64);
}

static bool ppc_op_is_ds_form(const char *op)
{
    return strcmp(op, "ld") == 0 || strcmp(op, "std") == 0 || strcmp(op, "lwa") == 0;
}

/* Whether the D or DS form of `op` encodes a displacement known to be a
 * multiple of `known_multiple`: a displacement, or an address alignment (a
 * power of two, at least 1). */
static bool ppc_form_encodes_multiple(const char *op, uint64_t known_multiple)
{
    return !ppc_op_is_ds_form(op) || known_multiple % PPC_DS_MULTIPLE == 0;
}

/* VSX vector loads and stores have only the indexed form. */
static bool ppc_op_is_x_only(const char *op)
{
    return strncmp(op, "lxv", 3) == 0 || strncmp(op, "stxv", 4) == 0;
}

/* The X form (`op` with `suffix`) of an access at `base` + `offset`: `reg, 0, base`
 * (a first address register of r0 reads as zero), or with an offset the
 * offset in r0 as the second (r0 is never allocated, and as that operand it
 * is an ordinary register).  `base` must not be r0. */
static void ppc_emit_offset_xform(ppc_mir_emit_t *emit, const char *op, const char *suffix, const char *reg, const char *base, int64_t offset)
{
    if (offset == 0) {
        anvil_strbuf_appendf(&emit->code, "\t%s%s %s, 0, %s\n", op, suffix, reg, base);
        return;
    }
    /* A store cannot also take its data from r0 (a load may overwrite it). */
    const char *scratch = ppc_gpr_names[PPC_SCRATCH_GPR];
    if (strncmp(op, "st", 2) == 0 && strcmp(reg, scratch) == 0) {
        emit->failed = true;
        return;
    }
    ppc_emit_load_imm(emit, PPC_SCRATCH_GPR, offset);
    anvil_strbuf_appendf(&emit->code, "\t%s%s %s, %s, %s\n", op, suffix, reg, base, scratch);
}

/* `op reg, offset(base)`: D/DS form when the displacement fits, else the
 * prefixed form for 34 signed bits where the CPU has it, otherwise the
 * indexed form (ppc_emit_offset_xform). */
void ppc_emit_mem_access(ppc_mir_emit_t *emit, const char *op, const char *reg, const char *base, int64_t offset)
{
    if (!ppc_op_is_x_only(op) && ppc_simm16(offset) && ppc_form_encodes_multiple(op, (uint64_t)offset)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %lld(%s)\n", op, reg, (long long)offset, base);
        return;
    }
    /* ISA 3.1: 34 bits of displacement, any multiple of one. */
    if (ppc_prefixed(emit) && ppc_simm34(offset) && ppc_has_prefixed_form(op)) {
        anvil_strbuf_appendf(&emit->code, "\tp%s %s, %lld(%s)\n", op, reg, (long long)offset, base);
        return;
    }
    ppc_emit_offset_xform(emit, op, "x", reg, base, offset);
}

/* `to` = `from` + `value` in one instruction, when one takes it: addi
 * (16 bits), addis (a multiple of 2^16 within 32 bits), ISA 3.1's paddi
 * (34 bits).  `from` must not be r0, which addi and addis read as zero. */
static bool ppc_emit_add_single(ppc_mir_emit_t *emit, const char *to, const char *from, int64_t value)
{
    if (ppc_simm16(value))
        anvil_strbuf_appendf(&emit->code, "\taddi %s, %s, %lld\n", to, from, (long long)value);
    else if (ppc_shifted_simm16(value))
        anvil_strbuf_appendf(&emit->code, "\taddis %s, %s, %lld\n", to, from, (long long)(value / (INT64_C(1) << 16)));
    else if (ppc_prefixed(emit) && ppc_simm34(value))
        anvil_strbuf_appendf(&emit->code, "\tpaddi %s, %s, %lld\n", to, from, (long long)value);
    else
        return false;
    return true;
}

/* dst = base + offset in one instruction where ppc_emit_add_single finds
 * one (addi, addis, paddi); otherwise addis with the high half, adjusted
 * for the sign of the low half, then addi with the low half.  A 32-bit
 * target adds modulo 2^32, so every offset splits so; a 64-bit one when the
 * high half fits addis's signed field, and any other offset is built in r0
 * and added.  addi and addis read a base of r0 as zero, so neither register
 * may be r0. */
void ppc_emit_addi_large(ppc_mir_emit_t *emit, int dst, int base, int64_t offset)
{
    if (dst == PPC_SCRATCH_GPR || base == PPC_SCRATCH_GPR) {
        emit->failed = true;
        return;
    }
    const char *to = ppc_gpr_names[dst], *from = ppc_gpr_names[base];
    int64_t value = ppc_is_64(emit) ? offset : anvil_opt_sign_extend((uint64_t)offset, 32);
    if (ppc_emit_add_single(emit, to, from, value))
        return;

    int64_t low = anvil_opt_sign_extend((uint64_t)value, 16);
    /* (value - low) / 2^16, exact; computed modulo 2^64, which wraps only
     * for an offset far beyond addis's field. */
    int64_t high = anvil_opt_sign_extend(((uint64_t)value - (uint64_t)low) >> 16, 48);
    if (!ppc_is_64(emit))
        high = anvil_opt_sign_extend((uint64_t)high, 16);
    if (ppc_simm16(high)) {
        anvil_strbuf_appendf(&emit->code, "\taddis %s, %s, %lld\n", to, from, (long long)high);
        if (low != 0)
            anvil_strbuf_appendf(&emit->code, "\taddi %s, %s, %lld\n", to, to, (long long)low);
        return;
    }

    ppc_emit_load_imm(emit, PPC_SCRATCH_GPR, offset);
    anvil_strbuf_appendf(&emit->code, "\tadd %s, %s, %s\n", to, from, ppc_gpr_names[PPC_SCRATCH_GPR]);
}

/* Frame offsets count down from the caller's SP: r31 - offset, or
 * r1 + frame_size - offset without a frame pointer.  Returns the base
 * register and sets `*disp`. */
static int ppc_frame_offset_base(const ppc_mir_emit_t *emit, int64_t offset, int64_t *disp)
{
    *disp = emit->frame_pointer ? -offset : (int64_t)emit->frame_size - offset;
    return emit->frame_pointer ? PPC_FRAME_POINTER : PPC_STACK_POINTER;
}

/* anvil_dwarf_slot_location_fn: the slot as the accesses address it, once
 * the frame is set up (a general register's DWARF number is its own). */
static bool ppc_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset)
{
    const ppc_mir_emit_t *emit = printer;
    if (!emit->has_frame || emit->wrapped || slot < 0 || (size_t)slot >= emit->num_frame_slot_offsets)
        return false;
    *dwarf_register = (unsigned)ppc_frame_offset_base(emit, emit->frame_slot_offsets[slot], offset);
    return true;
}

static void ppc_emit_local_access(ppc_mir_emit_t *emit, const char *op, const char *reg, int offset)
{
    if (offset < 0) {
        emit->failed = true;
        return;
    }

    int64_t disp;
    int base = ppc_frame_offset_base(emit, offset, &disp);
    ppc_emit_mem_access(emit, op, reg, ppc_gpr_names[base], disp);
}

static void ppc_emit_sp_access(ppc_mir_emit_t *emit, const char *op, const char *reg, int offset)
{
    if (offset < 0) {
        emit->failed = true;
        return;
    }

    ppc_emit_mem_access(emit, op, reg, ppc_gpr_names[PPC_STACK_POINTER], offset);
}

static void ppc_emit_incoming_stack_access(ppc_mir_emit_t *emit, const char *op, const char *reg, int offset)
{
    if (offset < 0) {
        emit->failed = true;
        return;
    }

    if (emit->frame_pointer)
        ppc_emit_mem_access(emit, op, reg, ppc_gpr_names[PPC_FRAME_POINTER], offset);
    else
        ppc_emit_mem_access(emit, op, reg, ppc_gpr_names[PPC_STACK_POINTER], (int64_t)emit->frame_size + offset);
}

static const char *ppc_load_op(const anvil_ppc_target_desc_t *desc, anvil_mir_reg_class_t reg_class, int size, bool is_signed)
{
    if (reg_class == ANVIL_MIR_REG_VECTOR)
        return "lxvd2";
    if (reg_class == ANVIL_MIR_REG_FPR)
        return size <= 4 ? "lfs" : "lfd";
    if (is_signed) {
        switch (size) {
        case 1:
            return "lbz";
        case 2:
            return "lha";
        case 4:
            return desc->word_size == 8 ? "lwa" : "lwz";
        default:
            return "ld";
        }
    }
    switch (size) {
    case 1:
        return "lbz";
    case 2:
        return "lhz";
    case 4:
        return "lwz";
    default:
        return "ld";
    }
}

static const char *ppc_store_op(const anvil_ppc_target_desc_t *desc, anvil_mir_reg_class_t reg_class, int size)
{
    (void)desc;
    if (reg_class == ANVIL_MIR_REG_VECTOR)
        return "stxvd2";
    if (reg_class == ANVIL_MIR_REG_FPR)
        return size <= 4 ? "stfs" : "stfd";
    switch (size) {
    case 1:
        return "stb";
    case 2:
        return "sth";
    case 4:
        return "stw";
    default:
        return "std";
    }
}

static void ppc_emit_sign_extend_loaded_byte(ppc_mir_emit_t *emit, const anvil_mir_vreg_info_t *info, const char *reg, int size)
{
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR || !info->is_signed)
        return;
    if (size == 1) {
        anvil_strbuf_appendf(&emit->code, "\textsb %s, %s\n", reg, reg);
    }
}

anvil_cpu_features_t ppc_usable_features(const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features)
{
    return features & ~desc->abi_ops->unusable_features;
}

bool ppc_pc_relative(const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features)
{
    anvil_cpu_features_t needed = desc->abi_ops->pc_relative_features;
    return needed && (features & needed) == needed;
}

bool ppc_symbol_splits(const ppc_mir_emit_t *emit)
{
    const ppc_abi_ops_t *abi = emit->desc->abi_ops;
    return abi->symbol_high && (!abi->split_static_only || emit->reloc == ANVIL_RELOC_STATIC) && !ppc_pc_relative(emit->desc, emit->features);
}

/* `symbol` + `addend` followed by `suffix` (a relocation operator). */
void ppc_symbol_operand(ppc_mir_emit_t *emit, const char *symbol, int64_t addend, const char *suffix)
{
    char text[ANVIL_ASM_ADDEND_SIZE];
    anvil_strbuf_appendf(&emit->code, "%s%s%s", symbol, anvil_asm_addend(text, addend), suffix);
}

static void ppc_emit_symbol_high(ppc_mir_emit_t *emit, const char *dst, const char *symbol, int64_t addend)
{
    const ppc_abi_ops_t *abi = emit->desc->abi_ops;
    if (abi->symbol_high_base)
        anvil_strbuf_appendf(&emit->code, "\taddis %s, %s, ", dst, abi->symbol_high_base);
    else
        anvil_strbuf_appendf(&emit->code, "\tlis %s, ", dst);
    ppc_symbol_operand(emit, symbol, addend, abi->symbol_high);
    anvil_strbuf_append(&emit->code, "\n");
}

void ppc_emit_symbol_parts(ppc_mir_emit_t *emit, const char *dst, const char *symbol, int64_t addend)
{
    ppc_emit_symbol_high(emit, dst, symbol, addend);
    anvil_strbuf_appendf(&emit->code, "\taddi %s, %s, ", dst, dst);
    ppc_symbol_operand(emit, symbol, addend, emit->desc->abi_ops->symbol_low);
    anvil_strbuf_append(&emit->code, "\n");
}

/* An access that spells its symbol: `pop reg, S+disp@pcrel` where the
 * symbol's address is in place (ppc_takes_symbol), or `op reg,
 * S<low>(base)` based on the high part of its address
 * (anvil_mir_isel_low_part, which holds the displacement). */
static bool ppc_emit_symbol_access(ppc_mir_emit_t *emit, anvil_mir_vreg_t ptr, const char *op, const char *reg, const char *base, int64_t disp)
{
    const char *symbol;
    int64_t offset;
    if (!anvil_mir_isel_materialize(&emit->isel, ptr) && anvil_mir_isel_symbol(&emit->isel, ptr, &symbol, &offset)) {
        anvil_strbuf_appendf(&emit->code, "\tp%s %s, ", op, reg);
        ppc_symbol_operand(emit, symbol, offset + disp, "@pcrel\n");
        return true;
    }
    if (!anvil_mir_isel_low_part(&emit->isel, ptr, &symbol, &offset))
        return false;
    anvil_strbuf_appendf(&emit->code, "\t%s %s, ", op, reg);
    ppc_symbol_operand(emit, symbol, offset, emit->desc->abi_ops->symbol_low);
    anvil_strbuf_appendf(&emit->code, "(%s)\n", base);
    return true;
}

/* The D-form mnemonic of the load or store at `index` whose base is use
 * `use`, NULL for any other reader and for a byte-reversed access (X-form
 * only, with no prefixed form either). */
static const char *ppc_access_op(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, size_t use)
{
    const anvil_mir_vreg_info_t *value_info = anvil_mir_get_vreg_info(emit->mir, anvil_mir_isel_accessed_value(emit->mir, index, info, use));
    if (!value_info || info->byte_reversed)
        return NULL;
    int size = anvil_mir_size_bytes(value_info->size_bits);
    return info->op == ANVIL_MIR_OP_LOAD ? ppc_load_op(emit->desc, value_info->reg_class, size, value_info->is_signed)
                                         : ppc_store_op(emit->desc, value_info->reg_class, size);
}

/* The isel facts' low-part hook: a D-form access takes the low part as
 * its displacement; a DS-form one only when the address is a multiple of
 * PPC_DS_MULTIPLE (ppc_form_encodes_multiple); a byte-reversed one (X-form
 * only) never. */
static bool ppc_takes_low_part(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                               uint32_t address_align)
{
    const ppc_mir_emit_t *emit = ctx;
    (void)symbol;
    (void)offset;
    const char *op = ppc_symbol_splits(emit) ? ppc_access_op(emit, index, info, use) : NULL;
    return op && !ppc_op_is_x_only(op) && ppc_form_encodes_multiple(op, address_align);
}

/* The isel facts' takes-symbol hook: a frame slot's address as a plain
 * access's base (anvil_mir_isel_takes_frame_base) and, where the ABI
 * addresses symbols from the instruction, a symbol's address as the
 * PC-relative displacement of an access with a prefixed form. */
static bool ppc_takes_symbol(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset,
                             uint32_t address_align)
{
    const ppc_mir_emit_t *emit = ctx;
    if (!symbol)
        return anvil_mir_isel_takes_frame_base(ctx, index, info, use, symbol, offset, address_align);
    const char *op = ppc_pc_relative(emit->desc, emit->features) && !info->index_scale ? ppc_access_op(emit, index, info, use) : NULL;
    return op && ppc_has_prefixed_form(op);
}

static void ppc_emit_base_offset_access(ppc_mir_emit_t *emit, const char *op, const char *reg, const char *base, int64_t offset)
{
    ppc_emit_mem_access(emit, op, reg, base, offset);
}

static bool ppc_emit_label(ppc_mir_emit_t *emit, anvil_mir_block_t block)
{
    anvil_branch_reach_add_label(&emit->reach, block, emit->code.len);
    if (!anvil_obj_emit_block_label(&emit->code, anvil_obj_format_elf.local_label_prefix, emit->mir, block))
        return false;
    anvil_strbuf_append(&emit->code, ":\n");
    return true;
}

static bool ppc_emit_branch_target(ppc_mir_emit_t *emit, anvil_mir_block_t block)
{
    block = anvil_mir_layout_target(&emit->layout, block);
    return anvil_obj_emit_block_label(&emit->code, anvil_obj_format_elf.local_label_prefix, emit->mir, block);
}

/* Integer <-> floating conversions the CPU performs inline (64-bit
 * implementations: fcfid/fctidz; ISA 2.06: the unsigned and single forms);
 * the rest call a run-time helper. */
static bool ppc_conversion_is_native(anvil_cpu_features_t features, anvil_mir_opcode_t op, uint16_t int_bits, bool single)
{
    bool wide = int_bits > 32;
    bool int64 = (features & ANVIL_FEATURE_PPC_64BIT) != 0;
    bool fpcvt = (features & ANVIL_FEATURE_PPC_FPCVT) != 0;
    switch (op) {
    case ANVIL_MIR_OP_FPTOSI:
        return !wide || int64;
    case ANVIL_MIR_OP_FPTOUI:
        return fpcvt || (!wide && int64);
    case ANVIL_MIR_OP_SITOFP:
        /* fcfid then frsp would round twice for a wide integer. */
        return !wide || (int64 && (!single || fpcvt));
    case ANVIL_MIR_OP_UITOFP:
        return !wide || fpcvt;
    default:
        return false;
    }
}

/* Moves of `bytes` between general and floating registers without memory
 * (ISA 2.07 direct moves): a word on every target (mtvsrwa, mtvsrwz,
 * mfvsrwz), a doubleword where the ABI keeps a 64-bit integer in one
 * register (mtvsrd, mfvsrd; a 32-bit ABI keeps nothing in a register's
 * upper half). */
static bool ppc_moves_direct(anvil_cpu_features_t features, bool word64, int bytes)
{
    return (features & ANVIL_FEATURE_PPC_DIRECT_MOVE) && (bytes <= 4 || word64);
}

/* An inline conversion's integer crosses between the register files by a
 * direct move (fcfid and fctidz need a 64-bit implementation). */
static bool ppc_conversion_moves_direct(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_PPC_DIRECT_MOVE) && (features & ANVIL_FEATURE_PPC_64BIT);
}

/* The double a single-precision value widens to exactly, as lfs converts
 * it: NaN payloads kept (no quieting), denormals normalized. */
static uint64_t ppc_single_as_double(uint32_t bits)
{
    uint64_t sign = (uint64_t)(bits >> 31) << 63;
    uint32_t exponent = (bits >> 23) & 0xffu, fraction = bits & 0x7fffffu;
    if (exponent == 0xffu)
        return sign | UINT64_C(0x7ff) << 52 | (uint64_t)fraction << 29;
    if (exponent == 0) {
        if (!fraction)
            return sign;
        unsigned shift = 0;
        while (!(fraction & 0x800000u)) {
            fraction <<= 1;
            shift++;
        }
        return sign | (uint64_t)(1023 - 126 - shift) << 52 | (uint64_t)(fraction & 0x7fffffu) << 29;
    }
    return sign | (uint64_t)(exponent - 127 + 1023) << 52 | (uint64_t)fraction << 29;
}

/* The single-precision bits xxspltidp widens back to the double `bits`:
 * zero, a normal value, an infinity or a NaN whose fraction fits 23 bits
 * (the instruction leaves the result undefined for a denormal). */
static bool ppc_double_as_single(uint64_t bits, uint32_t *single)
{
    uint32_t sign = (uint32_t)(bits >> 63) << 31;
    int exponent = (int)((bits >> 52) & 0x7ffu);
    uint64_t fraction = bits & ((UINT64_C(1) << 52) - 1);
    if (fraction & ((UINT64_C(1) << 29) - 1))
        return false;
    uint32_t narrow = (uint32_t)(fraction >> 29);
    if (exponent == 0x7ff) {
        *single = sign | UINT32_C(0xff) << 23 | narrow;
        return true;
    }
    if (exponent == 0) {
        *single = sign;
        return !fraction;
    }
    int biased = exponent - 1023 + 127;
    if (biased < 1 || biased > 254)
        return false;
    *single = sign | (uint32_t)biased << 23 | narrow;
    return true;
}

/* The double an FPR constant holds (a single widened as lfs would). */
static uint64_t ppc_fp_constant_double(uint16_t size_bits, int64_t value)
{
    uint64_t bits = anvil_mir_isel_fp_bits(size_bits, value);
    return size_bits <= 32 ? ppc_single_as_double((uint32_t)bits) : bits;
}

ppc_fp_constant_t ppc_fp_constant_form(anvil_cpu_features_t features, uint16_t size_bits, int64_t value)
{
    uint64_t wide = ppc_fp_constant_double(size_bits, value);
    uint32_t narrow;
    if (!wide && (features & ANVIL_FEATURE_PPC_VSX))
        return PPC_FP_CONSTANT_ZERO;
    if ((features & ANVIL_FEATURE_PPC_PREFIXED) && (features & ANVIL_FEATURE_PPC_POWER10_VEC))
        return ppc_double_as_single(wide, &narrow) ? PPC_FP_CONSTANT_SPLAT : PPC_FP_CONSTANT_WORDS;
    return PPC_FP_CONSTANT_POOL;
}

static bool ppc_is_conversion(anvil_mir_opcode_t op)
{
    return op == ANVIL_MIR_OP_SITOFP || op == ANVIL_MIR_OP_UITOFP || op == ANVIL_MIR_OP_FPTOSI || op == ANVIL_MIR_OP_FPTOUI;
}

/* Conversion operand shape: the integer side's width and whether the
 * floating side is single precision. */
static bool ppc_conversion_shape(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, uint16_t *int_bits, bool *single)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, info->def);
    const anvil_mir_vreg_info_t *src = info->num_uses == 1 ? anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0)) : NULL;
    if (!def || !src)
        return false;
    bool to_fp = info->op == ANVIL_MIR_OP_SITOFP || info->op == ANVIL_MIR_OP_UITOFP;
    *int_bits = to_fp ? src->size_bits : def->size_bits;
    *single = (to_fp ? def->size_bits : src->size_bits) <= 32;
    return true;
}

static bool ppc_conversion_native_at(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    uint16_t int_bits;
    bool single;
    return ppc_conversion_shape(emit->mir, index, info, &int_bits, &single) && ppc_conversion_is_native(emit->features, info->op, int_bits, single);
}

bool ppc_conversion_calls_helper(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, anvil_cpu_features_t features)
{
    uint16_t int_bits;
    bool single;
    return ppc_is_conversion(info->op) &&
           !(ppc_conversion_shape(mir, index, info, &int_bits, &single) && ppc_conversion_is_native(features, info->op, int_bits, single));
}

/* The FPR constant MOV `info` (+0.0 without an immediate), NULL otherwise. */
static const anvil_mir_vreg_info_t *ppc_fp_constant(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = info->op == ANVIL_MIR_OP_MOV ? anvil_mir_get_vreg_info(mir, info->def) : NULL;
    return def && def->reg_class == ANVIL_MIR_REG_FPR ? def : NULL;
}

static bool ppc_fp_constant_from_pool(const anvil_mir_func_t *mir, anvil_cpu_features_t features, const anvil_mir_instr_info_t *info)
{
    const anvil_mir_vreg_info_t *def = ppc_fp_constant(mir, info);
    return def && ppc_fp_constant_form(features, def->size_bits, info->has_imm ? info->imm : 0) == PPC_FP_CONSTANT_POOL;
}

bool ppc_annotate_printer_scratch(anvil_mir_func_t *mir, const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features)
{
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        uint64_t gpr = 0, fpr = 0;
        if ((ppc_fp_constant_from_pool(mir, features, &info) && !ppc_pc_relative(desc, features)) || info.op == ANVIL_MIR_OP_DYN_ALLOCA)
            gpr = UINT64_C(1) << PPC_PRINTER_TEMP_GPR;
        else if (ppc_is_conversion(info.op) && !ppc_conversion_calls_helper(mir, index, &info, features))
            fpr = ppc_conversion_moves_direct(features) ? (info.op == ANVIL_MIR_OP_FPTOSI || info.op == ANVIL_MIR_OP_FPTOUI ? UINT64_C(1) : 0)
                                                         : UINT64_C(1) | (UINT64_C(1) << 13);
        if ((gpr && !anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, gpr)) ||
            (fpr && !anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_FPR, fpr)))
            return false;
    }
    return true;
}

/* Whether the code changes LR.  What the printer itself adds, which needs
 * a frame record beyond anvil_mir_needs_frame_record: calls to conversion
 * helpers and the bcl/mflr of 32-bit position-independent addresses; with
 * `calls`, also every call that returns here (a function or a runtime
 * helper; a sibling call branches with the caller's LR). */
static bool ppc_changes_lr(const ppc_mir_emit_t *emit, bool calls)
{
    for (size_t i = 0; i < anvil_mir_num_instrs(emit->mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->mir, i, &info))
            return true;
        if (ppc_is_conversion(info.op) && !ppc_conversion_native_at(emit, i, &info))
            return true;
        /* An address built from the bcl/mflr address moves LR. */
        if ((info.op == ANVIL_MIR_OP_SYMBOL_ADDR || ppc_fp_constant_from_pool(emit->mir, emit->features, &info)) && !ppc_symbol_splits(emit) &&
            !ppc_pc_relative(emit->desc, emit->features))
            return true;
        if (calls && !info.tail && anvil_mir_isel_calls(&info))
            return true;
    }
    return false;
}

static bool ppc_instr_needs_fp_scratch(const ppc_mir_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t instr;
        if (!anvil_mir_get_instr_info(mir, i, &instr))
            return true;

        if (instr.def == ANVIL_MIR_NO_VREG) {
            continue;
        }
        const anvil_mir_vreg_info_t *def_info = anvil_mir_get_vreg_info(mir, instr.def);
        if (!def_info)
            return true;

        /* Inline conversions move values through memory without direct
         * moves. */
        if (ppc_is_conversion(instr.op) && ppc_conversion_native_at(emit, i, &instr) && !ppc_conversion_moves_direct(emit->features))
            return true;

        if ((instr.op == ANVIL_MIR_OP_COPY || instr.op == ANVIL_MIR_OP_BITCAST) && instr.num_uses == 1) {
            anvil_mir_vreg_t src = anvil_mir_get_instr_use(mir, i, 0);
            const anvil_mir_vreg_info_t *src_info = anvil_mir_get_vreg_info(mir, src);
            if (!src_info)
                return true;
            const anvil_mir_vreg_info_t *fp = def_info->reg_class == ANVIL_MIR_REG_FPR ? def_info : src_info;
            if (src_info->reg_class != def_info->reg_class && fp->reg_class == ANVIL_MIR_REG_FPR &&
                !ppc_moves_direct(emit->features, ppc_is_64(emit), anvil_mir_size_bytes(fp->size_bits)))
                return true;
        }
    }
    return false;
}

static bool ppc_scan_outgoing_stack_args(ppc_mir_emit_t *emit)
{
    int outgoing_size = 0;

    for (size_t i = 0; i < anvil_mir_num_instrs(emit->mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->mir, i, &info))
            return false;
        /* A variadic callee may dump its argument registers into the
         * caller's parameter save area. */
        if (info.op == ANVIL_MIR_OP_CALL && !info.tail && info.has_imm && outgoing_size < (int)emit->desc->abi_ops->variadic_save_area)
            outgoing_size = (int)emit->desc->abi_ops->variadic_save_area;
    }
    int arguments = 0;
    if (!anvil_mir_outgoing_stack_bytes(emit->mir, emit->desc->word_size, &arguments))
        return false;
    if (arguments > outgoing_size)
        outgoing_size = arguments;
    return anvil_add_align_int(outgoing_size, 0, (int)emit->desc->stack_alignment, &emit->outgoing_size);
}

/* The end of the outgoing area past the linkage area, false past int. */
static bool ppc_outgoing_end(const ppc_mir_emit_t *emit, int *end)
{
    return anvil_add_align_int((int)emit->desc->outgoing_arg_offset, emit->outgoing_size, 1, end);
}

static bool ppc_prepare_frame(ppc_mir_emit_t *emit)
{
    for (size_t i = 0; i < PPC_NUM_REGISTERS; i++) {
        emit->gpr_save_offsets[i] = -1;
        emit->fpr_save_offsets[i] = -1;
        emit->vector_save_offsets[i] = -1;
    }
    emit->fp_move_scratch_offset = -1;
    emit->counter_save_offset = -1;

    if (!ppc_scan_outgoing_stack_args(emit))
        return false;

    int word = (int)emit->desc->word_size;
    /* A frame pointer only where r1 moves (a dynamic allocation or a stack
     * restore) or the variadic homing code addresses through it. */
    emit->frame_pointer = anvil_mir_moves_stack_pointer(emit->mir) || anvil_mir_has_op(emit->mir, ANVIL_MIR_OP_VA_START);
    int offset = emit->frame_pointer ? word : 0;
    emit->gpr_save_offsets[PPC_FRAME_POINTER] = emit->frame_pointer ? offset : -1;

    /* A counter loop's cold calls keep CTR in a slot moved through r0, so
     * it must take the D form: next to r31's slot with a frame pointer
     * (r31 - offset), last without one (near r1). */
    bool counter_saved = false;
    for (size_t index = 0; index < anvil_mir_num_instrs(emit->mir) && !counter_saved; index++)
        counter_saved = emit->counter_roles[index] == ANVIL_MIR_COUNTER_SAVE;
    if (counter_saved && emit->frame_pointer)
        emit->counter_save_offset = offset += word;

    /* The pools' registers a call preserves that printed code writes. */
    int saved[PPC_NUM_REGISTERS];
    size_t count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_GPR, ppc_alloc_gpr_regs, sizeof(ppc_alloc_gpr_regs) / sizeof(int),
                                                  emit->desc->abi_ops->call_gpr_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->gpr_save_offsets[saved[c]] = offset += word;
    count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_FPR, ppc_alloc_fpr_regs, sizeof(ppc_alloc_fpr_regs) / sizeof(int),
                                           emit->desc->abi_ops->call_fpr_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->fpr_save_offsets[saved[c]] = offset = anvil_align_int(offset, 8) + 8;
    /* The CFA is aligned to the stack's alignment, so an offset aligned to
     * the save area's alignment is an aligned address. */
    count = anvil_mir_isel_saved_registers(emit->mir, &emit->isel, ANVIL_MIR_REG_VECTOR, ppc_alloc_vector_regs, PPC_NUM_ALLOC_VECTOR_REGS,
                                           emit->desc->abi_ops->call_vector_clobbers, saved);
    for (size_t c = 0; c < count; c++)
        emit->vector_save_offsets[saved[c]] = offset = anvil_align_int(offset, (int)emit->desc->abi_ops->vector_save_alignment) + PPC_VECTOR_BYTES;

    anvil_mir_slot_rules_t rules = {(uint32_t)word, emit->desc->stack_alignment, 0, PPC_VECTOR_BYTES, true, 0, (int32_t)emit->desc->incoming_arg_offset};
    if (!anvil_mir_layout_slots(emit->mir, offset, &rules, &emit->frame_slot_offsets, &emit->num_frame_slot_offsets, &emit->spill_offsets, &emit->num_spill_offsets,
                                &offset))
        return false;

    if (ppc_instr_needs_fp_scratch(emit)) {
        if (!anvil_add_align_int(offset, 8, 8, &offset))
            return false;
        emit->fp_move_scratch_offset = offset;
    }
    if (counter_saved && !emit->frame_pointer) {
        if (!anvil_add_align_int(offset, word, word, &offset))
            return false;
        emit->counter_save_offset = offset;
    }

    int outgoing_end, needed;
    if (!ppc_outgoing_end(emit, &outgoing_end) || !anvil_add_align_int(offset, outgoing_end, 1, &needed))
        return false;

    /* Own bytes beyond r31's slot (the linkage area of outgoing_end only
     * matters to a function that calls). */
    emit->has_frame = offset > (emit->frame_pointer ? word : 0) || emit->outgoing_size > 0 || anvil_mir_needs_frame_record(emit->mir) ||
                      ppc_changes_lr(emit, false) || ppc_instr_needs_fp_scratch(emit);
    if (!emit->has_frame) {
        emit->frame_size = 0;
        return true;
    }
    emit->saves_lr = ppc_changes_lr(emit, true);

    if (needed < (int)emit->desc->min_frame_size) {
        needed = (int)emit->desc->min_frame_size;
    }
    if (!anvil_add_align_int(needed, 0, (int)emit->desc->stack_alignment, &emit->frame_size))
        return false;
    /* A slot still out of the D form's reach (a frame beyond 32 KiB below
     * it): the function counts no loop in CTR. */
    int64_t counter_disp;
    ppc_frame_offset_base(emit, emit->counter_save_offset, &counter_disp);
    if (counter_saved && !ppc_simm16(counter_disp))
        memset(emit->counter_roles, ANVIL_MIR_COUNTER_NONE, anvil_mir_num_instrs(emit->mir));
    return true;
}

/* r1 -= the size in the printer's temporary, storing the back chain. */
static void ppc_emit_stack_push(ppc_mir_emit_t *emit)
{
    const char *temp = ppc_gpr_names[PPC_PRINTER_TEMP_GPR], *sp = ppc_gpr_names[PPC_STACK_POINTER];
    anvil_strbuf_appendf(&emit->code, "\tneg %s, %s\n", temp, temp);
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_register_form(emit, PPC_STORE_UPDATE_INDEXED), sp, sp, temp);
}

static void ppc_emit_frame_adjust(ppc_mir_emit_t *emit, const char *op, int frame_size)
{
    if (ppc_simm16(frame_size)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %%r1, %s%d(%%r1)\n", ppc_register_form(emit, PPC_STORE_UPDATE), op[0] == '-' ? "-" : "", frame_size);
        return;
    }

    ppc_emit_load_imm(emit, PPC_PRINTER_TEMP_GPR, frame_size);
    ppc_emit_stack_push(emit);
}

static void ppc_emit_frame_entry(ppc_mir_emit_t *emit);

/* The DWARF numbers of the call frame information: r0 to r31 as 0 to 31,
 * f0 to f31 as 32 to 63, LR as 65 and v0 to v31 as 77 to 108 (ELFv2's
 * table; GCC, LLVM and libgcc's unwinder number the 32-bit and ELFv1
 * frames' registers the same way). */
enum { PPC_DWARF_FIRST_FPR = 32, PPC_DWARF_LR = 65, PPC_DWARF_FIRST_VR = 77 };

/* `mr to, from`, the CFA then computed from `to` (DWARF numbers a GPR as
 * itself). */
static void ppc_emit_cfa_move(ppc_mir_emit_t *emit, int to, int from)
{
    anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n\t.cfi_def_cfa_register %d\n", ppc_gpr_names[to], ppc_gpr_names[from], to);
}

static void ppc_emit_prologue(ppc_mir_emit_t *emit)
{
    emit->desc->abi_ops->emit_function_header(emit);
    /* The CFA is the caller's SP, which r12 and then r31 hold once the
     * frame exists. */
    anvil_strbuf_append(&emit->code, "\t.cfi_startproc\n");
    if (!emit->has_frame || emit->wrapped)
        return;
    ppc_emit_frame_entry(emit);
}

/* The frame: LR (when the code changes it), the stack frame, saves and
 * va_start's homing (at the entry, or at the frame block). */
static void ppc_emit_frame_entry(ppc_mir_emit_t *emit)
{
    if (emit->saves_lr) {
        anvil_strbuf_append(&emit->code, "\tmflr %r0\n");
        anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %u(%%r1)\n", ppc_register_form(emit, PPC_STORE), emit->desc->lr_save_offset);
        anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %d, %u\n", PPC_DWARF_LR, emit->desc->lr_save_offset);
    }

    if (emit->frame_pointer) {
        /* r12 (dead at entry once the TOC is set) keeps the old SP, so r31
         * is saved inside the new frame with a short displacement for any
         * frame size, and nothing is stored below the stack pointer. */
        ppc_emit_cfa_move(emit, PPC_CALLER_SP_GPR, PPC_STACK_POINTER);
        ppc_emit_frame_adjust(emit, "-", emit->frame_size);
        ppc_emit_mem_access(emit, ppc_register_form(emit, PPC_STORE), ppc_gpr_names[PPC_FRAME_POINTER], ppc_gpr_names[PPC_CALLER_SP_GPR],
                            -(int64_t)emit->gpr_save_offsets[PPC_FRAME_POINTER]);
        anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %d, %d\n", PPC_FRAME_POINTER, -emit->gpr_save_offsets[PPC_FRAME_POINTER]);
        ppc_emit_cfa_move(emit, PPC_FRAME_POINTER, PPC_CALLER_SP_GPR);
    } else {
        /* The frame first (nothing below the stack pointer), then the saves
         * from r1. */
        ppc_emit_frame_adjust(emit, "-", emit->frame_size);
        anvil_strbuf_appendf(&emit->code, "\t.cfi_def_cfa_offset %d\n", emit->frame_size);
    }

    /* The frame pointer is saved with the frame above. */
    for (int reg = PPC_FIRST_NONVOLATILE; reg < PPC_FRAME_POINTER; reg++) {
        if (emit->gpr_save_offsets[reg] >= 0) {
            ppc_emit_local_access(emit, ppc_register_form(emit, PPC_STORE), ppc_gpr_names[reg], emit->gpr_save_offsets[reg]);
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %d, %d\n", reg, -emit->gpr_save_offsets[reg]);
        }
    }
    for (int reg = PPC_FIRST_NONVOLATILE; reg < PPC_NUM_REGISTERS; reg++) {
        if (emit->fpr_save_offsets[reg] >= 0) {
            ppc_emit_local_access(emit, "stfd", ppc_fpr_names[reg], emit->fpr_save_offsets[reg]);
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %d, %d\n", PPC_DWARF_FIRST_FPR + reg, -emit->fpr_save_offsets[reg]);
        }
    }
    for (int reg = PPC_FIRST_NONVOLATILE_VECTOR; reg < PPC_NUM_REGISTERS; reg++) {
        if (emit->vector_save_offsets[reg] >= 0) {
            ppc_emit_local_access(emit, ppc_store_op(emit->desc, ANVIL_MIR_REG_VECTOR, PPC_VECTOR_BYTES), ppc_vector_vsr(reg), emit->vector_save_offsets[reg]);
            anvil_strbuf_appendf(&emit->code, "\t.cfi_offset %d, %d\n", PPC_DWARF_FIRST_VR + reg, -emit->vector_save_offsets[reg]);
        }
    }

    /* A variadic callee homes its argument registers for va_arg before
     * anything can overwrite them: into each va_start's own frame object,
     * or once into the caller's area. */
    bool homed = false;
    for (size_t index = 0; index < anvil_mir_num_instrs(emit->mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(emit->mir, index, &info) || info.op != ANVIL_MIR_OP_VA_START || (homed && info.frame_slot < 0))
            continue;
        if (!emit->desc->abi_ops->emit_va_register_save)
            emit->failed = true;
        else
            emit->desc->abi_ops->emit_va_register_save(emit, index, &info);
        homed = true;
    }
}

/* The epilogue, leaving through `exit`: a return, or a sibling call's
 * branch.  Before the frame block (nothing saved) only the exit. */
static void ppc_emit_epilogue(ppc_mir_emit_t *emit, const char *exit)
{
    if (emit->wrapped && emit->block < anvil_mir_frame_block(emit->mir)) {
        anvil_strbuf_append(&emit->code, exit);
        return;
    }
    if (emit->has_frame)
        anvil_strbuf_append(&emit->code, "\t.cfi_remember_state\n");
    if (emit->has_frame) {
        for (int reg = PPC_FIRST_NONVOLATILE_VECTOR; reg < PPC_NUM_REGISTERS; reg++) {
            if (emit->vector_save_offsets[reg] >= 0)
                ppc_emit_local_access(emit, ppc_load_op(emit->desc, ANVIL_MIR_REG_VECTOR, PPC_VECTOR_BYTES, false), ppc_vector_vsr(reg), emit->vector_save_offsets[reg]);
        }
        for (int reg = PPC_FIRST_NONVOLATILE; reg < PPC_NUM_REGISTERS; reg++) {
            if (emit->fpr_save_offsets[reg] >= 0) {
                ppc_emit_local_access(emit, "lfd", ppc_fpr_names[reg], emit->fpr_save_offsets[reg]);
            }
        }
        for (int reg = PPC_FRAME_POINTER - 1; reg >= PPC_FIRST_NONVOLATILE; reg--) {
            if (emit->gpr_save_offsets[reg] >= 0) {
                ppc_emit_local_access(emit, ppc_register_form(emit, PPC_LOAD), ppc_gpr_names[reg], emit->gpr_save_offsets[reg]);
            }
        }

        if (emit->frame_pointer) {
            if (emit->saves_lr) {
                anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %u(%%r31)\n", ppc_register_form(emit, PPC_LOAD), emit->desc->lr_save_offset);
                anvil_strbuf_appendf(&emit->code, "\tmtlr %%r0\n\t.cfi_restore %d\n", PPC_DWARF_LR);
            }
            /* r31 holds the caller's SP: reload r31 while the frame is
             * still allocated, then release it (also after dynamic
             * allocation). */
            ppc_emit_cfa_move(emit, PPC_CALLER_SP_GPR, PPC_FRAME_POINTER);
            ppc_emit_mem_access(emit, ppc_register_form(emit, PPC_LOAD), ppc_gpr_names[PPC_FRAME_POINTER], ppc_gpr_names[PPC_CALLER_SP_GPR],
                                -(int64_t)emit->gpr_save_offsets[PPC_FRAME_POINTER]);
            anvil_strbuf_appendf(&emit->code, "\t.cfi_restore %d\n", PPC_FRAME_POINTER);
            ppc_emit_cfa_move(emit, PPC_STACK_POINTER, PPC_CALLER_SP_GPR);
        } else {
            if (emit->saves_lr) {
                ppc_emit_mem_access(emit, ppc_register_form(emit, PPC_LOAD), "%r0", "%r1", (int64_t)emit->frame_size + emit->desc->lr_save_offset);
                anvil_strbuf_appendf(&emit->code, "\tmtlr %%r0\n\t.cfi_restore %d\n", PPC_DWARF_LR);
            }
            /* Release the frame: an add, or the back chain beyond reach. */
            if (ppc_simm16(emit->frame_size))
                anvil_strbuf_appendf(&emit->code, "\taddi %%r1, %%r1, %d\n", emit->frame_size);
            else
                ppc_emit_mem_access(emit, ppc_register_form(emit, PPC_LOAD), "%r1", "%r1", 0);
            anvil_strbuf_append(&emit->code, "\t.cfi_def_cfa_offset 0\n");
        }
    }
    anvil_strbuf_append(&emit->code, exit);
    if (emit->has_frame)
        anvil_strbuf_append(&emit->code, "\t.cfi_restore_state\n");
}

static bool ppc_get_uses2(const anvil_mir_func_t *mir, size_t instr_index, anvil_mir_vreg_t *lhs, anvil_mir_vreg_t *rhs)
{
    *lhs = anvil_mir_get_instr_use(mir, instr_index, 0);
    *rhs = anvil_mir_get_instr_use(mir, instr_index, 1);
    return *lhs != ANVIL_MIR_NO_VREG && *rhs != ANVIL_MIR_NO_VREG;
}

/* FPR `fpr` set to the single-precision value whose bits general register
 * `gpr` holds (its low word).  xscvspdpn widens word 0 of the register as
 * lfs does; mtvsrwz fills word 1 (rotated into word 0 by xxsldwi), ISA
 * 3.0's mtvsrws every word. */
static void ppc_emit_word_to_single(ppc_mir_emit_t *emit, int fpr, const char *gpr)
{
    const char *vsr = ppc_fpr_vsr(fpr);
    if (emit->features & ANVIL_FEATURE_PPC_POWER9_VEC) {
        anvil_strbuf_appendf(&emit->code, "\tmtvsrws %s, %s\n", vsr, gpr);
    } else {
        anvil_strbuf_appendf(&emit->code, "\tmtvsrwz %s, %s\n", vsr, gpr);
        anvil_strbuf_appendf(&emit->code, "\txxsldwi %s, %s, %s, 1\n", vsr, vsr, vsr);
    }
    anvil_strbuf_appendf(&emit->code, "\txscvspdpn %s, %s\n", vsr, vsr);
}

/* General register `gpr` set to the bits of the single-precision value in
 * FPR `fpr` (stfs's conversion, no quieting).  xscvdpspn defines word 0 of
 * its result only, which xxsldwi rotates into word 1 for mfvsrwz; the
 * printer's vector temporary holds it. */
static void ppc_emit_single_to_word(ppc_mir_emit_t *emit, const char *gpr, int fpr)
{
    const char *temp = ppc_vector_vsr(PPC_VECTOR_TEMP);
    anvil_strbuf_appendf(&emit->code, "\txscvdpspn %s, %s\n", temp, ppc_fpr_vsr(fpr));
    anvil_strbuf_appendf(&emit->code, "\txxsldwi %s, %s, %s, 3\n", temp, temp, temp);
    anvil_strbuf_appendf(&emit->code, "\tmfvsrwz %s, %s\n", gpr, temp);
}

static void ppc_emit_copy(ppc_mir_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = ppc_vreg_info_checked(emit, dst);
    const anvil_mir_vreg_info_t *src_info = ppc_vreg_info_checked(emit, src);
    const anvil_regalloc_assignment_t *dst_assignment = ppc_assignment_checked(emit, dst);
    const anvil_regalloc_assignment_t *src_assignment = ppc_assignment_checked(emit, src);
    if (!dst_info || !src_info || !dst_assignment || !src_assignment)
        return;

    const char *dst_reg = ppc_reg_name(emit, dst);
    const char *src_reg = ppc_reg_name(emit, src);
    if (emit->failed)
        return;
    if (dst_assignment->phys_reg == src_assignment->phys_reg && dst_info->reg_class == src_info->reg_class) {
        return;
    }

    if (dst_info->reg_class == ANVIL_MIR_REG_GPR && src_info->reg_class == ANVIL_MIR_REG_GPR) {
        anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", dst_reg, src_reg);
        return;
    }
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR && src_info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "\tfmr %s, %s\n", dst_reg, src_reg);
        return;
    }
    if (dst_info->reg_class == ANVIL_MIR_REG_VECTOR || src_info->reg_class == ANVIL_MIR_REG_VECTOR) {
        if (dst_info->reg_class != src_info->reg_class) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\txxlor %s, %s, %s\n", dst_reg, src_reg, src_reg);
        return;
    }

    /* Between the register files: the floating side's size. */
    bool to_fpr = dst_info->reg_class == ANVIL_MIR_REG_FPR;
    int fp_size = anvil_mir_size_bytes(to_fpr ? dst_info->size_bits : src_info->size_bits);
    if (to_fpr != (src_info->reg_class == ANVIL_MIR_REG_FPR) && ppc_moves_direct(emit->features, ppc_is_64(emit), fp_size)) {
        int fpr = to_fpr ? dst_assignment->phys_reg : src_assignment->phys_reg;
        if (fp_size > 4)
            anvil_strbuf_appendf(&emit->code, to_fpr ? "\tmtfprd %s, %s\n" : "\tmffprd %s, %s\n", dst_reg, src_reg);
        else if (to_fpr)
            ppc_emit_word_to_single(emit, fpr, src_reg);
        else
            ppc_emit_single_to_word(emit, dst_reg, fpr);
        return;
    }

    if (!emit->has_frame || emit->fp_move_scratch_offset < 0) {
        emit->failed = true;
        return;
    }

    if (src_info->reg_class == ANVIL_MIR_REG_GPR && dst_info->reg_class == ANVIL_MIR_REG_FPR) {
        int size = anvil_mir_size_bytes(dst_info->size_bits);
        ppc_emit_local_access(emit, size <= 4 ? "stw" : ppc_register_form(emit, PPC_STORE), src_reg, emit->fp_move_scratch_offset);
        ppc_emit_local_access(emit, size <= 4 ? "lfs" : "lfd", dst_reg, emit->fp_move_scratch_offset);
        return;
    }

    if (src_info->reg_class == ANVIL_MIR_REG_FPR && dst_info->reg_class == ANVIL_MIR_REG_GPR) {
        int size = anvil_mir_size_bytes(src_info->size_bits);
        ppc_emit_local_access(emit, size <= 4 ? "stfs" : "stfd", src_reg, emit->fp_move_scratch_offset);
        ppc_emit_local_access(emit, size <= 4 ? "lwz" : ppc_register_form(emit, PPC_LOAD), dst_reg, emit->fp_move_scratch_offset);
        return;
    }

    emit->failed = true;
}

/* Immediate operand forms (D-form arithmetic, logical and compare
 * instructions, rotate-and-mask shifts). */
static bool ppc_operand_wide(const ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, vreg);
    return ppc_is_64(emit) && info && info->size_bits > 32;
}

static int64_t ppc_imm_in_width(int64_t value, bool wide)
{
    return wide ? value : (int64_t)(int32_t)value;
}

static bool ppc_uimm16(int64_t value)
{
    return value >= 0 && value <= UINT16_MAX;
}

/* A GPR select's arm `value` needs no register (ppc_emit_select): without
 * isel any 16-bit one, loaded by the branch's copy; with it 0 (isel's
 * first source r0 reads as zero, else r0 set to it); with ISA 3.1 also 1
 * or -1 (on 32 or 64 bits) beside a 0 arm (setbc, setnbc and their
 * reversed forms). */
static bool ppc_select_takes_constant(const ppc_mir_emit_t *emit, const anvil_mir_vreg_info_t *def, int64_t value, anvil_mir_vreg_t other_arm)
{
    int64_t other;
    if (!(emit->features & ANVIL_FEATURE_PPC_ISEL))
        return ppc_simm16(value);
    if (value == 0)
        return true;
    return (emit->features & ANVIL_FEATURE_PPC_ISA310) && (value == 1 || (value == -1 && (def->size_bits == 32 || def->size_bits == 64))) &&
           anvil_mir_isel_constant(&emit->isel, other_arm, &other) && other == 0;
}

bool ppc_compare_immediate(int64_t value, bool wide, bool is_unsigned)
{
    int64_t v = ppc_imm_in_width(value, wide);
    return is_unsigned ? ppc_uimm16(v) : ppc_simm16(v);
}

/* mulli is one instruction: only a power of two becomes a shift. */
static int ppc_pow2_shift(int64_t value, bool wide)
{
    unsigned shift;
    return anvil_mir_isel_mul_form(value, wide ? 64 : 32, &shift) == ANVIL_MIR_MUL_SHIFT ? (int)shift : -1;
}

/* The rotate-and-mask instruction computing `rm`, if one does: rlwinm on
 * 32-bit operands (mask bits begin..end, wrapping when begin > end),
 * rldicl/rldicr/rldic (masks ending at either end, or at the rotation) on
 * 64-bit ones, with its one mask operand. */
typedef struct {
    const char *mnemonic, *record;
    unsigned begin, end;
    bool both;  /* rlwinm: begin and end */
} ppc_rotate_form_t;

static bool ppc_rotate_mask_form(const anvil_rotate_mask_t *rm, ppc_rotate_form_t *form)
{
    unsigned begin, end;
    if (!anvil_rotate_mask_range(rm, &begin, &end))
        return false;
    *form = (ppc_rotate_form_t){NULL, NULL, begin, end, false};
    if (rm->width == 32)
        *form = (ppc_rotate_form_t){"rlwinm", "rlwinm.", begin, end, true};
    else if (begin > end)
        return false;
    else if (end == 63)
        *form = (ppc_rotate_form_t){"rldicl", "rldicl.", begin, 0, false};
    else if (begin == 0)
        *form = (ppc_rotate_form_t){"rldicr", "rldicr.", end, 0, false};
    else if (end == 63 - rm->rotate)
        *form = (ppc_rotate_form_t){"rldic", "rldic.", begin, 0, false};
    return form->mnemonic != NULL;
}

/* Whether `rm` prints in at most two rotate-and-masks: any run, wrapping
 * or not (a 64-bit one no single form takes in two, ppc_emit_rotate_mask). */
static bool ppc_rotate_mask_prints(const anvil_rotate_mask_t *rm)
{
    unsigned begin, end;
    return anvil_rotate_mask_range(rm, &begin, &end);
}

/* The right operand of binary `op` on 32-bit or `wide` 64-bit operands as
 * an immediate (`value` in that width): addi, a negated addi (paddi of a
 * 34-bit value where `prefixed`), mulli or a shift, andi. or one or two
 * rotate-and-masks, ori, xori, any shift count. */
static bool ppc_binary_immediate(anvil_mir_opcode_t op, int64_t value, bool wide, bool prefixed)
{
    switch (op) {
    case ANVIL_MIR_OP_ADD:
        return ppc_simm16(value) || ppc_shifted_simm16(value) || (prefixed && ppc_simm34(value));
    case ANVIL_MIR_OP_SUB:
        return value != INT64_MIN && (ppc_simm16(-value) || ppc_shifted_simm16(-value) || (prefixed && ppc_simm34(-value)));
    case ANVIL_MIR_OP_MUL:
        return ppc_pow2_shift(value, wide) >= 0 || ppc_simm16(value);
    case ANVIL_MIR_OP_AND: {
        /* andi., or a rotate-and-mask by 0 for a mask of one run. */
        anvil_rotate_mask_t rm;
        return ppc_uimm16(value) || (anvil_rotate_mask_of(op, value, wide ? 64 : 32, wide ? 64 : 32, &rm) && ppc_rotate_mask_prints(&rm));
    }
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
        return ppc_uimm16(value);
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return true;
    default:
        return false;
    }
}

/* On 64-bit PowerPC a 32-bit form that leaves the high word nonzero (a
 * wrapping rlwinm repeats the rotated word there, rlwimi keeps the base's)
 * is cleared after where the isel facts call result `def` zero-extended,
 * which its readers rely on (ppc_clear_high_word). */
static bool ppc_clears_high_word(const ppc_mir_emit_t *emit, anvil_mir_vreg_t def)
{
    return ppc_is_64(emit) && anvil_mir_isel_zero_extended(&emit->isel, def);
}

/* Whether rotate-and-mask `form` wraps around a 32-bit word. */
static bool ppc_rotate_form_wraps(const ppc_rotate_form_t *form)
{
    return form->both && form->begin > form->end;
}

/* Whether AND with mask `value` (in its width) into `def` prints in one
 * instruction: andi. or one rotate-and-mask form, and no high-word clear
 * after a wrapping one (ppc_emit_rotate_mask). */
static bool ppc_mask_prints_alone(const ppc_mir_emit_t *emit, int64_t value, bool wide, anvil_mir_vreg_t def)
{
    anvil_rotate_mask_t rm;
    ppc_rotate_form_t form;
    if (ppc_uimm16(value))
        return true;
    if (!anvil_rotate_mask_of(ANVIL_MIR_OP_AND, value, wide ? 64 : 32, wide ? 64 : 32, &rm) || !ppc_rotate_mask_form(&rm, &form))
        return false;
    return !ppc_rotate_form_wraps(&form) || !ppc_clears_high_word(emit, def);
}

/* Whether `block` lies in a loop (or the loops are unknown). */
static bool ppc_in_loop(const ppc_mir_emit_t *emit, anvil_mir_block_t block)
{
    return !emit->loops || anvil_mir_natural_loop_innermost(emit->loops, block) != SIZE_MAX;
}

bool ppc_operation_immediate(anvil_op_t op, int64_t value, bool wide, bool prefixed)
{
    anvil_mir_opcode_t mir_op;
    return anvil_ir_binary_op(op, &mir_op) && ppc_binary_immediate(mir_op, ppc_imm_in_width(value, wide), wide, prefixed);
}

/* Mirrors the forms chosen by ppc_emit_binary and ppc_emit_cmp. */
static bool ppc_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value)
{
    const ppc_mir_emit_t *emit = ctx;
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(emit->mir, info->def) : NULL;
    /* A splat of zero clears the vector (ppc_emit_vector_splat). */
    if (info->op == ANVIL_MIR_OP_VECTOR && info->ir_op == ANVIL_OP_SPLAT && use == 0 && value == 0)
        return def && def->reg_class == ANVIL_MIR_REG_VECTOR;
    if (info->op == ANVIL_MIR_OP_SELECT)
        return def && def->reg_class == ANVIL_MIR_REG_GPR && info->num_uses == 3 && (use == 1 || use == 2) &&
               ppc_select_takes_constant(emit, def, ppc_imm_in_width(value, ppc_operand_wide(emit, info->def)),
                                         anvil_mir_get_instr_use(emit->mir, index, 3 - use));
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || info->num_uses != 2)
        return false;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    bool wide = ppc_operand_wide(emit, lhs);
    int64_t v = ppc_imm_in_width(value, wide), other;
    /* c - x: subfic, x in a register. */
    if (use == 0)
        return info->op == ANVIL_MIR_OP_SUB && ppc_simm16(v) && !anvil_mir_isel_constant(&emit->isel, anvil_mir_get_instr_use(emit->mir, index, 1), &other);
    if (use != 1)
        return false;
    switch (info->op) {
    case ANVIL_MIR_OP_AND:
        /* A mask taking two instructions in place only outside loops: in
         * one, its constant's register, hoisted out of the loop
         * (anvil_mir_hoist_materialized_constants), leaves one AND. */
        return ppc_binary_immediate(info->op, v, wide, ppc_prefixed(emit)) && (ppc_mask_prints_alone(emit, v, wide, info->def) || !ppc_in_loop(emit, info->block));
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_SHR:
    case ANVIL_MIR_OP_SAR:
        return ppc_binary_immediate(info->op, v, wide, ppc_prefixed(emit));
    case ANVIL_MIR_OP_SCALAR:
        return info->ir_op == ANVIL_OP_ROTL;
    default: {
        const anvil_mir_vreg_info_t *lhs_info = anvil_mir_get_vreg_info(emit->mir, lhs);
        if (!anvil_mir_op_is_compare(info->op) || !lhs_info || lhs_info->reg_class != ANVIL_MIR_REG_GPR)
            return false;
        return ppc_compare_immediate(value, wide, anvil_mir_op_is_unsigned_compare(info->op));
    }
    }
}

/* c - x as subfic (ppc_takes_immediate). */
static bool ppc_lhs_immediate(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, int64_t *out)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    int64_t value;
    if (info->op != ANVIL_MIR_OP_SUB || !anvil_mir_isel_constant(&emit->isel, lhs, &value) || !ppc_takes_immediate((void *)emit, index, info, 0, value))
        return false;
    *out = ppc_imm_in_width(value, ppc_operand_wide(emit, lhs));
    return true;
}

static bool ppc_rhs_immediate(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, int64_t *out)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0);
    anvil_mir_vreg_t rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    int64_t value;
    if (!anvil_mir_isel_constant(&emit->isel, rhs, &value) || !ppc_takes_immediate((void *)emit, index, info, 1, value))
        return false;
    *out = ppc_imm_in_width(value, ppc_operand_wide(emit, lhs));
    return true;
}

/* The count of a doubleword shift left by a constant, or of a multiply by
 * a power of two (printed as that shift), at `index`; -1 for anything
 * else. */
static int ppc_left_shift_count(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    int64_t imm;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(emit->mir, info->def);
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || def->size_bits != 64 || !ppc_rhs_immediate(emit, index, info, &imm))
        return -1;
    if (info->op == ANVIL_MIR_OP_SHL)
        return (int)(imm & 63);
    return info->op == ANVIL_MIR_OP_MUL ? ppc_pow2_shift(imm, true) : -1;
}

/* Whether `op` (a load or store mnemonic) has an update form taking
 * displacement `disp`. */
static bool ppc_has_update_form(const char *op, int64_t disp)
{
    static const char *const forms[] = {"lbz", "lhz", "lha", "lwz", "lfs", "lfd", "stb", "sth", "stw", "stfs", "stfd", "ld", "std"};
    return ppc_simm16(disp) && ppc_in_list(forms, sizeof(forms) / sizeof(forms[0]), op, strlen(op)) && ppc_form_encodes_multiple(op, (uint64_t)disp);
}

/* `addi r, r, disp` whose register's next use in the block is an access at
 * 0(r) (no index): the access in its update form does both (EA = r +
 * disp, then r = EA), the add printing nothing.  A load's target must
 * differ from the base. */
static bool ppc_fuse_update(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, int64_t disp)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    const anvil_regalloc_assignment_t *d = anvil_mir_get_assignment(emit->mir, info->def), *a = anvil_mir_get_assignment(emit->mir, lhs);
    if (!d || !a || d->spilled || a->spilled || d->phys_reg != a->phys_reg)
        return false;
    int reg = d->phys_reg;
    bool writes;
    anvil_mir_instr_info_t next;
    size_t at = anvil_mir_isel_next_gpr_access(emit->mir, instr_index, reg, &writes);
    if (at == SIZE_MAX || !anvil_mir_get_instr_info(emit->mir, at, &next) || next.index_scale || (next.has_imm && next.imm != 0) ||
        (next.op != ANVIL_MIR_OP_LOAD && next.op != ANVIL_MIR_OP_STORE) || next.byte_reversed)
        return false;
    anvil_mir_vreg_t base = anvil_mir_get_instr_use(emit->mir, at, anvil_mir_op_address_operand(next.op));
    anvil_mir_vreg_t value = next.op == ANVIL_MIR_OP_LOAD ? next.def : anvil_mir_get_instr_use(emit->mir, at, 0);
    const anvil_regalloc_assignment_t *b = anvil_mir_get_assignment(emit->mir, base), *v = anvil_mir_get_assignment(emit->mir, value);
    const anvil_mir_vreg_info_t *vi = anvil_mir_get_vreg_info(emit->mir, value);
    if (!b || !v || !vi || b->spilled || v->spilled || b->phys_reg != reg || (vi->reg_class == ANVIL_MIR_REG_GPR && v->phys_reg == reg) ||
        !anvil_mir_isel_whole_address(&emit->isel, base))
        return false;
    int size = anvil_mir_size_bytes(vi->size_bits);
    const char *op = next.op == ANVIL_MIR_OP_LOAD ? ppc_load_op(emit->desc, vi->reg_class, size, vi->is_signed) : ppc_store_op(emit->desc, vi->reg_class, size);
    if (!ppc_has_update_form(op, disp) || emit->update_disps[at] != PPC_NO_UPDATE)
        return false;
    emit->update_disps[at] = (int32_t)disp;
    return true;
}

/* The integer operation just printed (its mnemonic at `at`, `length`
 * characters) has a record form, `spelling`, setting CR0 from the result:
 * offered when the result fills the register, which is what CR0
 * compares.  A NULL spelling: the form printed records already. */
static void ppc_offer_record(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info, size_t at, size_t length, const char *spelling)
{
    const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(emit->mir, info->def);
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(emit->mir, info->def);
    int bytes = ppc_is_64(emit) ? 8 : 4;
    /* The whole register compares with zero: a full-width result, or one
     * zero above its width (== / != 0 alike at either width). */
    if (def && assignment && !assignment->spilled && def->reg_class == ANVIL_MIR_REG_GPR &&
        (def->size_bits == bytes * 8 || anvil_mir_isel_zero_extended(&emit->isel, info->def)))
        anvil_print_flags_offer(&emit->flags, assignment->phys_reg, bytes, at, length, spelling);
}

/* The high word cleared after a 32-bit form that leaves it nonzero, where
 * ppc_clears_high_word holds; CR0 may then come from the clearing. */
static void ppc_clear_high_word(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info, const char *dst)
{
    if (!ppc_clears_high_word(emit, info->def))
        return;
    ppc_offer_record(emit, info, emit->code.len + 1, strlen("rldicl"), "rldicl.");
    anvil_strbuf_appendf(&emit->code, "\trldicl %s, %s, 0, 32\n", dst, dst);
}

/* Prints rotate-and-mask `rm` of `src` into the result of `info`: one
 * instruction, or for a 64-bit mask no one form takes two: rldicl then
 * rldicr for a run inside the register; for one wrapping around, rldicl
 * rotating it to end at bit 63 (by end + 1 more) and a rotation back. */
static bool ppc_emit_rotate_mask(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info, const char *dst, const char *src,
                                 const anvil_rotate_mask_t *rm)
{
    ppc_rotate_form_t form;
    unsigned begin, end;
    if (ppc_rotate_mask_form(rm, &form)) {
        bool wraps = ppc_rotate_form_wraps(&form);
        if (!wraps || !ppc_is_64(emit))
            ppc_offer_record(emit, info, emit->code.len + 1, strlen(form.mnemonic), form.record);
        if (form.both)
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %u, %u, %u\n", form.mnemonic, dst, src, rm->rotate, form.begin, form.end);
        else
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %u, %u\n", form.mnemonic, dst, src, rm->rotate, form.begin);
        if (wraps)
            ppc_clear_high_word(emit, info, dst);
        return true;
    }
    if (rm->width != 64 || !anvil_rotate_mask_range(rm, &begin, &end))
        return false;
    if (begin <= end) {
        anvil_strbuf_appendf(&emit->code, "\trldicl %s, %s, %u, %u\n", dst, src, rm->rotate, begin);
        ppc_offer_record(emit, info, emit->code.len + 1, strlen("rldicr"), "rldicr.");
        anvil_strbuf_appendf(&emit->code, "\trldicr %s, %s, 0, %u\n", dst, dst, end);
    } else {
        anvil_strbuf_appendf(&emit->code, "\trldicl %s, %s, %u, %u\n", dst, src, (rm->rotate + end + 1) % 64, begin - end - 1);
        ppc_offer_record(emit, info, emit->code.len + 1, strlen("rldicl"), "rldicl.");
        anvil_strbuf_appendf(&emit->code, "\trldicl %s, %s, %u, 0\n", dst, dst, 63 - end);
    }
    return true;
}

static bool ppc_spells_insert(void *ctx, const anvil_rotate_mask_t *rm)
{
    (void)ctx;
    unsigned begin, end;
    if (!anvil_rotate_mask_range(rm, &begin, &end))
        return false;
    return rm->width == 32 || (begin <= end && end == 63 - rm->rotate);
}

static bool ppc_counter_free(const ppc_mir_emit_t *emit, size_t index)
{
    return index == SIZE_MAX || !emit->counter_roles || emit->counter_roles[index] == ANVIL_MIR_COUNTER_NONE;
}

/* Whether instruction `index` prints as part of another: a pending fold
 * printing there or taking it, the loop counter, or an access with update;
 * or of a carry chain as well (ppc_claimed).  SIZE_MAX is none. */
static bool ppc_folded(const ppc_mir_emit_t *emit, size_t index)
{
    if (index == SIZE_MAX)
        return false;
    size_t pending[] = {emit->rotate_target, emit->rotate_skip, emit->madd_target, emit->insert.insert, emit->complement_at, emit->widening_at,
                        emit->widening_skip, emit->test_at};
    for (size_t p = 0; p < sizeof(pending) / sizeof(pending[0]); p++)
        if (pending[p] == index)
            return true;
    return anvil_bitfield_insert_member(&emit->insert, index) || !ppc_counter_free(emit, index) || emit->update_disps[index] != PPC_NO_UPDATE;
}

static bool ppc_claimed(const ppc_mir_emit_t *emit, size_t index)
{
    return ppc_folded(emit, index) || anvil_mir_isel_carry_claims(&emit->carry, index);
}

/* The first instruction of a bit-field insert (anvil_mir_bitfield_insert)
 * no pending fold reads: the others print nothing, the OR rlwimi or
 * rldimi (whose mask ends where the rotation puts the field's bit 0). */
static bool ppc_start_insert(ppc_mir_emit_t *emit, size_t instr_index)
{
    anvil_bitfield_insert_t found;
    if (emit->insert.insert != SIZE_MAX || !anvil_mir_bitfield_insert(emit->mir, &emit->isel, instr_index, 32, ppc_spells_insert, NULL, &found))
        return false;
    for (size_t m = 0; m <= found.count; m++)
        if (ppc_claimed(emit, m < found.count ? found.members[m] : found.insert))
            return false;
    emit->insert = found;
    return true;
}

/* The OR of a bit-field insert: base copied into the result unless there,
 * then the field rotated and inserted under the mask. */
static void ppc_emit_insert(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    anvil_bitfield_insert_t insert = emit->insert;
    emit->insert.insert = SIZE_MAX;
    const char *dst = ppc_reg_name(emit, info->def), *base = ppc_reg_name(emit, insert.base), *field = ppc_reg_name(emit, insert.field);
    unsigned begin, end;
    if (emit->failed || !anvil_rotate_mask_range(&insert.rm, &begin, &end)) {
        emit->failed = true;
        return;
    }
    if (strcmp(dst, base) != 0)
        anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", dst, base);
    if (insert.rm.width == 64) {
        anvil_strbuf_appendf(&emit->code, "\trldimi %s, %s, %u, %u\n", dst, field, insert.rm.rotate, begin);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\trlwimi %s, %s, %u, %u, %u\n", dst, field, insert.rm.rotate, begin, end);
    /* The high word is base's, but under a wrapping mask. */
    if (begin > end || !anvil_mir_isel_zero_extended(&emit->isel, insert.base))
        ppc_clear_high_word(emit, info, dst);
}

/* A complement fold (anvil_mir_isel_complement): andc, orc or eqv at the
 * logic operation, nand, nor or eqv at the complement of one. */
static bool ppc_start_complement(ppc_mir_emit_t *emit, size_t instr_index)
{
    static const char *const records[2][3] = {{"andc.", "orc.", "eqv."}, {"nand.", "nor.", "eqv."}};
    anvil_mir_isel_complement_t found;
    if (emit->complement_at != SIZE_MAX || !anvil_mir_isel_complement(emit->mir, &emit->isel, instr_index, &found) || ppc_claimed(emit, instr_index) ||
        ppc_claimed(emit, found.at))
        return false;
    emit->complement_at = found.at;
    emit->complement_record = records[found.result][found.logic == ANVIL_MIR_OP_AND ? 0 : found.logic == ANVIL_MIR_OP_OR ? 1 : 2];
    emit->complement_operands[0] = found.operands[0];
    emit->complement_operands[1] = found.operands[1];
    return true;
}

static void ppc_emit_complement(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    emit->complement_at = SIZE_MAX;
    const char *dst = ppc_reg_name(emit, info->def), *a = ppc_reg_name(emit, emit->complement_operands[0]);
    const char *b = ppc_reg_name(emit, emit->complement_operands[1]);
    if (emit->failed)
        return;
    /* The mnemonic is the record form without its dot. */
    size_t length = strlen(emit->complement_record) - 1;
    ppc_offer_record(emit, info, emit->code.len + 1, length, emit->complement_record);
    anvil_strbuf_appendf(&emit->code, "\t%.*s %s, %s, %s\n", (int)length, emit->complement_record, dst, a, b);
}

static bool ppc_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                 const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info);

/* Whether the sign extension at `index` prints an instruction: its own, or
 * the mr of a copy of a value already extended into another register
 * (ppc_emit_gpr_extend). */
static bool ppc_extension_prints(ppc_mir_emit_t *emit, size_t index)
{
    anvil_mir_instr_info_t extension;
    if (!anvil_mir_get_instr_info(emit->mir, index, &extension))
        return false;
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *src_info = src == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(emit->mir, src);
    const anvil_mir_vreg_info_t *dst_info = anvil_mir_get_vreg_info(emit->mir, extension.def);
    if (!src_info || !dst_info)
        return false;
    return !ppc_extension_copies(emit, &emit->isel, index, extension.op, src, src_info, dst_info) ||
           strcmp(ppc_reg_name(emit, extension.def), ppc_reg_name(emit, src)) != 0;
}

/* The first sign extension of a 64-bit product of two words extended so
 * (anvil_mir_isel_widening_multiply): both print nothing, the product
 * mullw, which in 64-bit mode leaves the whole signed product of the low
 * words.  No unsigned form (mulhwu gives only the high word).  Only where
 * an extension would print: of words already extended in place, mulld
 * costs the same and stays free to become maddld. */
static bool ppc_start_widening(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (info->op != ANVIL_MIR_OP_SEXT || !ppc_is_64(emit) || emit->widening_at != SIZE_MAX)
        return false;
    anvil_mir_widening_t found;
    size_t other, at = anvil_mir_isel_widening_start(emit->mir, &emit->isel, instr_index, &found, &other);
    if (at == SIZE_MAX || !found.is_signed[0] || !found.is_signed[1] || ppc_claimed(emit, instr_index) || ppc_claimed(emit, other) ||
        ppc_claimed(emit, at) || (!ppc_extension_prints(emit, instr_index) && !ppc_extension_prints(emit, other)))
        return false;
    emit->widening_at = at;
    emit->widening_skip = other;
    emit->widening_sources[0] = found.source[0];
    emit->widening_sources[1] = found.source[1];
    return true;
}

static void ppc_emit_widening(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    emit->widening_at = SIZE_MAX;
    const char *dst = ppc_reg_name(emit, info->def), *a = ppc_reg_name(emit, emit->widening_sources[0]);
    const char *b = ppc_reg_name(emit, emit->widening_sources[1]);
    if (!emit->failed)
        anvil_strbuf_appendf(&emit->code, "\tmullw %s, %s, %s\n", dst, a, b);
}

/* The shift, mask or zero extension at `instr_index` composed with its
 * only reader into one rotate-and-mask (anvil_mir_rotate_mask_pair) the
 * reader prints: this one prints nothing. */
static bool ppc_start_rotate_pair(ppc_mir_emit_t *emit, size_t instr_index)
{
    size_t reader, between;
    anvil_mir_vreg_t source;
    anvil_rotate_mask_t rm;
    ppc_rotate_form_t form;
    if (emit->rotate_target != SIZE_MAX || !ppc_counter_free(emit, instr_index) ||
        !anvil_mir_rotate_mask_pair(emit->mir, &emit->isel, instr_index, 32, &rm, &reader, &between, &source) || !ppc_rotate_mask_form(&rm, &form) ||
        ppc_claimed(emit, reader) || (between != SIZE_MAX && ppc_claimed(emit, between)))
        return false;
    emit->rotate_target = reader;
    emit->rotate_skip = between;
    emit->rotate_source = source;
    emit->rotate = rm;
    return true;
}

/* Whether the instruction chained to a carry step prints with it: none
 * folds it otherwise. */
static bool ppc_chained_free(const ppc_mir_emit_t *emit, const anvil_mir_isel_carry_t *carry)
{
    return carry->chained != SIZE_MAX && !ppc_folded(emit, carry->chained);
}

/* Whether y, chained to a carry step, is in a register. */
static bool ppc_addend_in_register(const ppc_mir_emit_t *emit, const anvil_mir_isel_carry_t *carry)
{
    int64_t constant;
    return ppc_chained_free(emit, carry) &&
           (!anvil_mir_isel_constant(&emit->isel, carry->addend, &constant) || anvil_mir_isel_materialize(&emit->isel, carry->addend));
}

/* x, what a carry step adds the carry to, when it is a constant held in no
 * register (`out`, in the operation's width). */
static bool ppc_incoming_immediate(const ppc_mir_emit_t *emit, const anvil_mir_isel_carry_t *carry, int64_t *out)
{
    int64_t constant;
    if (!anvil_mir_isel_constant(&emit->isel, carry->incoming, &constant) || anvil_mir_isel_materialize(&emit->isel, carry->incoming))
        return false;
    *out = ppc_imm_in_width(constant, ppc_operand_wide(emit, carry->incoming));
    return true;
}

/* What prints a chain found at `source` (anvil_mir_isel_carry_next), on
 * full-register values, CA being the carry out of the whole register: at
 * a chain, addc or addic (subfc, subfic, or addic of the negated constant:
 * a - c borrows exactly when a + -c does not carry, for c != 0; a constant
 * past 16 bits read from its register or built in r0 for addc); at a
 * step's compare, for a subtract of the condition, the same subtract into
 * r0 (no compare leaves CA as a u< b, what an add with carry reads).  The
 * instructions involved count nothing and the source and step fold into
 * nothing else; x, what the step adds the carry to, is in a register, is
 * zero (0 - borrow, 0 - y - borrow, 0 + y + carry) or is an immediate li
 * puts in r0 (li leaves CA). */
static bool ppc_carry_accept(void *printer, anvil_mir_isel_carry_kind_t kind, size_t source, const anvil_mir_isel_carry_t *carry)
{
    const ppc_mir_emit_t *emit = printer;
    anvil_mir_instr_info_t info;
    int64_t imm, constant;
    if (!anvil_mir_get_instr_info(emit->mir, source, &info))
        return false;
    anvil_mir_vreg_t operand = kind == ANVIL_MIR_CARRY_CHAIN ? info.def : anvil_mir_get_instr_use(emit->mir, source, 0);
    const anvil_mir_vreg_info_t *sized = anvil_mir_get_vreg_info(emit->mir, operand);
    if (!sized || sized->size_bits != (ppc_is_64(emit) ? 64u : 32u) || ppc_claimed(emit, source) || ppc_claimed(emit, carry->compare) ||
        ppc_claimed(emit, carry->extension) || ppc_claimed(emit, carry->step) || !ppc_counter_free(emit, carry->chained) ||
        !ppc_counter_free(emit, carry->constant))
        return false;
    if (ppc_incoming_immediate(emit, carry, &constant) &&
        (!ppc_simm16(constant) || (constant == 0 && !carry->subtract && !ppc_addend_in_register(emit, carry))))
        return false;
    bool immediate = ppc_rhs_immediate(emit, source, &info, &imm);
    if (kind == ANVIL_MIR_CARRY_CHAIN)
        return !immediate || info.op == ANVIL_MIR_OP_ADD || (imm != 0 && imm != INT64_MIN);
    return carry->subtract && ((info.op == ANVIL_MIR_OP_CMP_ULT && (!immediate || (imm != 0 && imm != INT64_MIN && ppc_simm16(-imm)))) ||
                               (info.op == ANVIL_MIR_OP_CMP_UGT && !immediate));
}

static void ppc_emit_carry_source(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    bool subtract = info->op == ANVIL_MIR_OP_SUB;
    int64_t imm;
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    const char *dst = ppc_reg_name(emit, info->def);
    if (ppc_lhs_immediate(emit, index, info, &imm)) {
        anvil_strbuf_appendf(&emit->code, "\tsubfic %s, %s, %lld\n", dst, ppc_reg_name(emit, rhs), (long long)imm);
        return;
    }
    const char *a = ppc_reg_name(emit, lhs);
    /* A constant some other reader keeps in a register (the carry's
     * compare) is read from there. */
    if (ppc_rhs_immediate(emit, index, info, &imm) && !anvil_mir_isel_materialize(&emit->isel, rhs)) {
        int64_t addend = subtract ? -imm : imm;
        if (ppc_simm16(addend)) {
            anvil_strbuf_appendf(&emit->code, "\taddic %s, %s, %lld\n", dst, a, (long long)addend);
            return;
        }
        ppc_emit_load_imm(emit, PPC_SCRATCH_GPR, addend);
        anvil_strbuf_appendf(&emit->code, "\taddc %s, %s, %s\n", dst, a, ppc_gpr_names[PPC_SCRATCH_GPR]);
    } else if (subtract)
        anvil_strbuf_appendf(&emit->code, "\tsubfc %s, %s, %s\n", dst, ppc_reg_name(emit, rhs), a);
    else
        anvil_strbuf_appendf(&emit->code, "\taddc %s, %s, %s\n", dst, a, ppc_reg_name(emit, rhs));
}

/* The compare of a step (a u< b, b u> a) as a - b into r0: CA is 1 when
 * nothing is borrowed. */
static void ppc_emit_carry_flags(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, index, 0), rhs = anvil_mir_get_instr_use(emit->mir, index, 1);
    anvil_mir_vreg_t below = info->op == ANVIL_MIR_OP_CMP_UGT ? rhs : lhs, above = below == lhs ? rhs : lhs;
    const char *scratch = ppc_gpr_names[PPC_SCRATCH_GPR], *a = ppc_reg_name(emit, below);
    int64_t imm;
    if (below == lhs && ppc_rhs_immediate(emit, index, info, &imm))
        anvil_strbuf_appendf(&emit->code, "\taddic %s, %s, %lld\n", scratch, a, (long long)-imm);
    else
        anvil_strbuf_appendf(&emit->code, "\tsubfc %s, %s, %s\n", scratch, ppc_reg_name(emit, above), a);
}

/* x + CA, x - borrow (x + CA - 1), and y added (subtracted) as well when
 * chained: adde, subfe, or for y = 0 or -1 addze and addme, into the
 * chained instruction's register; otherwise addze or addme into the step's.
 * x = 0 held in no register: addze and subfze of y, or -borrow as subfe
 * of a register from itself; another such constant goes into r0 first. */
static void ppc_emit_carry_step(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    anvil_mir_isel_carry_t carry = emit->carry.carry;
    int64_t y, constant = 0;
    bool immediate = ppc_incoming_immediate(emit, &carry, &constant), zero = immediate && constant == 0;
    const char *x = zero ? NULL : immediate ? ppc_gpr_names[PPC_SCRATCH_GPR] : ppc_reg_name(emit, carry.incoming);
    if (immediate && !zero)
        anvil_strbuf_appendf(&emit->code, "\tli %s, %lld\n", x, (long long)constant);
    anvil_mir_instr_info_t chained;
    if (ppc_chained_free(emit, &carry) && anvil_mir_get_instr_info(emit->mir, carry.chained, &chained)) {
        const char *dst = ppc_reg_name(emit, chained.def);
        bool known = anvil_mir_isel_constant(&emit->isel, carry.addend, &y);
        y = known ? ppc_imm_in_width(y, ppc_operand_wide(emit, carry.addend)) : 0;
        if (!zero && known && (y == 0 || y == -1)) {
            /* x + 0 + CA, x + -1 + CA; x - 0 - borrow, x - -1 - borrow. */
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", (y == 0) != carry.subtract ? "addze" : "addme", dst, x);
            anvil_mir_isel_carry_took_chained(&emit->carry);
            return;
        }
        if (ppc_addend_in_register(emit, &carry)) {
            const char *addend = ppc_reg_name(emit, carry.addend);
            if (zero)
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", carry.subtract ? "subfze" : "addze", dst, addend);
            else if (carry.subtract)
                anvil_strbuf_appendf(&emit->code, "\tsubfe %s, %s, %s\n", dst, addend, x);
            else
                anvil_strbuf_appendf(&emit->code, "\tadde %s, %s, %s\n", dst, x, addend);
            anvil_mir_isel_carry_took_chained(&emit->carry);
            return;
        }
    }
    const char *step = ppc_reg_name(emit, info->def);
    if (zero)
        anvil_strbuf_appendf(&emit->code, "\tsubfe %s, %s, %s\n", step, step, step);
    else
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", carry.subtract ? "addme" : "addze", step, x);
}

bool ppc_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)mir;
    (void)index;
    return info->op == ANVIL_MIR_OP_ADD || info->op == ANVIL_MIR_OP_SUB || info->op == ANVIL_MIR_OP_AND || info->op == ANVIL_MIR_OP_OR ||
           info->op == ANVIL_MIR_OP_XOR;
}

/* anvil_mir_keeps_flags_fn: what prints without a record form or a compare
 * (the explicit-flags rule), but AND (andi. records CR0) and the integer
 * divisions and remainders. */
bool ppc_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)index;
    switch (info->op) {
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return false;
    default:
        return anvil_mir_isel_leaves_explicit_flags(mir, info);
    }
}

/* x & c tested against zero (anvil_mir_isel_and_test) with c within one
 * halfword of the low word: andi. or andis. into r0 (never allocated)
 * records CR0, EQ exactly when the bits are all zero. */
static bool ppc_and_test(ppc_mir_emit_t *emit, size_t instr_index, const char *source, bool wide)
{
    int64_t mask;
    if (emit->test_at != SIZE_MAX)
        return false;
    size_t reader = anvil_mir_isel_and_test(emit->mir, &emit->isel, instr_index, ppc_keeps_flags, NULL, &mask);
    uint64_t bits = wide ? (uint64_t)mask : (uint32_t)mask;
    if (reader == SIZE_MAX || ppc_claimed(emit, reader) || !bits || ((bits & ~UINT64_C(0xFFFF)) && (bits & ~UINT64_C(0xFFFF0000))))
        return false;
    bool low = (bits & ~UINT64_C(0xFFFF)) == 0;
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %llu\n", low ? "andi." : "andis.", ppc_gpr_names[0], source,
                         (unsigned long long)(low ? bits : bits >> 16));
    emit->test_at = reader;
    return true;
}

static void ppc_emit_binary(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t lhs;
    anvil_mir_vreg_t rhs;
    if (!ppc_get_uses2(emit->mir, instr_index, &lhs, &rhs)) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    if (!def_info)
        return;

    const char *dst = ppc_reg_name(emit, info->def);
    const char *a = ppc_reg_name(emit, lhs);
    const char *b = ppc_reg_name(emit, rhs);
    if (emit->failed)
        return;

    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        const char *op = NULL;
        bool single = def_info->size_bits == 32;
        switch (info->op) {
        case ANVIL_MIR_OP_ADD:
            op = single ? "fadds" : "fadd";
            break;
        case ANVIL_MIR_OP_SUB:
            op = single ? "fsubs" : "fsub";
            break;
        case ANVIL_MIR_OP_MUL:
            op = single ? "fmuls" : "fmul";
            break;
        case ANVIL_MIR_OP_DIV:
        case ANVIL_MIR_OP_FDIV:
            op = single ? "fdivs" : "fdiv";
            break;
        default:
            break;
        }
        if (!op) {
            emit->failed = true;
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", op, dst, a, b);
        return;
    }

    if (instr_index == emit->extswsli_target) {
        /* The sign extension before printed nothing: both in one. */
        emit->extswsli_target = SIZE_MAX;
        int count = ppc_left_shift_count(emit, instr_index, info);
        const char *source = ppc_reg_name(emit, emit->extswsli_source);
        if (count < 0)
            emit->failed = true;
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\textswsli %s, %s, %d\n", dst, source, count);
        return;
    }

    if (instr_index == emit->madd_target) {
        emit->madd_target = SIZE_MAX;
        const char *f0 = ppc_reg_name(emit, emit->madd_factors[0]), *f1 = ppc_reg_name(emit, emit->madd_factors[1]);
        const char *c = ppc_reg_name(emit, emit->madd_addend);
        if (!emit->failed)
            anvil_strbuf_appendf(&emit->code, "\tmaddld %s, %s, %s, %s\n", dst, f0, f1, c);
        return;
    }
    /* ISA 3.0 adds a product of two registers in one instruction (low
     * doubleword, also right for words); it has no subtracting form.  One
     * product pending at a time. */
    bool counter = !ppc_counter_free(emit, instr_index);
    if (info->op == ANVIL_MIR_OP_MUL && (emit->features & ANVIL_FEATURE_PPC_ISA300) && emit->madd_target == SIZE_MAX && !counter) {
        bool subtract;
        anvil_mir_vreg_t addend;
        size_t reader = anvil_mir_isel_multiply_add(emit->mir, &emit->isel, instr_index, &subtract, &addend);
        if (reader != SIZE_MAX && !subtract && !ppc_claimed(emit, reader)) {
            emit->madd_target = reader;
            emit->madd_factors[0] = lhs;
            emit->madd_factors[1] = rhs;
            emit->madd_addend = addend;
            return;
        }
    }

    if (instr_index == emit->rotate_target) {
        /* The shift or mask before printed nothing: both in one. */
        emit->rotate_target = SIZE_MAX;
        const char *src = ppc_reg_name(emit, emit->rotate_source);
        if (emit->failed || !ppc_emit_rotate_mask(emit, info, dst, src, &emit->rotate))
            emit->failed = true;
        return;
    }
    if (ppc_start_rotate_pair(emit, instr_index))
        return;

    bool wide = ppc_is_64(emit) && def_info->size_bits > 32;
    int64_t imm;
    if (ppc_lhs_immediate(emit, instr_index, info, &imm)) {
        anvil_strbuf_appendf(&emit->code, "\tsubfic %s, %s, %lld\n", dst, b, (long long)imm);
        return;
    }
    const anvil_regalloc_assignment_t *base = ppc_assignment_checked(emit, lhs);
    if (base && ppc_rhs_immediate(emit, instr_index, info, &imm)) {
        bool operand_wide = ppc_operand_wide(emit, lhs);
        int bits = operand_wide ? 64 : 32;
        switch (info->op) {
        case ANVIL_MIR_OP_ADD:
        case ANVIL_MIR_OP_SUB:
            /* addi reads register 0 as the literal zero. */
            if (base->phys_reg == PPC_SCRATCH_GPR)
                break;
            int64_t addend = info->op == ANVIL_MIR_OP_ADD ? imm : -imm;
            /* Past 16 bits: addis or paddi (ppc_takes_immediate took it). */
            if (!ppc_simm16(addend)) {
                if (!ppc_emit_add_single(emit, dst, a, addend))
                    emit->failed = true;
                return;
            }
            if (ppc_fuse_update(emit, instr_index, info, addend))
                return;
            ppc_offer_record(emit, info, emit->code.len + 1, 4, "addic.");
            anvil_strbuf_appendf(&emit->code, "\taddi %s, %s, %lld\n", dst, a, (long long)addend);
            return;
        case ANVIL_MIR_OP_MUL: {
            int shift = ppc_pow2_shift(imm, operand_wide);
            if (shift >= 0)
                anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %d\n", ppc_form(PPC_SHL_IMMEDIATE, operand_wide), dst, a, shift);
            else
                anvil_strbuf_appendf(&emit->code, "\tmulli %s, %s, %lld\n", dst, a, (long long)imm);
            return;
        }
        case ANVIL_MIR_OP_AND:
            if (ppc_and_test(emit, instr_index, a, operand_wide))
                return;
            if (!ppc_uimm16(imm)) {
                /* A contiguous mask: rotate by 0 and mask. */
                anvil_rotate_mask_t rm;
                if (!anvil_rotate_mask_of(info->op, imm, (unsigned)bits, (unsigned)bits, &rm) || !ppc_emit_rotate_mask(emit, info, dst, a, &rm))
                    emit->failed = true;
                return;
            }
            /* andi. also records CR0, which carries nothing here. */
            anvil_strbuf_appendf(&emit->code, "\tandi. %s, %s, %lld\n", dst, a, (long long)imm);
            ppc_offer_record(emit, info, 0, 0, NULL);
            return;
        case ANVIL_MIR_OP_OR:
            anvil_strbuf_appendf(&emit->code, "\tori %s, %s, %lld\n", dst, a, (long long)imm);
            return;
        case ANVIL_MIR_OP_XOR:
            anvil_strbuf_appendf(&emit->code, "\txori %s, %s, %lld\n", dst, a, (long long)imm);
            return;
        case ANVIL_MIR_OP_SHL:
        case ANVIL_MIR_OP_SHR:
        case ANVIL_MIR_OP_SAR: {
            int count = (int)(imm & (bits - 1));
            const char *op = info->op == ANVIL_MIR_OP_SHL ? (ppc_form(PPC_SHL_IMMEDIATE, operand_wide))
                           : info->op == ANVIL_MIR_OP_SHR ? (ppc_form(PPC_SHR_IMMEDIATE, operand_wide)) : (ppc_form(PPC_SAR_IMMEDIATE, operand_wide));
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %d\n", op, dst, a, count);
            return;
        }
        default:
            break;
        }
    }
    switch (info->op) {
    case ANVIL_MIR_OP_ADD:
        ppc_offer_record(emit, info, emit->code.len + 1, 3, "add.");
        anvil_strbuf_appendf(&emit->code, "\tadd %s, %s, %s\n", dst, a, b);
        break;
    case ANVIL_MIR_OP_SUB:
        ppc_offer_record(emit, info, emit->code.len + 1, 4, "subf.");
        anvil_strbuf_appendf(&emit->code, "\tsubf %s, %s, %s\n", dst, b, a);
        break;
    case ANVIL_MIR_OP_MUL:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_MUL, wide), dst, a, b);
        break;
    case ANVIL_MIR_OP_DIV:
    case ANVIL_MIR_OP_SDIV:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_DIV, wide), dst, a, b);
        break;
    case ANVIL_MIR_OP_UDIV:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_DIV_UNSIGNED, wide), dst, a, b);
        break;
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD: {
        bool is_unsigned = info->op == ANVIL_MIR_OP_UMOD;
        /* ISA 3.0 remainders (a word's upper half undefined, like
         * divw's, which no reader of a word reads). */
        if (emit->features & ANVIL_FEATURE_PPC_ISA300) {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(is_unsigned ? PPC_MOD_UNSIGNED : PPC_MOD, wide), dst, a, b);
            break;
        }
        /* r0: the operands may sit in the spill scratch registers. */
        anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %s, %s\n", ppc_form(is_unsigned ? PPC_DIV_UNSIGNED : PPC_DIV, wide), a, b);
        anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %%r0, %s\n", ppc_form(PPC_MUL, wide), b);
        anvil_strbuf_appendf(&emit->code, "\tsubf %s, %%r0, %s\n", dst, a);
        break;
    }
    case ANVIL_MIR_OP_AND:
        ppc_offer_record(emit, info, emit->code.len + 1, 3, "and.");
        anvil_strbuf_appendf(&emit->code, "\tand %s, %s, %s\n", dst, a, b);
        break;
    case ANVIL_MIR_OP_OR:
        ppc_offer_record(emit, info, emit->code.len + 1, 2, "or.");
        anvil_strbuf_appendf(&emit->code, "\tor %s, %s, %s\n", dst, a, b);
        break;
    case ANVIL_MIR_OP_XOR:
        ppc_offer_record(emit, info, emit->code.len + 1, 3, "xor.");
        anvil_strbuf_appendf(&emit->code, "\txor %s, %s, %s\n", dst, a, b);
        break;
    case ANVIL_MIR_OP_SHL:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_SHL, wide), dst, a, b);
        break;
    case ANVIL_MIR_OP_SHR:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_SHR, wide), dst, a, b);
        break;
    case ANVIL_MIR_OP_SAR:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_form(PPC_SAR, wide), dst, a, b);
        break;
    default:
        emit->failed = true;
        break;
    }
}

/* A compare into CR0 sets its LT, GT and EQ bits (0, 1, 2), fcmpu its
 * unordered bit (3) too: a code is one bit set or clear (value: bit * 2,
 * plus 1 for clear), the text after "b" of its branch. */
static const anvil_mir_cond_code_t condition_codes[] = {
    {"lt", MIR_LT, ANVIL_MIR_ORDERS_INTEGER, 0},     {"ge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 1},
    {"gt", MIR_GT, ANVIL_MIR_ORDERS_INTEGER, 2},     {"le", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 3},
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_INTEGER, 4},     {"ne", MIR_LT | MIR_GT, ANVIL_MIR_ORDERS_INTEGER, 5},
    {"lt", MIR_LT, ANVIL_MIR_ORDERS_FP, 0},          {"ge", MIR_GT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 1},
    {"gt", MIR_GT, ANVIL_MIR_ORDERS_FP, 2},          {"le", MIR_LT | MIR_EQ | MIR_UN, ANVIL_MIR_ORDERS_FP, 3},
    {"eq", MIR_EQ, ANVIL_MIR_ORDERS_FP, 4},          {"ne", MIR_LT | MIR_GT | MIR_UN, ANVIL_MIR_ORDERS_FP, 5},
    {"un", MIR_UN, ANVIL_MIR_ORDERS_FP, 6},          {"nu", MIR_LT | MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 7},
};

static const anvil_mir_cond_table_t conditions = {condition_codes, sizeof(condition_codes) / sizeof(condition_codes[0])};

/* The CR bit a condition of two outcomes is combined into (CR5's first,
 * volatile in every PowerPC ABI). */
enum { PPC_CR_COMBINED = 20 };

/* A condition code's CR0 bit and polarity: value bit * 2, plus 1 where the
 * condition is that bit clear. */
static int ppc_code_bit(const anvil_mir_cond_code_t *code)
{
    return code->value / 2;
}

static bool ppc_code_negated(const anvil_mir_cond_code_t *code)
{
    return code->value % 2;
}

/* The CR bit holding `cond` after a compare into CR0, and whether the
 * condition is that bit clear: one of CR0's, or PPC_CR_COMBINED set to the
 * OR of two of them (cror), to one (creqv) or to zero (crxor). */
static bool ppc_cond_bit(ppc_mir_emit_t *emit, anvil_mir_cond_t cond, int *bit, bool *negated)
{
    const anvil_mir_cond_code_t *code = anvil_mir_cond_code(&conditions, cond);
    anvil_mir_cond_union_t decided;
    *bit = PPC_CR_COMBINED;
    *negated = false;
    if (code) {
        *bit = ppc_code_bit(code);
        *negated = ppc_code_negated(code);
    } else if (anvil_mir_cond_always(cond) || anvil_mir_cond_never(cond)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %d, %d, %d\n", anvil_mir_cond_always(cond) ? "creqv" : "crxor", PPC_CR_COMBINED, PPC_CR_COMBINED,
                             PPC_CR_COMBINED);
    } else if (anvil_mir_cond_union(&conditions, cond, &decided) && decided.count == 2 && !ppc_code_negated(decided.code[0]) &&
               !ppc_code_negated(decided.code[1])) {
        anvil_strbuf_appendf(&emit->code, "\tcror %d, %d, %d\n", PPC_CR_COMBINED, ppc_code_bit(decided.code[0]), ppc_code_bit(decided.code[1]));
    } else {
        return false;
    }
    return true;
}

/* The branch on CR bit `bit` set (clear where `negated`), up to its
 * target: CR0's by its extended mnemonic. */
static void ppc_bit_branch(int bit, bool negated, char *text, size_t size)
{
    const anvil_mir_cond_code_t *code = NULL;
    for (size_t i = 0; bit < 4 && i < conditions.count && !code; i++)
        if (condition_codes[i].orders == ANVIL_MIR_ORDERS_FP && condition_codes[i].value == bit * 2 + negated)
            code = &condition_codes[i];
    if (code)
        snprintf(text, size, "b%s ", code->name);
    else
        snprintf(text, size, "bc %d, %d, ", negated ? PPC_BO_BIT_CLEAR : PPC_BO_BIT_SET, bit);
}

/* Whether ppc_emit_cr_bit_value loads r0 with 0 for isel's second source
 * (the bit's value without ISA 3.1, where 1 is isel's first source). */
static bool ppc_cr_bit_value_loads_r0(const ppc_mir_emit_t *emit, bool negated)
{
    return !(emit->features & ANVIL_FEATURE_PPC_ISA310) && (emit->features & ANVIL_FEATURE_PPC_ISEL) && !negated;
}

/* General register `dst` set to 1 (-1 with `ones`) where CR bit `bit` is
 * set (clear where `negated`), else 0, keeping the condition register:
 * ISA 3.1's setbc or setbcr (setnbc or setnbcr, the only form of -1);
 * isel between 1 and 0 (r0 as isel's first source reads as zero); or the
 * bit moved down from the condition register, by mfocrf of its field
 * where the CPU has it (mfcr moves all eight, more slowly). */
static void ppc_emit_cr_bit_value(ppc_mir_emit_t *emit, const char *dst, int bit, bool negated, bool ones)
{
    static const char *const forms[2][2] = {{"setbc", "setbcr"}, {"setnbc", "setnbcr"}};
    if (emit->features & ANVIL_FEATURE_PPC_ISA310) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %d\n", forms[ones][negated], dst, bit);
    } else if (ones) {
        emit->failed = true;
    } else if (emit->features & ANVIL_FEATURE_PPC_ISEL) {
        anvil_strbuf_appendf(&emit->code, "\tli %s, 1\n", dst);
        if (ppc_cr_bit_value_loads_r0(emit, negated))
            anvil_strbuf_appendf(&emit->code, "\tli %%r0, 0\n\tisel %s, %s, %%r0, %d\n", dst, dst, bit);
        else
            anvil_strbuf_appendf(&emit->code, "\tisel %s, 0, %s, %d\n", dst, dst, bit);
    } else {
        if (emit->features & ANVIL_FEATURE_PPC_MFOCRF)
            anvil_strbuf_appendf(&emit->code, "\tmfocrf %%r0, %d\n", PPC_CR_FIELD_MASK >> (bit / PPC_CR_FIELD_BITS));
        else
            anvil_strbuf_append(&emit->code, "\tmfcr %r0\n");
        anvil_strbuf_appendf(&emit->code, "\trlwinm %s, %%r0, %d, 31, 31\n", dst, bit + 1);
        if (negated)
            anvil_strbuf_appendf(&emit->code, "\txori %s, %s, 1\n", dst, dst);
    }
}

static bool ppc_fp_zero(const ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    bool zero;
    return anvil_mir_isel_fp_known(&emit->isel, vreg, &zero) && zero;
}

/* FP compares from VSX's ordered cmpeq, cmpge and cmpgt (all ones where
 * the compare holds, zeros on a NaN; xv with the lane width's sp or dp for
 * vectors, xs with dp for scalars), planned by anvil_mir_vector_fcmp;
 * value 1: operands swapped (b >= a is a <= b). */
static const anvil_mir_cond_code_t ppc_vsx_fp_compare_codes[] = {
    {"cmpeq", MIR_EQ, ANVIL_MIR_ORDERS_FP, 0},     {"cmpge", MIR_GT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 0}, {"cmpgt", MIR_GT, ANVIL_MIR_ORDERS_FP, 0},
    {"cmpge", MIR_LT | MIR_EQ, ANVIL_MIR_ORDERS_FP, 1}, {"cmpgt", MIR_LT, ANVIL_MIR_ORDERS_FP, 1},
};
static const anvil_mir_cond_table_t ppc_vsx_fp_compares = {ppc_vsx_fp_compare_codes, sizeof(ppc_vsx_fp_compare_codes) / sizeof(ppc_vsx_fp_compare_codes[0])};
/* cmpge and cmpgt raise the invalid exception on a quiet NaN, which the
 * branch's fcmpu does not; cmpeq only on a signaling one, as fcmpu. */
static const anvil_mir_cond_table_t ppc_vsx_fp_quiet_compares = {ppc_vsx_fp_compare_codes, 1};

const anvil_mir_cond_code_t *ppc_vsx_fp_mask_compare(bool quiet, anvil_mir_cond_t cond, bool *inverted)
{
    return anvil_mir_fp_mask_compare(quiet ? &ppc_vsx_fp_quiet_compares : &ppc_vsx_fp_compares, cond, inverted);
}

/* An FP select reading only the FP compare right before it, without a
 * branch (the compare prints nothing; anvil_mir_fp_select): a bound by
 * ISA 3.0 xsmaxcdp or xsmincdp (left, right); a mask (ISA 3.0
 * xscmpeqdp/xscmpgtdp/xscmpgedp, all ones where the ordered compare holds,
 * zeros on a NaN; only xscmpeqdp where the function keeps the FP
 * environment) choosing an arm by xxsel; or fsel, x >= 0 ? p : q with
 * -0 >= 0 and a NaN taking q, for a compare with zero where the function
 * does not keep the FP environment.  The bounds are
 * taken by a nonzero constant only: implementations disagree on two equal
 * zeros (qemu gives the first operand). */
static bool ppc_fp_select_plan(const ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, ppc_fp_select_t *plan)
{
    anvil_mir_fp_select_t shape;
    if (!anvil_mir_fp_select(&emit->isel, index, info, false, &shape))
        return false;
    anvil_mir_vreg_t x = shape.x, y = shape.y;
    anvil_fcmp_pred_t pred = (anvil_fcmp_pred_t)info->imm;
    *plan = (ppc_fp_select_t){.select = shape.select, .yes = shape.yes, .no = shape.no};
    if (ppc_vsx_fp_selects(emit->features)) {
        if (shape.bound) {
            plan->kind = PPC_FP_SELECT_BOUND;
            snprintf(plan->op, sizeof(plan->op), shape.max ? "xsmaxcdp" : "xsmincdp");
            plan->left = shape.left;
            plan->right = shape.right;
            return true;
        }
        /* One compare, or one for the complement with the arms swapped. */
        bool inverted;
        const anvil_mir_cond_code_t *code = ppc_vsx_fp_mask_compare(anvil_mir_func_fp_environment_kept(emit->mir), shape.cond, &inverted);
        if (!code)
            return false;
        plan->kind = PPC_FP_SELECT_MASK;
        snprintf(plan->op, sizeof(plan->op), "xs%sdp", code->name);
        plan->left = code->value ? y : x;
        plan->right = code->value ? x : y;
        if (inverted) {
            plan->yes = shape.no;
            plan->no = shape.yes;
        }
        return true;
    }
    /* x >= 0 ? p : q, and x < 0 or unordered ? p : q (fsel with the arms
     * swapped); 0 <= x and 0 > x or unordered the same.  fsel raises no
     * exception, where the fcmpu it replaces raises the invalid one on a
     * signaling NaN: not where the function keeps the FP environment. */
    if (anvil_mir_func_fp_environment_kept(emit->mir))
        return false;
    bool zero_right = ppc_fp_zero(emit, y), zero_left = ppc_fp_zero(emit, x);
    bool holds = (zero_right && pred == ANVIL_FCMP_OGE) || (zero_left && pred == ANVIL_FCMP_OLE);
    bool fails = (zero_right && pred == ANVIL_FCMP_ULT) || (zero_left && pred == ANVIL_FCMP_UGT);
    if (!(emit->features & ANVIL_FEATURE_PPC_GFXOPT) || !(holds || fails))
        return false;
    plan->kind = PPC_FP_SELECT_FSEL;
    plan->left = zero_right ? x : y;
    if (fails) {
        plan->yes = shape.no;
        plan->no = shape.yes;
    }
    return true;
}

static void ppc_emit_fp_select(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    const ppc_fp_select_t *plan = &emit->fp_select;
    const anvil_regalloc_assignment_t *to = ppc_assignment_checked(emit, info->def), *yes = ppc_assignment_checked(emit, plan->yes),
                                      *no = ppc_assignment_checked(emit, plan->no), *left = ppc_assignment_checked(emit, plan->left);
    if (!to || !yes || !no || !left)
        return;
    if (plan->kind == PPC_FP_SELECT_FSEL) {
        anvil_strbuf_appendf(&emit->code, "\tfsel %s, %s, %s, %s\n", ppc_fpr_names[to->phys_reg], ppc_fpr_names[left->phys_reg],
                             ppc_fpr_names[yes->phys_reg], ppc_fpr_names[no->phys_reg]);
        return;
    }
    const anvil_regalloc_assignment_t *right = ppc_assignment_checked(emit, plan->right);
    if (!right)
        return;
    if (plan->kind == PPC_FP_SELECT_BOUND) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", plan->op, ppc_fpr_vsr(to->phys_reg), ppc_fpr_vsr(left->phys_reg),
                             ppc_fpr_vsr(right->phys_reg));
        return;
    }
    /* xxsel takes its second source where the mask is one. */
    const char *mask = ppc_vector_vsr(PPC_VECTOR_TEMP);
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", plan->op, mask, ppc_fpr_vsr(left->phys_reg), ppc_fpr_vsr(right->phys_reg));
    anvil_strbuf_appendf(&emit->code, "\txxsel %s, %s, %s, %s\n", ppc_fpr_vsr(to->phys_reg), ppc_fpr_vsr(no->phys_reg), ppc_fpr_vsr(yes->phys_reg), mask);
}

/* The sources isel reads for the select at `index` (the arms, `then_v`
 * and `else_v`) where the CR bit tells its condition set (clear where
 * `negated`): source[0] the arm the set bit picks, source[1] the other.
 * An arm taken as an immediate (ppc_select_takes_constant) is read in the
 * select's width, as the hook read it. */
typedef struct {
    anvil_mir_vreg_t vreg[2];
    bool constant[2];
    int64_t value[2];
} ppc_isel_sources_t;

static ppc_isel_sources_t ppc_isel_sources(const ppc_mir_emit_t *emit, anvil_mir_vreg_t def, anvil_mir_vreg_t then_v, anvil_mir_vreg_t else_v, bool negated)
{
    ppc_isel_sources_t sources = {{negated ? else_v : then_v, negated ? then_v : else_v}, {false, false}, {0, 0}};
    bool wide = ppc_operand_wide(emit, def);
    for (int k = 0; k < 2; k++) {
        sources.constant[k] = anvil_mir_isel_unheld_constant(&emit->isel, sources.vreg[k], &sources.value[k]);
        sources.value[k] = ppc_imm_in_width(sources.value[k], wide);
    }
    return sources;
}

/* 1 or -1 beside 0: one setbc form (ppc_emit_cr_bit_value). */
static bool ppc_isel_sets_bit_value(const ppc_isel_sources_t *sources)
{
    return sources->constant[0] && sources->constant[1] && (sources->value[0] == 0) != (sources->value[1] == 0);
}

/* isel can read its first source: a constant 0 (r0 reads as zero) or a
 * register other than r0. */
static bool ppc_isel_reads_first(const ppc_mir_emit_t *emit, const ppc_isel_sources_t *sources)
{
    if (sources->constant[0])
        return sources->value[0] == 0;
    const anvil_regalloc_assignment_t *held = anvil_mir_get_assignment(emit->mir, sources->vreg[0]);
    return held && !held->spilled && held->phys_reg != PPC_SCRATCH_GPR;
}

/* What a GPR select costs beyond its isel, by its sources: a setbc form
 * or isel loading nothing 0, one r0 load 1, the branches (isel cannot
 * read its first source) 2. */
static int ppc_isel_select_cost(const ppc_mir_emit_t *emit, const ppc_isel_sources_t *sources)
{
    if (ppc_isel_sets_bit_value(sources))
        return ppc_cr_bit_value_loads_r0(emit, sources->value[0] == 0);
    if (!ppc_isel_reads_first(emit, sources))
        return 2;
    return sources->constant[1];
}

/* How many instructions fewer compare `index` and its flag readers (up to
 * `last`, SIZE_MAX: none) print when the CR bit tells their condition the
 * other way (clear where it now tells it set by `negated` clear, and the
 * other way round): the GPR selects, and the compare's value where no flag
 * reader or a ZEXT one reads it. */
static int ppc_isel_zero_gain(const ppc_mir_emit_t *emit, size_t index, size_t last, anvil_mir_vreg_t result, bool negated)
{
    size_t extension;
    int gain = 0;
    if (last == SIZE_MAX || anvil_mir_isel_flag_extensions(emit->mir, index, last, &extension))
        gain += ppc_cr_bit_value_loads_r0(emit, negated) - ppc_cr_bit_value_loads_r0(emit, !negated);
    for (size_t reader = index + 1; last != SIZE_MAX && reader <= last; reader++) {
        anvil_mir_instr_info_t select;
        const anvil_mir_vreg_info_t *def;
        if (!anvil_mir_get_instr_info(emit->mir, reader, &select) || select.op != ANVIL_MIR_OP_SELECT || select.num_uses != 3 ||
            anvil_mir_get_instr_use(emit->mir, reader, 0) != result || !(def = anvil_mir_get_vreg_info(emit->mir, select.def)) ||
            def->reg_class != ANVIL_MIR_REG_GPR)
            continue;
        anvil_mir_vreg_t then_v = anvil_mir_get_instr_use(emit->mir, reader, 1), else_v = anvil_mir_get_instr_use(emit->mir, reader, 2);
        ppc_isel_sources_t now = ppc_isel_sources(emit, select.def, then_v, else_v, negated);
        ppc_isel_sources_t flipped = ppc_isel_sources(emit, select.def, then_v, else_v, !negated);
        gain += ppc_isel_select_cost(emit, &now) - ppc_isel_select_cost(emit, &flipped);
    }
    return gain;
}

static void ppc_emit_cmp(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    ppc_fp_select_t plan;
    if (ppc_fp_select_plan(emit, instr_index, info, &plan)) {
        emit->fp_select = plan;
        return;
    }

    anvil_mir_vreg_t lhs;
    anvil_mir_vreg_t rhs;
    anvil_mir_cond_t cond;
    if (!ppc_get_uses2(emit->mir, instr_index, &lhs, &rhs) || !anvil_mir_cond_of_instr(emit->mir, instr_index, info, &cond)) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *lhs_info = ppc_vreg_info_checked(emit, lhs);
    const char *dst = ppc_reg_name(emit, info->def);
    const char *a = ppc_reg_name(emit, lhs);
    const char *b = ppc_reg_name(emit, rhs);
    if (!lhs_info || emit->failed)
        return;

    size_t last = anvil_mir_isel_flag_readers(emit->mir, &emit->isel, instr_index, ppc_keeps_flags, NULL);
    bool fused = last != SIZE_MAX, tested = instr_index == emit->test_at;
    if (tested)
        emit->test_at = SIZE_MAX;
    const anvil_regalloc_assignment_t *left = anvil_mir_get_assignment(emit->mir, lhs);
    int64_t imm;
    bool immediate = lhs_info->reg_class != ANVIL_MIR_REG_FPR && ppc_rhs_immediate(emit, instr_index, info, &imm);
    bool wide_compare = ppc_is_64(emit) && lhs_info->size_bits > 32;
    const anvil_mir_cond_code_t *code = anvil_mir_cond_code(&conditions, cond), *adjacent_code;
    anvil_mir_cond_t adjacent;
    int64_t adjacent_imm;
    /* x < c as x <= c - 1 and the like, where that puts the selects' 0
     * arms, and the value's, where isel reads them for free (the other
     * order bit, the other polarity). */
    if (immediate && !tested && code && (emit->features & ANVIL_FEATURE_PPC_ISEL) &&
        anvil_mir_cond_adjacent(cond, imm, wide_compare ? 64 : 32, &adjacent, &adjacent_imm) &&
        ppc_compare_immediate(adjacent_imm, wide_compare, anvil_mir_op_is_unsigned_compare(info->op)) &&
        (adjacent_code = anvil_mir_cond_code(&conditions, adjacent)) && ppc_code_negated(adjacent_code) != ppc_code_negated(code) &&
        ppc_isel_zero_gain(emit, instr_index, last, info->def, ppc_code_negated(code)) > 0) {
        cond = adjacent;
        imm = adjacent_imm;
    }
    if (tested) {
        /* The andi. before it recorded CR0.  anvil_mir_isel_and_test found
         * these flag readers with the same facts and hook. */
        emit->failed |= !fused;
    } else if (lhs_info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_strbuf_appendf(&emit->code, "\tfcmpu 0, %s, %s\n", a, b);
    } else if (immediate && imm == 0 && (info->op == ANVIL_MIR_OP_CMP_EQ || info->op == ANVIL_MIR_OP_CMP_NE) && fused && left && !left->spilled &&
               (lhs_info->size_bits == (ppc_is_64(emit) ? 64 : 32) || anvil_mir_isel_zero_extended(&emit->isel, lhs)) &&
               anvil_print_flags_take(&emit->flags, &emit->code, left->phys_reg, ppc_is_64(emit) ? 8 : 4)) {
        /* == 0 or != 0 of the value just computed: CR0 from its record
         * form tells. */
    } else {
        const char *op = anvil_mir_op_is_unsigned_compare(info->op) ? ppc_form(PPC_COMPARE_LOGICAL, wide_compare) : ppc_form(PPC_COMPARE, wide_compare);
        if (immediate)
            anvil_strbuf_appendf(&emit->code, "\t%si 0, %s, %lld\n", op, a, (long long)imm);
        else
            anvil_strbuf_appendf(&emit->code, "\t%s 0, %s, %s\n", op, a, b);
    }
    int bit = 0;
    bool negated = false;
    if (!ppc_cond_bit(emit, cond, &bit, &negated)) {
        emit->failed = true;
        return;
    }
    /* Consumed by the branches and selects after: the CR bit; ZEXT
     * readers among them read the result too. */
    size_t extension;
    if (fused) {
        emit->fused_bit = bit;
        emit->fused_negated = negated;
        emit->fused_last = last;
        if (!anvil_mir_isel_flag_extensions(emit->mir, instr_index, last, &extension))
            return;
    }
    /* The result itself, without branches and keeping the condition
     * register. */
    ppc_emit_cr_bit_value(emit, dst, bit, negated, false);
}

/* The branch at `index` to `target` on `test`, the branch up to its target
 * ("blt ", "bc 12, 5, "), whose `opposite` anvil_branch_reach_apply prints
 * over a b when the target is beyond a conditional branch's reach. */
static void ppc_emit_test_branch(ppc_mir_emit_t *emit, size_t index, const char *test, const char *opposite, anvil_mir_block_t target)
{
    size_t at = emit->code.len;
    anvil_strbuf_appendf(&emit->code, "\t%s", test);
    emit->failed |= !ppc_emit_branch_target(emit, target);
    anvil_strbuf_append(&emit->code, "\n");
    anvil_branch_reach_add_site(&emit->reach, &emit->code, at, strlen(test), anvil_mir_layout_target(&emit->layout, target), PPC_CONDITIONAL_BRANCH_RANGE,
                                opposite, "b ", anvil_obj_format_elf.local_label_prefix, anvil_mir_func_name(emit->mir), index);
}

/* The branch at `index` to true_block on `test` (the branch up to its
 * target), else to false_block (`inverse`: the branch on the opposite); a
 * target that is the next block falls through. */
static void ppc_emit_cond_branch(ppc_mir_emit_t *emit, size_t index, const char *test, const char *inverse, anvil_mir_block_t true_block,
                                 anvil_mir_block_t false_block)
{
    anvil_mir_layout_branch_t branch;
    anvil_mir_layout_branch(&emit->layout, emit->block, true_block, false_block, &branch);
    ppc_emit_test_branch(emit, index, branch.inverted ? inverse : test, branch.inverted ? test : inverse, branch.target);
    if (branch.jump != ANVIL_MIR_NO_BLOCK) {
        anvil_strbuf_append(&emit->code, "\tb ");
        emit->failed |= !ppc_emit_branch_target(emit, branch.jump);
        anvil_strbuf_append(&emit->code, "\n");
    }
}

static void ppc_emit_unary(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    const char *dst = ppc_reg_name(emit, info->def);
    const char *s = ppc_reg_name(emit, src);
    if (!def_info || emit->failed)
        return;

    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        switch (info->op) {
        case ANVIL_MIR_OP_NEG:
            anvil_strbuf_appendf(&emit->code, "\tfneg %s, %s\n", dst, s);
            break;
        case ANVIL_MIR_OP_FABS:
            anvil_strbuf_appendf(&emit->code, "\tfabs %s, %s\n", dst, s);
            break;
        default:
            emit->failed = true;
            break;
        }
        return;
    }

    switch (info->op) {
    case ANVIL_MIR_OP_NEG:
        ppc_offer_record(emit, info, emit->code.len + 1, 3, "neg.");
        anvil_strbuf_appendf(&emit->code, "\tneg %s, %s\n", dst, s);
        break;
    case ANVIL_MIR_OP_NOT:
        anvil_strbuf_appendf(&emit->code, "\tnor %s, %s, %s\n", dst, s, s);
        break;
    default:
        emit->failed = true;
        break;
    }
}

/* Whether frame slot `slot` has an address: any slot of a frame, and in a
 * function without one (r1 then the caller's SP) an incoming slot. */
static bool ppc_slot_addressable(const ppc_mir_emit_t *emit, int slot)
{
    anvil_mir_frame_slot_info_t info;
    return slot >= 0 && (size_t)slot < emit->num_frame_slot_offsets &&
           (emit->has_frame || (anvil_mir_get_frame_slot_info(emit->mir, slot, &info) && info.incoming));
}

void ppc_emit_frame_slot_address(ppc_mir_emit_t *emit, int dst, int frame_slot, int64_t addend)
{
    if (!ppc_slot_addressable(emit, frame_slot)) {
        emit->failed = true;
        return;
    }
    int64_t disp;
    int base = ppc_frame_offset_base(emit, emit->frame_slot_offsets[frame_slot], &disp);
    ppc_emit_addi_large(emit, dst, base, disp + addend);
}

static void ppc_emit_frame_addr(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    /* Spelled by the accesses that read it (ppc_frame_base). */
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, info->def);
    if (!assignment)
        return;
    ppc_emit_frame_slot_address(emit, assignment->phys_reg, info->frame_slot, info->has_imm ? info->imm : 0);
}

static void ppc_emit_dyn_alloca(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t count = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (count == ANVIL_MIR_NO_VREG || !info->has_imm || info->imm <= 0) {
        emit->failed = true;
        return;
    }

    const anvil_regalloc_assignment_t *dst_assignment = ppc_assignment_checked(emit, info->def);
    const char *count_reg = ppc_reg_name(emit, count);
    if (!dst_assignment || emit->failed)
        return;

    const char *temp = ppc_gpr_names[PPC_PRINTER_TEMP_GPR];
    if (info->imm == 1) {
        anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", temp, count_reg);
    } else if (ppc_simm16(info->imm)) {
        anvil_strbuf_appendf(&emit->code, "\tmulli %s, %s, %lld\n", temp, count_reg, (long long)info->imm);
    } else {
        ppc_emit_load_imm(emit, PPC_PRINTER_TEMP_GPR, info->imm);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", ppc_register_form(emit, PPC_MUL), temp, temp, count_reg);
    }
    /* The dynamic frame must expose a complete ABI linkage/outgoing area to
       nested calls.  Keep user payload beyond that aligned prefix. */
    int prefix;
    if (!ppc_outgoing_end(emit, &prefix)) {
        emit->failed = true;
        return;
    }
    if (prefix < (int)emit->desc->min_frame_size) {
        prefix = (int)emit->desc->min_frame_size;
    }
    /* At most the frame, which ppc_prepare_frame keeps aligned to the
     * stack's alignment within int; the size rounds up to it too. */
    int align = (int)emit->desc->stack_alignment, bits = ppc_pow2_shift(align, false);
    if (bits < 0) {
        emit->failed = true;
        return;
    }
    prefix = anvil_align_int(prefix, align);
    ppc_emit_addi_large(emit, PPC_PRINTER_TEMP_GPR, PPC_PRINTER_TEMP_GPR, prefix + (align - 1));
    if (ppc_is_64(emit))
        anvil_strbuf_appendf(&emit->code, "\tclrrdi %s, %s, %d\n", temp, temp, bits);
    else
        anvil_strbuf_appendf(&emit->code, "\trlwinm %s, %s, 0, 0, %d\n", temp, temp, 31 - bits);
    ppc_emit_stack_push(emit);
    ppc_emit_addi_large(emit, dst_assignment->phys_reg, PPC_STACK_POINTER, prefix);
}

/* r1 copied out, or set back.  A saved r1 still heads a back chain: the
 * dynamic allocations made since lie below it and left its word alone. */
static void ppc_emit_stack_extent(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    bool save = info->op == ANVIL_MIR_OP_STACK_SAVE;
    anvil_mir_vreg_t extent = save ? info->def : anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    const char *reg = extent == ANVIL_MIR_NO_VREG ? NULL : ppc_reg_name(emit, extent);
    if (!reg || emit->failed) {
        emit->failed = true;
        return;
    }
    if (save)
        anvil_strbuf_appendf(&emit->code, "\tmr %s, %%r1\n", reg);
    else
        anvil_strbuf_appendf(&emit->code, "\tmr %%r1, %s\n", reg);
}

/* +0.0 by xxlxor where VSX exists; with ISA 3.1 any other value by
 * xxspltidp or two xxsplti32dx; elsewhere a load from the function's
 * literal pool: PC-relative plfd, or through r11 (the printer's temporary)
 * the address's high part and a load at its low part, or the whole
 * address. */
static void ppc_emit_mov_fpr_imm(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info, int fpr)
{
    const char *dst = ppc_fpr_names[fpr], *vsr = ppc_fpr_vsr(fpr);
    int64_t imm = info->has_imm ? info->imm : 0;
    uint64_t value = ppc_fp_constant_double(def_info->size_bits, imm);
    uint32_t narrow = 0;
    switch (ppc_fp_constant_form(emit->features, def_info->size_bits, imm)) {
    case PPC_FP_CONSTANT_ZERO:
        anvil_strbuf_appendf(&emit->code, "\txxlxor %s, %s, %s\n", vsr, vsr, vsr);
        return;
    case PPC_FP_CONSTANT_SPLAT:
        ppc_double_as_single(value, &narrow);
        anvil_strbuf_appendf(&emit->code, "\txxspltidp %s, %u\n", vsr, (unsigned)narrow);
        return;
    case PPC_FP_CONSTANT_WORDS:
        /* Word 0 (the high one) and word 1 of each doubleword. */
        anvil_strbuf_appendf(&emit->code, "\txxsplti32dx %s, 0, %u\n", vsr, (unsigned)(value >> 32));
        anvil_strbuf_appendf(&emit->code, "\txxsplti32dx %s, 1, %u\n", vsr, (unsigned)(uint32_t)value);
        return;
    case PPC_FP_CONSTANT_POOL:
        break;
    }
    int size = anvil_mir_size_bytes(def_info->size_bits);
    bool single = size <= 4;
    const char *load = single ? "lfs" : "lfd";
    uint64_t bits = anvil_mir_isel_fp_bits(def_info->size_bits, imm);
    const char *label = anvil_gnu_literal(&emit->literals, &anvil_obj_format_elf, anvil_mir_func_name(emit->mir), bits, 0, (unsigned)size);
    if (!label) {
        emit->failed = true;
        return;
    }
    if (ppc_pc_relative(emit->desc, emit->features)) {
        anvil_strbuf_appendf(&emit->code, "\tp%s %s, ", load, dst);
        ppc_symbol_operand(emit, label, 0, "@pcrel\n");
        return;
    }
    if (ppc_symbol_splits(emit)) {
        ppc_emit_symbol_high(emit, ppc_gpr_names[PPC_PRINTER_TEMP_GPR], label, 0);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, ", load, dst);
        ppc_symbol_operand(emit, label, 0, emit->desc->abi_ops->symbol_low);
        anvil_strbuf_appendf(&emit->code, "(%s)\n", ppc_gpr_names[PPC_PRINTER_TEMP_GPR]);
        return;
    }
    emit->desc->abi_ops->emit_symbol_address(emit, PPC_PRINTER_TEMP_GPR, label, 0, false);
    anvil_strbuf_appendf(&emit->code, "\t%s %s, 0(%s)\n", load, dst, ppc_gpr_names[PPC_PRINTER_TEMP_GPR]);
}

/* How an instruction reads its general operands' registers: only their
 * low words, which the word forms of multiply and divide (mullw, divw,
 * divwu, the high product's mulhw and mulhwu, the remainder through them
 * or ISA 3.0's modsw and moduw), of compares (cmpw, cmplw) and the
 * extensions that print an instruction do; its
 * stored value's low word (stw, sth, stb and their byte-reversed forms, a
 * value of 32 bits or fewer); as wide as its own result is read (an add,
 * subtract, logical operation, left shift, truncation or copy of a word,
 * whose low word depends on its operands' low words alone); or wide. */
typedef enum { PPC_READS_WORDS, PPC_READS_STORED_WORD, PPC_READS_AS_RESULT, PPC_READS_WIDE } ppc_operand_reads_t;

static ppc_operand_reads_t ppc_operand_reads(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t operand = info->num_uses > 0 ? anvil_mir_get_instr_use(emit->mir, index, 0) : ANVIL_MIR_NO_VREG;
    const anvil_mir_vreg_info_t *def = info->def != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(emit->mir, info->def) : NULL;
    const anvil_mir_vreg_info_t *lhs = operand != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(emit->mir, operand) : NULL;
    bool word_result = def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits <= 32;
    switch (info->op) {
    case ANVIL_MIR_OP_MUL:
    case ANVIL_MIR_OP_SDIV:
    case ANVIL_MIR_OP_UDIV:
    case ANVIL_MIR_OP_SMOD:
    case ANVIL_MIR_OP_UMOD:
        return word_result ? PPC_READS_WORDS : PPC_READS_WIDE;
    case ANVIL_MIR_OP_SCALAR:
        return (info->ir_op == ANVIL_OP_UMULH || info->ir_op == ANVIL_OP_SMULH) && info->has_imm && info->imm == 32 ? PPC_READS_WORDS : PPC_READS_WIDE;
    case ANVIL_MIR_OP_STORE:
        return lhs && lhs->reg_class == ANVIL_MIR_REG_GPR && lhs->size_bits <= 32 ? PPC_READS_STORED_WORD : PPC_READS_WIDE;
    case ANVIL_MIR_OP_ZEXT:
    case ANVIL_MIR_OP_SEXT:
        /* extsw, clrldi and the narrower ones read the low word; an
         * extension printed as a copy passes the whole register on. */
        return def && lhs && lhs->reg_class == ANVIL_MIR_REG_GPR && def->reg_class == ANVIL_MIR_REG_GPR &&
                       !ppc_extension_copies(emit, &emit->isel, index, info->op, operand, lhs, def)
                   ? PPC_READS_WORDS
                   : PPC_READS_WIDE;
    case ANVIL_MIR_OP_ADD:
    case ANVIL_MIR_OP_SUB:
    case ANVIL_MIR_OP_AND:
    case ANVIL_MIR_OP_OR:
    case ANVIL_MIR_OP_XOR:
    case ANVIL_MIR_OP_SHL:
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_COPY:
        return word_result && !info->byte_reversed ? PPC_READS_AS_RESULT : PPC_READS_WIDE;
    default:
        return anvil_mir_op_is_compare(info->op) && lhs && lhs->reg_class == ANVIL_MIR_REG_GPR && lhs->size_bits <= 32 ? PPC_READS_WORDS : PPC_READS_WIDE;
    }
}

/* Marks in read_wide every vreg some reader reads beyond the low word of
 * its register (ppc_operand_reads).  A word result read wide, or one the
 * facts take as zero above its width (anvil_mir_isel_zero_extended: an
 * extension or a record form may rely on that), has its operands read
 * wide too; repeated until nothing changes, for values a loop carries. */
static bool ppc_word_reads_build(ppc_mir_emit_t *emit)
{
    size_t num_vregs = anvil_mir_num_vregs(emit->mir);
    size_t num_instrs = anvil_mir_num_instrs(emit->mir);
    emit->read_wide = calloc(num_vregs ? num_vregs : 1, sizeof(*emit->read_wide));
    if (!emit->read_wide)
        return false;
    bool changed = true;
    while (changed) {
        changed = false;
        /* Backward: a reader mostly comes after what it reads. */
        for (size_t i = num_instrs; i-- > 0;) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(emit->mir, i, &info))
                return false;
            ppc_operand_reads_t reads = ppc_operand_reads(emit, i, &info);
            if (reads == PPC_READS_WORDS)
                continue;
            if (reads == PPC_READS_AS_RESULT && info.def < num_vregs && !emit->read_wide[info.def] && !anvil_mir_isel_zero_extended(&emit->isel, info.def))
                continue;
            for (size_t u = reads == PPC_READS_STORED_WORD ? 1 : 0; u < info.num_uses; u++) {
                anvil_mir_vreg_t use = anvil_mir_get_instr_use(emit->mir, i, u);
                if (use < num_vregs && !emit->read_wide[use]) {
                    emit->read_wide[use] = true;
                    changed = true;
                }
            }
        }
    }
    return true;
}

/* Whether every reader of `vreg` reads only the low word of its register
 * (ppc_word_reads_build). */
static bool ppc_read_as_word(const ppc_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    return emit->read_wide && vreg < anvil_mir_num_vregs(emit->mir) && !emit->read_wide[vreg];
}

static void ppc_emit_mov(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (!info->has_imm) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, info->def);
    if (!def_info || !assignment || emit->failed)
        return;

    if (def_info->reg_class == ANVIL_MIR_REG_FPR) {
        ppc_emit_mov_fpr_imm(emit, info, def_info, assignment->phys_reg);
        return;
    }
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;

    /* A word above INT32_MAX read only as a word: lis and ori, whose
     * sign-extended upper half nothing reads (li 0, oris, ori otherwise). */
    int64_t imm = info->imm;
    if (ppc_is_64(emit) && def_info->size_bits <= 32 && imm > INT32_MAX && imm <= (int64_t)UINT32_MAX && ppc_read_as_word(emit, info->def))
        imm = anvil_opt_sign_extend((uint64_t)imm, 32);
    ppc_emit_load_imm(emit, assignment->phys_reg, imm);
}

/* A vector register named for a VSX instruction (all 64 VSX registers) or
 * an AltiVec one (the AltiVec file). */
static const char *ppc_vector_operand(bool vsx, int vr)
{
    return vsx ? ppc_vector_vsr(vr) : ppc_vr_names[vr];
}

/* Whether a row's instruction is a VSX one (anvil_vector_isa_t.form). */
static bool ppc_row_vsx(const anvil_vector_isa_t *isa)
{
    return isa->form == PPC_FORM_VSX || isa->form == PPC_FORM_FMA_VSX;
}

/* xxpermdi t, a, b, selector: doubleword (selector >> 1) of a, then
 * doubleword (selector & 1) of b. */
static void ppc_vector_permdi(ppc_mir_emit_t *emit, int t, int a, int b, int selector)
{
    anvil_strbuf_appendf(&emit->code, "\txxpermdi %s, %s, %s, %d\n", ppc_vector_vsr(t), ppc_vector_vsr(a), ppc_vector_vsr(b), selector);
}

static void ppc_vector_three(ppc_mir_emit_t *emit, bool vsx, const char *op, int dst, int a, int b);

/* Broadcast of a scalar.  An FPR holds doubleword 0 of its VSR in double
 * format: f64 lanes take that doubleword twice, f32 lanes convert it to
 * single (words 0 and 2) and splat word 0.  A GPR moves into v0 (word 1 or
 * doubleword 0, big-endian element numbering on both endiannesses) and
 * splats from there; an integer zero clears the vector instead. */
static void ppc_emit_vector_splat(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info,
                                  anvil_mir_vreg_t scalar)
{
    const anvil_regalloc_assignment_t *d = ppc_assignment_checked(emit, info->def);
    const anvil_mir_vreg_info_t *source = ppc_vreg_info_checked(emit, scalar);
    int64_t value = 1;
    if (d && source && source->reg_class == ANVIL_MIR_REG_GPR && anvil_mir_isel_constant(&emit->isel, scalar, &value) && value == 0) {
        ppc_vector_three(emit, false, "vxor", d->phys_reg, d->phys_reg, d->phys_reg);
        return;
    }
    const anvil_regalloc_assignment_t *s = ppc_assignment_checked(emit, scalar);
    if (!d || !s || !source)
        return;
    const char *dst = ppc_vector_operand(ppc_row_vsx(isa), d->phys_reg);
    if (source->reg_class == ANVIL_MIR_REG_FPR) {
        const char *from = ppc_vsr_names[s->phys_reg];
        if (info->imm == 64) {
            anvil_strbuf_appendf(&emit->code, "\txxpermdi %s, %s, %s, 0\n", dst, from, from);
            return;
        }
        anvil_strbuf_appendf(&emit->code, "\txvcvdpsp %s, %s\n", dst, from);
        anvil_strbuf_appendf(&emit->code, "\txxspltw %s, %s, 0\n", dst, dst);
        return;
    }
    const char *temp = ppc_vector_operand(ppc_row_vsx(isa), PPC_VECTOR_TEMP);
    const char *gpr = ppc_gpr_names[s->phys_reg];
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", info->imm == 64 ? "mtvsrd" : "mtvsrwz", ppc_vector_vsr(PPC_VECTOR_TEMP), gpr);
    switch (info->imm) {
    case 64:
        ppc_vector_permdi(emit, d->phys_reg, PPC_VECTOR_TEMP, PPC_VECTOR_TEMP, 0);
        break;
    case 32:
        anvil_strbuf_appendf(&emit->code, "\txxspltw %s, %s, 1\n", dst, temp);
        break;
    default:
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %d\n", isa->mnemonic, dst, temp, info->imm == 16 ? 3 : 7);
        break;
    }
}

/* dst = op(a, b) on vector registers, named for a VSX or an AltiVec
 * instruction. */
static void ppc_vector_three(ppc_mir_emit_t *emit, bool vsx, const char *op, int dst, int a, int b)
{
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s\n", op, ppc_vector_operand(vsx, dst), ppc_vector_operand(vsx, a), ppc_vector_operand(vsx, b));
}

static void ppc_vector_not(ppc_mir_emit_t *emit, int reg)
{
    ppc_vector_three(emit, true, "xxlnor", reg, reg, reg);
}

/* Integer compares: equality and greater-than only
 * (anvil_vector_compare_from_eq_gt). */
static void ppc_vector_int_compare(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, anvil_op_t op, int dst, int a, int b)
{
    bool swap, complement;
    anvil_vector_compare_from_eq_gt(op, &swap, &complement);
    ppc_vector_three(emit, ppc_row_vsx(isa), isa->mnemonic, dst, swap ? b : a, swap ? a : b);
    if (complement)
        ppc_vector_not(emit, dst);
}

typedef struct {
    ppc_mir_emit_t *emit;
    int dst, a, b;
    const char *lanes;
} ppc_vector_fcmp_t;

static void ppc_fcmp_compare(void *user, const anvil_mir_cond_code_t *code, bool into_temp)
{
    ppc_vector_fcmp_t *f = user;
    char op[16];
    snprintf(op, sizeof(op), "xv%s%s", code->name, f->lanes);
    ppc_vector_three(f->emit, true, op, into_temp ? PPC_VECTOR_TEMP : f->dst, code->value ? f->b : f->a, code->value ? f->a : f->b);
}

static void ppc_fcmp_or_temp(void *user)
{
    ppc_vector_fcmp_t *f = user;
    ppc_vector_three(f->emit, true, "xxlor", f->dst, f->dst, PPC_VECTOR_TEMP);
}

static void ppc_fcmp_invert(void *user)
{
    ppc_vector_fcmp_t *f = user;
    ppc_vector_not(f->emit, f->dst);
}

static void ppc_fcmp_constant(void *user, bool ones)
{
    ppc_vector_fcmp_t *f = user;
    ppc_vector_three(f->emit, !ones, ones ? "vcmpequb" : "xxlxor", f->dst, f->dst, f->dst);
}

static void ppc_vector_fcmp(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info, int dst, int a, int b)
{
    static const anvil_mir_vector_fcmp_ops_t ops = {ppc_fcmp_compare, ppc_fcmp_or_temp, ppc_fcmp_invert, ppc_fcmp_constant};
    ppc_vector_fcmp_t f = {emit, dst, a, b, info->imm == 32 ? "sp" : "dp"};
    if (!anvil_mir_vector_fcmp_emit(&ppc_vsx_fp_compares, info->fcmp_pred, &ops, &f))
        emit->failed = true;
}

/* t = t op b for a reduction step.  vmladduhm, the halfword multiply,
 * also adds a third vector: t * b + b, less b. */
static void ppc_reduce_step(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, bool halfword_product, int t, int b)
{
    if (!halfword_product) {
        ppc_vector_three(emit, ppc_row_vsx(isa), isa->mnemonic, t, t, b);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n\tvsubuhm %s, %s, %s\n", isa->mnemonic, ppc_vr_names[t], ppc_vr_names[t], ppc_vr_names[b],
                         ppc_vr_names[b], ppc_vr_names[t], ppc_vr_names[t], ppc_vr_names[b]);
}

/* A reduction: the whole vector rotated and combined with the table's lane
 * operation (doublewords swapped, then rotations by 4, 2 and 1 bytes down
 * to the lane width) in v0/v1, so every lane holds the result; the first
 * doubleword then moves to the result register.  A lane mask's OR needs
 * only the doubleword fold: x | -x has the sign bit exactly when x != 0. */
static void ppc_emit_vector_reduce(ppc_mir_emit_t *emit, size_t instr_index, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info,
                                   anvil_mir_vreg_t source)
{
    const anvil_regalloc_assignment_t *vector = ppc_assignment_checked(emit, source);
    const anvil_regalloc_assignment_t *result = ppc_assignment_checked(emit, info->def);
    const anvil_mir_vreg_info_t *result_info = ppc_vreg_info_checked(emit, info->def);
    if (!vector || !result || !result_info)
        return;
    int t = PPC_VECTOR_TEMP, t2 = PPC_VECTOR_TEMP2, v = vector->phys_reg;
    bool halfword_product = info->ir_op == ANVIL_OP_REDUCE_MUL && info->imm == 16;
    bool mask = info->ir_op == ANVIL_OP_REDUCE_OR && anvil_vector_mir_is_mask(emit->mir, instr_index, source);
    unsigned bytes[ANVIL_VECTOR_FOLD_STEPS_MAX];
    size_t steps = anvil_vector_fold_steps((unsigned)info->imm, mask, bytes);
    /* The halves swap as doublewords (xxpermdi), the rest rotate (vsldoi). */
    ppc_vector_permdi(emit, t, v, v, 2);
    ppc_reduce_step(emit, isa, halfword_product, t, v);
    for (size_t step = 1; step < steps; step++) {
        anvil_strbuf_appendf(&emit->code, "\tvsldoi %s, %s, %s, %u\n", ppc_vr_names[t2], ppc_vr_names[t], ppc_vr_names[t], bytes[step]);
        ppc_reduce_step(emit, isa, halfword_product, t, t2);
    }
    if (result_info->reg_class == ANVIL_MIR_REG_FPR) {
        /* An FPR is the first doubleword, in double format. */
        if (info->imm == 64)
            anvil_strbuf_appendf(&emit->code, "\txxlor %s, %s, %s\n", ppc_vsr_names[result->phys_reg], ppc_vector_vsr(t), ppc_vector_vsr(t));
        else
            anvil_strbuf_appendf(&emit->code, "\txscvspdpn %s, %s\n", ppc_vsr_names[result->phys_reg], ppc_vector_vsr(t));
        return;
    }
    const char *dst = ppc_gpr_names[result->phys_reg];
    anvil_strbuf_appendf(&emit->code, "\tmfvsrd %s, %s\n", dst, ppc_vector_vsr(t));
    if (mask)
        anvil_strbuf_appendf(&emit->code, "\tneg %%r0, %s\n\tor %%r0, %%r0, %s\n\tsradi %s, %%r0, 63\n", dst, dst, dst);
}

/* A bit count or byte swap the table's entry `isa` prints as more than one
 * instruction (false: one does).  popcntb's byte counts are summed by
 * shifting and adding halves (r0 the temporary) down to the low byte; a
 * word's bytes swap by rotating it left by 8, which places bytes 1 and 3,
 * then inserting bytes 0 and 2 from it rotated by 24. */
static bool ppc_emit_bit_operation(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, const char *d, const char *a)
{
    bool wide = info->imm == 64;
    if (info->ir_op == ANVIL_OP_CTPOP && !(isa->features & ANVIL_FEATURE_PPC_POPCNTD)) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", isa->mnemonic, d, a);
        for (int shift = 8; shift < info->imm; shift *= 2)
            anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %s, %d\n\tadd %s, %s, %%r0\n", wide ? "srdi" : "srwi", d, shift, d, d);
        /* The count needs the bits of the width itself: clear those above. */
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %d\n", wide ? "clrldi" : "clrlwi", d, d, (int)(info->imm - anvil_bit_length((uint64_t)info->imm)));
        return true;
    }
    if (info->ir_op == ANVIL_OP_BSWAP && !(isa->features & ANVIL_FEATURE_PPC_ISA310)) {
        const char *work = strcmp(d, a) == 0 ? "%r0" : d;
        anvil_strbuf_appendf(&emit->code, "\trotlwi %s, %s, 8\n\t%s %s, %s, 24, 0, 7\n\t%s %s, %s, 24, 16, 23\n", work, a, isa->mnemonic, work, a,
                             isa->mnemonic, work, a);
        if (work != d)
            anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", d, work);
        return true;
    }
    return false;
}

/* dst = acc + the narrow lanes of b summed into acc's lanes (ACCUM_*) by the
 * row's form: word (or halfword) sums in v0, or b's own words for
 * doublewords; doublewords take both halves of those words unpacked with
 * their signs, or b's merged with zero. */
static void ppc_emit_vector_accumulate(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, int dst, int acc,
                                       int lanes)
{
    /* The odd products of bytes and halfwords, unsigned then signed (the
     * row names the even ones). */
    static const char *const odd_products[2][2] = {{"vmuloub", "vmulosb"}, {"vmulouh", "vmulosh"}};
    int t = PPC_VECTOR_TEMP, t2 = PPC_VECTOR_TEMP2, sums = t;
    unsigned wide = (unsigned)info->imm, narrow = wide / info->widening;
    bool sign = info->ir_op == ANVIL_OP_ACCUM_SEXT;
    if (isa->form == PPC_FORM_SUM_GROUPS) {
        ppc_vector_three(emit, false, "vxor", t, t, t);
        ppc_vector_three(emit, false, isa->mnemonic, t, lanes, t);
    } else if (isa->form == PPC_FORM_SUM_PRODUCTS && (narrow == 8 || narrow == 16)) {
        anvil_strbuf_appendf(&emit->code, "\tvspltis%c %s, 1\n", narrow == 8 ? 'b' : 'h', ppc_vr_names[t2]);
        ppc_vector_three(emit, false, isa->mnemonic, t, lanes, t2);
        ppc_vector_three(emit, false, odd_products[narrow == 16][sign], t2, lanes, t2);
        ppc_vector_three(emit, false, narrow == 8 ? "vadduhm" : "vadduwm", t, t, t2);
    } else if (isa->form == PPC_FORM_WORDS && wide == 64) {
        sums = lanes;
    } else {
        emit->failed = true;
        return;
    }
    if (wide <= 32) {
        ppc_vector_three(emit, false, wide == 16 ? "vadduhm" : "vadduwm", dst, acc, t);
        return;
    }
    if (sums == lanes && !sign) {
        ppc_vector_three(emit, false, "vxor", t2, t2, t2);
        ppc_vector_three(emit, false, "vmrghw", t, t2, lanes);
        ppc_vector_three(emit, false, "vmrglw", t2, t2, lanes);
    } else {
        anvil_strbuf_appendf(&emit->code, "\tvupklsw %s, %s\n\tvupkhsw %s, %s\n", ppc_vr_names[t2], ppc_vr_names[sums], ppc_vr_names[t],
                             ppc_vr_names[sums]);
    }
    ppc_vector_three(emit, false, "vaddudm", t, t, t2);
    ppc_vector_three(emit, false, "vaddudm", dst, acc, t);
}

/* A scalar operation the table prices: fmadd(s) d, a, b, c; fsqrt(s) d, a;
 * the bit counts and byte swaps. */
static void ppc_emit_scalar(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(ppc_vector_isa, ppc_vector_isa_count, emit->mir, instr_index, info, anvil_mir_func_cpu_features(emit->mir));
    const char *names[4] = {NULL};
    for (size_t operand = 0; isa && operand <= info->num_uses && operand < 4; operand++) {
        anvil_mir_vreg_t vreg = operand ? anvil_mir_get_instr_use(emit->mir, instr_index, operand - 1) : info->def;
        names[operand] = vreg == ANVIL_MIR_NO_VREG ? NULL : ppc_reg_name(emit, vreg);
    }
    if (isa && info->ir_op == ANVIL_OP_ABS && names[0] && names[1]) {
        /* r0 is never allocated: the sign spread lives there. */
        anvil_strbuf_appendf(&emit->code, "\t%s %%r0, %s, %d\n\txor %s, %s, %%r0\n\tsubf %s, %%r0, %s\n", isa->mnemonic, names[1], (int)info->imm - 1,
                             names[0], names[1], names[0], names[0]);
        return;
    }
    int64_t count;
    if (isa && info->ir_op == ANVIL_OP_ROTL && names[0] && names[1] &&
        anvil_mir_isel_constant(&emit->isel, anvil_mir_get_instr_use(emit->mir, instr_index, 1), &count)) {
        /* rotlwi/rotldi: the table's mnemonic with an immediate count. */
        anvil_strbuf_appendf(&emit->code, "\t%si %s, %s, %d\n", isa->mnemonic, names[0], names[1], (int)(count & (info->imm - 1)));
        return;
    }
    if (isa && names[0] && names[1] && ppc_emit_bit_operation(emit, isa, info, names[0], names[1]))
        return;
    if (!isa || info->num_uses > 3 || !anvil_vector_isa_print(&emit->code, isa->mnemonic, names, info->num_uses + 1))
        emit->failed = true;
}

/* WIDEN_LOW/HIGH of a, or NARROW of a and b, into d.  The table's rows are
 * big-endian forms, where the first lanes are the high (left) half.  On
 * little-endian (lxvd2x keeps each doubleword's lanes in reverse) the same
 * forms hold the result's doublewords swapped: a widening swaps them after,
 * unless its lanes need no order (anvil_mir_lane_order_free, `order_free`),
 * a pack swaps each input's before.  Conversions of doublewords to words
 * pair the even and odd doublewords (in each endianness' order), convert
 * each pair into words 0 and 2, and merge those. */
static void ppc_vector_convert(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, bool order_free, int d, int a,
                               int b)
{
    const char *m = isa->mnemonic;
    int t = PPC_VECTOR_TEMP, t2 = PPC_VECTOR_TEMP2;
    bool little = emit->desc->little_endian;
    bool integer = info->ir_op == ANVIL_OP_SEXT || info->ir_op == ANVIL_OP_ZEXT || info->ir_op == ANVIL_OP_TRUNC;
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_NARROW) {
        if (integer && !little) {
            ppc_vector_three(emit, ppc_row_vsx(isa), m, d, a, b);
            return;
        }
        if (integer) {
            ppc_vector_permdi(emit, t, a, a, 2);
            ppc_vector_permdi(emit, t2, b, b, 2);
            ppc_vector_three(emit, ppc_row_vsx(isa), m, d, t, t2);
            return;
        }
        ppc_vector_permdi(emit, t, a, b, little ? 3 : 0);
        ppc_vector_permdi(emit, t2, a, b, little ? 0 : 3);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n\t%s %s, %s\n", m, ppc_vector_vsr(t), ppc_vector_vsr(t), m, ppc_vector_vsr(t2),
                             ppc_vector_vsr(t2));
        ppc_vector_three(emit, false, "vmrgew", d, t, t2);
        return;
    }
    bool high = info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH;
    if (info->ir_op == ANVIL_OP_SEXT) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", m, ppc_vr_names[d], ppc_vr_names[a]);
    } else if (info->ir_op == ANVIL_OP_ZEXT) {
        ppc_vector_three(emit, false, "vxor", t, t, t);
        ppc_vector_three(emit, ppc_row_vsx(isa), m, d, t, a);
    } else {
        ppc_vector_three(emit, true, high ? "xxmrglw" : "xxmrghw", t, a, a);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", m, ppc_vector_vsr(d), ppc_vector_vsr(t));
    }
    if (little && !order_free)
        ppc_vector_permdi(emit, d, d, d, 2);
}

/* lxvl and stxvl read the byte length from bits 0 to 7 of RB, its top byte. */
enum { PPC_LENGTH_SHIFT = 56 };

/* A masked access by a count (lxvl, stxvl): the count's bytes into the top
 * byte of r0 (never allocated); on little-endian lxvl and stxvl keep the
 * element order and every other vector access the lxvd2x one, whose
 * doublewords are swapped (a store's through the vector temporary). */
static void ppc_emit_masked_access(ppc_mir_emit_t *emit, const anvil_vector_isa_t *isa, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    bool store = info->ir_op == ANVIL_OP_MASKED_STORE;
    const anvil_regalloc_assignment_t *address = ppc_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, instr_index, store ? 1 : 0));
    const anvil_regalloc_assignment_t *count = ppc_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, instr_index, store ? 2 : 1));
    const anvil_regalloc_assignment_t *value = ppc_assignment_checked(emit, store ? anvil_mir_get_instr_use(emit->mir, instr_index, 0) : info->def);
    if (!address || !count || !value) {
        emit->failed = true;
        return;
    }
    /* The count in lanes, times the lane's bytes (8-bit lanes: no shift). */
    int lane_shift = ppc_pow2_shift(info->imm / 8, true);
    anvil_strbuf_appendf(&emit->code, "\tsldi %%r0, %s, %d\n", ppc_gpr_names[count->phys_reg], PPC_LENGTH_SHIFT + (lane_shift > 0 ? lane_shift : 0));
    bool swap = emit->desc->little_endian;
    const char *data = ppc_vector_vsr(value->phys_reg);
    if (store && swap) {
        anvil_strbuf_appendf(&emit->code, "\txxswapd %s, %s\n", ppc_vector_vsr(PPC_VECTOR_TEMP), data);
        data = ppc_vector_vsr(PPC_VECTOR_TEMP);
    }
    anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %%r0\n", isa->mnemonic, data, ppc_gpr_names[address->phys_reg]);
    if (!store && swap)
        anvil_strbuf_appendf(&emit->code, "\txxswapd %s, %s\n", data, data);
}

/* A lane-wise operation, as the VSX/AltiVec table names it for this CPU. */
static void ppc_emit_vector(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(ppc_vector_isa, ppc_vector_isa_count, emit->mir, instr_index, info, anvil_mir_func_cpu_features(emit->mir));
    anvil_mir_vreg_t lhs = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (!isa || lhs == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_SPLAT) {
        ppc_emit_vector_splat(emit, isa, info, lhs);
        return;
    }
    if (anvil_op_is_masked_access(info->ir_op)) {
        ppc_emit_masked_access(emit, isa, instr_index, info);
        return;
    }
    if (anvil_op_is_reduction(info->ir_op)) {
        ppc_emit_vector_reduce(emit, instr_index, isa, info, lhs);
        return;
    }
    anvil_mir_vreg_t rhs = info->num_uses > 1 ? anvil_mir_get_instr_use(emit->mir, instr_index, 1) : ANVIL_MIR_NO_VREG;
    const anvil_regalloc_assignment_t *d = ppc_assignment_checked(emit, info->def);
    const anvil_regalloc_assignment_t *a = ppc_assignment_checked(emit, lhs);
    const anvil_regalloc_assignment_t *b = rhs == ANVIL_MIR_NO_VREG ? NULL : ppc_assignment_checked(emit, rhs);
    const char *m = isa->mnemonic;
    if (d && a && (info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_LOW || info->vector_shape == ANVIL_VECTOR_SHAPE_WIDEN_HIGH)) {
        ppc_vector_convert(emit, isa, info, emit->order_free && emit->order_free[instr_index], d->phys_reg, a->phys_reg, -1);
        return;
    }
    if (d && a && info->ir_op == ANVIL_OP_ABS) {
        anvil_vector_key_t key = {.operation = ANVIL_OP_SUB, .lane_bits = isa->lane_bits, .shape = ANVIL_VECTOR_SHAPE_LANES};
        const anvil_vector_isa_t *negate =
            anvil_vector_isa_find(ppc_vector_isa, ppc_vector_isa_count, &key, anvil_mir_func_cpu_features(emit->mir));
        if (!negate) {
            emit->failed = true;
            return;
        }
        ppc_vector_three(emit, false, "vxor", PPC_VECTOR_TEMP, PPC_VECTOR_TEMP, PPC_VECTOR_TEMP);
        ppc_vector_three(emit, ppc_row_vsx(negate), negate->mnemonic, PPC_VECTOR_TEMP, PPC_VECTOR_TEMP, a->phys_reg);
        ppc_vector_three(emit, ppc_row_vsx(isa), m, d->phys_reg, a->phys_reg, PPC_VECTOR_TEMP);
        return;
    }
    if (d && a && info->num_uses == 1) {
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", m, ppc_vector_operand(ppc_row_vsx(isa), d->phys_reg), ppc_vector_operand(ppc_row_vsx(isa), a->phys_reg));
        return;
    }
    /* The third operand of a select, a dot product or a fused multiply-add. */
    anvil_mir_vreg_t third = info->num_uses > 2 ? anvil_mir_get_instr_use(emit->mir, instr_index, 2) : ANVIL_MIR_NO_VREG;
    const anvil_regalloc_assignment_t *c = third == ANVIL_MIR_NO_VREG ? NULL : ppc_assignment_checked(emit, third);
    bool three = info->ir_op == ANVIL_OP_SELECT || info->ir_op == ANVIL_OP_FMA || anvil_op_is_dot(info->ir_op);
    if (!d || !a || !b || (three && !c)) {
        emit->failed = true;
        return;
    }
    if (info->ir_op == ANVIL_OP_SELECT) {
        /* xxsel picks its second source where the mask is set. */
        anvil_strbuf_appendf(&emit->code, "\txxsel %s, %s, %s, %s\n", ppc_vector_vsr(d->phys_reg), ppc_vector_vsr(c->phys_reg),
                             ppc_vector_vsr(b->phys_reg), ppc_vector_vsr(a->phys_reg));
        return;
    }
    if (info->ir_op == ANVIL_OP_FCMP) {
        ppc_vector_fcmp(emit, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (info->vector_shape == ANVIL_VECTOR_SHAPE_NARROW) {
        ppc_vector_convert(emit, isa, info, false, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (anvil_op_is_dot(info->ir_op)) {
        /* vmsum* d, x, y, acc; vmsummbm takes the signed factor first. */
        bool swap = info->ir_op == ANVIL_OP_DOT_ZEXT_SEXT;
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n", m, ppc_vr_names[d->phys_reg], ppc_vr_names[swap ? c->phys_reg : b->phys_reg],
                             ppc_vr_names[swap ? b->phys_reg : c->phys_reg], ppc_vr_names[a->phys_reg]);
        return;
    }
    if (info->widening) {
        ppc_emit_vector_accumulate(emit, isa, info, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (isa->form == PPC_FORM_FMA_VSX) {
        /* xvmadda accumulates into its target (c copied there first);
         * xvmaddm multiplies it, so a target holding a or b takes that form
         * (`xvmaddm t, x, c` is x * t + c). */
        if (isa->lane_bits != 32 && isa->lane_bits != 64) {
            emit->failed = true;
            return;
        }
        if (d->phys_reg != c->phys_reg && (d->phys_reg == a->phys_reg || d->phys_reg == b->phys_reg)) {
            ppc_vector_three(emit, true, isa->lane_bits == 32 ? "xvmaddmsp" : "xvmaddmdp", d->phys_reg, d->phys_reg == a->phys_reg ? b->phys_reg : a->phys_reg,
                             c->phys_reg);
            return;
        }
        if (d->phys_reg != c->phys_reg)
            ppc_vector_three(emit, true, "xxlor", d->phys_reg, c->phys_reg, c->phys_reg);
        ppc_vector_three(emit, true, m, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (anvil_op_is_compare(info->ir_op)) {
        ppc_vector_int_compare(emit, isa, info->ir_op, d->phys_reg, a->phys_reg, b->phys_reg);
        return;
    }
    if (info->ir_op == ANVIL_OP_MUL && info->imm == 16) {
        /* vmladduhm multiplies and adds a third vector: zero. */
        anvil_strbuf_appendf(&emit->code, "\tvxor %s, %s, %s\n", ppc_vr_names[PPC_VECTOR_TEMP], ppc_vr_names[PPC_VECTOR_TEMP],
                             ppc_vr_names[PPC_VECTOR_TEMP]);
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s, %s, %s\n", m, ppc_vr_names[d->phys_reg], ppc_vr_names[a->phys_reg],
                             ppc_vr_names[b->phys_reg], ppc_vr_names[PPC_VECTOR_TEMP]);
        return;
    }
    ppc_vector_three(emit, ppc_row_vsx(isa), m, d->phys_reg, a->phys_reg, b->phys_reg);
}

static void ppc_emit_symbol_addr(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (!info->symbol || !info->symbol[0]) {
        emit->failed = true;
        return;
    }

    /* Spelled by the accesses that read it (ppc_takes_symbol). */
    if (!anvil_mir_isel_materialize(&emit->isel, info->def))
        return;
    const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, info->def);
    const char *symbol;
    int64_t offset;
    if (!assignment)
        return;
    /* The high part alone where every access adds the low part itself. */
    if (anvil_mir_isel_low_part(&emit->isel, info->def, &symbol, &offset)) {
        ppc_emit_symbol_high(emit, ppc_gpr_names[assignment->phys_reg], symbol, offset);
        return;
    }
    emit->desc->abi_ops->emit_symbol_address(emit, assignment->phys_reg, info->symbol, info->has_imm ? info->imm : 0,
                                             info->symbol_got);
}

/* An X-form access, `op` with `suffix` (x: the X-form of a D-form op):
 * `opx reg, base, index`. */
static void ppc_emit_indexed_access(ppc_mir_emit_t *emit, size_t instr_index, size_t index_use, const char *op, const char *suffix, const char *reg,
                                    const char *base)
{
    anvil_mir_vreg_t index = anvil_mir_get_instr_use(emit->mir, instr_index, index_use);
    const char *index_name = index == ANVIL_MIR_NO_VREG ? NULL : ppc_reg_name(emit, index);
    if (!index_name || emit->failed) {
        emit->failed = true;
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\t%s%s %s, %s, %s\n", op, suffix, reg, base, index_name);
}

/* An access base held in no register (anvil_mir_isel_takes_frame_base):
 * a frame slot's address, `*reg` plus `*offset` (ppc_frame_offset_base). */
static bool ppc_frame_base(ppc_mir_emit_t *emit, anvil_mir_vreg_t base, const char **reg, int64_t *offset)
{
    int slot;
    int64_t extra;
    if (anvil_mir_isel_materialize(&emit->isel, base) || !anvil_mir_isel_frame_address(&emit->isel, base, &slot, &extra))
        return false;
    if (!ppc_slot_addressable(emit, slot)) {
        emit->failed = true;
        return false;
    }
    int64_t disp;
    *reg = ppc_gpr_names[ppc_frame_offset_base(emit, emit->frame_slot_offsets[slot], &disp)];
    *offset = disp + extra;
    return true;
}

/* A byte-reversed access (lwbrx, ldbrx, stwbrx, stdbrx) through `ptr`: an
 * X form, indexed or at a displacement (a frame slot's included). */
static void ppc_emit_reversed_access(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, const char *reg,
                                     anvil_mir_vreg_t ptr, size_t index_use)
{
    const anvil_vector_isa_t *isa =
        anvil_vector_isa_for_mir(ppc_vector_isa, ppc_vector_isa_count, emit->mir, instr_index, info, anvil_mir_func_cpu_features(emit->mir));
    const char *base = ppc_reg_name(emit, ptr);
    int64_t frame = 0;
    bool on_frame = ppc_frame_base(emit, ptr, &base, &frame);
    if (!isa || emit->failed) {
        emit->failed = true;
        return;
    }
    if (info->index_scale && !on_frame) {
        ppc_emit_indexed_access(emit, instr_index, index_use, isa->mnemonic, "", reg, base);
        return;
    }
    ppc_emit_offset_xform(emit, isa->mnemonic, "", reg, base, frame + (info->has_imm ? info->imm : 0));
}

static void ppc_emit_load(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t ptr = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (ptr == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    const char *dst = ppc_reg_name(emit, info->def);
    const char *base = ppc_reg_name(emit, ptr);
    if (!def_info || emit->failed)
        return;

    if (info->byte_reversed) {
        ppc_emit_reversed_access(emit, instr_index, info, dst, ptr, 1);
        return;
    }
    int size = anvil_mir_size_bytes(def_info->size_bits);
    const char *op = ppc_load_op(emit->desc, def_info->reg_class, size, def_info->is_signed);
    int64_t frame = 0;
    if (ppc_frame_base(emit, ptr, &base, &frame))
        ppc_emit_base_offset_access(emit, op, dst, base, frame + (info->has_imm ? info->imm : 0));
    else if (emit->update_disps[instr_index] != PPC_NO_UPDATE) {
        anvil_strbuf_appendf(&emit->code, "\t%su %s, %lld(%s)\n", op, dst, (long long)emit->update_disps[instr_index], base);
    } else if (info->index_scale)
        ppc_emit_indexed_access(emit, instr_index, 1, op, "x", dst, base);
    else if (!ppc_emit_symbol_access(emit, ptr, op, dst, base, info->has_imm ? info->imm : 0))
        ppc_emit_base_offset_access(emit, op, dst, base, info->has_imm ? info->imm : 0);
    /* lbz zero-extends; the sign matters only to readers of the upper
     * bits. */
    if (!anvil_mir_isel_low_bits_only(&emit->isel, info->def))
        ppc_emit_sign_extend_loaded_byte(emit, def_info, dst, size);
}

static void ppc_emit_store(ppc_mir_emit_t *emit, size_t instr_index)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    anvil_mir_vreg_t ptr = anvil_mir_get_instr_use(emit->mir, instr_index, 1);
    if (value == ANVIL_MIR_NO_VREG || ptr == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *value_info = ppc_vreg_info_checked(emit, value);
    const char *src = ppc_reg_name(emit, value);
    const char *base = ppc_reg_name(emit, ptr);
    if (!value_info || emit->failed)
        return;

    anvil_mir_instr_info_t info;
    int64_t offset = 0;
    if (anvil_mir_get_instr_info(emit->mir, instr_index, &info) && info.has_imm) {
        offset = info.imm;
    }

    if (info.byte_reversed) {
        ppc_emit_reversed_access(emit, instr_index, &info, src, ptr, 2);
        return;
    }
    int size = anvil_mir_size_bytes(value_info->size_bits);
    int64_t frame = 0;
    if (ppc_frame_base(emit, ptr, &base, &frame))
        ppc_emit_base_offset_access(emit, ppc_store_op(emit->desc, value_info->reg_class, size), src, base, frame + offset);
    else if (emit->update_disps[instr_index] != PPC_NO_UPDATE) {
        anvil_strbuf_appendf(&emit->code, "\t%su %s, %lld(%s)\n", ppc_store_op(emit->desc, value_info->reg_class, size), src,
                             (long long)emit->update_disps[instr_index], base);
    } else if (info.index_scale)
        ppc_emit_indexed_access(emit, instr_index, 2, ppc_store_op(emit->desc, value_info->reg_class, size), "x", src, base);
    else if (!ppc_emit_symbol_access(emit, ptr, ppc_store_op(emit->desc, value_info->reg_class, size), src, base, offset))
        ppc_emit_base_offset_access(emit, ppc_store_op(emit->desc, value_info->reg_class, size), src, base, offset);
}

static void ppc_emit_incoming_stack_arg(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    int frame_offset = 0;
    if (!info->has_imm || !anvil_mir_isel_stack_offset(info->imm, (int)emit->desc->incoming_arg_offset, &frame_offset)) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    const char *dst = ppc_reg_name(emit, info->def);
    if (!def_info || emit->failed)
        return;

    int size = anvil_mir_size_bytes(def_info->size_bits);
    ppc_emit_incoming_stack_access(emit, ppc_load_op(emit->desc, def_info->reg_class, size, def_info->is_signed), dst, frame_offset);
    ppc_emit_sign_extend_loaded_byte(emit, def_info, dst, size);
}

/* Whether an extension prints as a copy (`mr`, nothing in one register):
 * loads extend narrow integers to the whole register (ppc_emit_load:
 * lbz+extsb, lha, lhz, lwa, lwz), and an extension within a word (or
 * within the doubleword on ppc64) needs no instruction. */
static bool ppc_extension_is_copy(const ppc_mir_emit_t *emit, const anvil_mir_isel_facts_t *facts, anvil_mir_vreg_t src, const anvil_mir_vreg_info_t *src_info,
                                  int src_size, int dst_size, bool sign_extend)
{
    if (anvil_mir_isel_already_extended(facts, src, src_info, src_size, dst_size, sign_extend, (int)emit->desc->word_size))
        return true;
    return src_size > 2 && !(ppc_is_64(emit) && dst_size > 4 && src_size <= 4);
}

static bool ppc_extension_copies(void *ctx, const anvil_mir_isel_facts_t *facts, size_t index, anvil_mir_opcode_t op, anvil_mir_vreg_t src,
                                 const anvil_mir_vreg_info_t *src_info, const anvil_mir_vreg_info_t *dst_info)
{
    (void)index;
    return ppc_extension_is_copy(ctx, facts, src, src_info, anvil_mir_size_bytes(src_info->size_bits), anvil_mir_size_bytes(dst_info->size_bits),
                                 op == ANVIL_MIR_OP_SEXT);
}

static void ppc_emit_gpr_extend(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info, bool sign_extend)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *dst_info = ppc_vreg_info_checked(emit, info->def);
    const anvil_mir_vreg_info_t *src_info = ppc_vreg_info_checked(emit, src);
    const char *dst = ppc_reg_name(emit, info->def);
    const char *s = ppc_reg_name(emit, src);
    if (!dst_info || !src_info || emit->failed)
        return;
    if (dst_info->reg_class != ANVIL_MIR_REG_GPR || src_info->reg_class != ANVIL_MIR_REG_GPR) {
        emit->failed = true;
        return;
    }

    int src_size = anvil_mir_size_bytes(src_info->size_bits);
    int dst_size = anvil_mir_size_bytes(dst_info->size_bits);
    /* A zero extension shifted or masked by its only reader: one
     * rotate-and-mask there. */
    if (!sign_extend && ppc_start_rotate_pair(emit, instr_index))
        return;
    if (ppc_extension_is_copy(emit, &emit->isel, src, src_info, src_size, dst_size, sign_extend)) {
        if (strcmp(dst, s) != 0)
            anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", dst, s);
        return;
    }
    /* ISA 3.0: a word sign-extended and shifted left by a constant, read
     * only by that shift shortly after, is one extswsli printed there. */
    size_t reader = SIZE_MAX;
    anvil_mir_instr_info_t shift;
    if (sign_extend && src_size == 4 && dst_size == 8 && (emit->features & ANVIL_FEATURE_PPC_ISA300) && emit->extswsli_target == SIZE_MAX &&
        ppc_counter_free(emit, instr_index))
        reader = anvil_mir_isel_fold_reader(emit->mir, &emit->isel, instr_index, ANVIL_MIR_ISEL_FOLD_WINDOW, false);
    if (reader != SIZE_MAX && anvil_mir_get_instr_info(emit->mir, reader, &shift) && anvil_mir_get_instr_use(emit->mir, reader, 0) == info->def &&
        ppc_left_shift_count(emit, reader, &shift) >= 0 && ppc_counter_free(emit, reader) && reader != emit->rotate_target &&
        reader != emit->madd_target) {
        emit->extswsli_target = reader;
        emit->extswsli_source = src;
        return;
    }
    if (sign_extend)
        anvil_strbuf_appendf(&emit->code, "\texts%c %s, %s\n", src_size <= 1 ? 'b' : src_size <= 2 ? 'h' : 'w', dst, s);
    else if (src_size <= 2)
        anvil_strbuf_appendf(&emit->code, "\trlwinm %s, %s, 0, %d, 31\n", dst, s, src_size <= 1 ? 24 : 16);
    else
        anvil_strbuf_appendf(&emit->code, "\trldicl %s, %s, 0, 32\n", dst, s);
}

/* Local frame offset (for ppc_emit_local_access) of the word holding the
 * low-order or high-order half of the 8-byte scratch slot. */
static int ppc_scratch_word(const ppc_mir_emit_t *emit, bool low_order)
{
    bool at_higher_address = low_order != emit->desc->little_endian;
    return emit->fp_move_scratch_offset - (at_higher_address ? 4 : 0);
}

/* Extends a narrow integer into r0 so it can be converted as a whole. */
static void ppc_emit_extend_to_r0(ppc_mir_emit_t *emit, const char *source, uint16_t bits, bool is_unsigned, bool to_doubleword)
{
    if (bits <= 8)
        anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %%r0, %s, 0, 24, 31\n" : "\textsb %%r0, %s\n", source);
    else if (bits <= 16)
        anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %%r0, %s, 0, 16, 31\n" : "\textsh %%r0, %s\n", source);
    else if (bits <= 32 && to_doubleword)
        anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trldicl %%r0, %s, 0, 32\n" : "\textsw %%r0, %s\n", source);
    else
        anvil_strbuf_appendf(&emit->code, "\tmr %%r0, %s\n", source);
}

/* Inline integer <-> floating conversion: the integer crosses by a direct
 * move, or through the scratch slot; f0 or f13 and r0 hold it on the way
 * (none of them allocatable to live values here). */
static void ppc_emit_native_conversion(ppc_mir_emit_t *emit, anvil_mir_opcode_t op, const char *dst, const char *source,
                                       const anvil_mir_vreg_info_t *dst_info, const anvil_mir_vreg_info_t *src_info)
{
    bool int64 = (emit->features & ANVIL_FEATURE_PPC_64BIT) != 0;
    bool fpcvt = (emit->features & ANVIL_FEATURE_PPC_FPCVT) != 0;
    bool direct = ppc_conversion_moves_direct(emit->features);
    int slot = emit->fp_move_scratch_offset;
    if (!direct && (!emit->has_frame || slot < 0)) {
        emit->failed = true;
        return;
    }

    if (op == ANVIL_MIR_OP_FPTOSI || op == ANVIL_MIR_OP_FPTOUI) {
        bool is_unsigned = op == ANVIL_MIR_OP_FPTOUI;
        bool wide = dst_info->size_bits > 32;
        const char *convert = is_unsigned ? (fpcvt ? (ppc_form(PPC_TO_UNSIGNED, wide)) : "fctidz") : (ppc_form(PPC_TO_INTEGER, wide));
        anvil_strbuf_appendf(&emit->code, "\t%s %%f0, %s\n", convert, source);
        /* The integer is the doubleword, or its low-order word: a word's
         * readers read only the word (an extension to 64 bits is its own
         * instruction). */
        if (direct) {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %%f0\n", wide ? "mffprd" : "mffprwz", dst);
            if (wide)
                return;
        } else {
            ppc_emit_local_access(emit, "stfd", "%f0", slot);
            if (wide) {
                ppc_emit_local_access(emit, ppc_register_form(emit, PPC_LOAD), dst, slot);
                return;
            }
            ppc_emit_local_access(emit, "lwz", dst, ppc_scratch_word(emit, true));
        }
        /* Keep the register canonical for its width, as loads do. */
        if (dst_info->size_bits <= 8)
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %s, %s, 0, 24, 31\n" : "\textsb %s, %s\n", dst, dst);
        else if (dst_info->size_bits <= 16)
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %s, %s, 0, 16, 31\n" : "\textsh %s, %s\n", dst, dst);
        return;
    }

    bool is_unsigned = op == ANVIL_MIR_OP_UITOFP;
    bool single = dst_info->size_bits <= 32;
    if (int64) {
        /* fcfid reads a doubleword: a word source sign- or zero-extended
         * on the way (mtvsrwa, mtvsrwz), a narrower one first in r0. */
        const char *integer = source;
        if (src_info->size_bits <= 16 || (src_info->size_bits <= 32 && !direct)) {
            ppc_emit_extend_to_r0(emit, source, src_info->size_bits, is_unsigned, true);
            integer = "%r0";
        }
        const char *fp = direct ? dst : "%f0";
        if (direct) {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", src_info->size_bits > 32 ? "mtfprd" : is_unsigned ? "mtfprwz" : "mtfprwa", dst, integer);
        } else if (ppc_is_64(emit)) {
            ppc_emit_local_access(emit, "std", integer, slot);
            ppc_emit_local_access(emit, "lfd", fp, slot);
        } else {
            /* A 32-bit ABI keeps no doubleword in a register: the word,
             * then its extension as the high-order word. */
            ppc_emit_local_access(emit, "stw", integer, ppc_scratch_word(emit, true));
            if (is_unsigned)
                anvil_strbuf_append(&emit->code, "\tli %r0, 0\n");
            else
                anvil_strbuf_appendf(&emit->code, "\tsrawi %%r0, %s, 31\n", integer);
            ppc_emit_local_access(emit, "stw", "%r0", ppc_scratch_word(emit, false));
            ppc_emit_local_access(emit, "lfd", fp, slot);
        }
        /* A narrow integer always fits fcfid's signed doubleword. */
        bool unsigned_form = is_unsigned && src_info->size_bits > 32;
        const char *convert = single && fpcvt ? (unsigned_form ? "fcfidus" : "fcfids") : (unsigned_form ? "fcfidu" : "fcfid");
        anvil_strbuf_appendf(&emit->code, "\t%s %s, %s\n", convert, dst, fp);
        if (single && !fpcvt)
            anvil_strbuf_appendf(&emit->code, "\tfrsp %s, %s\n", dst, dst);
        return;
    }

    /* 32-bit implementations: the double 2^52 + x, built from words, minus
     * 2^52 (biased by 2^31 for signed values) is exactly x. */
    const char *temp = strcmp(dst, "%f0") == 0 ? "%f13" : "%f0";
    ppc_emit_extend_to_r0(emit, source, src_info->size_bits, is_unsigned, false);
    if (!is_unsigned)
        anvil_strbuf_append(&emit->code, "\txoris %r0, %r0, 0x8000\n");
    ppc_emit_local_access(emit, "stw", "%r0", ppc_scratch_word(emit, true));
    anvil_strbuf_append(&emit->code, "\tlis %r0, 0x4330\n");
    ppc_emit_local_access(emit, "stw", "%r0", ppc_scratch_word(emit, false));
    ppc_emit_local_access(emit, "lfd", temp, slot);
    anvil_strbuf_append(&emit->code, is_unsigned ? "\tli %r0, 0\n" : "\tlis %r0, 0x8000\n");
    ppc_emit_local_access(emit, "stw", "%r0", ppc_scratch_word(emit, true));
    ppc_emit_local_access(emit, "lfd", dst, slot);
    anvil_strbuf_appendf(&emit->code, "\tfsub %s, %s, %s\n", dst, temp, dst);
    if (single)
        anvil_strbuf_appendf(&emit->code, "\tfrsp %s, %s\n", dst, dst);
}

static void ppc_emit_cast(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (src == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *dst_info = ppc_vreg_info_checked(emit, info->def);
    const anvil_mir_vreg_info_t *src_info = ppc_vreg_info_checked(emit, src);
    if (!dst_info || !src_info)
        return;

    const char *dst = ppc_reg_name(emit, info->def);
    const char *source = ppc_reg_name(emit, src);
    if (emit->failed)
        return;

    if (ppc_is_conversion(info->op) && ppc_conversion_native_at(emit, instr_index, info)) {
        ppc_emit_native_conversion(emit, info->op, dst, source, dst_info, src_info);
        return;
    }

    switch (info->op) {
    case ANVIL_MIR_OP_ZEXT:
        ppc_emit_gpr_extend(emit, instr_index, info, false);
        break;
    case ANVIL_MIR_OP_SEXT:
        ppc_emit_gpr_extend(emit, instr_index, info, true);
        break;
    case ANVIL_MIR_OP_TRUNC:
    case ANVIL_MIR_OP_BITCAST:
        ppc_emit_copy(emit, info->def, src);
        break;
    case ANVIL_MIR_OP_SITOFP:
    case ANVIL_MIR_OP_UITOFP: {
        bool is_unsigned = info->op == ANVIL_MIR_OP_UITOFP;
        if (src_info->size_bits <= 8) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %%r3, %s, 0, 24, 31\n" : "\textsb %%r3, %s\n", source);
        } else if (src_info->size_bits <= 16) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %%r3, %s, 0, 16, 31\n" : "\textsh %%r3, %s\n", source);
        } else if (src_info->size_bits <= 32 && ppc_is_64(emit)) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trldicl %%r3, %s, 0, 32\n" : "\textsw %%r3, %s\n", source);
        } else if (strcmp(source, "%r3") != 0) {
            anvil_strbuf_appendf(&emit->code, "\tmr %%r3, %s\n", source);
        }

        const char *helper = anvil_runtime_int_to_fp(emit->desc->abi_ops->runtime_helpers, is_unsigned, src_info->size_bits > 32, dst_info->size_bits != 32);
        emit->desc->abi_ops->emit_direct_call(emit, helper, emit->reloc != ANVIL_RELOC_STATIC);
        if (strcmp(dst, "%f1") != 0) {
            anvil_strbuf_appendf(&emit->code, "\tfmr %s, %%f1\n", dst);
        }
        break;
    }
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI: {
        bool is_unsigned = info->op == ANVIL_MIR_OP_FPTOUI;
        if (strcmp(source, "%f1") != 0) {
            anvil_strbuf_appendf(&emit->code, "\tfmr %%f1, %s\n", source);
        }
        const char *helper = anvil_runtime_fp_to_int(emit->desc->abi_ops->runtime_helpers, is_unsigned, dst_info->size_bits > 32, src_info->size_bits != 32);
        emit->desc->abi_ops->emit_direct_call(emit, helper, emit->reloc != ANVIL_RELOC_STATIC);

        if (dst_info->size_bits <= 8) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %s, %%r3, 0, 24, 31\n" : "\textsb %s, %%r3\n", dst);
        } else if (dst_info->size_bits <= 16) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trlwinm %s, %%r3, 0, 16, 31\n" : "\textsh %s, %%r3\n", dst);
        } else if (dst_info->size_bits <= 32 && ppc_is_64(emit)) {
            anvil_strbuf_appendf(&emit->code, is_unsigned ? "\trldicl %s, %%r3, 0, 32\n" : "\textsw %s, %%r3\n", dst);
        } else if (strcmp(dst, "%r3") != 0) {
            anvil_strbuf_appendf(&emit->code, "\tmr %s, %%r3\n", dst);
        }
        break;
    }
    case ANVIL_MIR_OP_FPEXT:
        /* PowerPC FPRs hold a loaded f32 as its numeric value in the
         * register's wider representation, so extending it is a move. */
        ppc_emit_copy(emit, info->def, src);
        break;
    case ANVIL_MIR_OP_FPTRUNC:
        anvil_strbuf_appendf(&emit->code, "\tfrsp %s, %s\n", dst, source);
        break;
    default:
        emit->failed = true;
        break;
    }
}

/* dst = arm: a copy, or the constant loaded. */
static void ppc_emit_select_arm(ppc_mir_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t arm)
{
    int64_t value;
    const anvil_regalloc_assignment_t *to = ppc_assignment_checked(emit, dst);
    if (!anvil_mir_isel_unheld_constant(&emit->isel, arm, &value))
        ppc_emit_copy(emit, dst, arm);
    else if (to)
        ppc_emit_load_imm(emit, to->phys_reg, ppc_imm_in_width(value, ppc_operand_wide(emit, dst)));
}

static void ppc_emit_select(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (instr_index == emit->fp_select.select) {
        emit->fp_select.select = SIZE_MAX;
        ppc_emit_fp_select(emit, info);
        return;
    }
    anvil_mir_vreg_t cond = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    anvil_mir_vreg_t then_v = anvil_mir_get_instr_use(emit->mir, instr_index, 1);
    anvil_mir_vreg_t else_v = anvil_mir_get_instr_use(emit->mir, instr_index, 2);
    if (cond == ANVIL_MIR_NO_VREG || then_v == ANVIL_MIR_NO_VREG || else_v == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
    const char *cond_reg = ppc_reg_name(emit, cond);
    if (!def_info || emit->failed)
        return;

    /* isel rD, rA, rB, bit picks rA when the CR0 bit is set (rA = r0 reads
     * as zero, so that order falls back to the branches). */
    int bit = emit->fused_bit;
    bool negated = emit->fused_negated, fused = bit >= 0;
    if (instr_index >= emit->fused_last)
        emit->fused_bit = -1;
    if (!fused) {
        bit = 2;          /* EQ after comparing the boolean with zero */
        negated = true;
    }
    ppc_isel_sources_t sources = ppc_isel_sources(emit, info->def, then_v, else_v, negated);
    bool constant_then = sources.constant[negated ? 1 : 0], constant_else = sources.constant[negated ? 0 : 1];
    if (ppc_isel_selects(emit->features) && def_info->reg_class == ANVIL_MIR_REG_GPR) {
        if (ppc_isel_sets_bit_value(&sources)) {
            /* 1 or -1 where the bit is set (or clear), else 0. */
            int64_t set = sources.value[0] ? sources.value[0] : sources.value[1];
            if (!fused)
                anvil_strbuf_appendf(&emit->code, "\tcmpwi 0, %s, 0\n", cond_reg);
            ppc_emit_cr_bit_value(emit, ppc_reg_name(emit, info->def), bit, sources.value[0] == 0, set == -1);
            return;
        }
        /* A first constant other than 0 (a 1 or -1 whose 0 arm kept a
         * register) goes to the branches. */
        if (ppc_isel_reads_first(emit, &sources)) {
            if (!fused)
                anvil_strbuf_appendf(&emit->code, "\tcmpwi 0, %s, 0\n", cond_reg);
            if (sources.constant[1])
                ppc_emit_load_imm(emit, 0, sources.value[1]);
            anvil_strbuf_appendf(&emit->code, "\tisel %s, %s, %s, %d\n", ppc_reg_name(emit, info->def), sources.constant[0] ? "0" : ppc_reg_name(emit, sources.vreg[0]),
                                 sources.constant[1] ? "%r0" : ppc_reg_name(emit, sources.vreg[1]), bit);
            return;
        }
    }
    /* Without isel (or for a first constant isel cannot read), one branch
     * around one copy: the destination already
     * holding an arm, the other copied where the condition calls for it;
     * else the else arm first, then the then arm where the condition
     * holds.  A boolean is compared with zero first (its EQ bit clear when
     * it holds). */
    if (!fused)
        anvil_strbuf_appendf(&emit->code, "\tcmpwi 0, %s, 0\n", cond_reg);
    /* A constant arm is in no register: the destination never holds it. */
    const anvil_regalloc_assignment_t *to = ppc_assignment_checked(emit, info->def);
    const anvil_regalloc_assignment_t *yes = constant_then ? NULL : ppc_assignment_checked(emit, then_v);
    const anvil_regalloc_assignment_t *no = constant_else ? NULL : ppc_assignment_checked(emit, else_v);
    if (!to || (!yes && !constant_then) || (!no && !constant_else))
        return;
    bool holds_then = yes && to->phys_reg == yes->phys_reg, holds_else = no && to->phys_reg == no->phys_reg;
    int fails = negated ? PPC_BO_BIT_SET : PPC_BO_BIT_CLEAR, holds = negated ? PPC_BO_BIT_CLEAR : PPC_BO_BIT_SET;
    size_t id = emit->label_counter++;
    bool keep_then = holds_then && !holds_else;
    if (!keep_then && !holds_else)
        ppc_emit_select_arm(emit, info->def, else_v);
    anvil_strbuf_appendf(&emit->code, "\tbc %d, %d, .L%s_select_done_%zu\n", keep_then ? holds : fails, bit, anvil_mir_func_name(emit->mir), id);
    ppc_emit_select_arm(emit, info->def, keep_then ? else_v : then_v);
    anvil_strbuf_appendf(&emit->code, ".L%s_select_done_%zu:\n", anvil_mir_func_name(emit->mir), id);
}

static void ppc_emit_call_stack_arg(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    int offset = 0;
    int base = (int)(info->tail ? emit->desc->incoming_arg_offset : emit->desc->outgoing_arg_offset);
    if (!info->has_imm || info->num_uses != 1 || !anvil_mir_isel_stack_offset(info->imm, base, &offset)) {
        emit->failed = true;
        return;
    }

    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (value == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const anvil_mir_vreg_info_t *value_info = ppc_vreg_info_checked(emit, value);
    const char *src = ppc_reg_name(emit, value);
    if (!value_info || emit->failed)
        return;

    int size = anvil_mir_size_bytes(value_info->size_bits);
    /* A sibling call's argument: where the function's own arrived. */
    if (info->tail)
        ppc_emit_incoming_stack_access(emit, ppc_store_op(emit->desc, value_info->reg_class, size), src, offset);
    else
        ppc_emit_sp_access(emit, ppc_store_op(emit->desc, value_info->reg_class, size), src, offset);
}

/* anvil_mir_isel_load_zero_extends_fn (`ctx` the printer): lbz, lhz and
 * lwz zero-extend, and a reload is one of them or ld of its slot's size
 * (ppc_emit_spill_load). */
static bool ppc_load_zero_extends(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def)
{
    const ppc_mir_emit_t *emit = ctx;
    return anvil_mir_isel_unsigned_loads_zero_extend(emit->mir, info, def);
}

static void ppc_emit_spill_load(ppc_mir_emit_t *emit, const anvil_mir_instr_info_t *info)
{
    if (info->spill_slot < 0 || (size_t)info->spill_slot >= emit->num_spill_offsets) {
        emit->failed = true;
        return;
    }

    anvil_mir_spill_slot_info_t slot;
    if (!anvil_mir_get_spill_slot_info(emit->mir, info->spill_slot, &slot)) {
        emit->failed = true;
        return;
    }

    const char *dst = ppc_reg_name(emit, info->def);
    if (emit->failed)
        return;
    int size = anvil_mir_size_bytes(slot.size_bits);
    ppc_emit_local_access(emit, ppc_load_op(emit->desc, slot.reg_class, size, false), dst, emit->spill_offsets[info->spill_slot]);
}

static void ppc_emit_spill_store(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (info->spill_slot < 0 || (size_t)info->spill_slot >= emit->num_spill_offsets) {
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

    const char *src = ppc_reg_name(emit, src_vreg);
    if (emit->failed)
        return;
    int size = anvil_mir_size_bytes(slot.size_bits);
    ppc_emit_local_access(emit, ppc_store_op(emit->desc, slot.reg_class, size), src, emit->spill_offsets[info->spill_slot]);
}

static void ppc_emit_ret(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (anvil_mir_isel_sibling_return(emit->mir, instr_index))
        return;
    if (info->num_uses > 0) {
        anvil_mir_vreg_t ret = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
        const anvil_mir_vreg_info_t *ret_info = ppc_vreg_info_checked(emit, ret);
        const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, ret);
        if (!ret_info || !assignment)
            return;

        int ret_reg = ret_info->reg_class == ANVIL_MIR_REG_FPR ? emit->desc->fpr_return_reg : emit->desc->gpr_return_reg;
        if (assignment->phys_reg != ret_reg) {
            if (ret_info->reg_class == ANVIL_MIR_REG_FPR) {
                anvil_strbuf_appendf(&emit->code, "\tfmr %s, %s\n", ppc_fpr_names[ret_reg], ppc_fpr_names[assignment->phys_reg]);
            } else {
                anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", ppc_gpr_names[ret_reg], ppc_gpr_names[assignment->phys_reg]);
            }
        }
    }
    if (!emit->failed)
        ppc_emit_epilogue(emit, "\tblr\n");
}

static void ppc_emit_indirect_call(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (info->num_uses == 0) {
        emit->failed = true;
        return;
    }

    anvil_mir_vreg_t target = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
    if (target == ANVIL_MIR_NO_VREG) {
        emit->failed = true;
        return;
    }

    const char *target_reg = ppc_reg_name(emit, target);
    if (emit->failed)
        return;

    emit->desc->abi_ops->emit_indirect_call(emit, target_reg);
}

/* The epilogue before a sibling call's jump (anvil_mir_isel_place_call). */
static void ppc_emit_exit(void *emit, const char *exit)
{
    ppc_emit_epilogue(emit, exit);
}

/* The epilogue, then a branch to the callee: to its symbol (its local
 * entry, the TOC shared: ppc_abi_ops_t.sibling_shares_toc; @notoc in
 * PC-relative code, which keeps no TOC), or through CTR, loaded before the
 * epilogue, which keeps it. */
static void ppc_emit_sibling_call(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    anvil_strbuf_t text;
    anvil_strbuf_init(&text);
    if (info->symbol && info->symbol[0]) {
        anvil_strbuf_appendf(&text, "\tb %s%s\n", info->symbol, ppc_pc_relative(emit->desc, emit->features) ? "@notoc" : "");
    } else {
        anvil_mir_vreg_t target = info->num_uses ? anvil_mir_get_instr_use(emit->mir, instr_index, 0) : ANVIL_MIR_NO_VREG;
        const char *target_reg = target != ANVIL_MIR_NO_VREG ? ppc_reg_name(emit, target) : NULL;
        if (target_reg && !emit->failed) {
            anvil_strbuf_appendf(&emit->code, "\tmtctr %s\n", target_reg);
            anvil_strbuf_append(&text, "\tbctr\n");
        }
    }
    if (!anvil_mir_isel_place_call(&emit->code, &text, true, ppc_emit_exit, emit))
        emit->failed = true;
}

static void ppc_parallel_move_reg(void *user, int dst, int src)
{
    ppc_mir_emit_t *emit = user;
    anvil_strbuf_appendf(&emit->code, "\tmr %s, %s\n", ppc_gpr_names[dst], ppc_gpr_names[src]);
}

/* Atomics as reservation loops (lwarx/stwcx., ldarx/stdcx. on 64-bit).
 * 8/16-bit read-modify-writes work on the containing aligned word through
 * a shifted mask, which needs no lbarx/lharx. Temporaries: r0, r5-r10,
 * with the operands staged in r3, r4, r11 (all declared clobbered). */
static void ppc_emit_atomic(ppc_mir_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info)
{
    anvil_memory_order_t order = info->atomic.order;
    bool acquire = order == ANVIL_ORDER_ACQUIRE || order == ANVIL_ORDER_ACQ_REL || order == ANVIL_ORDER_SEQ_CST;
    bool release = order == ANVIL_ORDER_RELEASE || order == ANVIL_ORDER_ACQ_REL || order == ANVIL_ORDER_SEQ_CST;
    const char *leading = order == ANVIL_ORDER_SEQ_CST ? "\tsync\n" : (release ? "\tlwsync\n" : "");

    if (info->ir_op == ANVIL_OP_ATOMIC_FENCE) {
        if (order != ANVIL_ORDER_RELAXED)
            anvil_strbuf_append(&emit->code, order == ANVIL_ORDER_SEQ_CST ? "\tsync\n" : "\tlwsync\n");
        return;
    }

    anvil_mir_vreg_t value = info->def != ANVIL_MIR_NO_VREG ? info->def : anvil_mir_get_instr_use(emit->mir, index, 1);
    const anvil_mir_vreg_info_t *type = ppc_vreg_info_checked(emit, value);
    if (!type || emit->failed)
        return;
    /* Operands are staged in r3, r4 and r11, clear of the loop's
     * temporaries, as one parallel move (they may sit anywhere). */
    static const int staging[3] = {3, 4, 11};
    static const anvil_parallel_move_ops_t moves = {ppc_parallel_move_reg, NULL, 0};
    const char *operand_names[3] = {NULL, NULL, NULL};
    int sources[3];
    size_t count = info->num_uses < 3 ? info->num_uses : 3;
    for (size_t operand = 0; operand < count; operand++) {
        const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, anvil_mir_get_instr_use(emit->mir, index, operand));
        if (!assignment)
            return;
        sources[operand] = assignment->phys_reg;
        operand_names[operand] = ppc_gpr_names[staging[operand]];
    }
    if (!anvil_parallel_move(&moves, emit, staging, sources, count)) {
        emit->failed = true;
        return;
    }

    const char *address = operand_names[0];
    unsigned bits = type->size_bits;
    const char *prefix = ".L";
    const char *function = anvil_mir_func_name(emit->mir);
    if (info->ir_op == ANVIL_OP_ATOMIC_LOAD || info->ir_op == ANVIL_OP_ATOMIC_STORE) {
        bool load = info->ir_op == ANVIL_OP_ATOMIC_LOAD;
        const char *op = bits == 8 ? (load ? "lbz" : "stb") : bits == 16 ? (load ? "lhz" : "sth") : bits == 32 ? (load ? "lwz" : "stw") : (load ? "ld" : "std");
        anvil_strbuf_append(&emit->code, load ? (order == ANVIL_ORDER_SEQ_CST ? "\tsync\n" : "") : leading);
        if (load) {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, 0(%s)\n", op, ppc_reg_name(emit, info->def), address);
            if (acquire)
                anvil_strbuf_append(&emit->code, "\tlwsync\n");
        } else {
            anvil_strbuf_appendf(&emit->code, "\t%s %s, 0(%s)\n", op, operand_names[1], address);
        }
        return;
    }

    bool compare = info->ir_op == ANVIL_OP_ATOMIC_CMPXCHG;
    anvil_atomic_rmw_t rmw = info->atomic.rmw;
    anvil_strbuf_append(&emit->code, leading);
    if (bits >= 32) {
        bool wide = bits == 64;
        const char *larx = ppc_form(PPC_LOAD_RESERVE, wide);
        const char *stcx = ppc_form(PPC_STORE_CONDITIONAL, wide);
        const char *update = operand_names[1];
        anvil_strbuf_appendf(&emit->code, "%s%s_atomic_%zu_retry:\n\t%s %%r7, 0, %s\n", prefix, function, index, larx, address);
        if (compare) {
            anvil_strbuf_appendf(&emit->code, "\t%s %%r7, %s\n\tbne- %s%s_atomic_%zu_done\n", ppc_form(PPC_COMPARE, wide), operand_names[1], prefix, function, index);
            update = operand_names[2];
        } else if (rmw != ANVIL_ATOMIC_EXCHANGE) {
            if (rmw == ANVIL_ATOMIC_SUB)
                anvil_strbuf_appendf(&emit->code, "\tsubf %%r8, %s, %%r7\n", operand_names[1]);
            else
                anvil_strbuf_appendf(&emit->code, "\t%s %%r8, %%r7, %s\n",
                                     rmw == ANVIL_ATOMIC_ADD ? "add" : rmw == ANVIL_ATOMIC_AND ? "and" : rmw == ANVIL_ATOMIC_OR ? "or" : "xor", operand_names[1]);
            update = "%r8";
        }
        anvil_strbuf_appendf(&emit->code, "\t%s %s, 0, %s\n\tbne- %s%s_atomic_%zu_retry\n%s%s_atomic_%zu_done:\n", stcx, update, address, prefix,
                             function, index, prefix, function, index);
        if (acquire)
            anvil_strbuf_append(&emit->code, "\tisync\n");
        anvil_strbuf_appendf(&emit->code, "\tmr %s, %%r7\n", ppc_reg_name(emit, info->def));
        return;
    }

    /* r10: field shift, r9: aligned word address, r0: field mask. */
    anvil_strbuf_appendf(&emit->code, "\trlwinm %%r10, %s, 3, 27, %d\n", address, bits == 8 ? 28 : 27);
    if (!emit->desc->little_endian)
        anvil_strbuf_appendf(&emit->code, "\txori %%r10, %%r10, %d\n", bits == 8 ? 24 : 16);
    if (ppc_is_64(emit))
        anvil_strbuf_appendf(&emit->code, "\trldicr %%r9, %s, 0, 61\n", address);
    else
        anvil_strbuf_appendf(&emit->code, "\trlwinm %%r9, %s, 0, 0, 29\n", address);
    anvil_strbuf_appendf(&emit->code, "\tli %%r0, -1\n\trlwinm %%r0, %%r0, 0, %d, 31\n\tslw %%r0, %%r0, %%r10\n", bits == 8 ? 24 : 16);
    /* r8: the operand (CMPXCHG: expected) in field position, r6: desired. */
    anvil_strbuf_appendf(&emit->code, "\tslw %%r8, %s, %%r10\n\tand %%r8, %%r8, %%r0\n", operand_names[1]);
    if (compare)
        anvil_strbuf_appendf(&emit->code, "\tslw %%r6, %s, %%r10\n\tand %%r6, %%r6, %%r0\n", operand_names[2]);

    anvil_strbuf_appendf(&emit->code, "%s%s_atomic_%zu_retry:\n\tlwarx %%r7, 0, %%r9\n", prefix, function, index);
    if (compare) {
        anvil_strbuf_appendf(&emit->code, "\tand %%r5, %%r7, %%r0\n\tcmpw %%r5, %%r8\n\tbne- %s%s_atomic_%zu_done\n", prefix, function, index);
        anvil_strbuf_append(&emit->code, "\tandc %r5, %r7, %r0\n\tor %r5, %r5, %r6\n");
    } else {
        switch (rmw) {
        case ANVIL_ATOMIC_EXCHANGE:
            anvil_strbuf_append(&emit->code, "\tandc %r5, %r7, %r0\n\tor %r5, %r5, %r8\n");
            break;
        case ANVIL_ATOMIC_ADD:
        case ANVIL_ATOMIC_SUB:
            anvil_strbuf_append(&emit->code, rmw == ANVIL_ATOMIC_ADD ? "\tadd %r5, %r7, %r8\n" : "\tsubf %r5, %r8, %r7\n");
            anvil_strbuf_append(&emit->code, "\tand %r5, %r5, %r0\n\tandc %r6, %r7, %r0\n\tor %r5, %r5, %r6\n");
            break;
        case ANVIL_ATOMIC_AND:
            anvil_strbuf_append(&emit->code, "\torc %r5, %r8, %r0\n\tand %r5, %r7, %r5\n");
            break;
        default:
            anvil_strbuf_appendf(&emit->code, "\t%s %%r5, %%r7, %%r8\n", rmw == ANVIL_ATOMIC_OR ? "or" : "xor");
            break;
        }
    }
    anvil_strbuf_appendf(&emit->code, "\tstwcx. %%r5, 0, %%r9\n\tbne- %s%s_atomic_%zu_retry\n%s%s_atomic_%zu_done:\n", prefix, function, index, prefix,
                         function, index);
    if (acquire)
        anvil_strbuf_append(&emit->code, "\tisync\n");
    anvil_strbuf_appendf(&emit->code, "\tand %%r7, %%r7, %%r0\n\tsrw %s, %%r7, %%r10\n", ppc_reg_name(emit, info->def));
}

static void ppc_emit_instr_body(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info);

/* Before allocation: constants every reader takes as an immediate, and
 * integer compares only the next branch reads, need no register. */
bool anvil_ppc_mark_registerless(anvil_mir_func_t *mir, const anvil_ppc_target_desc_t *desc, anvil_cpu_features_t features)
{
    ppc_mir_emit_t probe;
    memset(&probe, 0, sizeof(probe));
    probe.mir = mir;
    probe.desc = desc;
    probe.features = features;
    probe.loops = anvil_mir_natural_loops_create(mir);
    bool ok = probe.loops && anvil_mir_gather_flag_readers(mir, ppc_keeps_flags, NULL) &&
              anvil_mir_isel_mark_registerless(mir, &probe.isel, ppc_takes_immediate, ppc_takes_symbol, ppc_load_zero_extends, ppc_extension_copies, &probe);
    anvil_mir_natural_loops_destroy(probe.loops);
    return ok;
}

/* A counter loop (anvil_mir_counter_loops) counts in CTR: -j (j counting
 * up) or j (counting down) goes there after j's first value, and the test
 * branches on CTR (bdnz to the block of a nonzero count, bdz to the block
 * of a zero count when the nonzero one comes next); the step prints
 * nothing.  CTR counts at the register's width; a narrower j runs (-j) or
 * j modulo 2^bits times, or 2^bits from 0:
 * CTR = ((-j - 1) mod 2^bits) + 1, or ((j - 1) mod 2^bits) + 1. */
static void ppc_emit_instr(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    if (!anvil_mir_isel_registerless_ok(emit->mir, &emit->isel, instr_index, info)) {
        emit->failed = true;
        return;
    }
    uint8_t role = emit->counter_roles ? emit->counter_roles[instr_index] : ANVIL_MIR_COUNTER_NONE;
    if (role == ANVIL_MIR_COUNTER_STEP)
        return;
    switch (anvil_mir_isel_carry_next(&emit->carry, emit->mir, &emit->isel, instr_index, ppc_carry_accept, emit)) {
    case ANVIL_MIR_CARRY_PRINT:
        break;
    case ANVIL_MIR_CARRY_NOTHING:
        return;
    case ANVIL_MIR_CARRY_SOURCE:
        ppc_emit_carry_source(emit, instr_index, info);
        return;
    case ANVIL_MIR_CARRY_FLAGS:
        ppc_emit_carry_flags(emit, instr_index, info);
        return;
    case ANVIL_MIR_CARRY_STEP:
        ppc_emit_carry_step(emit, info);
        return;
    }
    if (instr_index == emit->rotate_skip) {
        /* A zero extension a rotate-and-mask after it does. */
        emit->rotate_skip = SIZE_MAX;
        return;
    }
    if (instr_index == emit->widening_skip) {
        emit->widening_skip = SIZE_MAX;
        return;
    }
    if (instr_index == emit->widening_at) {
        ppc_emit_widening(emit, info);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && ppc_start_widening(emit, instr_index, info))
        return;
    if (instr_index == emit->complement_at) {
        ppc_emit_complement(emit, info);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && ppc_start_complement(emit, instr_index))
        return;
    if (anvil_bitfield_insert_member(&emit->insert, instr_index))
        return;
    if (instr_index == emit->insert.insert) {
        ppc_emit_insert(emit, info);
        return;
    }
    if (role == ANVIL_MIR_COUNTER_NONE && ppc_start_insert(emit, instr_index))
        return;
    if (role == ANVIL_MIR_COUNTER_TEST) {
        emit->fused_counter = true;
        emit->fused_counter_test = info->op;
        return;
    }
    /* A call on a counter loop's cold path keeps CTR in the frame across
     * it (r0 is no allocated register). */
    if (role == ANVIL_MIR_COUNTER_SAVE) {
        anvil_strbuf_append(&emit->code, "\tmfctr %r0\n");
        ppc_emit_local_access(emit, ppc_register_form(emit, PPC_STORE), "%r0", emit->counter_save_offset);
        ppc_emit_instr_body(emit, instr_index, info);
        ppc_emit_local_access(emit, ppc_register_form(emit, PPC_LOAD), "%r0", emit->counter_save_offset);
        anvil_strbuf_append(&emit->code, "\tmtctr %r0\n");
        return;
    }
    if (role == ANVIL_MIR_COUNTER_INIT) {
        /* j = -x counts x: CTR takes x, before j (which may take x's
         * register) is set, and only where something but the loop's step
         * and test (which print nothing) reads it. */
        const anvil_mir_vreg_info_t *counter = anvil_mir_get_vreg_info(emit->mir, info->def);
        anvil_mir_vreg_t negated = anvil_mir_counter_negated(emit->mir, instr_index, info);
        if (negated != ANVIL_MIR_NO_VREG && counter && counter->size_bits == (unsigned)emit->desc->word_size * 8) {
            anvil_strbuf_appendf(&emit->code, "\tmtctr %s\n", ppc_reg_name(emit, negated));
            if (emit->isel.use_count[info->def] > 2)
                ppc_emit_instr_body(emit, instr_index, info);
            return;
        }
    }
    ppc_emit_instr_body(emit, instr_index, info);
    bool down = role == ANVIL_MIR_COUNTER_INIT_DOWN;
    if ((role == ANVIL_MIR_COUNTER_INIT || down) && !emit->failed) {
        const anvil_mir_vreg_info_t *counter = anvil_mir_get_vreg_info(emit->mir, info->def);
        unsigned width = (unsigned)emit->desc->word_size * 8, bits = counter && counter->size_bits ? counter->size_bits : width;
        const char *counter_reg = ppc_reg_name(emit, info->def);
        if (bits < width) {
            /* -j - 1 is ~j; addic, as addi would read r0 as zero (it changes
             * only CA, which no carry pair holds across a narrow counter). */
            if (down)
                anvil_strbuf_appendf(&emit->code, "\taddi %%r0, %s, -1\n", counter_reg);
            else
                anvil_strbuf_appendf(&emit->code, "\tnor %%r0, %s, %s\n", counter_reg, counter_reg);
            if (width == 64)
                anvil_strbuf_appendf(&emit->code, "\trldicl %%r0, %%r0, 0, %u\n", 64 - bits);
            else
                anvil_strbuf_appendf(&emit->code, "\trlwinm %%r0, %%r0, 0, %u, 31\n", 32 - bits);
            anvil_strbuf_append(&emit->code, "\taddic %r0, %r0, 1\n\tmtctr %r0\n");
        } else if (down) {
            anvil_strbuf_appendf(&emit->code, "\tmtctr %s\n", counter_reg);
        } else {
            anvil_strbuf_appendf(&emit->code, "\tneg %%r0, %s\n\tmtctr %%r0\n", counter_reg);
        }
    }
}

static void ppc_emit_instr_body(ppc_mir_emit_t *emit, size_t instr_index, const anvil_mir_instr_info_t *info)
{
    switch (info->op) {
    case ANVIL_MIR_OP_ATOMIC:
        ppc_emit_atomic(emit, instr_index, info);
        return;
    case ANVIL_MIR_OP_MOV:
        ppc_emit_mov(emit, info);
        break;
    case ANVIL_MIR_OP_COPY: {
        anvil_mir_vreg_t src = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
        if (src == ANVIL_MIR_NO_VREG) {
            emit->failed = true;
            break;
        }
        ppc_emit_copy(emit, info->def, src);
        break;
    }
    case ANVIL_MIR_OP_VECTOR:
        ppc_emit_vector(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_SCALAR:
        ppc_emit_scalar(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_DECIMAL:
        ppc_emit_decimal(emit, instr_index, info);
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
        ppc_emit_binary(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_NEG:
    case ANVIL_MIR_OP_NOT:
    case ANVIL_MIR_OP_FABS:
        ppc_emit_unary(emit, instr_index, info);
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
        ppc_emit_cast(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_SELECT:
        ppc_emit_select(emit, instr_index, info);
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
        ppc_emit_cmp(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_SYMBOL_ADDR:
        ppc_emit_symbol_addr(emit, info);
        break;
    case ANVIL_MIR_OP_LOAD:
        ppc_emit_load(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_STORE:
        ppc_emit_store(emit, instr_index);
        break;
    case ANVIL_MIR_OP_FRAME_ADDR:
        ppc_emit_frame_addr(emit, info);
        break;
    case ANVIL_MIR_OP_VA_START: {
        const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, info->def);
        if (!assignment || !emit->desc->abi_ops->emit_va_start)
            emit->failed = true;
        else
            emit->desc->abi_ops->emit_va_start(emit, assignment->phys_reg, info);
        break;
    }
    case ANVIL_MIR_OP_DYN_ALLOCA:
        ppc_emit_dyn_alloca(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_STACK_SAVE:
    case ANVIL_MIR_OP_STACK_RESTORE:
        ppc_emit_stack_extent(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        ppc_emit_incoming_stack_arg(emit, info);
        break;
    case ANVIL_MIR_OP_CALL:
        if (info->has_imm && emit->desc->abi_ops->emit_variadic_call_setup)
            emit->desc->abi_ops->emit_variadic_call_setup(emit, info->imm != 0);
        if (info->tail)
            ppc_emit_sibling_call(emit, instr_index, info);
        else if (info->symbol && info->symbol[0])
            emit->desc->abi_ops->emit_direct_call(emit, info->symbol, info->symbol_got);
        else
            ppc_emit_indirect_call(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_CALL_STACK_ARG:
        ppc_emit_call_stack_arg(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_BR:
        if (anvil_mir_layout_falls_into(&emit->layout, emit->block, info->true_block))
            break;
        anvil_strbuf_append(&emit->code, "\tb ");
        if (!ppc_emit_branch_target(emit, info->true_block)) {
            emit->failed = true;
            break;
        }
        anvil_strbuf_append(&emit->code, "\n");
        break;
    case ANVIL_MIR_OP_BR_COND: {
        anvil_mir_vreg_t cond = anvil_mir_get_instr_use(emit->mir, instr_index, 0);
        if (cond == ANVIL_MIR_NO_VREG) {
            emit->failed = true;
            break;
        }
        if (emit->fused_counter) {
            anvil_mir_block_t at_zero = ANVIL_MIR_NO_BLOCK;
            anvil_mir_block_t left = anvil_mir_counter_targets(emit->fused_counter_test, info, &at_zero);
            emit->fused_counter = false;
            ppc_emit_cond_branch(emit, instr_index, "bdnz ", "bdz ", left, at_zero);
            break;
        }
        int bit = emit->fused_bit;
        bool negated = emit->fused_negated;
        emit->fused_bit = -1;
        if (bit < 0) {
            /* A boolean: its EQ bit with zero clear. */
            const char *cond_reg = ppc_reg_name(emit, cond);
            if (emit->failed)
                break;
            anvil_strbuf_appendf(&emit->code, "\tcmpwi 0, %s, 0\n", cond_reg);
            bit = 2;
            negated = true;
        }
        char test[32], inverse[32];
        ppc_bit_branch(bit, negated, test, sizeof(test));
        ppc_bit_branch(bit, !negated, inverse, sizeof(inverse));
        ppc_emit_cond_branch(emit, instr_index, test, inverse, info->true_block, info->false_block);
        break;
    }
    case ANVIL_MIR_OP_RET:
        ppc_emit_ret(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_SPILL_LOAD:
        ppc_emit_spill_load(emit, info);
        break;
    case ANVIL_MIR_OP_SPILL_STORE:
        ppc_emit_spill_store(emit, instr_index, info);
        break;
    case ANVIL_MIR_OP_CALL_RESULT: {
        /* Defined by the preceding call; the register was checked legal. */
        const anvil_regalloc_assignment_t *assignment = ppc_assignment_checked(emit, info->def);
        const anvil_mir_vreg_info_t *def_info = ppc_vreg_info_checked(emit, info->def);
        if (!assignment || !def_info || !def_info->has_fixed_reg || assignment->phys_reg != def_info->fixed_phys_reg) {
            emit->failed = true;
        }
    } break;
    case ANVIL_MIR_OP_KEEPALIVE:
        break;
    case ANVIL_MIR_OP_RET_VALUE_PART:
        emit->failed = true;
        break;
    default:
        emit->failed = true;
        break;
    }
}

bool anvil_ppc_emit_mir(const anvil_mir_func_t *mir, anvil_ppc_variant_t variant, char **output, size_t *len)
{
    const anvil_ppc_target_desc_t *desc = anvil_ppc_get_target_desc(variant);
    if (!desc)
        return false;
    return anvil_ppc_emit_mir_features(mir, variant, anvil_cpu_model_features(anvil_arch_default_cpu(desc->arch)), output, len);
}

bool anvil_ppc_emit_mir_features(const anvil_mir_func_t *mir, anvil_ppc_variant_t variant, anvil_cpu_features_t features,
                                 char **output, size_t *len)
{
    return ppc_emit_mir_reloc(mir, variant, features, ANVIL_RELOC_STATIC, output, len);
}

bool ppc_emit_mir_reloc(const anvil_mir_func_t *mir, anvil_ppc_variant_t variant, anvil_cpu_features_t features,
                        anvil_reloc_model_t reloc, char **output, size_t *len)
{
    if (!output)
        return false;
    *output = NULL;
    if (len)
        *len = 0;

    const anvil_ppc_target_desc_t *desc = anvil_ppc_get_target_desc(variant);
    if (!desc || !mir)
        return false;
    if (!anvil_ppc_verify_mir_legal(mir, variant, NULL, 0))
        return false;

    ppc_mir_emit_t emit;
    memset(&emit, 0, sizeof(emit));
    emit.rotate_target = emit.rotate_skip = emit.madd_target = emit.extswsli_target = emit.fp_select.select = SIZE_MAX;
    emit.insert.insert = emit.complement_at = emit.widening_at = emit.widening_skip = SIZE_MAX;
    anvil_mir_isel_carry_state_init(&emit.carry);
    emit.desc = desc;
    emit.features = ppc_usable_features(desc, features);
    emit.reloc = reloc == ANVIL_RELOC_DEFAULT ? ANVIL_RELOC_STATIC : reloc;
    emit.fused_bit = -1;
    emit.test_at = SIZE_MAX;
    emit.mir = mir;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir) && !emit.calls; i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info)) {
            emit.uses_toc = emit.calls = true;
            break;
        }
        emit.calls = anvil_mir_isel_calls(&info);
        emit.uses_toc |= emit.calls || info.op == ANVIL_MIR_OP_SYMBOL_ADDR || info.op == ANVIL_MIR_OP_VA_START || info.op == ANVIL_MIR_OP_ATOMIC ||
                         ppc_fp_constant_from_pool(emit.mir, emit.features, &info);
    }
    anvil_strbuf_init(&emit.code);
    anvil_branch_reach_init(&emit.reach);
    emit.reach.instruction_bytes = ppc_instruction_bytes;

    size_t num_instrs = anvil_mir_num_instrs(mir) ? anvil_mir_num_instrs(mir) : 1;
    emit.counter_roles = malloc(num_instrs);
    emit.order_free = desc->little_endian ? malloc(num_instrs * sizeof(*emit.order_free)) : NULL;
    emit.update_disps = malloc(num_instrs * sizeof(*emit.update_disps));
    for (size_t i = 0; emit.update_disps && i < num_instrs; i++)
        emit.update_disps[i] = PPC_NO_UPDATE;
    /* The facts first: the frame saves the registers printed code writes,
     * and keeps CTR (which calls clobber) where a counter loop's cold calls
     * do. */
    emit.loops = anvil_mir_natural_loops_create(mir);
    if (!emit.loops || !emit.counter_roles || !emit.update_disps ||
        (desc->little_endian && (!emit.order_free || !anvil_mir_lane_order_free(mir, PPC_DOUBLEWORD_BITS, emit.order_free))) ||
        !anvil_mir_isel_facts_build(&emit.isel, mir, ppc_takes_immediate, ppc_takes_symbol, ppc_load_zero_extends, &emit) ||
        !anvil_mir_isel_low_parts_build(&emit.isel, ppc_takes_low_part, &emit) || !ppc_word_reads_build(&emit) ||
        !anvil_mir_counter_loops(mir, &emit.isel, true, false, emit.desc->word_size * 8, 0, emit.counter_roles) || !ppc_prepare_frame(&emit) ||
        !anvil_mir_layout_build(&emit.layout, mir)) {
        anvil_mir_layout_destroy(&emit.layout);
        anvil_branch_reach_destroy(&emit.reach);
        free(emit.counter_roles);
        free(emit.order_free);
        free(emit.update_disps);
        free(emit.read_wide);
        anvil_strbuf_destroy(&emit.code);
        free(emit.spill_offsets);
        free(emit.frame_slot_offsets);
        anvil_mir_isel_facts_destroy(&emit.isel);
        anvil_mir_natural_loops_destroy(emit.loops);
        return false;
    }

    emit.wrapped = emit.has_frame && anvil_mir_isel_frameless_prefix(mir, &emit.isel, anvil_mir_frame_block(mir));
    ppc_emit_prologue(&emit);

    for (size_t b = 0; b < anvil_mir_num_blocks(mir) && !emit.code.failed; b++) {
        if (emit.layout.skip[b])
            continue;  /* prints only a jump: branches go where it leads */
        anvil_mir_layout_print_alignment(&emit.code, &emit.layout, mir, (anvil_mir_block_t)b);
        if (!ppc_emit_label(&emit, (anvil_mir_block_t)b)) {
            emit.failed = true;
            break;
        }
        emit.block = (anvil_mir_block_t)b;
        bool frame_entry = emit.wrapped && b == anvil_mir_frame_block(mir);
        anvil_dwarf_lines_block(&emit.lines, &emit.code, frame_entry);
        if (frame_entry)
            ppc_emit_frame_entry(&emit);
        /* A block may be entered from elsewhere: CR0 tells nothing yet. */
        anvil_print_flags_reset(&emit.flags);

        for (size_t instr_index = 0; instr_index < anvil_mir_num_instrs(mir); instr_index++) {
            anvil_mir_instr_info_t instr;
            if (!anvil_mir_get_instr_info(mir, instr_index, &instr)) {
                emit.failed = true;
                break;
            }
            if (instr.block != (anvil_mir_block_t)b)
                continue;
            anvil_dwarf_lines_instr(&emit.lines, &emit.code, instr_index);
            size_t printed = emit.code.len;
            ppc_emit_instr(&emit, instr_index, &instr);
            anvil_print_flags_after(&emit.flags, mir, instr_index, &instr, emit.code.len != printed, ppc_keeps_flags, &emit);
            anvil_dwarf_lines_instr_done(&emit.lines, &emit.code);
            if (emit.failed || emit.code.failed)
                break;
        }
        if (emit.failed || emit.code.failed)
            break;
    }
    if (!emit.failed && !anvil_branch_reach_apply(&emit.reach, &emit.code, PPC_INSTRUCTION_BYTES))
        emit.failed = true;
    anvil_branch_reach_destroy(&emit.reach);

    if (!emit.failed && !emit.code.failed)
        anvil_dwarf_lines_end(&emit.lines, &emit.code, ppc_slot_location, &emit);
    anvil_strbuf_append(&emit.code, "\t.cfi_endproc\n");
    if (emit.literals.count && !anvil_gnu_literal_pool_emit(&emit.code, &emit.literals, &anvil_obj_format_elf, anvil_mir_func_name(mir)))
        emit.failed = true;
    if (!anvil_gnu_emit_mir_strings(&emit.code, mir, &anvil_obj_format_elf, 1))
        emit.failed = true;
    anvil_gnu_literal_pool_destroy(&emit.literals);

    free(emit.spill_offsets);
    free(emit.frame_slot_offsets);
    anvil_mir_isel_facts_destroy(&emit.isel);
    anvil_mir_natural_loops_destroy(emit.loops);
    anvil_mir_layout_destroy(&emit.layout);
    free(emit.counter_roles);
    free(emit.order_free);
    free(emit.update_disps);
    free(emit.read_wide);

    if (emit.failed || emit.code.failed) {
        anvil_strbuf_destroy(&emit.code);
        return false;
    }
    return anvil_obj_finish_text(NULL, mir, &emit.code, &anvil_obj_format_elf, emit.desc->parenthesized_quoted_operands, output, len) == ANVIL_OK;
}
