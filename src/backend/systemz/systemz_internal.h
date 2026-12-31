/* Internal contracts shared by the SystemZ backend components. */

#ifndef ANVIL_SYSTEMZ_INTERNAL_H
#define ANVIL_SYSTEMZ_INTERNAL_H

#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "../common/aggregate_mir.h"
#include "../common/branch_reach.h"
#include "../common/decimal_mir.h"
#include "../common/dwarf.h"
#include "../common/ir_lower.h"
#include "../common/mir_cond.h"
#include "../common/mir_isel.h"
#include "../common/obj_format.h"
#include "../common/print_flags.h"
#include "../common/rotate_mask.h"
#include "../common/vector_isa.h"
#include "../common/wide_mir.h"
#include "../common/runtime_helpers.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Symbols as printed (a GNU name keeps its length, so the printers refuse a
 * longer one), and the printer's labels after a function's. */
enum { SYSTEMZ_SYMBOL_CAP = 512, SYSTEMZ_INTERNAL_LABEL_CAP = SYSTEMZ_SYMBOL_CAP + 64 };

/* D(X,B) displacements: RX/RS forms take an unsigned 12-bit one; with the
 * long-displacement facility their RXY/RSY forms (LY, STY, ...) take a
 * signed 20-bit one. */
enum { SYSTEMZ_SHORT_DISP_MAX = 4095, SYSTEMZ_LONG_DISP_MIN = -524288, SYSTEMZ_LONG_DISP_MAX = 524287 };

static inline bool systemz_short_displacement(int64_t disp)
{
    return disp >= 0 && disp <= SYSTEMZ_SHORT_DISP_MAX;
}

/* The value an immediate has as the operand of a 32-bit or `wide` 64-bit
 * operation: the 32-bit forms read its low word, sign-extended. */
static inline int64_t systemz_imm_in_width(int64_t value, bool wide)
{
    return wide ? value : (int64_t)(int32_t)value;
}

/* A signed halfword immediate (RI and SIL forms). */
static inline bool systemz_simm16(int64_t value)
{
    return anvil_mir_isel_fits_int16(value);
}

/* Whether a compare of 32-bit or `wide` 64-bit operands holds `value`, an
 * operand of that width, in the instruction: CHI/CGHI a signed halfword
 * (immediate-and-relative facility), and with the extended-immediate
 * facility CFI/CLFI any 32-bit value, CGFI/CLGFI a sign- or zero-extended
 * word.  A 32-bit compare without them reads any value from the literal
 * pool (C, CL). */
static inline bool systemz_compare_immediate(int64_t value, bool wide, bool is_unsigned, anvil_cpu_features_t features)
{
    if (!is_unsigned && (features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_simm16(value))
        return true;
    return (features & ANVIL_FEATURE_ZARCH_EIMM) && (!wide || (is_unsigned ? value >= 0 && value <= (int64_t)UINT32_MAX : anvil_mir_isel_fits_int32(value)));
}

static inline bool systemz_displacement_fits(int64_t disp, anvil_cpu_features_t features)
{
    return systemz_short_displacement(disp) ||
           ((features & ANVIL_FEATURE_ZARCH_LONGDISP) && disp >= SYSTEMZ_LONG_DISP_MIN && disp <= SYSTEMZ_LONG_DISP_MAX);
}

/* The widest general or floating register access (8 bytes); a wider one is
 * a vector register's (VL, VST: VRX), whose displacement is 12 bits
 * unsigned on every model. */
enum { SYSTEMZ_SCALAR_ACCESS_MAX = 8 };

static inline bool systemz_access_displacement_fits(int64_t disp, size_t access_bytes, anvil_cpu_features_t features)
{
    return access_bytes > SYSTEMZ_SCALAR_ACCESS_MAX ? systemz_short_displacement(disp) : systemz_displacement_fits(disp, features);
}

/* anvil_backend_ops_t.indexed_displacement: D(X,B) on the context's CPU
 * (the index unscaled), systemz_access_displacement_fits. */
bool anvil_systemz_indexed_displacement(anvil_backend_t *be, int64_t displacement, size_t access_bytes);
/* anvil_backend_ops_t.select_spreads_constant_adds: a select copies one arm
 * and loads the other on condition (LOCGR, or a branch around a copy),
 * and with the distinct-operands facility (z196) an add of a constant
 * writes another register in one instruction (AHIK, or ALHSIK where the
 * linkage does not keep the overflow mask off); without it a 32-bit add
 * needs a copy, and as the hook takes no width the 64-bit add's LA or LAY
 * (systemz_add_address) does not count. */
bool anvil_systemz_select_spreads_constant_adds(anvil_backend_t *be);
/* LOCR and LOCGR (load on condition, z196) select general registers;
 * before them a select copies one arm and branches around the other. */
static inline bool systemz_loads_on_condition(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_ZARCH_LOADSTORE) != 0;
}
/* anvil_backend_ops_t.select_branchless: integers where the CPU loads on
 * condition (systemz_loads_on_condition); FP values branch around a copy
 * (z14's WFMAXDB and WFMINDB bound the compared operands, never an arm
 * computed for the select). */
bool anvil_systemz_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query);
/* anvil_backend_ops_t.aggregate_register_parts: under the Linux linkage an
 * argument of 1, 2, 4 or 8 bytes travels in one register (an FPR for a
 * struct of one float or double); aggregates come back in memory, and MVS
 * passes every argument by an address. */
size_t anvil_systemz_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return,
                                              anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]);

/* The storage-and-immediate update of `bits` of storage at a base and
 * displacement `disp` (no index) by `op` with the constant `value`
 * (anvil_mir_fold_memory_updates): NI, OI and XI on a byte on every model
 * (NIY, OIY and XIY with a long displacement), and with the
 * general-instructions extension (z10) ALSI and ALGSI on a word and a
 * doubleword plus a signed byte (a subtract adds the negated constant).
 * The adds are logical, as the adds of registers (ALR, ALGR) are: never a
 * fixed-point overflow interruption, which ASI and AGSI may raise.  NULL
 * when none applies; *operand: the immediate as printed. */
static inline const char *systemz_storage_update(anvil_mir_opcode_t op, unsigned bits, int64_t value, int64_t disp, anvil_cpu_features_t features,
                                                 int64_t *operand)
{
    if (!systemz_displacement_fits(disp, features))
        return NULL;
    bool short_form = systemz_short_displacement(disp);
    if (bits == 8 && (op == ANVIL_MIR_OP_AND || op == ANVIL_MIR_OP_OR || op == ANVIL_MIR_OP_XOR)) {
        *operand = (uint8_t)value;
        return op == ANVIL_MIR_OP_AND ? (short_form ? "NI" : "NIY") : op == ANVIL_MIR_OP_OR ? (short_form ? "OI" : "OIY") : (short_form ? "XI" : "XIY");
    }
    int64_t addend = bits == 32 ? (int32_t)value : value;
    if ((bits != 32 && bits != 64) || (op != ANVIL_MIR_OP_ADD && op != ANVIL_MIR_OP_SUB) || !(features & ANVIL_FEATURE_ZARCH_GIE) || addend == INT64_MIN)
        return NULL;
    addend = op == ANVIL_MIR_OP_SUB ? -addend : addend;
    if (addend < INT8_MIN || addend > INT8_MAX)
        return NULL;
    *operand = addend;
    return bits == 32 ? "ALSI" : "ALGSI";
}

/* BRCT decrements and tests 32 bits (BRCTG 64): a narrower counter would
 * count modulo 2^32, not its own width. */
enum { SYSTEMZ_NARROWEST_COUNTER = 32 };
/* Every HLASM module equates R0-R15 and F0-F15 to the register numbers,
 * and V0-V31 (SYSTEMZ_VECTOR_REGS). */
enum { SYSTEMZ_HLASM_EQUATED_REGISTERS = 16 };

/* One statement's operand field at most (registers, a D(X,B), a label),
 * and its mnemonic. */
enum { SYSTEMZ_OPERAND_CAP = 2 * SYSTEMZ_INTERNAL_LABEL_CAP, SYSTEMZ_MNEMONIC_CAP = 8 };

