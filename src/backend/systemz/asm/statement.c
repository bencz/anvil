/* Statements in a function's syntax (systemz_syntax_t): instructions and
 * their lengths, labels, branches and the literal pool both syntaxes lay
 * out alike. */
#include "../systemz_internal.h"
#include "../../common/asm_addend.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* The extended mnemonics' conditions (BE/JE, BNH/JNH, ...) by
 * condition-code mask; another mask takes BC/BRC with the mask. */
static const struct {
    unsigned mask;
    const char *suffix;
} systemz_conditions[] = {
    {SYSTEMZ_CC_ANY, ""},
    {SYSTEMZ_CC_ZERO, "E"},
    {SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_ZERO, "NE"},
    {SYSTEMZ_CC_LOW, "L"},
    {SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_LOW, "NL"},
    {SYSTEMZ_CC_HIGH, "H"},
    {SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_HIGH, "NH"},
    {SYSTEMZ_CC_THREE, "O"},
    {SYSTEMZ_CC_ANY ^ SYSTEMZ_CC_THREE, "NO"},
};

const char *systemz_condition_suffix(unsigned mask)
{
    for (size_t i = 0; i < sizeof(systemz_conditions) / sizeof(systemz_conditions[0]); i++)
        if (systemz_conditions[i].mask == mask)
            return systemz_conditions[i].suffix;
    return NULL;
}

const char *systemz_gpr(const systemz_emit_t *emit, int reg)
{
    return reg >= 0 && reg <= SYSTEMZ_LAST_REG ? emit->syntax->gpr_names[reg] : "?";
}

const char *systemz_fpr(const systemz_emit_t *emit, int reg)
{
    return reg >= 0 && reg <= SYSTEMZ_LAST_REG ? emit->syntax->fpr_names[reg] : "?";
}

const char *systemz_vr(const systemz_emit_t *emit, int reg)
{
    return reg >= 0 && reg < SYSTEMZ_VECTOR_REGS ? emit->syntax->vr_names[reg] : "?";
}

const char *systemz_temp(systemz_emit_t *emit, int reg)
{
    if (reg >= 0 && reg <= SYSTEMZ_LAST_REG)
        emit->clobbered_gprs |= UINT32_C(1) << reg;
    return systemz_gpr(emit, reg);
}

const char *systemz_no_index(const systemz_emit_t *emit)
{
    return emit->syntax->no_index;
}

bool systemz_zarch_mode(const systemz_emit_t *emit)
{
    return emit->desc->has_64bit_gprs && (emit->features & ANVIL_FEATURE_ZARCH_64BIT);
}

bool systemz_far_branch_long(const systemz_emit_t *emit)
{
    return (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) && systemz_zarch_mode(emit);
}

/* Instruction lengths by format: RR (and the extended mnemonics of BCR) two
 * bytes; RXY, RSY, RIL, RIE, RXE, SIL, SIY, SS and the vector formats six;
 * the rest (RX, RS, RI, RRE, RRF, RRD, SI) four.  A compare and branch
 * (RIE) is six whatever its condition suffix. */