/* Sixteen general and sixteen floating registers on every model with the
 * floating-point extension; the Linux linkage's fixed roles. */
enum {
    SYSTEMZ_LAST_REG = 15,
    SYSTEMZ_ELF_STACK_POINTER = 15,
    SYSTEMZ_ELF_RETURN_ADDRESS = 14,
    /* The MVS linkage's entry address, free at a branch: a far branch's
     * target on models without BRCL (doc/MAINFRAME.md).  The Linux form's
     * stack pointer: its descriptor requires IMMREL and z/Architecture mode, so its far
     * branches are BRCL (required_features). */
    SYSTEMZ_FAR_BRANCH_REG = 15,
    SYSTEMZ_ELF_LITERAL_BASE = 12,
    SYSTEMZ_ELF_FRAME_POINTER = 11,
    SYSTEMZ_ELF_ENTRY_POINTER = 13,
    /* The MVS linkage's frame base, its save area and its return address
     * (the save area's back pointer in a realigned frame's body). */
    SYSTEMZ_MVS_FRAME_BASE = 11,
    SYSTEMZ_MVS_SAVE_AREA = 13,
    SYSTEMZ_MVS_RETURN_ADDRESS = 14
};

/* The vector facility's (z13) 32 registers of 16 bytes: V0-V15 hold F0-F15
 * in their leftmost doublewords.  V0, which is F0, is the printer's vector
 * temporary as F0 is its FP one. */
enum { SYSTEMZ_VECTOR_REGS = 32, SYSTEMZ_VECTOR_BYTES = 16, SYSTEMZ_VECTOR_TEMP = 0, SYSTEMZ_FPR_BITS = 64 };

/* Under the Linux ELF ABI and the OS linkage a call clobbers F0-F7 (every
 * FPR of S/370 and S/370-XA, which have F0-F6 alone), and of the vector
 * registers V0-V7 and V16-V31; V8-V15 keep only their leftmost
 * doublewords, which are F8-F15. */
enum { SYSTEMZ_FIRST_KEPT_FPR = 8 };
#define SYSTEMZ_CALL_FPR_CLOBBERS ((UINT64_C(1) << SYSTEMZ_FIRST_KEPT_FPR) - 1)
#define SYSTEMZ_CALL_VECTOR_PARTIAL (((UINT64_C(1) << (SYSTEMZ_LAST_REG + 1)) - 1) & ~SYSTEMZ_CALL_FPR_CLOBBERS)
#define SYSTEMZ_CALL_VECTOR_CLOBBERS (((UINT64_C(1) << SYSTEMZ_VECTOR_REGS) - 1) & ~SYSTEMZ_CALL_VECTOR_PARTIAL)
/* A second vector temporary, from the pool (no FPR shares it), for the
 * instructions that declare it their scratch (systemz_vector_needs_scratch). */
enum { SYSTEMZ_VECTOR_SCRATCH = 29 };

/* Condition-code masks (BC's M1, a bit per code, 8 for code 0 to 1 for
 * code 3): equal or zero, low or minus, high or plus, the fourth (overflow;
 * ones under TM); any.  A mask's complement is SYSTEMZ_CC_ANY ^ mask. */
enum { SYSTEMZ_CC_ZERO = 8, SYSTEMZ_CC_LOW = 4, SYSTEMZ_CC_HIGH = 2, SYSTEMZ_CC_THREE = 1, SYSTEMZ_CC_ANY = 15 };

/* A literal pool starts on a doubleword (HLASM's LTORG).  BRCL (RIL) is
 * six bytes.  A relative branch (BRC, BRCT, CRJ...) reaches a signed
 * halfword count of halfwords: 65534 bytes forward. */
enum { SYSTEMZ_POOL_ALIGN = 8, SYSTEMZ_LONG_BRANCH_BYTES = 6, SYSTEMZ_RELATIVE_BRANCH_REACH = INT16_MAX * 2 };

/* A constant of a function's literal pool: an integer (F, FD, H), a bit
 * image (X), the address of a symbol of the module plus an addend (A, AD)
 * or of an external one (V, VD); `bytes` wide. */
typedef enum { SYSTEMZ_LITERAL_INTEGER, SYSTEMZ_LITERAL_BITS, SYSTEMZ_LITERAL_ADDRESS, SYSTEMZ_LITERAL_EXTERNAL } systemz_literal_kind_t;

typedef struct {
    systemz_literal_kind_t kind;
    unsigned bytes;
    int64_t value;      /* the integer, the bit image, or the address's addend */
    char *symbol;       /* ADDRESS and EXTERNAL: as the syntax spells it */
} systemz_literal_t;

typedef struct systemz_emit systemz_emit_t;

/* How one assembler spells the printer's statements: HLASM (columns, R<n>,
 * D(,B), `NAME#` local labels, `=F'1'` literals HLASM pools at LTORG) or
 * GNU as (tabs, %r<n>, D(B), `.L` local labels, a pool the printer lays
 * out).  Both pools group the literals by size, doublewords first, so one
 * size counts both (systemz_literal_pool_bytes). */
typedef struct systemz_syntax {
    const char *gpr_names[SYSTEMZ_LAST_REG + 1];
    const char *fpr_names[SYSTEMZ_LAST_REG + 1];
    const char *vr_names[SYSTEMZ_VECTOR_REGS];
    /* D(X,B) without an index: what stands for the index (HLASM's D(,B)). */
    const char *no_index;
    bool lowercase_mnemonics;
    /* BRCL's extended mnemonics: the conditional ones' prefix (a condition
     * suffix follows) and the unconditional one.  GNU as spells them JG<cond>
     * and JG; HLASM JL<cond> and JLU (its JLE is BRCL on equal, GNU as's
     * jle BRC on low or equal). */
    const char *long_branch_prefix;
    const char *long_branch;
    /* What starts the function's local labels (block labels, a sequence's
     * own, the pool), from its label as printed and its source name. */
    bool (*local_prefix)(char *dest, size_t len, const char *function_label, const char *source_name);
    /* Symbols of at most SYSTEMZ_SHORT_SYMBOL characters (Assembler XF):
     * a local label is then '#', the function's ordinal in its module and
     * the label's number in the function (systemz_local_label), not the
     * prefix and the label's text. */
    bool short_local_labels;
    void (*instruction)(anvil_strbuf_t *out, const char *mnemonic, const char *operands);
    /* A label at the next halfword; `remark` (or NULL) the text a short
     * local label stands for, printed beside it. */
    void (*label)(anvil_strbuf_t *out, const char *label, const char *remark);
    /* Literal `index` of the function's pool as an operand. */
    bool (*literal_operand)(const systemz_emit_t *emit, size_t index, char *dest, size_t len);
    /* Register `reg` holds the address `label` (HLASM's USING; nothing in
     * GNU as, whose operands name their base). */
    void (*base_register)(systemz_emit_t *emit, const char *label, int reg);
    /* A word holding the address of `label`, in the code. */
    void (*address_constant)(systemz_emit_t *emit, const char *label);
    /* Around a function: its directives and label before its prologue,
     * and after its code the literal pool (labelled `<prefix>LIT`) and the
     * string literals. */
    void (*function_begin)(systemz_emit_t *emit);
    void (*function_end)(systemz_emit_t *emit);
} systemz_syntax_t;

struct systemz_emit {
    anvil_ctx_t *ctx;   /* errors and allocations (NULL: plain allocations) */
    const systemz_syntax_t *syntax;
    const anvil_mainframe_target_desc_t *desc;
    const anvil_mir_func_t *mir;
    anvil_fp_format_t fp_format;
    anvil_cpu_features_t features;  /* of the CPU model being targeted */
    anvil_strbuf_t code;
    char func_label[SYSTEMZ_SYMBOL_CAP];
    char local_prefix[SYSTEMZ_INTERNAL_LABEL_CAP];
    /* The function's place among the module's (short local labels), and
     * the texts of its local labels in the order they were first named:
     * a label's number is its index. */
    unsigned ordinal;
    /* The function's module (NULL: a function alone), which tells a call
     * to one of its internal functions from one to an external symbol. */
    const anvil_module_t *module;
    char **local_labels;
    size_t num_local_labels, local_label_capacity;
    /* An open-addressing index of local_labels by text: each slot one plus
     * a label's index, or 0 (a power of two of slots, at most half used). */
    size_t *local_label_slots;
    size_t local_label_slot_count;
    /* The literal pool as the function reads it, and the last operand
     * systemz_literal spelled. */
    systemz_literal_t *literals;
    size_t num_literals, literal_capacity;
    char literal_text[SYSTEMZ_OPERAND_CAP];
    /* Bytes of the instructions printed (systemz_instruction_bytes). */
    size_t code_bytes;
    /* General registers the printer's sequences wrote as fixed temporaries
     * (systemz_temp, frame addresses, calls' links); the ones the prologue
     * saves and whether it sets the literal base, as the pass being printed
     * assumes (abi_ops->settle). */
    uint32_t clobbered_gprs;
    uint32_t saved_gprs;
    bool literal_base;
    /* Based branches through R15 from the pool (no relative branches, a
     * function past one base register's reach). */
    bool far_branches;
    /* Relative branches to blocks, each in its far form where its block
     * lies past its reach (systemz_site_begin). */
    anvil_branch_reach_t reach;

    int *frame_offsets;
    size_t num_frame_offsets;
    int *spill_offsets;
    int frame_size;
    /* The register frame offsets are based on (the ABI's prepare_frame):
     * the arena's frame base, or the stack pointer once the frame is
     * allocated. */
    int frame_reg;
    /* The alignment the prologue gives the frame beyond the stack's
     * (anvil_mir_frame_realignment; 0: none), and the register that keeps
     * the entry's stack pointer meanwhile (-1: none, the frame is reached
     * from the frame base). */
    uint32_t realign;
    int entry_reg;
    /* The frame doubleword an image between the general and floating
     * registers passes through where the CPU has no direct move, and the
     * HFP conversions without the HFP-extension facility (prepare_frame;
     * -1: none): MVS's floating temporary, a slot of its own under ELF. */
    int image_temp_offset;
    /* ELF: where the callee-saved FPRs the function writes are kept (a
     * frame offset, or in a realigned frame a negative one from the entry's
     * stack pointer, entry_reg; -1: none), and those registers. */
    int fpr_save_offset;
    uint16_t saved_fprs;
    int outgoing_values_offset;
    int outgoing_param_list_offset;
    int *call_arg_value_offsets;
    bool *call_arg_is_last;
    size_t *call_arg_counts;
    size_t max_call_args;
    unsigned label_counter;
    /* RET_VALUE_PART's vreg (the low word of a pair result), moved by RET. */
    anvil_mir_vreg_t ret_low_word;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout;   /* blocks printed, and where branches land */
    anvil_mir_block_t block;     /* being emitted (blocks print in order) */
    /* A compare whose condition code the BR_COND and SELECT instructions
     * after it read (anvil_mir_isel_flag_readers): the mask under which
     * its condition holds, until the reader at fused_last. */
    bool fused;
    unsigned fused_mask;
    size_t fused_last;
    /* With fused, a compare only the next BR_COND reads: the
     * compare-and-branch form (CRJ, CGIJ...), the compare its far form
     * prints before BRCL (CR, CGHI...), and the operands both take; NULL:
     * a compare set the code. */
    const char *fused_compare, *fused_far_compare;
    char fused_compare_operands[SYSTEMZ_OPERAND_CAP];
    anvil_print_flags_t flags;   /* what the condition code tells */
    anvil_dwarf_lines_t lines;   /* the line table's rows (GNU syntax; none for HLASM) */
    anvil_dwarf_mark_t debug_mark; /* the module's debug unit before the function's first printing */
    /* anvil_mir_counter_loops roles: counters for BRCT/BRCTG, and the
     * counter register of the branch being printed and its test's opcode
     * (anvil_mir_counter_targets). */
    uint8_t *counter_roles;
    const char *counter_branch;
    anvil_mir_vreg_t counter_vreg;
    anvil_mir_opcode_t counter_test;
    /* A shift or mask folded into the one reading it, which prints both
     * as one RISBG of `rotate_source`. */
    size_t rotate_target, rotate_skip;  /* rotate_skip: a zero extension between */
    /* An extension its load already did (SIZE_MAX: none). */
    size_t extension_skip;
    /* A load read by the operation at load_target as its storage operand
     * (`AL R2,8(,R3)`, `C R2,8(,R3)`): the operation's other operand, the
     * compare's side of the load (load_is_lhs) and the address, long when
     * it needs a 20-bit displacement. */
    size_t load_target;
    anvil_mir_vreg_t load_other;
    /* A word, zero-extended or with widen_sign sign-extended, the add or
     * subtract at widen_target adds (subtracts) from its 32-bit register
     * (ALGFR, SLGFR, AGFR, SGFR) to widen_other: the extension prints
     * nothing (SIZE_MAX: none). */
    size_t widen_target;
    anvil_mir_vreg_t widen_other, widen_source;
    bool widen_sign;
    /* Carry chains and steps (anvil_mir_isel_carry_next): the condition
     * code of a logical add, subtract or compare holds the carry (a
     * subtract's: no borrow), which ALCR or SLBR at the step reads. */
    anvil_mir_isel_carry_state_t carry;
    bool load_is_lhs;
    bool load_long;
    char load_address[SYSTEMZ_OPERAND_CAP];
    /* The load at load_target compared with a constant in a
     * storage-immediate form (`CLI 0(R2),97`): its mnemonic (NULL: a
     * register compare) and immediate. */
    const char *load_compare_op;
    int64_t load_compare_immediate;
    /* x & c read only by `== 0` / `!= 0` feeding the branch: TMLL/TMLH,
     * the compare at tm_at prints nothing (SIZE_MAX: none). */
    size_t tm_at;
    /* An FP compare the select after it reads as a bound
     * (systemz_fp_bound): the compare prints nothing (SIZE_MAX: none). */
    size_t fp_bound_at;
    anvil_mir_fp_select_t fp_bound;
    anvil_mir_vreg_t rotate_source;
    anvil_rotate_mask_t rotate;
    /* A bit-field insert printed at its OR (insert.insert; SIZE_MAX: none
     * pending), its other members printing nothing. */
    anvil_bitfield_insert_t insert;
    /* A complement folded into the logic operation reading it (NCRK, OCRK,
     * NXRK), or a logic operation into its complement (NNRK, NORK, NXRK):
     * the one printing both (SIZE_MAX: none), its form and operands. */
    size_t complement_at;
    int complement_form;
    anvil_mir_vreg_t complement_operands[2];
    /* A 64-bit product of a sign-extended word (anvil_mir_isel_widening_multiply):
     * MSGFR at widening_at (SIZE_MAX: none) of the other factor and the
     * word, the extension printing nothing. */
    size_t widening_at;
    anvil_mir_vreg_t widening_factor, widening_word;
};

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
    SYSTEMZ_ADD_LOGICAL_IMMEDIATE_DISTINCT,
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
    SYSTEMZ_LOAD,
    SYSTEMZ_XOR_STORAGE,
    SYSTEMZ_OR_STORAGE,
    SYSTEMZ_ADD_STORAGE,
    SYSTEMZ_SUB_STORAGE,
    SYSTEMZ_AND_STORAGE,
    SYSTEMZ_COMPARE_STORAGE,
    SYSTEMZ_COMPARE_LOGICAL_STORAGE,
    SYSTEMZ_FORM_COUNT
} systemz_form_t;

/* A form's mnemonic on a word or (`wide`) a doubleword, and on the
 * variant's whole general register (asm/hlasm.c). */
const char *systemz_form(systemz_form_t form, bool wide);
const char *systemz_register_form(const systemz_emit_t *emit, systemz_form_t form);

/* Lowering state: the shared IR-to-MIR state, the target, and what the
 * linkage keeps between a function's parameters and its returns. */