static const char *const systemz_two_byte[] = {
    "LR",  "AR",  "SR",  "MR",  "DR",  "NR",  "OR",  "XR",  "CR",  "CLR", "LTR", "LCR", "LPR", "LNR", "BR",  "BCR",  "BALR", "BASR",
    "ALR", "SLR", "LDR", "LER", "ADR", "AER", "SDR", "SER", "MDR", "MER", "DDR", "DER", "CDR", "CER", "LTDR", "LTER", "LCDR", "LCER",
    "LPDR", "LPER", "LNDR", "LNER", "HDR", "HER", "LEDR", "LRER", "SPM", "BCTR",
};
static const char *const systemz_six_byte[] = {
    "LG",    "STG",   "LY",    "STY",   "LGF",   "LLGF",  "LGB",   "LLGC",  "LGH",   "LLGH",  "ICY",   "LHY",   "STCY",  "STHY",
    "LEY",   "LDY",   "STEY",  "STDY",  "LMG",   "STMG",  "SLLG",  "SRLG",  "SRAG",  "RLL",   "RLLG",  "SLLK",  "SRLK",  "SRAK",
    "ALG",   "SLG",   "NG",    "OG",    "XG",    "CG",    "CLG",   "MSG",   "ALY",   "SLY",   "NY",    "OY",    "XY",    "CY",
    "CLY",   "LT",    "LTG",   "LAY",   "BCTG",  "CVBG",  "CVDG",  "LARL",  "BRASL", "BRCL",  "LGFI",  "LLILF", "IILF",
    "NILF",  "OILF",  "XILF",  "AFI",   "AGFI",  "ALFI",  "ALGFI", "SLFI",  "CFI",   "CGFI",  "CLFI",  "CLGFI", "MSFI",  "MSGFI",
    "MVHHI", "MVHI",  "MVGHI", "MVIY",  "RISBG", "AHIK",  "AGHIK", "ALHSIK", "ALGHSIK", "SLGFI", "AEB",   "ADB",   "SEB",   "SDB",   "MEEB",  "MDB",   "DEB",
    "DDB",   "CEB",   "CDB",   "MVC",   "CLC",   "NC",    "OC",    "XC",    "MVZ",   "MVN",   "MVO",   "PACK",  "UNPK",  "ZAP",
    "AP",    "SP",    "MP",    "DP",    "CP",    "ED",    "EDMK",  "TR",    "TRT",   "SRP",   "LRV",   "LRVG",  "STRV",  "STRVG",
    "LRL",   "LGRL",  "LGFRL", "LLGFRL", "LHRL", "LGHRL", "LLHRL", "LLGHRL", "STRL", "STGRL", "STHRL", "LLH",   "LOCHI", "LOCGHI",
    "CHHSI", "CHSI",  "CGHSI", "CLHHSI", "CLFHSI", "CLGHSI", "CLIY", "NIY",   "OIY",   "XIY",   "ALSI",  "ALGSI", "CSG",   "LAA",
    "LAAG",  "LAAL",  "LAALG", "LAN",   "LANG",  "LAO",   "LAOG",  "LAX",   "LAXG",
};
/* Six bytes whatever the suffix: compare and branch (RIE) by its
 * condition, and the vector facility's instructions (VRR, VRX, VRI, VRS
 * and VRV formats, all beginning with V, their scalar forms with WF).  The
 * long branches on condition (BRCL) are counted where they are printed. */
static const char *const systemz_six_byte_prefixes[] = {"CRJ", "CGRJ", "CLRJ", "CLGRJ", "CIJ", "CGIJ", "CLIJ", "CLGIJ", "V", "WF"};

static bool systemz_in(const char *const *names, size_t count, const char *mnemonic)
{
    for (size_t i = 0; i < count; i++)
        if (!strcmp(names[i], mnemonic))
            return true;
    return false;
}

size_t systemz_instruction_bytes(const char *mnemonic)
{
    if (systemz_in(systemz_two_byte, sizeof(systemz_two_byte) / sizeof(systemz_two_byte[0]), mnemonic))
        return 2;
    if (systemz_in(systemz_six_byte, sizeof(systemz_six_byte) / sizeof(systemz_six_byte[0]), mnemonic))
        return 6;
    for (size_t i = 0; i < sizeof(systemz_six_byte_prefixes) / sizeof(systemz_six_byte_prefixes[0]); i++) {
        size_t length = strlen(systemz_six_byte_prefixes[i]);
        if (!strncmp(mnemonic, systemz_six_byte_prefixes[i], length))
            return 6;
    }
    return 4;
}

/* An instruction of `bytes` bytes, or of its mnemonic's length when 0. */
static void systemz_instruction(systemz_emit_t *emit, const char *mnemonic, const char *operands, size_t bytes)
{
    char name[SYSTEMZ_MNEMONIC_CAP];
    size_t length = strlen(mnemonic);
    if (length == 0 || length >= sizeof(name)) {
        emit->code.failed = true;
        return;
    }
    memcpy(name, mnemonic, length + 1);
    emit->code_bytes += bytes ? bytes : systemz_instruction_bytes(name);
    for (size_t i = 0; emit->syntax->lowercase_mnemonics && i < length; i++)
        name[i] = (char)tolower((unsigned char)name[i]);
    emit->syntax->instruction(&emit->code, name, operands);
}

/* `format` with `args` into `operands`; false, the function failed, when they
 * do not fit. */