typedef struct {
    anvil_ir_lower_t base;
    const anvil_mainframe_target_desc_t *desc;

    /* The hidden SRET argument, returned when the ABI says so. */
    anvil_mir_vreg_t sret_pointer;
    /* MVS variadic functions: the first unnamed parameter-list entry. */
    anvil_mir_vreg_t va_base;
    /* ELF variadic functions: the argument registers and stack bytes the
     * named parameters take. */
    unsigned named_gprs, named_fprs;
    int64_t named_stack;
} systemz_lower_t;

/* A save area's words: the back and forward chains, R14's and R0's slots,
 * the frame word that holds the next available byte (NAB, -1: none) and
 * whether it is the 64-bit F4SA (C'F4SA' at byte 4). */
typedef struct {
    int back, forward, r14, r0, nab;
    bool format_4;
} systemz_save_area_t;

/* The standard 72-byte save area of 24- and 31-bit code (the back chain at
 * 4, the forward chain at 8, R14-R12 from 12), with its NAB word. */
#define SYSTEMZ_SAVE_AREA_72(nab) {4, 8, 12, 20, (nab), false}

/* A linkage convention: how arguments, results and frames travel, in the
 * lowering (IR to MIR) and in the printer.  MVS passes an address list in
 * R1 (parameter_list) through ANVIL's caller-owned arena; the Linux s390x
 * ELF ABI passes values in R2-R6 and F0-F6 and on the stack. */
typedef struct anvil_systemz_abi_ops {
    const char *name;
    anvil_abi_t abi;
    anvil_cc_t cc;
    /* A second convention the linkage's functions and calls may take (DEFAULT:
     * none): the OS linkage's list of argument addresses (abi/mvs_os.c). */
    anvil_cc_t reference_cc;
    /* The alignment of an outgoing argument's offset (mir_legal's
     * stack_arg_align: 0 the value's size, 1 any). */
    unsigned stack_arg_align;
    /* Arguments are entries of an address list (CALL_STACK_ARG numbers the
     * entry; a call's entries form one bundle before it); otherwise
     * CALL_STACK_ARG's immediate is a byte offset in the outgoing area. */
    bool parameter_list;
    /* Whether a spilled incoming stack argument reloads from its own place
     * (no: an MVS parameter list is read through R1, which a call
     * replaces). */
    bool incoming_args_reloadable;
    /* The register that bases the frame when a dynamic allocation moves
     * the stack pointer, kept out of such a function's allocation pool (-1:
     * the frame never moves). */
    int dynamic_frame_reg;
    /* The register that keeps the entry's stack pointer in a frame the
     * prologue realigns, kept out of such a function's allocation pool (-1:
     * the linkage reaches its caller's storage otherwise). */
    int realign_entry_reg;
    /* Facilities the linkage's code assumes of every CPU (the Linux form
     * bases nothing in R15, the stack pointer, so it needs the relative
     * branches and LARL of the immediate-and-relative facility). */
    anvil_cpu_features_t required_features;
    /* Registers every call may change (bit per register number), and the
     * vector registers a call keeps only in their leftmost doubleword (the
     * FPR they hold; a vector in one does not survive a call). */
    uint64_t call_gpr_clobbers;
    uint64_t call_fpr_clobbers;
    uint64_t call_vector_clobbers;
    uint64_t call_vector_partial;
    /* The prologue saves every general register whatever the function
     * writes (MVS: STM R14,R12 into the caller's save area). */
    bool saves_every_gpr;
    /* The PSW's fixed-point-overflow mask is off in every function (the
     * s390x ELF ABI: the program mask is zero on entry and exit), so the
     * arithmetic forms (AHI, LCR) may wrap; without it the printer adds
     * and negates with the logical forms, which never interrupt. */
    bool overflow_masked;
    /* Aggregates.  A BYVAL argument's parameter-list slot holds the address
     * of a copy the caller makes for that call (and the callee may modify);
     * an SRET result is written through the hidden first argument, which
     * the callee also returns in the result GPR when sret_returns_address. */
    bool sret_returns_address;
    /* R15 holds a return code its caller may test: an integer result
     * extended to a register, zero from a function with no result. */
    bool defined_return_code;
    /* The save area the MVS linkages' prologues fill and their returns
     * read (NULL: none, the Linux form). */
    const systemz_save_area_t *save_area;
    /* 64-bit integers where GPRs hold 32 bits: an argument takes two
     * consecutive parameter-list entries (high word first, the words
     * contiguous in the value area); a result returns its high word in the
     * result GPR and its low word in pair_low_gpr (-1: no word pairs). */
    int pair_low_gpr;
    /* A call whose result the function returns may release the frame and
     * jump to the callee (doc/BACKENDS.md, "Sibling Calls").  None under
     * the MVS linkage: the parameter list R1 addresses lies in the caller's
     * storage, and a callee reusing the caller's save area (R13) would
     * overwrite the registers the caller's own caller left there. */
    bool sibling_calls;
    /* A block memory operation may call the routine the module registers
     * (anvil_mem_default_lowering): the linkage's programs are linked with
     * a C library.  Otherwise every operation is performed inline. */
    bool mem_routines;
    bool (*lower_params)(systemz_lower_t *lower);
    bool (*lower_call)(systemz_lower_t *lower, anvil_instr_t *instr);
    bool (*lower_return)(systemz_lower_t *lower, anvil_value_t *value);
    bool (*lower_va_start)(systemz_lower_t *lower, anvil_instr_t *instr);
    /* Frame offsets of the slots and spills, the frame's size and base,
     * and what the prologue first assumes it saves. */
    bool (*prepare_frame)(systemz_emit_t *emit);
    /* After a pass printed the function: true when its prologue saved what
     * the code used; otherwise the assumptions grow for another pass (NULL:
     * the prologue saves the same whatever the code). */
    bool (*settle)(systemz_emit_t *emit);
    void (*emit_prologue)(systemz_emit_t *emit);
    void (*emit_epilogue)(systemz_emit_t *emit);
    void (*emit_incoming_arg)(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
    void (*emit_call_stack_arg)(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
    void (*emit_call)(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
    void (*emit_dynamic_alloca)(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count);
    /* STACK_SAVE (extent: its result) and STACK_RESTORE (extent: its use). */
    void (*emit_stack_extent)(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent);
    void (*emit_va_start)(systemz_emit_t *emit, anvil_mir_instr_info_t instr);
    anvil_value_t *(*build_va_arg)(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
    anvil_value_t *(*build_va_copy)(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
    bool (*build_va_copy_into)(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
    /* The run-time library's helper names. */
    const anvil_runtime_helpers_t *runtime_helpers;
    /* External names spelled as GCCMVS, PDPCLIB and Metal C (NOLONGNAME)
     * spell them, on every form: '_' as '@', a renamed name marked by '$'.
     * Otherwise HLASM's spelling: '_' kept, a renamed name marked by '@'
     * (Assembler XF, which has no '_', always takes GCCMVS's). */
    bool gccmvs_names;
} systemz_abi_ops_t;

typedef struct anvil_systemz_asm_ops {
    const char *name;
    anvil_syntax_t syntax;
    const systemz_syntax_t *spelling;
    bool (*emit_globals)(const anvil_mainframe_target_desc_t *desc, anvil_strbuf_t *out, anvil_module_t *mod, anvil_fp_format_t fp_format,
                         size_t pointer_size);
    /* Once per module, before the functions: section, addressing modes,
     * register equates and symbol bindings, and the debug unit (dwarf.h;
     * none for HLASM, doc/REVIEW.md R142); after the data, the unit's
     * sections and the module's end.  Code generation abandons the unit
     * on an error between them; false (the module's context holding the
     * reason) when the module's symbols cannot be spelled apart. */
    bool (*emit_module_begin)(anvil_strbuf_t *out, anvil_module_t *mod, const anvil_mainframe_target_desc_t *desc, anvil_dwarf_unit_t *unit);
    void (*emit_module_end)(anvil_strbuf_t *out, anvil_dwarf_unit_t *unit);
    /* The spelling of a source symbol in this syntax, under the linkage's
     * names (gccmvs: systemz_abi_ops_t's gccmvs_names); false when it does
     * not fit in max_len bytes (the spelling is then cut). */
    bool (*symbol_name)(char *dest, size_t max_len, const char *src, bool gccmvs);
    /* ENTRY or EXTRN of a source symbol, with what the binder needs to
     * resolve it by its source spelling (NULL: GNU's bindings). */
    void (*emit_external)(anvil_strbuf_t *out, const char *directive, const char *src, bool gccmvs);
    /* The object format a GNU syntax writes (NULL: HLASM's object deck,
     * whose data directives align to SYSTEMZ_HLASM_MAX_DATA_ALIGN). */
    const anvil_obj_format_t *format;
} systemz_asm_ops_t;

/* The MVS arena linkage's conventions, shared by its 31- and 64-bit forms:
 * the callee restores every GPR (STM/LM) but no FPR and no vector
 * register. */
#define SYSTEMZ_MVS_LINKAGE                                                  \
    .cc = ANVIL_CC_MVS,                                                      \
    .parameter_list = true,                                                  \
    .stack_arg_align = 1,                                                    \
    .dynamic_frame_reg = -1,                                                 \
    .realign_entry_reg = -1,                                                 \
    .call_fpr_clobbers = UINT64_C(0xffff),                                   \
    .saves_every_gpr = true,                                                 \
    .call_vector_clobbers = (UINT64_C(1) << SYSTEMZ_VECTOR_REGS) - 1,        \
    .sret_returns_address = true,                                            \
    .sibling_calls = false,                                                  \
    .lower_params = systemz_mvs_lower_params,                                \
    .lower_call = systemz_mvs_lower_call,                                    \
    .lower_return = systemz_mvs_lower_return,                                \
    .lower_va_start = systemz_mvs_lower_va_start,                            \
    .prepare_frame = systemz_mvs_prepare_frame,                              \
    .emit_incoming_arg = systemz_mvs_emit_incoming_arg,                      \
    .emit_call_stack_arg = systemz_mvs_emit_call_stack_arg,                  \
    .emit_call = systemz_mvs_emit_call,                                      \
    .emit_dynamic_alloca = systemz_mvs_emit_dynamic_alloca,                  \
    .emit_stack_extent = systemz_mvs_emit_stack_extent,                      \
    .build_va_arg = systemz_mvs_build_va_arg,                                \
    .build_va_copy = systemz_mvs_build_va_copy,                              \
    .build_va_copy_into = systemz_mvs_build_va_copy_into,                    \
    .runtime_helpers = &anvil_libgcc_helpers

extern const systemz_abi_ops_t systemz_mvs_arena_31_abi_ops;
extern const systemz_abi_ops_t systemz_mvs_arena_64_abi_ops;
extern const systemz_abi_ops_t systemz_elf64_abi_ops;
extern const systemz_abi_ops_t systemz_mvs_os_31_abi_ops;
extern const systemz_abi_ops_t systemz_mvs_os_64_abi_ops;
extern const systemz_asm_ops_t systemz_hlasm_ops;
extern const systemz_asm_ops_t systemz_xf_ops;
extern const systemz_asm_ops_t systemz_gas_ops;
extern const systemz_syntax_t systemz_hlasm_syntax;
extern const systemz_syntax_t systemz_xf_syntax;
extern const systemz_syntax_t systemz_gas_syntax;

/* The GPR pool, R2 to R11: the OS linkage allocates all of it (R13 bases
 * its frame), the arena all but R11, its frame register. */
extern const int systemz_alloc_gprs[10];
#define SYSTEMZ_OS_ALLOC_GPRS (sizeof(systemz_alloc_gprs) / sizeof(systemz_alloc_gprs[0]))
#define SYSTEMZ_ARENA_ALLOC_GPRS (SYSTEMZ_OS_ALLOC_GPRS - 1)
extern const int systemz_scratch_gprs[3];
extern const int systemz_s370_fprs[3];
extern const int systemz_s370_scratch_fprs[2];
extern const int systemz_s390_fprs[15];
extern const int systemz_s390_scratch_fprs[2];
/* The vector facility's allocation and spill scratch pools, and the vector
 * registers that are FPRs too (systemz_target.c). */
enum { SYSTEMZ_NUM_ALLOC_VECTOR_REGS = 27, SYSTEMZ_NUM_SCRATCH_VECTOR_REGS = 2, SYSTEMZ_NUM_VECTOR_FPRS = 13 };
extern const int systemz_vector_regs[SYSTEMZ_NUM_ALLOC_VECTOR_REGS];
extern const int systemz_scratch_vector_regs[SYSTEMZ_NUM_SCRATCH_VECTOR_REGS];
extern const anvil_regalloc_alias_t systemz_vector_fprs[SYSTEMZ_NUM_VECTOR_FPRS];
/* R12 setup for the function entry (R15 = entry point) and the label of
 * its literal pool (emitted at the function's end). */
void systemz_emit_establish_base(systemz_emit_t *emit);

/* Lowering pieces every linkage uses (systemz_lower.c), and the MVS
 * linkage's own. */
bool systemz_type_is_fp(anvil_type_t *type);
bool systemz_type_is_signed(anvil_type_t *type);
anvil_mir_reg_class_t systemz_reg_class_for_type(anvil_type_t *type);
uint16_t systemz_bits_for_type(const anvil_mainframe_target_desc_t *desc, anvil_type_t *type);
anvil_mir_vreg_t systemz_add_vreg_for_type(systemz_lower_t *lower, anvil_type_t *type);
bool systemz_set_call_clobbers(systemz_lower_t *lower);
/* Whether the linkage's functions and calls may be of convention `cc`: its
 * own, or its by-reference one. */
bool systemz_abi_takes_cc(const struct anvil_systemz_abi_ops *abi, anvil_cc_t cc);
/* 64-bit integers where GPRs hold 32 bits: word pairs (common/wide_mir). */
bool systemz_needs_pair(const systemz_lower_t *lower, anvil_type_t *type);
bool systemz_type_is_u64(anvil_type_t *type);
/* General register `reg` as it is on entry (R1's list, R0's result
 * storage), copied to an ordinary register. */
anvil_mir_vreg_t systemz_entry_register(systemz_lower_t *lower, int reg);
/* base + offset, an address, in a new register. */
anvil_mir_vreg_t systemz_offset_address(systemz_lower_t *lower, anvil_mir_vreg_t base, int64_t offset);
/* An integer value of `type` extended to a general register's width,
 * signed as its type (an i1 zero-extended). */
anvil_mir_vreg_t systemz_widen_to_register(systemz_lower_t *lower, anvil_mir_vreg_t value, anvil_type_t *type);
/* The CALL of `instr` (its arguments placed), `callee` its target register
 * or ANVIL_MIR_NO_VREG for a direct call, `hidden` a register argument
 * besides the list (or ANVIL_MIR_NO_VREG), and its result. */
bool systemz_lower_call_result(systemz_lower_t *lower, anvil_instr_t *instr, anvil_mir_vreg_t callee, anvil_mir_vreg_t hidden);
bool systemz_mvs_lower_params(systemz_lower_t *lower);
bool systemz_mvs_lower_call(systemz_lower_t *lower, anvil_instr_t *instr);
bool systemz_mvs_lower_return(systemz_lower_t *lower, anvil_value_t *value);
bool systemz_mvs_lower_va_start(systemz_lower_t *lower, anvil_instr_t *instr);

/* Printer pieces (asm/hlasm.c) the linkages use, and the MVS linkage's
 * own statements. */
const char *systemz_vreg_reg_name(systemz_emit_t *emit, anvil_mir_vreg_t vreg);
const char *systemz_load_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp);
const char *systemz_store_op(systemz_emit_t *emit, uint16_t size_bits, anvil_mir_reg_class_t reg_class, bool long_disp);
void systemz_emit_narrow_load_prefix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst);
void systemz_emit_narrow_load_suffix(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst);
/* The load of `def` from `address` where it needs no prefix: one load
 * extending a narrow value (LLGC, LGH...), or a byte inserted through R1
 * where the destination is the address's register (`overlaps`); false,
 * nothing printed, otherwise. */
bool systemz_emit_narrow_load(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t def, const char *address, bool overlaps,
                              bool long_displacement);
/* A narrow atomic result `dst`, extended by its signedness through its
 * low word, extended through the whole register where a narrow load of it
 * would be (systemz_extend_form then extends it no further). */
void systemz_emit_narrow_result_extension(systemz_emit_t *emit, const anvil_mir_vreg_info_t *info, anvil_mir_vreg_t dst);
/* Register `reg` holding a `bits`-wide integer extended by its signedness
 * through the whole register. */
void systemz_emit_integer_normalize(systemz_emit_t *emit, const char *reg, uint16_t bits, bool is_signed);
/* Frame byte `offset` as a storage operand: a displacement from the frame
 * base when it fits, otherwise based on emitter temporary `temp` (its
 * address from systemz_emit_frame_address); systemz_base_operand the same
 * from register `base`. */
const char *systemz_frame_operand(systemz_emit_t *emit, int offset, int temp, char *buf, size_t len);
const char *systemz_base_operand(systemz_emit_t *emit, int base, int offset, int temp, char *buf, size_t len);
bool systemz_emit_symbol_name(const systemz_emit_t *emit, char *dest, size_t max_len, const char *src);
/* GPR `reg` times elem_size, in place.  On the 31-bit forms M multiplies
 * the odd register of an even/odd pair, named by the even one, and writes
 * the product's high word there: `reg` must be odd (an even one fails the
 * emission) and reg - 1 is clobbered. */
void systemz_emit_scaled_count(systemz_emit_t *emit, int reg, long long elem_size);
/* `reg` (an address or a byte count, whose sum with align_mask cannot
 * overflow) rounded up to a multiple of align_mask + 1, in place: a power
 * of two of at most 4 KB, as LA's displacement reaches.  The add is LA,
 * which never interrupts, on the 31-bit forms and where the linkage leaves
 * the fixed-point overflow unmasked (`reg` then is not R0, which LA reads
 * as no base), else AGHI; NILL or a shift pair (no literal) clears the
 * low bits. */
void systemz_emit_round_up(systemz_emit_t *emit, const char *reg, unsigned align_mask);
void systemz_emit_align_down(systemz_emit_t *emit, const char *reg, unsigned align_mask);
bool systemz_mvs_prepare_frame(systemz_emit_t *emit);
void systemz_mvs_emit_incoming_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
void systemz_mvs_emit_call_stack_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
void systemz_mvs_emit_call(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
void systemz_mvs_emit_dynamic_alloca(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count);
void systemz_mvs_emit_stack_extent(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent);
/* R11 <- the arena frame's base (systemz_mvs_prepare_frame): R13, rounded up
 * to the frame's alignment where it realigns. */
void systemz_mvs_emit_frame_base(systemz_emit_t *emit);
/* The register that holds the frame's save area: R11, or in a realigned
 * frame R14, loaded from the back chain of the next save area R13. */
int systemz_mvs_save_area(systemz_emit_t *emit);
/* The end-of-list bit of a 24- and 31-bit parameter list's last entry;
 * shifted right by 16, the high-order bit of a high halfword (NIHH, OIHH
 * on a doubleword entry). */
#define SYSTEMZ_LIST_END UINT32_C(0x80000000)
/* The return of the MVS linkages through the linkage's save area: R13
 * from the frame's back chain, then from the caller's save area R14 and R0
 * (R1 past a pair result's low word) to R12; BR R14. */
void systemz_mvs_emit_return(systemz_emit_t *emit);
/* The FPRs of emit->saved_fprs stored (`op` STD) or reloaded (LD) at
 * emit->fpr_save_offset from the frame's base, or in a realigned frame
 * from the entry register (entry_reg), general register `temp` basing an
 * offset beyond a displacement; with `cfa` (non-zero, the canonical frame
 * address's offset from that register), the stores' call-frame records. */
void systemz_emit_saved_fprs(systemz_emit_t *emit, const char *op, int temp, int cfa);
/* The FPRs the function writes that survive calls (emit->saved_fprs), laid
 * out from frame byte *end, aligned to their size, *end moved past them;
 * in a realigned frame below the entry register instead. */
bool systemz_layout_saved_fprs(systemz_emit_t *emit, int *end);
/* Links save area `area` after `frame`'s (register numbers) in the
 * linkage's save-area layout: `frame`'s forward chain names `area`, and
 * with `back`, `area`'s back chain names `frame`. */
void systemz_mvs_emit_chain(systemz_emit_t *emit, int frame, int area, bool back);

/* Statements in the function's syntax (asm/statement.c).  systemz_op prints
 * one instruction, its operands as `format` spells them (NULL: none), and
 * counts its bytes; systemz_label places a label; systemz_branch branches
 * under a condition-code mask (15: always) to a label, relative with the
 * immediate-and-relative facility, else based (through R15 from the pool
 * for a function past one base register's reach); systemz_far_branch
 * branches as far as any address: BRCL on z/Architecture, else through R15
 * from the pool; systemz_vop is systemz_op with its arguments in a va_list. */
void systemz_op(systemz_emit_t *emit, const char *mnemonic, const char *format, ...) ANVIL_PRINTF_LIKE(3, 4);
void systemz_vop(systemz_emit_t *emit, const char *mnemonic, const char *format, va_list args) ANVIL_PRINTF_LIKE(3, 0);
void systemz_label(systemz_emit_t *emit, const char *label);
void systemz_branch(systemz_emit_t *emit, unsigned mask, const char *label);
void systemz_far_branch(systemz_emit_t *emit, unsigned mask, const char *label);
/* A relative branch to a block, relaxed alone (anvil_branch_reach): the
 * caller prints its near form after systemz_site_begin, its far form after
 * systemz_site_far (systemz_far_branch, for a compare and branch the
 * compare before it), and systemz_site_end records the far form, which
 * replaces the near one where `target`'s label lies past its reach. */
typedef struct {
    size_t at, bytes, near_bytes, literals;
    anvil_strbuf_t code;
} systemz_site_t;
void systemz_site_begin(systemz_emit_t *emit, systemz_site_t *site);
void systemz_site_far(systemz_emit_t *emit, systemz_site_t *site);
void systemz_site_end(systemz_emit_t *emit, systemz_site_t *site, anvil_mir_block_t target);
/* An instruction whose last operand is a label (compare and branch, branch
 * on count), `format` spelling the operands before it. */
void systemz_op_to_label(systemz_emit_t *emit, const char *mnemonic, const char *label, const char *format, ...) ANVIL_PRINTF_LIKE(4, 5);
/* Forgets the function's short local labels. */
void systemz_local_labels_clear(systemz_emit_t *emit);
/* Ends the HLASM statement begun at `start` of `out` with `remark` (or
 * NULL) in the remarks field. */
void systemz_hlasm_remark(anvil_strbuf_t *out, size_t start, const char *remark);
/* The text short local label `label` stands for (NULL: none). */
const char *systemz_local_label_text(const systemz_emit_t *emit, const char *label);
/* A label of the function's own: its local prefix, then `format` (under
 * short_local_labels, the short name standing for that text). */
void systemz_local_label(systemz_emit_t *emit, char *dest, size_t len, const char *format, ...) ANVIL_PRINTF_LIKE(4, 5);
/* The extended mnemonics' condition (E, NE, L...) of a condition-code
 * mask, or NULL. */
const char *systemz_condition_suffix(unsigned mask);
/* A word of the code holding the address of `label`. */
void systemz_address_word(systemz_emit_t *emit, const char *label);
/* A call-frame directive (`.cfi_` and `format`) where the syntax's object
 * format records them. */
void systemz_cfi(systemz_emit_t *emit, const char *format, ...) ANVIL_PRINTF_LIKE(2, 3);
/* Register names; systemz_temp names a fixed temporary the sequence writes
 * (clobbered_gprs). */
const char *systemz_gpr(const systemz_emit_t *emit, int reg);
const char *systemz_fpr(const systemz_emit_t *emit, int reg);
const char *systemz_vr(const systemz_emit_t *emit, int reg);
const char *systemz_temp(systemz_emit_t *emit, int reg);
const char *systemz_no_index(const systemz_emit_t *emit);
/* z/Architecture's own instructions (LARL, BRCL, RLL, MLR...): a 64-bit
 * target in z/Architecture mode (ANVIL_FEATURE_ZARCH_64BIT,
 * systemz_features_suffice). */
bool systemz_zarch_mode(const systemz_emit_t *emit);
/* A far branch is BRCL, which reaches 4 GB (relative branches and
 * z/Architecture's own instructions); otherwise it goes through R15, loaded
 * from an address constant in the pool. */
bool systemz_far_branch_long(const systemz_emit_t *emit);
/* Whether CPU features run the target: its linkage's facilities, and
 * z/Architecture's own instructions on a 64-bit target. */
bool systemz_features_suffice(const anvil_mainframe_target_desc_t *desc, anvil_cpu_features_t features);
/* A literal of the pool as an operand (valid until the next call). */
const char *systemz_literal(systemz_emit_t *emit, systemz_literal_kind_t kind, unsigned bytes, int64_t value, const char *symbol);
void systemz_literals_clear(systemz_emit_t *emit);
/* The pool's bytes, each literal once, grouped by size. */
size_t systemz_literal_pool_bytes(const systemz_emit_t *emit);
/* Bytes of an instruction by its mnemonic (2, 4 or 6). */
size_t systemz_instruction_bytes(const char *mnemonic);
/* The literal's operand as HLASM writes it (=F'1', =X'..', =A(X+4)). */
bool systemz_hlasm_literal_text(const systemz_literal_t *literal, char *dest, size_t len);
/* The pool's literals by size, doublewords first, as both syntaxes lay
 * them out: `order` receives the indexes. */
void systemz_literal_order(const systemz_emit_t *emit, size_t *order);

/* Variadic support: the linkage's (the MVS parameter list as a cursor). */
anvil_value_t *systemz_mvs_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
anvil_value_t *systemz_mvs_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool systemz_mvs_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);
anvil_value_t *anvil_systemz_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name);
anvil_value_t *anvil_systemz_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name);
bool anvil_systemz_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor);

/* The backend vtable entries every variant shares: each finds its target
 * descriptor through the vtable's architecture. */
anvil_error_t anvil_systemz_backend_init(anvil_backend_t *be, anvil_ctx_t *ctx);
void anvil_systemz_backend_cleanup(anvil_backend_t *be);
void anvil_systemz_backend_reset(anvil_backend_t *be);
anvil_error_t anvil_systemz_backend_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len);
anvil_error_t anvil_systemz_backend_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len);
bool anvil_systemz_backend_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned);
bool anvil_systemz_backend_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits);
/* Whether the add, sub, mul, and, or or xor `op` on 32-bit or `wide`
 * 64-bit operands takes `value`, an operand of that width, without
 * building it in a register: in the instruction, or for a 32-bit logical
 * operation from the literal pool. */