static bool systemz_format_operands(systemz_emit_t *emit, char *operands, size_t size, const char *format, va_list args)
{
    int written = vsnprintf(operands, size, format, args);
    if (written >= 0 && (size_t)written < size)
        return true;
    emit->code.failed = true;
    return false;
}

void systemz_vop(systemz_emit_t *emit, const char *mnemonic, const char *format, va_list args)
{
    char operands[SYSTEMZ_OPERAND_CAP] = "";
    if (!format || systemz_format_operands(emit, operands, sizeof(operands), format, args))
        systemz_instruction(emit, mnemonic, operands, 0);
}

void systemz_op(systemz_emit_t *emit, const char *mnemonic, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    systemz_vop(emit, mnemonic, format, args);
    va_end(args);
}

void systemz_op_to_label(systemz_emit_t *emit, const char *mnemonic, const char *label, const char *format, ...)
{
    char operands[SYSTEMZ_OPERAND_CAP];
    va_list args;
    va_start(args, format);
    bool formatted = systemz_format_operands(emit, operands, sizeof(operands), format, args);
    va_end(args);
    if (!formatted)
        return;
    size_t written = strlen(operands);
    int total = snprintf(operands + written, sizeof(operands) - written, ",%s", label);
    if (total < 0 || written + (size_t)total >= sizeof(operands)) {
        emit->code.failed = true;
        return;
    }
    systemz_instruction(emit, mnemonic, operands, 0);
}

void systemz_label(systemz_emit_t *emit, const char *label)
{
    emit->syntax->label(&emit->code, label, systemz_local_label_text(emit, label));
}

/* A short local label: '#', the function's ordinal in SYSTEMZ_SHORT_ORDINAL
 * base-36 digits and the label's number in SYSTEMZ_SHORT_LABEL digits,
 * the number being the label text's place among the function's. */
enum { SYSTEMZ_SHORT_ORDINAL = 3, SYSTEMZ_SHORT_LABEL = 4, SYSTEMZ_SHORT_RADIX = 36 };
_Static_assert(1 + SYSTEMZ_SHORT_ORDINAL + SYSTEMZ_SHORT_LABEL == SYSTEMZ_SHORT_SYMBOL, "a short local label is a whole symbol");

static const char systemz_short_alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";

static bool systemz_short_digits(char *dest, size_t value, size_t digits)
{
    const char *alphabet = systemz_short_alphabet;
    for (size_t i = digits; i-- > 0;) {
        dest[i] = alphabet[value % SYSTEMZ_SHORT_RADIX];
        value /= SYSTEMZ_SHORT_RADIX;
    }
    return value == 0;
}

/* The slot of local label text `text`: its own, or the empty one where it
 * goes. */
static size_t systemz_short_label_slot(const systemz_emit_t *emit, const char *text)
{
    size_t mask = emit->local_label_slot_count - 1;
    size_t slot = (size_t)anvil_hash_bytes(text, strlen(text)) & mask;
    while (emit->local_label_slots[slot] && strcmp(emit->local_labels[emit->local_label_slots[slot] - 1], text) != 0)
        slot = (slot + 1) & mask;
    return slot;
}

/* Room in the index for one more label. */
static bool systemz_short_label_reserve(systemz_emit_t *emit)
{
    if (2 * (emit->num_local_labels + 1) <= emit->local_label_slot_count)
        return true;
    size_t count = emit->local_label_slot_count ? emit->local_label_slot_count * 2 : 64;
    size_t *slots = anvil_ctx_calloc(emit->ctx, count, sizeof(*slots));
    if (!slots)
        return false;
    free(emit->local_label_slots);
    emit->local_label_slots = slots;
    emit->local_label_slot_count = count;
    for (size_t i = 0; i < emit->num_local_labels; i++)
        slots[systemz_short_label_slot(emit, emit->local_labels[i])] = i + 1;
    return true;
}

static bool systemz_short_label(systemz_emit_t *emit, const char *text, char *dest, size_t len)
{
    if (!systemz_short_label_reserve(emit))
        return false;
    size_t slot = systemz_short_label_slot(emit, text);
    size_t index = emit->local_label_slots[slot] ? emit->local_label_slots[slot] - 1 : emit->num_local_labels;
    if (index == emit->num_local_labels) {
        if (emit->num_local_labels == emit->local_label_capacity) {
            size_t capacity = emit->local_label_capacity ? emit->local_label_capacity * 2 : 16;
            char **labels = anvil_ctx_realloc(emit->ctx, emit->local_labels, capacity * sizeof(*labels));
            if (!labels)
                return false;
            emit->local_labels = labels;
            emit->local_label_capacity = capacity;
        }
        char *copy = anvil_ctx_strdup(emit->ctx, text);
        if (!copy)
            return false;
        emit->local_labels[emit->num_local_labels++] = copy;
        emit->local_label_slots[slot] = emit->num_local_labels;
    }
    if (len < 1 + SYSTEMZ_SHORT_ORDINAL + SYSTEMZ_SHORT_LABEL + 1)
        return false;
    dest[0] = '#';
    dest[1 + SYSTEMZ_SHORT_ORDINAL + SYSTEMZ_SHORT_LABEL] = '\0';
    if (systemz_short_digits(dest + 1, emit->ordinal, SYSTEMZ_SHORT_ORDINAL) && systemz_short_digits(dest + 1 + SYSTEMZ_SHORT_ORDINAL, index, SYSTEMZ_SHORT_LABEL))
        return true;
    anvil_set_error(emit->ctx, ANVIL_ERR_CODEGEN, "more functions or local labels than Assembler XF's 8-character labels number");
    return false;
}

const char *systemz_local_label_text(const systemz_emit_t *emit, const char *label)
{
    if (!emit->syntax->short_local_labels || label[0] != '#' || strlen(label) != 1 + SYSTEMZ_SHORT_ORDINAL + SYSTEMZ_SHORT_LABEL)
        return NULL;
    size_t index = 0;
    for (const char *digit = label + 1 + SYSTEMZ_SHORT_ORDINAL; *digit; digit++) {
        const char *at = strchr(systemz_short_alphabet, *digit);
        if (!at)
            return NULL;
        index = index * SYSTEMZ_SHORT_RADIX + (size_t)(at - systemz_short_alphabet);
    }
    return index < emit->num_local_labels ? emit->local_labels[index] : NULL;
}

void systemz_local_labels_clear(systemz_emit_t *emit)
{
    for (size_t i = 0; i < emit->num_local_labels; i++)
        free(emit->local_labels[i]);
    emit->num_local_labels = 0;
    if (emit->local_label_slots)
        memset(emit->local_label_slots, 0, emit->local_label_slot_count * sizeof(*emit->local_label_slots));
}

void systemz_local_label(systemz_emit_t *emit, char *dest, size_t len, const char *format, ...)
{
    char text[SYSTEMZ_INTERNAL_LABEL_CAP];
    int prefix = snprintf(text, sizeof(text), "%s", emit->local_prefix);
    va_list args;
    va_start(args, format);
    int suffix = prefix < 0 || (size_t)prefix >= sizeof(text) ? -1 : vsnprintf(text + prefix, sizeof(text) - (size_t)prefix, format, args);
    va_end(args);
    bool ok = suffix >= 0 && (size_t)(prefix + suffix) < sizeof(text);
    if (ok && emit->syntax->short_local_labels)
        ok = systemz_short_label(emit, text, dest, len);
    else if (ok)
        ok = (size_t)snprintf(dest, len, "%s", text) < len;
    if (!ok) {
        if (len)
            dest[0] = '\0';
        emit->code.failed = true;
    }
}

/* BRC, BC or BRCL under `mask`, spelled by its extended mnemonic where one
 * exists. */
static void systemz_branch_on_condition(systemz_emit_t *emit, unsigned mask, const char *label, bool relative, bool long_relative)
{
    const char *suffix = systemz_condition_suffix(mask);
    if (!suffix) {
        systemz_op(emit, long_relative ? "BRCL" : relative ? "BRC" : "BC", "%u,%s", mask, label);
        return;
    }
    char mnemonic[SYSTEMZ_MNEMONIC_CAP];
    if (long_relative && !*suffix)
        snprintf(mnemonic, sizeof(mnemonic), "%s", emit->syntax->long_branch);
    else
        snprintf(mnemonic, sizeof(mnemonic), "%s%s", long_relative ? emit->syntax->long_branch_prefix : relative ? "J" : "B", suffix);
    systemz_instruction(emit, mnemonic, label, long_relative ? SYSTEMZ_LONG_BRANCH_BYTES : 0);
}