bool systemz_operation_immediate(anvil_op_t op, int64_t value, bool wide, anvil_cpu_features_t features, bool has_64bit_gprs);
bool anvil_systemz_backend_sibling_calls(anvil_backend_t *be);
anvil_mem_lowering_t anvil_systemz_backend_mem_lowering(anvil_backend_t *be, const anvil_mem_request_t *request);
size_t anvil_systemz_backend_max_stack_alignment(anvil_backend_t *be);
bool anvil_systemz_backend_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type);
size_t anvil_systemz_backend_max_global_alignment(anvil_backend_t *be);
/* The widest vector the variant's table covers with the context's CPU: 16
 * bytes with the vector facility (z13), else none. */
size_t anvil_systemz_backend_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);
anvil_syntax_t anvil_systemz_backend_abi_syntax(anvil_backend_t *be, anvil_abi_t abi);

/* HLASM aligns data to a doubleword at most (DS 0D; a control section
 * starts on one). */
#define SYSTEMZ_HLASM_MAX_DATA_ALIGN 8

/* The Linux s390x register save area at the bottom of every frame that
 * calls (abi/elf64.c). */
#define SYSTEMZ_ELF_SAVE_AREA 160

/* The OS linkage's frame (abi/mvs_os.c): under 24 and 31 bits the 72-byte
 * save area, a reserved word, the NAB word at 76 and the 8-byte image
 * temporary at 80, the outgoing values from 88 (GCCMVS's layout); under 64
 * bits the 144-byte F4SA (its forward chain the NAB), the image temporary
 * at 144 and the outgoing values from 152.  The arena's save areas have
 * the same sizes (its 64-bit one the 72-byte area's words as doublewords),
 * then 16 bytes of image temporary before its local area. */