void systemz_branch(systemz_emit_t *emit, unsigned mask, const char *label)
{
    mask &= SYSTEMZ_CC_ANY;
    if (mask == 0)
        return;
    if (emit->far_branches) {
        systemz_far_branch(emit, mask, label);
        return;
    }
    systemz_branch_on_condition(emit, mask, label, (emit->features & ANVIL_FEATURE_ZARCH_IMMREL) != 0, false);
}

void systemz_far_branch(systemz_emit_t *emit, unsigned mask, const char *label)
{
    mask &= SYSTEMZ_CC_ANY;
    if (mask == 0)
        return;
    /* Without BRCL, R15 holds the target: it holds nothing at a branch,
     * and these models have no 64-bit address. */
    if (systemz_far_branch_long(emit)) {
        systemz_branch_on_condition(emit, mask, label, true, true);
        return;
    }
    const char *target = systemz_temp(emit, SYSTEMZ_FAR_BRANCH_REG);
    systemz_op(emit, "L", "%s,%s", target, systemz_literal(emit, SYSTEMZ_LITERAL_ADDRESS, (unsigned)emit->desc->ptr_size, 0, label));
    systemz_op(emit, "BCR", "%u,%s", mask, target);
}

void systemz_site_begin(systemz_emit_t *emit, systemz_site_t *site)
{
    site->at = emit->code.len;
    site->bytes = emit->code_bytes;
}

/* The far form prints into a text of its own; its address constant, if
 * any, leaves the table at systemz_site_end, to join it again if the form
 * replaces the near one (systemz_print_function).  Only a far branch
 * through R15 holds one (systemz_far_branch_long), and only those rejoin
 * the table, so systemz_site_end refuses a literal in a far form whose
 * branch is BRCL. */
void systemz_site_far(systemz_emit_t *emit, systemz_site_t *site)
{
    site->near_bytes = emit->code_bytes - site->bytes;
    site->literals = emit->num_literals;
    site->code = emit->code;
    anvil_strbuf_init(&emit->code);
}

void systemz_site_end(systemz_emit_t *emit, systemz_site_t *site, anvil_mir_block_t target)
{
    anvil_strbuf_t far = emit->code;
    size_t far_bytes = emit->code_bytes - site->bytes - site->near_bytes;
    emit->code = site->code;
    emit->code_bytes = site->bytes + site->near_bytes;
    bool far_literals = emit->num_literals > site->literals;
    for (size_t i = site->literals; i < emit->num_literals; i++)
        free(emit->literals[i].symbol);
    emit->num_literals = site->literals;
    if (far.failed || far_bytes <= site->near_bytes || (far_literals && systemz_far_branch_long(emit)))
        emit->code.failed = true;
    else
        anvil_branch_reach_add_counted_site(&emit->reach, &emit->code, site->at, site->bytes, target, SYSTEMZ_RELATIVE_BRANCH_REACH, far.data,
                                            far_bytes - site->near_bytes);
    anvil_strbuf_destroy(&far);
}

void systemz_address_word(systemz_emit_t *emit, const char *label)
{
    emit->code_bytes += emit->desc->ptr_size;
    emit->syntax->address_constant(emit, label);
}

void systemz_cfi(systemz_emit_t *emit, const char *format, ...)
{
    const anvil_obj_format_t *object = emit->desc->asm_ops->format;
    if (!object || !object->cfi)
        return;
    va_list args;
    va_start(args, format);
    anvil_strbuf_append(&emit->code, "\t.cfi_");
    anvil_strbuf_vappendf(&emit->code, format, args);
    anvil_strbuf_append(&emit->code, "\n");
    va_end(args);
}