enum {
    SYSTEMZ_SAVE_AREA_BYTES = 72,
    SYSTEMZ_F4SA_BYTES = 144,
    SYSTEMZ_ARENA_TEMP_BYTES = 16,
    SYSTEMZ_ARENA_LOCAL_AREA_31 = SYSTEMZ_SAVE_AREA_BYTES + SYSTEMZ_ARENA_TEMP_BYTES,
    SYSTEMZ_ARENA_LOCAL_AREA_64 = SYSTEMZ_F4SA_BYTES + SYSTEMZ_ARENA_TEMP_BYTES,
    SYSTEMZ_F4SA_BACK_CHAIN = 128,
    SYSTEMZ_OS_NAB_64 = SYSTEMZ_F4SA_BACK_CHAIN + 8,
    SYSTEMZ_OS_NAB_31 = SYSTEMZ_SAVE_AREA_BYTES + 4,
    SYSTEMZ_OS_FP_TEMP_31 = SYSTEMZ_SAVE_AREA_BYTES + 8,
    SYSTEMZ_OS_LOCAL_AREA_31 = SYSTEMZ_OS_FP_TEMP_31 + 8,
    SYSTEMZ_OS_FP_TEMP_64 = SYSTEMZ_F4SA_BYTES,
    SYSTEMZ_OS_LOCAL_AREA_64 = SYSTEMZ_OS_FP_TEMP_64 + 8
};

#define ANVIL_SYSTEMZ_BACKEND_OPS                                                  \
    .init = anvil_systemz_backend_init,                                            \
    .cleanup = anvil_systemz_backend_cleanup,                                      \
    .reset = anvil_systemz_backend_reset,                                          \
    .codegen_module = anvil_systemz_backend_codegen_module,                        \
    .codegen_func = anvil_systemz_backend_codegen_func,                            \
    .get_arch_info = anvil_backend_arch_info,                                      \
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET),    \
    .build_va_arg = anvil_systemz_build_va_arg,                                    \
    .build_va_copy = anvil_systemz_build_va_copy,                                  \
    .build_va_copy_into = anvil_systemz_build_va_copy_into,                        \
    .indexed_displacement = anvil_systemz_indexed_displacement,                    \
    .select_spreads_constant_adds = anvil_systemz_select_spreads_constant_adds,   \
    .select_branchless = anvil_systemz_select_branchless,                          \
    .aggregate_register_parts = anvil_systemz_aggregate_register_parts,            \
    .compare_immediate = anvil_systemz_backend_compare_immediate,                  \
    .operation_immediate = anvil_systemz_backend_operation_immediate,              \
    .sibling_calls = anvil_systemz_backend_sibling_calls,                          \
    .max_stack_alignment = anvil_systemz_backend_max_stack_alignment,              \
    .atomic_is_lock_free = anvil_systemz_backend_atomic_is_lock_free,              \
    .preferred_vector_bytes = anvil_systemz_backend_preferred_vector_bytes,        \
    .mem_lowering = anvil_systemz_backend_mem_lowering,                            \
    .max_global_alignment = anvil_systemz_backend_max_global_alignment,            \
    .vector_operation_cost = anvil_systemz_vector_operation_cost,                  \
    .division_cost = anvil_systemz_division_cost,                                  \
    .decimal_lowering = anvil_systemz_decimal_lowering,                            \
    .abi_syntax = anvil_systemz_backend_abi_syntax

extern const anvil_mainframe_target_desc_t s370_target_desc;
extern const anvil_mainframe_target_desc_t s370_xa_target_desc;
extern const anvil_mainframe_target_desc_t s390_target_desc;
extern const anvil_mainframe_target_desc_t zarch_target_desc;
extern const anvil_mainframe_target_desc_t zarch_linux_target_desc;
extern const anvil_mainframe_target_desc_t s370_os_target_desc;
extern const anvil_mainframe_target_desc_t s370_xa_os_target_desc;
extern const anvil_mainframe_target_desc_t s390_os_target_desc;
extern const anvil_mainframe_target_desc_t zarch_os_target_desc;
/* The descriptor of a backend: its architecture's, under the context's ABI. */
const anvil_mainframe_target_desc_t *systemz_backend_desc(const anvil_backend_t *be);

/* Aggregates in registers: a word of the variant's width, big-endian. */
static inline anvil_agg_target_t systemz_agg_target(const anvil_mainframe_target_desc_t *desc)
{
    return (anvil_agg_target_t){desc->ptr_size, true, 0};
}

void systemz_uppercase(char *dest, const char *src, size_t max_len);
/* An object deck's external names, and Assembler XF's every symbol, hold
 * at most 8 characters. */
enum { SYSTEMZ_SHORT_SYMBOL = 8 };
/* The HLASM spelling (at most 8 characters) of a source symbol, HLASM's or
 * with `gccmvs` GCCMVS's, and whether it differs from the plain uppercase
 * name (an ALIAS then carries the source spelling for externals). */
bool systemz_symbol_name(char *dest, size_t max_len, const char *src, bool gccmvs);
bool systemz_symbol_is_renamed(const char *src);
void systemz_emit_external(anvil_strbuf_t *out, const char *directive, const char *src, bool gccmvs);
/* Assembler XF's spelling: GCCMVS's under every linkage, as XF has no '_'.
 * It has no ALIAS: ENTRY and EXTRN name the spelling alone.
 * systemz_xf_names_distinct fails (the module's context naming both) when
 * two of the names the module defines or references spell alike: its
 * section, functions and globals, the linkage's run-time helpers and the
 * decimal routines, which calls name without a declaration. */
bool systemz_xf_symbol_name(char *dest, size_t max_len, const char *src, bool gccmvs);
void systemz_xf_emit_external(anvil_strbuf_t *out, const char *directive, const char *src, bool gccmvs);
bool systemz_xf_names_distinct(anvil_module_t *mod, const anvil_runtime_helpers_t *helpers);
/* The source name the module's control section spells from: the module's
 * name, or with a symbol of the module named so too (a section and a label
 * cannot share a name) that name and ".section", which spells as a renamed
 * name.  `buf` holds the derived name. */
const char *systemz_section_source(const anvil_module_t *mod, char *buf, size_t len);
/* Reloads and recomputed values that spill materialization may place among
 * a call's stack arguments. */
bool systemz_is_call_preparation(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr);
void systemz_emit_load_imm(systemz_emit_t *emit, int reg, int64_t imm);
/* LOCHI, or LOCGHI for the variant's 64-bit registers (load on condition 2, z13). */
const char *systemz_load_immediate_on_condition(const systemz_emit_t *emit);
/* The physical register of an allocated vreg; general register `reg` set to frame byte `offset`'s address. */
int systemz_phys_reg(systemz_emit_t *emit, anvil_mir_vreg_t vreg);
void systemz_emit_frame_address(systemz_emit_t *emit, int reg, int offset);
/* Temporary `reg` <- register `base` + `offset`. */
void systemz_emit_base_address(systemz_emit_t *emit, int reg, int base, int offset);
/* dst = base + index + disp (index NULL: none) by LA, or LAY past its
 * 12-bit displacement (the caller checks systemz_displacement_fits);
 * neither touches the condition code. */
void systemz_load_address(systemz_emit_t *emit, const char *dst, int64_t disp, const char *index, const char *base);

/* Decimal operations in the decimal instructions (asm/hlasm_decimal.c): whether they take `routine` on its
 * operands' types (as anvil_decimal_mir_imm orders them), the frame storage one works in, and its printing. */
bool systemz_decimal_inline(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, bool has_64bit_gprs);
extern const size_t systemz_decimal_area_bytes;
/* Whether `call` of `routine` is the decimal instructions' (its operands' types into `operands`); whether a declaration is referenced other than by such calls (a decimal
 * routine every call of which the instructions perform needs no external reference). */
bool systemz_decimal_call_inline(const anvil_instr_t *call, anvil_decimal_routine_t routine, bool has_64bit_gprs, anvil_decimal_operand_t *operands);
bool systemz_declaration_referenced(const anvil_module_t *mod, const anvil_func_t *declared, bool has_64bit_gprs);
void systemz_emit_decimal(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
/* The vector facility's operations (asm/vector.c): MIR VECTOR instruction
 * `index`, and whether its use `use` reads constant `value` in the
 * instruction (a broadcast's VREPI, a common shift count's displacement). */
void systemz_emit_vector(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
bool systemz_vector_takes_immediate(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value);
/* Whether the printer may work MIR instruction `info`, of table row `isa`,
 * through SYSTEMZ_VECTOR_SCRATCH besides V0 (a reduction of lanes narrower
 * than a doubleword, an accumulation by the even and odd lanes, bytes summed
 * into doublewords), which the allocator is told is its scratch
 * (anvil_mir_set_instr_scratch). */
bool systemz_vector_needs_scratch(const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info);
/* The atomic operations (asm/atomic.c): MIR ATOMIC instruction `index`;
 * whether its use `use` is a constant the instruction reads in place (NI,
 * OI or XI); the general registers it works through besides the printer's
 * temporaries, which the allocator is told are its scratch. */
void systemz_emit_atomic(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index);
bool systemz_atomic_takes_immediate(const systemz_emit_t *emit, size_t index, const anvil_mir_instr_info_t *instr, size_t use);
uint64_t systemz_atomic_scratch(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
/* A function in its target's syntax, the `ordinal`th of `module` (NULL:
 * a function alone); `ctx` (NULL: none) receives the reason it cannot be
 * printed. */
bool systemz_emit_mir(anvil_ctx_t *ctx, const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_fp_format_t fp_format,
                      anvil_cpu_features_t features, const anvil_module_t *module, unsigned ordinal, char **output, size_t *len);
/* The module's data, its symbols spelled and bound as the descriptor's syntax and linkage spell them. */
bool systemz_emit_globals(const anvil_mainframe_target_desc_t *desc, anvil_strbuf_t *out, anvil_module_t *mod, anvil_fp_format_t fp_format, size_t pointer_size);

bool anvil_systemz_mark_registerless(anvil_mir_func_t *mir, const anvil_mainframe_target_desc_t *desc, anvil_cpu_features_t features);
/* Whether a CPU's features move a value's image between a floating and a
 * general register (LDGR, LGDR: the FPR-GR-transfer facility, in
 * z/Architecture mode). */
static inline bool systemz_moves_image(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_ZARCH_FPR_GR) && (features & ANVIL_FEATURE_ZARCH_64BIT);
}
/* Whether the function moves an image between the general and floating
 * registers through memory: a BITCAST between them on a CPU without the
 * direct moves. */
bool systemz_images_through_memory(const systemz_emit_t *emit);
/* anvil_mir_keeps_flags_fn of the printer (`user`: the printer, or NULL
 * before allocation). */
bool systemz_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);

/* How the printer writes a scalar row (anvil_vector_isa_t.form): a high
 * half through the R0/R1 pair (the multiplicand copied into R1), as the
 * row's product gives it or corrected to the operation's other signedness
 * (systemz_emit_high_correction), or into R0 from two distinct sources. */
enum {
    SYSTEMZ_FORM_HIGH_PAIR = ANVIL_VECTOR_FORM_PLAIN + 1,
    SYSTEMZ_FORM_HIGH_PAIR_CORRECTED,
    SYSTEMZ_FORM_HIGH_DISTINCT,
};

/* The scalar and vector operations (systemz_isa.c, gated by CPU features),
 * and the backends' cost hooks. */
const anvil_vector_isa_t *systemz_isa_table(size_t *count);
unsigned anvil_systemz_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape);
unsigned anvil_systemz_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type);
anvil_decimal_lowering_t anvil_systemz_decimal_lowering(anvil_backend_t *be, const anvil_decimal_request_t *request);

#endif