const char *systemz_literal(systemz_emit_t *emit, systemz_literal_kind_t kind, unsigned bytes, int64_t value, const char *symbol)
{
    /* The pools hold literals of 8, 4, 2 and 1 bytes (systemz_literal_order). */
    if (bytes == 0 || bytes > sizeof(uint64_t) || (bytes & (bytes - 1))) {
        emit->code.failed = true;
        return "";
    }
    /* A bit image is its low `bytes`: -1 and 0xFFFFFFFF are one word. */
    if (kind == SYSTEMZ_LITERAL_BITS)
        value = (int64_t)((uint64_t)value & anvil_opt_width_mask(8 * bytes));
    size_t index = 0;
    while (index < emit->num_literals) {
        const systemz_literal_t *literal = &emit->literals[index];
        if (literal->kind == kind && literal->bytes == bytes && literal->value == value &&
            (!symbol ? !literal->symbol : literal->symbol && !strcmp(literal->symbol, symbol)))
            break;
        index++;
    }
    if (index == emit->num_literals) {
        char *copy = symbol ? anvil_ctx_strdup(emit->ctx, symbol) : NULL;
        if (emit->num_literals == emit->literal_capacity && (!symbol || copy)) {
            size_t capacity = emit->literal_capacity ? 2 * emit->literal_capacity : 16;
            systemz_literal_t *grown = anvil_ctx_realloc(emit->ctx, emit->literals, capacity * sizeof(*grown));
            if (grown) {
                emit->literals = grown;
                emit->literal_capacity = capacity;
            }
        }
        if ((symbol && !copy) || emit->num_literals >= emit->literal_capacity) {
            free(copy);
            emit->code.failed = true;
            return "";
        }
        emit->literals[emit->num_literals++] = (systemz_literal_t){kind, bytes, value, copy};
    }
    if (!emit->syntax->literal_operand(emit, index, emit->literal_text, sizeof(emit->literal_text))) {
        emit->code.failed = true;
        return "";
    }
    return emit->literal_text;
}

void systemz_literals_clear(systemz_emit_t *emit)
{
    for (size_t i = 0; i < emit->num_literals; i++)
        free(emit->literals[i].symbol);
    emit->num_literals = 0;
}

/* HLASM aligns a literal of 8, 4 or 2 bytes to its size, grouping the
 * pool by size; the GNU pool keeps the same order. */
static const unsigned systemz_literal_sizes[] = {8, 4, 2, 1};

void systemz_literal_order(const systemz_emit_t *emit, size_t *order)
{
    size_t next = 0;
    for (size_t size = 0; size < sizeof(systemz_literal_sizes) / sizeof(systemz_literal_sizes[0]); size++)
        for (size_t i = 0; i < emit->num_literals; i++)
            if (emit->literals[i].bytes == systemz_literal_sizes[size])
                order[next++] = i;
}

size_t systemz_literal_pool_bytes(const systemz_emit_t *emit)
{
    size_t bytes = 0;
    for (size_t i = 0; i < emit->num_literals; i++)
        bytes += emit->literals[i].bytes;
    return bytes;
}

bool systemz_hlasm_literal_text(const systemz_literal_t *literal, char *dest, size_t len)
{
    static const char *const integers[] = {[2] = "H", [4] = "F", [8] = "FD"};
    static const char *const addresses[] = {[4] = "A", [8] = "AD"};
    static const char *const externals[] = {[4] = "V", [8] = "VD"};
    unsigned bytes = literal->bytes;
    int written = -1;
    if (bytes > 8 || (bytes & (bytes - 1)))
        return false;
    switch (literal->kind) {
    case SYSTEMZ_LITERAL_INTEGER:
        written = integers[bytes] ? snprintf(dest, len, "=%s'%lld'", integers[bytes], (long long)literal->value) : -1;
        break;
    case SYSTEMZ_LITERAL_BITS: {
        written = snprintf(dest, len, "=X'%0*llX'", (int)(2 * bytes), (unsigned long long)literal->value);
        break;
    }
    case SYSTEMZ_LITERAL_ADDRESS:
    case SYSTEMZ_LITERAL_EXTERNAL: {
        const char *type = (literal->kind == SYSTEMZ_LITERAL_ADDRESS ? addresses : externals)[bytes];
        if (!type || !literal->symbol)
            return false;
        char addend[ANVIL_ASM_ADDEND_SIZE];
        written = snprintf(dest, len, "=%s(%s%s)", type, literal->symbol, anvil_asm_addend(addend, literal->value));
        break;
    }
    }
    return written >= 0 && (size_t)written < len;
}
