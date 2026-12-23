/* Bit-manipulation idioms one instruction does where the CPU has it: a
 * complemented operand of AND, OR or XOR and the complement of one (ARM64
 * bic/orn/eon, PowerPC andc/orc/eqv/nand/nor, x86 andn with BMI1, z15
 * NCRK/OCRK/NXRK/NNRK/NORK), a field inserted under a mask (ARM64 bfi/bfxil,
 * PowerPC rlwimi/rldimi, SystemZ RISBG keeping the other bits), a zero
 * extension shifted left, masks whose run of ones wraps, the absolute
 * value (the IR's ABS, formed from a select where the target prices it, a
 * sign-spread form where it does not), the extension of x < 0 as x's sign
 * bit shifted, masks taking two instructions kept in a register in loops, and products of two extended
 * words (ARM64 smull/umull/smaddl/smsubl, SystemZ MSGFR, PowerPC 64-bit
 * mullw); each checked also on a CPU lacking the feature. */
#include "anvil/anvil.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_x86_mir.h"
#include "asm_text.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef enum {
    AND_NOT32,      /* a & ~b (u32) */
    AND_NOT64,      /* ~b & a (u64) */
    OR_NOT32,       /* a | ~b (u32) */
    XOR_NOT32,      /* a ^ ~b (u32) */
    XOR_ONES32,     /* a & (b ^ 0xffffffff) (i32): the XOR complements */
    NAND32,         /* ~(a & b) (u32) */
    NOR64,          /* ~(a | b) (u64) */
    EQV32,          /* ~(a ^ b) (u32) */
    AND_NOT_TESTED32,  /* r = a & ~b; r != 0 ? r : c (u32): the compare takes the record form */
    AND_NOT_TESTED64,  /* the same in u64 */
    NOR_TESTED64,      /* r = ~(a | b); r != 0 ? r : c (u64) */
    INSERT_MID32,   /* (a & ~0xff0) | ((b << 4) & 0xff0) (u32) */
    INSERT_LOW32,   /* (a & ~0xff) | (b & 0xff) (u32) */
    INSERT_WRAP32,  /* (a & 0x0ffffff0) | (b & 0xf000000f) (u32) */
    INSERT_MID64,   /* (a & ~0xffff00) | ((b << 8) & 0xffff00) (u64) */
    PACK64,         /* (zext(b) << 32) | zext(a) (u32 to u64): base zero-extended, the field first */
    PACK64_MASKED,  /* (b << 32) | (a & 0xffffffff) (u64) */
    ZEXT_SHL,       /* zext(a) << 3 (u32 to u64) */
    ZEXT_SHL_XOR,   /* c ^ (zext(a | b) << 3) (u32 to u64): the extension of a 32-bit result */
    ZEXT_SHR,       /* zext(a) >> 3 (u32 to u64) */
    WRAP32,         /* a & 0xfffff00f (u32) */
    WRAP64,         /* a & 0xff000000000000ff (u64) */
    MIDDLE64,       /* a & 0x0000ffffffff0000 (u64) */
    ABS32,          /* a < 0 ? -a : a (i32) */
    ABS64,          /* a >= 0 ? a : 0 - a (i64) */
    ABS_DIVIDED,    /* (a < 0 ? 0 - a : a) / 4 (i32, the subtract no-wrap, a branch): a logical shift */
    ABS_WIDENED,    /* sext(a < 0 ? 0 - a : a) (i32 to i64, alike): a zero extension */
    SIGN_BIT32,     /* zext(a < 0) (i32 to u32): the sign bit shifted down */
    SIGN_BIT_WIDE,  /* zext(a < 0) (i32 to u64) */
    SIGN_SPREAD64,  /* sext(0 > a) (i64): the sign shifted across */
    MUL_SIGNED,     /* sext(a) * sext(b) (i32 to i64) */
    MUL_UNSIGNED,   /* zext(a) * zext(b) (u32 to u64) */
    MUL_ADD,        /* c + sext(a) * sext(b) */
    MUL_SUB,        /* c - sext(a) * sext(b) */
    MUL_UADD,       /* c + zext(a) * zext(b) */
    MUL_USUB,       /* c - zext(a) * zext(b) */
    MUL_BY_1000,    /* sext(a) * 1000 (i32 to i64): an immediate factor */
    MUL_COMPUTED,   /* sext(a + b) * sext(a - b) (i32 to i64): words no convention extends */
    MUL_ONE_COMPUTED,  /* sext(a + b) * sext(b): one word extended by the convention */
    MUL_MIXED,      /* sext(a + b) * zext(a - b): extended differently */
    MUL_KEPT,       /* (sext(a) * sext(b)) ^ sext(a + b): the words read after the product */
    /* Two folds reaching for one instruction: the first keeps it. */
    XOR_SHIFT_NOT32,   /* ~(a ^ (b << 3)) (u32) */
    AND_SHIFT_ONES32,  /* a & ((b << 3) ^ 0xffffffff) (i32) */
    INSERT_NOT32,      /* ~INSERT_MID32 (u32) */
    MUL_LOAD,          /* sext(a) * *c (i32 to i64) */
    AND_NOT_LOAD,      /* ~a & *c (u64) */
    NAND_LOAD,         /* ~(a & *c) (u64) */
    INSERT_LOAD64,     /* (a & 0xffffffff00000000) | zext(*(u32 *)c) (u64) */
} shape_t;

static anvil_func_t *build(anvil_ctx_t *ctx, anvil_module_t **module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx);
    anvil_type_t *operand = u32, *result = u32;
    switch (shape) {
    case AND_NOT64:
    case AND_NOT_TESTED64:
    case NOR_TESTED64:
    case AND_NOT_LOAD:
    case NAND_LOAD:
    case INSERT_LOAD64:
    case NOR64:
    case INSERT_MID64:
    case PACK64_MASKED:
    case WRAP64:
    case MIDDLE64:
        operand = result = u64;
        break;
    case XOR_ONES32:
    case AND_SHIFT_ONES32:
    case ABS32:
    case ABS_DIVIDED:
        operand = result = i32;
        break;
    case ABS_WIDENED:
        operand = i32, result = i64;
        break;
    case ABS64:
    case SIGN_SPREAD64:
        operand = result = i64;
        break;
    case SIGN_BIT32:
        operand = i32;
        break;
    case SIGN_BIT_WIDE:
        operand = i32, result = u64;
        break;
    case ZEXT_SHL:
    case ZEXT_SHL_XOR:
    case ZEXT_SHR:
    case PACK64:
    case MUL_UNSIGNED:
    case MUL_UADD:
    case MUL_USUB:
        result = u64;
        break;
    case MUL_SIGNED:
    case MUL_ADD:
    case MUL_SUB:
    case MUL_LOAD:
    case MUL_BY_1000:
    case MUL_COMPUTED:
    case MUL_ONE_COMPUTED:
    case MUL_MIXED:
    case MUL_KEPT:
        operand = i32, result = i64;
        break;
    default:
        break;
    }
    bool loads = shape == MUL_LOAD || shape == AND_NOT_LOAD || shape == NAND_LOAD || shape == INSERT_LOAD64;
    anvil_type_t *loaded = shape == INSERT_LOAD64 ? u32 : result;
    *module = anvil_module_create(ctx, "bits");
    anvil_type_t *params[] = {operand, operand, loads ? anvil_type_ptr(ctx, loaded) : result};
    anvil_func_t *func = anvil_func_create(*module, "f", anvil_type_func(ctx, result, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *c = anvil_func_get_param(func, 2), *value = NULL;
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    switch (shape) {
    case AND_NOT32:
        value = anvil_build_and(ctx, a, anvil_build_not(ctx, b, "nb"), "r");
        break;
    case AND_NOT64:
        value = anvil_build_and(ctx, anvil_build_not(ctx, b, "nb"), a, "r");
        break;
    case OR_NOT32:
        value = anvil_build_or(ctx, a, anvil_build_not(ctx, b, "nb"), "r");
        break;
    case XOR_NOT32:
        value = anvil_build_xor(ctx, a, anvil_build_not(ctx, b, "nb"), "r");
        break;
    case XOR_ONES32:
        value = anvil_build_and(ctx, a, anvil_build_xor(ctx, b, anvil_const_i32(ctx, -1), "nb"), "r");
        break;
    case NAND32:
        value = anvil_build_not(ctx, anvil_build_and(ctx, a, b, "ab"), "r");
        break;
    case NOR64:
        value = anvil_build_not(ctx, anvil_build_or(ctx, a, b, "ab"), "r");
        break;
    case EQV32:
        value = anvil_build_not(ctx, anvil_build_xor(ctx, a, b, "ab"), "r");
        break;
    case AND_NOT_TESTED32:
    case AND_NOT_TESTED64:
    case NOR_TESTED64: {
        anvil_value_t *masked = shape == NOR_TESTED64 ? anvil_build_not(ctx, anvil_build_or(ctx, a, b, "ab"), "m")
                                                      : anvil_build_and(ctx, a, anvil_build_not(ctx, b, "nb"), "m");
        anvil_value_t *zero = shape == AND_NOT_TESTED32 ? anvil_const_u32(ctx, 0) : anvil_const_u64(ctx, 0);
        value = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, masked, zero, "set"), masked, c, "r");
        break;
    }
    case INSERT_MID32: {
        anvil_value_t *kept = anvil_build_and(ctx, a, anvil_const_u32(ctx, ~0xff0u), "kept");
        anvil_value_t *field = anvil_build_and(ctx, anvil_build_shl(ctx, b, anvil_const_u32(ctx, 4), "s"), anvil_const_u32(ctx, 0xff0u), "field");
        value = anvil_build_or(ctx, kept, field, "r");
        break;
    }
    case INSERT_LOW32:
        value = anvil_build_or(ctx, anvil_build_and(ctx, a, anvil_const_u32(ctx, ~0xffu), "kept"), anvil_build_and(ctx, b, anvil_const_u32(ctx, 0xffu), "field"),
                               "r");
        break;
    case INSERT_WRAP32:
        value = anvil_build_or(ctx, anvil_build_and(ctx, a, anvil_const_u32(ctx, 0x0ffffff0u), "kept"),
                               anvil_build_and(ctx, b, anvil_const_u32(ctx, 0xf000000fu), "field"), "r");
        break;
    case INSERT_MID64: {
        anvil_value_t *kept = anvil_build_and(ctx, a, anvil_const_u64(ctx, ~UINT64_C(0xffff00)), "kept");
        anvil_value_t *field = anvil_build_and(ctx, anvil_build_shl(ctx, b, anvil_const_u64(ctx, 8), "s"), anvil_const_u64(ctx, 0xffff00), "field");
        value = anvil_build_or(ctx, kept, field, "r");
        break;
    }
    case PACK64:
        value = anvil_build_or(ctx, anvil_build_shl(ctx, anvil_build_zext(ctx, b, u64, "high"), anvil_const_u64(ctx, 32), "s"),
                               anvil_build_zext(ctx, a, u64, "low"), "r");
        break;
    case PACK64_MASKED:
        value = anvil_build_or(ctx, anvil_build_shl(ctx, b, anvil_const_u64(ctx, 32), "s"), anvil_build_and(ctx, a, anvil_const_u64(ctx, 0xffffffffu), "low"),
                               "r");
        break;
    case ZEXT_SHL:
        value = anvil_build_shl(ctx, anvil_build_zext(ctx, a, u64, "wide"), anvil_const_u64(ctx, 3), "r");
        break;
    case ZEXT_SHR:
        value = anvil_build_shr(ctx, anvil_build_zext(ctx, a, u64, "wide"), anvil_const_u64(ctx, 3), "r");
        break;
    case ZEXT_SHL_XOR: {
        anvil_value_t *wide = anvil_build_zext(ctx, anvil_build_or(ctx, a, b, "either"), u64, "wide");
        value = anvil_build_xor(ctx, c, anvil_build_shl(ctx, wide, anvil_const_u64(ctx, 3), "s"), "r");
        break;
    }
    case WRAP32:
        value = anvil_build_and(ctx, a, anvil_const_u32(ctx, 0xfffff00fu), "r");
        break;
    case WRAP64:
        value = anvil_build_and(ctx, a, anvil_const_u64(ctx, UINT64_C(0xff000000000000ff)), "r");
        break;
    case MIDDLE64:
        value = anvil_build_and(ctx, a, anvil_const_u64(ctx, UINT64_C(0x0000ffffffff0000)), "r");
        break;
    case ABS32:
        value = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, a, anvil_const_i32(ctx, 0), "neg"), anvil_build_neg(ctx, a, "minus"), a, "r");
        break;
    case ABS64:
        value = anvil_build_select(ctx, anvil_build_cmp_ge(ctx, a, anvil_const_i64(ctx, 0), "pos"), a,
                                   anvil_build_sub(ctx, anvil_const_i64(ctx, 0), a, "minus"), "r");
        break;
    case ABS_DIVIDED:
    case ABS_WIDENED: {
        /* if (a < 0) a = 0 - a, as C's conditional is built: the select comes from if-conversion. */
        anvil_block_t *entry = anvil_get_insert_block(ctx), *negative = anvil_block_create(func, "negative"), *join = anvil_block_create(func, "join");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, a, anvil_const_i32(ctx, 0), "neg"), negative, join);
        anvil_set_insert_point(ctx, negative);
        anvil_value_t *minus = anvil_build_sub(ctx, anvil_const_i32(ctx, 0), a, "minus");
        anvil_set_no_wrap(minus, true);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        value = anvil_build_phi(ctx, i32, "abs");
        anvil_phi_add_incoming(value, a, entry);
        anvil_phi_add_incoming(value, minus, negative);
        value = shape == ABS_DIVIDED ? anvil_build_sdiv(ctx, value, anvil_const_i32(ctx, 4), "r") : anvil_build_sext(ctx, value, i64, "r");
        break;
    }
    case SIGN_BIT32:
    case SIGN_BIT_WIDE:
        value = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, a, anvil_const_i32(ctx, 0), "neg"), result, "r");
        break;
    case SIGN_SPREAD64:
        value = anvil_build_sext(ctx, anvil_build_cmp_gt(ctx, anvil_const_i64(ctx, 0), a, "neg"), result, "r");
        break;
    case MUL_SIGNED:
    case MUL_ADD:
    case MUL_SUB: {
        anvil_value_t *product = anvil_build_mul(ctx, anvil_build_sext(ctx, a, i64, "wa"), anvil_build_sext(ctx, b, i64, "wb"), "p");
        value = shape == MUL_ADD ? anvil_build_add(ctx, c, product, "r") : shape == MUL_SUB ? anvil_build_sub(ctx, c, product, "r") : product;
        break;
    }
    case MUL_UNSIGNED:
    case MUL_UADD:
    case MUL_USUB: {
        anvil_value_t *product = anvil_build_mul(ctx, anvil_build_zext(ctx, a, u64, "wa"), anvil_build_zext(ctx, b, u64, "wb"), "p");
        value = shape == MUL_UADD ? anvil_build_add(ctx, c, product, "r") : shape == MUL_USUB ? anvil_build_sub(ctx, c, product, "r") : product;
        break;
    }
    case MUL_BY_1000:
        value = anvil_build_mul(ctx, anvil_build_sext(ctx, a, i64, "wa"), anvil_const_i64(ctx, 1000), "r");
        break;
    case MUL_COMPUTED:
    case MUL_ONE_COMPUTED:
    case MUL_MIXED: {
        anvil_value_t *sum = anvil_build_sext(ctx, anvil_build_add(ctx, a, b, "s"), i64, "ws");
        anvil_value_t *difference = anvil_build_sub(ctx, a, b, "d");
        anvil_value_t *other = shape == MUL_ONE_COMPUTED ? anvil_build_sext(ctx, b, i64, "wb")
                               : shape == MUL_MIXED      ? anvil_build_zext(ctx, difference, i64, "wd")
                                                         : anvil_build_sext(ctx, difference, i64, "wd");
        value = anvil_build_mul(ctx, sum, other, "r");
        break;
    }
    case MUL_KEPT: {
        anvil_value_t *product = anvil_build_mul(ctx, anvil_build_sext(ctx, a, i64, "wa"), anvil_build_sext(ctx, b, i64, "wb"), "p");
        value = anvil_build_xor(ctx, product, anvil_build_sext(ctx, anvil_build_add(ctx, a, b, "s"), i64, "ws"), "r");
        break;
    }
    case XOR_SHIFT_NOT32:
        value = anvil_build_not(ctx, anvil_build_xor(ctx, a, anvil_build_shl(ctx, b, anvil_const_u32(ctx, 3), "s"), "x"), "r");
        break;
    case AND_SHIFT_ONES32: {
        anvil_value_t *shifted = anvil_build_shl(ctx, b, anvil_const_i32(ctx, 3), "s");
        value = anvil_build_and(ctx, a, anvil_build_xor(ctx, shifted, anvil_const_i32(ctx, -1), "ns"), "r");
        break;
    }
    case INSERT_NOT32: {
        anvil_value_t *kept = anvil_build_and(ctx, a, anvil_const_u32(ctx, ~0xff0u), "kept");
        anvil_value_t *field = anvil_build_and(ctx, anvil_build_shl(ctx, b, anvil_const_u32(ctx, 4), "s"), anvil_const_u32(ctx, 0xff0u), "field");
        value = anvil_build_not(ctx, anvil_build_or(ctx, kept, field, "i"), "r");
        break;
    }
    case MUL_LOAD: {
        anvil_value_t *wide = anvil_build_sext(ctx, a, i64, "wa");
        value = anvil_build_mul(ctx, wide, anvil_build_load(ctx, i64, c, "q"), "r");
        break;
    }
    case AND_NOT_LOAD: {
        anvil_value_t *mask = anvil_build_not(ctx, a, "na");
        value = anvil_build_and(ctx, mask, anvil_build_load(ctx, u64, c, "q"), "r");
        break;
    }
    case NAND_LOAD:
        value = anvil_build_not(ctx, anvil_build_and(ctx, a, anvil_build_load(ctx, u64, c, "q"), "ab"), "r");
        break;
    case INSERT_LOAD64: {
        anvil_value_t *kept = anvil_build_and(ctx, a, anvil_const_u64(ctx, UINT64_C(0xffffffff00000000)), "kept");
        value = anvil_build_or(ctx, kept, anvil_build_zext(ctx, anvil_build_load(ctx, u32, c, "q"), u64, "field"), "r");
        break;
    }
    }
    anvil_build_ret(ctx, value);
    return func;
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    const char *line;      /* a line starting so ... */
    const char *operands;  /* ... and holding this */
    const char *absent;    /* no line starts so (NULL: unchecked) */
} idiom_case_t;

#define Z "         "

static const idiom_case_t cases[] = {
    /* Complemented operands. */
    {ANVIL_ARCH_ARM64, 0, AND_NOT32, "\tbic w", NULL, "\tmvn "},
    {ANVIL_ARCH_ARM64, 0, AND_NOT64, "\tbic x", NULL, "\tmvn "},
    {ANVIL_ARCH_ARM64, 0, OR_NOT32, "\torn w", NULL, "\tmvn "},
    {ANVIL_ARCH_ARM64, 0, XOR_NOT32, "\teon w", NULL, "\tmvn "},
    {ANVIL_ARCH_ARM64, 0, XOR_ONES32, "\tbic w", NULL, "\teor "},
    {ANVIL_ARCH_ARM64, 0, EQV32, "\teon w", NULL, "\tmvn "},
    {ANVIL_ARCH_PPC64LE, 0, AND_NOT32, "\tandc ", NULL, "\tnor "},
    {ANVIL_ARCH_PPC64, 0, AND_NOT64, "\tandc ", NULL, "\tnor "},
    /* A register pair: one complement pending at a time, the other word's
     * printed (nor) and read. */
    {ANVIL_ARCH_PPC32, 0, AND_NOT64, "\tandc ", NULL, NULL},
    {ANVIL_ARCH_PPC32, 0, AND_NOT64, "\tnor ", NULL, NULL},
    {ANVIL_ARCH_PPC32, 0, OR_NOT32, "\torc ", NULL, "\tnor "},
    {ANVIL_ARCH_PPC64LE, 0, XOR_NOT32, "\teqv ", NULL, "\tnor "},
    {ANVIL_ARCH_PPC64LE, 0, NAND32, "\tnand ", NULL, "\tand "},
    {ANVIL_ARCH_PPC64LE, 0, NOR64, "\tnor ", NULL, "\tor "},
    {ANVIL_ARCH_PPC32, 0, EQV32, "\teqv ", NULL, "\txor "},
    /* The compare with zero takes the complement's record form. */
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, AND_NOT_TESTED64, "\tandc. ", NULL, "\tcmpdi "},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, AND_NOT_TESTED64, "\tandc. ", NULL, "\tcmpdi "},
    {ANVIL_ARCH_PPC32, 0, AND_NOT_TESTED32, "\tandc. ", NULL, "\tcmpwi "},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, NOR_TESTED64, "\tnor. ", NULL, "\tcmpdi "},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, AND_NOT32, "\tandnl ", NULL, "\tnotl "},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, AND_NOT64, "\tandnq ", NULL, "\tnotq "},
    /* Without BMI1: not and and, the not in place (no self-move). */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, AND_NOT32, "\tnotl ", NULL, "\tandn"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, AND_NOT32, "\tandnl ", NULL, "\tnotl "},
    /* One complement pending at a time: one word's andn, the other's not. */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, AND_NOT64, "\tandnl ", NULL, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, AND_NOT64, "\tnotl ", NULL, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, AND_NOT32, "\tnotl ", NULL, "\tandn"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, AND_NOT32, "\tandl ", NULL, "\tmovl %esi, %esi"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, AND_NOT64, Z "NCGRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, OR_NOT32, Z "OCRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, XOR_NOT32, Z "NXRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, NAND32, Z "NNRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, NOR64, Z "NOGRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, EQV32, Z "NXRK ", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, AND_NOT64, Z "XG ", NULL, Z "NCGRK "},
    /* Field inserts. */
    {ANVIL_ARCH_ARM64, 0, INSERT_MID32, "\tbfi w", ", #4, #8", "\torr "},
    {ANVIL_ARCH_ARM64, 0, INSERT_LOW32, "\tbfxil w", ", #0, #8", "\torr "},
    {ANVIL_ARCH_ARM64, 0, INSERT_MID64, "\tbfi x", ", #8, #16", "\torr "},
    {ANVIL_ARCH_PPC64LE, 0, INSERT_MID32, "\trlwimi ", ", 4, 20, 27", "\tor "},
    {ANVIL_ARCH_PPC32, 0, INSERT_WRAP32, "\trlwimi ", ", 0, 28, 3", "\tor "},
    /* 64-bit: a wrapping mask copies the rotated word into the high word, cleared after. */
    {ANVIL_ARCH_PPC64LE, 0, INSERT_WRAP32, "\trlwimi ", ", 0, 28, 3", "\tor "},
    {ANVIL_ARCH_PPC64LE, 0, INSERT_WRAP32, "\trldicl ", ", 0, 32", NULL},
    {ANVIL_ARCH_PPC64, 0, WRAP32, "\trldicl ", ", 0, 32", NULL},
    {ANVIL_ARCH_PPC64, 0, INSERT_MID64, "\trldimi ", ", 8, 40", "\tor "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, INSERT_MID64, Z "RISBG ", ",40,55,8", Z "OGR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, INSERT_MID32, Z "RISBG ", ",52,59,4", Z "OR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, INSERT_MID64, Z "OGR ", NULL, Z "RISBG "},
    /* Two words packed: one insert, the zero extension of the low word
     * replaced with the field; x86 (no insert) shifts the high word without
     * extending it, word pairs copy the words. */
    {ANVIL_ARCH_ARM64, 0, PACK64, "\tbfi x0, x1", ", #32, #32", "\torr "},
    {ANVIL_ARCH_ARM64, 0, PACK64_MASKED, "\tbfi x0, x1", ", #32, #32", "\torr "},
    {ANVIL_ARCH_PPC64LE, 0, PACK64, "\trldimi %r3, %r4", ", 32, 0", "\tor "},
    {ANVIL_ARCH_PPC64, 0, PACK64_MASKED, "\trldimi %r3, %r4", ", 32, 0", "\tor "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, PACK64, Z "RISBG ", ",0,31,32", Z "OGR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, PACK64_MASKED, Z "RISBG ", ",0,31,32", Z "OGR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, PACK64, Z "OGR ", NULL, Z "RISBG "},
    {ANVIL_ARCH_X86_64, 0, PACK64, "\tshlq $32, %rsi", NULL, "\tmovl %esi"},
    {ANVIL_ARCH_X86_64, 0, PACK64, "\torq %rsi, %rax", NULL, "\tmovq "},
    {ANVIL_ARCH_X86, 0, PACK64, "\tmovl 4(%esp), %eax", NULL, "\torl "},
    {ANVIL_ARCH_X86, 0, PACK64_MASKED, "\tmovl 12(%esp), %edx", NULL, "\tandl "},
    {ANVIL_ARCH_X86, 0, PACK64_MASKED, "\tmovl 4(%esp), %eax", NULL, "8(%esp)"},
    {ANVIL_ARCH_PPC32, 0, PACK64, "\tmr %r", NULL, "\tor "},
    {ANVIL_ARCH_S390, 0, PACK64_MASKED, Z "LR ", NULL, Z "OR "},
    /* A zero extension shifted left. */
    {ANVIL_ARCH_ARM64, 0, ZEXT_SHL, "\tubfiz x", ", #3, #32", "\tlsl "},
    {ANVIL_ARCH_ARM64, 0, ZEXT_SHL_XOR, "\teor x", ", lsl #3", "\tubfiz "},
    {ANVIL_ARCH_X86, 0, ZEXT_SHL, "\tshrl $29", NULL, "\torl "},
    {ANVIL_ARCH_PPC32, 0, ZEXT_SHL, "\tsrwi ", ", 29", "\tor "},
    {ANVIL_ARCH_S390, 0, ZEXT_SHL, Z "SRL ", ",29", Z "OR "},
    {ANVIL_ARCH_S370, 0, ZEXT_SHL, Z "SRL ", ",29", Z "OR "},
    {ANVIL_ARCH_X86, 0, ZEXT_SHR, "\tshrl $3", NULL, "\torl "},
    {ANVIL_ARCH_PPC32, 0, ZEXT_SHR, "\tsrwi ", ", 3", "\tor "},
    {ANVIL_ARCH_S390, 0, ZEXT_SHR, Z "SRL ", ",3", Z "OR "},
    {ANVIL_ARCH_S370, 0, ZEXT_SHR, Z "SRL ", ",3", Z "OR "},
    {ANVIL_ARCH_PPC64LE, 0, ZEXT_SHL, "\trldic ", ", 3, 29", "\tsldi "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ZEXT_SHL, Z "RISBG ", ",29,188,3", Z "LLGFR "},
    /* Wrapping masks. */
    {ANVIL_ARCH_PPC64LE, 0, WRAP32, "\trlwinm ", ", 0, 28, 19", "\tand "},
    {ANVIL_ARCH_PPC32, 0, WRAP32, "\trlwinm ", ", 0, 28, 19", "\trldicl "},
    {ANVIL_ARCH_PPC64, 0, WRAP64, "\trldicl ", ", 8, 48", "\tlis "},
    {ANVIL_ARCH_PPC64LE, 0, MIDDLE64, "\trldicr ", ", 0, 47", "\tlis "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, WRAP64, Z "RISBG ", ",56,135,0", Z "NG "},
    {ANVIL_ARCH_ARM64, 0, WRAP64, "\tand x", "#0xff000000000000ff", "\tmov "},
    /* Absolute values. */
    {ANVIL_ARCH_X86_64, 0, ABS32, "\tcmovsl ", NULL, "\tcmp"},
    {ANVIL_ARCH_X86_64, 0, ABS64, "\tcmovsq ", NULL, "\ttest"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ABS32, "\tcmovsl ", NULL, "\tj"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ABS32, "\tsarl $31", NULL, "\tcmov"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ABS64, "\tsarl $31", NULL, "\tj"},
    {ANVIL_ARCH_ARM64, 0, ABS32, "\tcneg w", ", mi", "\tcsel "},
    {ANVIL_ARCH_ARM64, 0, ABS64, "\tcneg x", ", mi", "\tcsel "},
    {ANVIL_ARCH_PPC64LE, 0, ABS32, "\tsrawi %r0, ", ", 31", "\tisel "},
    {ANVIL_ARCH_PPC64, 0, ABS64, "\tsradi %r0, ", ", 63", "\tisel "},
    {ANVIL_ARCH_PPC32, 0, ABS64, "\tsrawi ", ", 31", "\tisel "},
    /* The MVS linkages leave the fixed-point overflow unmasked, where LPR
     * of the most negative value would interrupt: the sign mask, its XOR
     * and a logical subtract (Linux s390x's LPR/LPGR: systemz_elf_regression). */
    {ANVIL_ARCH_ZARCH, 0, ABS32, Z "SRA ", ",31", Z "LPR "},
    {ANVIL_ARCH_ZARCH, 0, ABS64, Z "SRAG ", ",63", Z "LPGR "},
    {ANVIL_ARCH_S390, 0, ABS32, Z "SRA ", ",31", Z "LPR "},
    {ANVIL_ARCH_S370, 0, ABS32, Z "SRA ", ",31", Z "LPR "},
    {ANVIL_ARCH_S390, 0, ABS64, Z "SRA ", ",31", Z "LCR "},
    /* An absolute value whose negation is no-wrap is never negative: its
     * quotient by 4 a logical shift (no rounding fixup), its sign extension
     * a zero extension. */
    {ANVIL_ARCH_X86_64, 0, ABS_DIVIDED, "\tshrl $2", NULL, "\tsarl"},
    {ANVIL_ARCH_X86_64, 0, ABS_WIDENED, "\tcmovsl ", NULL, "\tmovslq"},
    {ANVIL_ARCH_X86, 0, ABS_DIVIDED, "\tshrl $2", NULL, "\tsarl"},
    {ANVIL_ARCH_X86, 0, ABS_WIDENED, "\txorl %edx, %edx", NULL, "\tsarl"},
    {ANVIL_ARCH_ARM64, 0, ABS_DIVIDED, "\tlsr w0, ", ", #2", "\tasr"},
    {ANVIL_ARCH_ARM64, 0, ABS_WIDENED, "\tcneg w0, ", NULL, "\tsxtw"},
    {ANVIL_ARCH_PPC32, 0, ABS_DIVIDED, "\tsrwi %r3, ", ", 2", "\taddze"},
    {ANVIL_ARCH_PPC32, 0, ABS_WIDENED, "\tli %r3, 0", NULL, NULL},
    {ANVIL_ARCH_PPC64, 0, ABS_DIVIDED, "\tsrwi %r3, ", ", 2", "\taddze"},
    {ANVIL_ARCH_PPC64, 0, ABS_WIDENED, "\trldicl %r3, ", ", 0, 32", "\textsw"},
    {ANVIL_ARCH_PPC64LE, 0, ABS_WIDENED, "\trldicl %r3, ", ", 0, 32", "\textsw"},
    {ANVIL_ARCH_ZARCH, 0, ABS_DIVIDED, Z "SRL ", ",2", Z "SRA   R2"},
    {ANVIL_ARCH_ZARCH, 0, ABS_WIDENED, Z "LLGFR ", NULL, Z "LGFR "},
    {ANVIL_ARCH_S390, 0, ABS_WIDENED, Z "LA    R3,0", NULL, NULL},
    {ANVIL_ARCH_S370, 0, ABS_DIVIDED, Z "SRL ", ",2", Z "SRA   R2"},
    {ANVIL_ARCH_M68K, 0, ABS_DIVIDED, "\tlsr.l #2", NULL, "\tasr.l #2"},
    {ANVIL_ARCH_M68K, 0, ABS_WIDENED, "\tmoveq #0,%d0", NULL, NULL},
    /* The sign bit shifted down or across, no compare (codegen preparation). */
    {ANVIL_ARCH_X86_64, 0, SIGN_BIT32, "\tshrl $31", NULL, "\tset"},
    {ANVIL_ARCH_X86_64, 0, SIGN_SPREAD64, "\tsarq $63", NULL, "\tset"},
    {ANVIL_ARCH_X86, 0, SIGN_BIT_WIDE, "\tshrl $31", NULL, "\tset"},
    {ANVIL_ARCH_X86, 0, SIGN_SPREAD64, "\tsarl $31", NULL, "\tset"},
    {ANVIL_ARCH_ARM64, 0, SIGN_BIT32, "\tlsr w0, w0, #31", NULL, "\tcset"},
    {ANVIL_ARCH_ARM64, 0, SIGN_SPREAD64, "\tasr x0, x0, #63", NULL, "\tcset"},
    {ANVIL_ARCH_PPC32, 0, SIGN_BIT_WIDE, "\tsrwi ", ", 31", "\tmfcr"},
    {ANVIL_ARCH_PPC32, 0, SIGN_SPREAD64, "\tsrawi ", ", 31", "\tmfcr"},
    {ANVIL_ARCH_PPC64, 0, SIGN_BIT32, "\tsrwi ", ", 31", "\tmfocrf"},
    {ANVIL_ARCH_PPC64, 0, SIGN_SPREAD64, "\tsradi ", ", 63", "\tmfocrf"},
    {ANVIL_ARCH_PPC64LE, 0, SIGN_BIT_WIDE, "\tsrwi ", ", 31", "\tisel"},
    {ANVIL_ARCH_ZARCH, 0, SIGN_BIT_WIDE, Z "SRL ", ",31", Z "C"},
    {ANVIL_ARCH_ZARCH, 0, SIGN_SPREAD64, Z "SRAG ", ",63", Z "C"},
    {ANVIL_ARCH_S390, 0, SIGN_BIT32, Z "SRL ", ",31", Z "C"},
    {ANVIL_ARCH_S390, 0, SIGN_SPREAD64, Z "SRA ", ",31", Z "C"},
    {ANVIL_ARCH_S370, 0, SIGN_BIT32, Z "SRL ", ",31", Z "C"},
    {ANVIL_ARCH_M68K, 0, SIGN_BIT32, "\tlsr.l ", NULL, "\ttst"},
    {ANVIL_ARCH_M68K, 0, SIGN_SPREAD64, "\tasr.l ", NULL, "\tcmp"},
    /* Products of extended words. */
    {ANVIL_ARCH_ARM64, 0, MUL_SIGNED, "\tsmull x", ", w", "\tsxtw "},
    {ANVIL_ARCH_ARM64, 0, MUL_UNSIGNED, "\tumull x", ", w", "\tmul "},
    {ANVIL_ARCH_ARM64, 0, MUL_ADD, "\tsmaddl x", ", w", "\tmadd "},
    {ANVIL_ARCH_ARM64, 0, MUL_SUB, "\tsmsubl x", ", w", "\tmsub "},
    {ANVIL_ARCH_ARM64, 0, MUL_UADD, "\tumaddl x", ", w", "\tmadd "},
    {ANVIL_ARCH_ARM64, 0, MUL_USUB, "\tumsubl x", ", w", "\tmsub "},
    {ANVIL_ARCH_ZARCH, 0, MUL_SIGNED, Z "MSGFR ", NULL, Z "MSGR "},
    {ANVIL_ARCH_ZARCH, 0, MUL_UNSIGNED, Z "MSGR ", NULL, Z "MSGFR "},
    {ANVIL_ARCH_ZARCH, 0, MUL_BY_1000, Z "MGHI ", ",1000", Z "MSGFR "},
    /* PowerPC 64-bit: mullw leaves the whole signed product (no extsw); no
     * unsigned form.  Of words already extended mulld stays, free to become
     * maddld (POWER9).  PowerPC 32-bit multiplies a register pair. */
    {ANVIL_ARCH_PPC64LE, 0, MUL_COMPUTED, "\tmullw ", NULL, "\textsw "},
    {ANVIL_ARCH_PPC64, 0, MUL_COMPUTED, "\tmullw ", NULL, "\tmulld "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_ONE_COMPUTED, "\tmullw ", NULL, "\textsw "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_MIXED, "\tmulld ", NULL, "\tmullw "},
    /* Words extended already but kept in their registers: each extension a mr. */
    {ANVIL_ARCH_PPC64LE, 0, MUL_KEPT, "\tmullw ", NULL, "\tmr "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_UNSIGNED, "\tmulld ", NULL, "\tmullw "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_SIGNED, "\tmulld ", NULL, "\tmullw "},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, MUL_ADD, "\tmaddld ", NULL, "\tmullw "},
    {ANVIL_ARCH_PPC32, 0, MUL_COMPUTED, "\tmulhw ", NULL, NULL},
    /* Folds meeting: each instruction printed once, by one of them. */
    {ANVIL_ARCH_ARM64, 0, XOR_SHIFT_NOT32, "\teor w", ", lsl #3", "\teon "},
    {ANVIL_ARCH_ARM64, 0, AND_SHIFT_ONES32, "\teor w", ", lsl #3", "\tbic "},
    {ANVIL_ARCH_ARM64, 0, INSERT_NOT32, "\tbfi w", ", #4, #8", "\teon "},
    {ANVIL_ARCH_PPC64LE, 0, INSERT_NOT32, "\trlwimi ", ", 4, 20, 27", NULL},
    {ANVIL_ARCH_PPC32, 0, INSERT_NOT32, "\trlwimi ", ", 4, 20, 27", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, INSERT_NOT32, Z "RISBG ", ",52,59,4", Z "NORK "},
    {ANVIL_ARCH_ZARCH, 0, MUL_LOAD, Z "MSG ", "0(,R3)", Z "MSGFR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, AND_NOT_LOAD, Z "LG    R3,0(,R3)", NULL, Z "NG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, AND_NOT_LOAD, Z "NCGRK ", NULL, NULL},
    /* A load read by a logic operation a z15 complement fold prints stays
     * a register (NNGRK reads two), not a storage operand with XG of a
     * literal after: whichever comes first, as the incoming arguments of
     * AND_NOT64 and NAND32. */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, NAND_LOAD, Z "LG    R3,0(,R3)", NULL, Z "XG "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, NAND_LOAD, Z "NNGRK ", NULL, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, INSERT_LOAD64, Z "L     R3,0(,R3)", NULL, Z "LLGF "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, INSERT_LOAD64, Z "RISBG ", ",32,63,0", NULL},
    {ANVIL_ARCH_ARM64, 0, INSERT_LOAD64, "\tldr w", NULL, "\tbfxil x0, x0"},
    {ANVIL_ARCH_ARM64, 0, INSERT_LOAD64, "\tbfxil x", ", #0, #32", NULL},
};

static char *generate(anvil_arch_t arch, anvil_cpu_model_t cpu, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = NULL;
    build(ctx, &module, shape);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* Where shifts take a cycle a bit (the 68000 and 68010) the sign bit
 * comes through the extend bit, register `r` throughout: `add.l r,r` and
 * `subx.l r,r` (r = 0 - sign), then for the logical shift `neg.l r`, and
 * no shift by a count. */
static bool m68k_sign_sequence(const char *text, bool logical)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        char reg[8], second[8], third[8], fourth[8], fifth[8];
        if (sscanf(line, "\tadd.l %7[^,],%7[^\n]", reg, second) != 2 || strcmp(reg, second) != 0)
            continue;
        const char *next = strchr(line, '\n') ? strchr(line, '\n') + 1 : "";
        if (sscanf(next, "\tsubx.l %7[^,],%7[^\n]", third, fourth) != 2 || strcmp(third, reg) != 0 || strcmp(fourth, reg) != 0)
            continue;
        const char *after = strchr(next, '\n') ? strchr(next, '\n') + 1 : "";
        bool negated = sscanf(after, "\tneg.l %7[^\n]", fifth) == 1 && strcmp(fifth, reg) == 0;
        return negated == logical && !has_line(text, "\tlsr.l", NULL) && !has_line(text, "\tasr.l", NULL) && (logical || !has_line(text, "\tneg.l", NULL));
    }
    return false;
}

static void test_m68k_sign_shift(void)
{
    const anvil_cpu_model_t cpus[] = {ANVIL_CPU_M68K_68000, ANVIL_CPU_M68K_68010};
    for (size_t c = 0; c < sizeof(cpus) / sizeof(cpus[0]); c++) {
        for (int logical = 0; logical < 2; logical++) {
            char *assembly = generate(ANVIL_ARCH_M68K, cpus[c], logical ? SIGN_BIT32 : SIGN_SPREAD64);
            bool ok = assembly && m68k_sign_sequence(assembly, logical);
            char message[120];
            snprintf(message, sizeof(message), "m68k cpu %d: the sign %s through the extend bit", (int)cpus[c], logical ? "bit" : "spread");
            CHECK(ok, message);
            if (!ok && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
        }
    }
}

static void test_idioms(void)
{
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const idiom_case_t *test = &cases[c];
        char *assembly = generate(test->arch, test->cpu, test->shape);
        bool ok = assembly && has_line(assembly, test->line, test->operands) && (!test->absent || !has_line(assembly, test->absent, NULL));
        char message[200];
        snprintf(message, sizeof(message), "case %zu (arch %d, cpu %d, shape %d): `%s...%s`", c, (int)test->arch, (int)test->cpu, (int)test->shape,
                 test->line, test->operands ? test->operands : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

/* ABS through the builder: integer scalars and vectors only, constants
 * folded (the most negative value is itself), known bits (|x << 2| & 3 is
 * 0). */
static void test_builder(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "abs");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *folded = anvil_func_create(module, "folded", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(folded));
    CHECK(!anvil_build_abs(ctx, anvil_const_f64(ctx, -1.0), "f"), "abs rejects floating point");
    CHECK(!anvil_build_abs(ctx, anvil_const_i1(ctx, true), "b"), "abs rejects i1");
    anvil_ctx_clear_error(ctx);
    anvil_value_t *minimum = anvil_build_abs(ctx, anvil_const_i32(ctx, INT32_MIN), "m");
    anvil_value_t *five = anvil_build_abs(ctx, anvil_const_i32(ctx, -5), "five");
    anvil_build_ret(ctx, anvil_build_xor(ctx, minimum, five, "both"));
    anvil_func_t *bits = anvil_func_create(module, "bits", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(bits));
    anvil_value_t *quad = anvil_build_shl(ctx, anvil_func_get_param(bits, 0), anvil_const_i32(ctx, 2), "quad");
    anvil_build_ret(ctx, anvil_build_and(ctx, anvil_build_abs(ctx, quad, "a"), anvil_const_i32(ctx, 3), "low"));
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    /* INT32_MIN ^ 5. */
    bool constant = generated && has_line(assembly, "\tmovl $-2147483643, %eax", NULL);
    bool known = generated && has_line(assembly, "\txorl %eax, %eax", NULL) && !has_line(assembly, "\tcmovs", NULL);
    CHECK(constant, "abs of constants folds, the minimum to itself");
    CHECK(known, "abs keeps known low zeros");
    if (!constant || !known)
        fprintf(stderr, "%s\n", assembly ? assembly : "(no assembly)");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* *p = abs(*p) on four i32 lanes: one instruction where the vector unit
 * has it, else (x ^ s) - s with s an arithmetic shift of the lanes. */
static void test_lanes(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *line;
    } lanes_cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_CORE2, "\tpabsd "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "\tvpabsd "},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "\tpsrad "},
        {ANVIL_ARCH_ARM64, 0, "\tabs v"},
    };
    for (size_t c = 0; c < sizeof(lanes_cases) / sizeof(lanes_cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(lanes_cases[c].arch, NULL);
        if (lanes_cases[c].cpu)
            anvil_ctx_set_cpu(ctx, lanes_cases[c].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "lanes");
        anvil_type_t *lanes = anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, lanes)};
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *pointer = anvil_func_get_param(func, 0);
        anvil_build_store(ctx, anvil_build_abs(ctx, anvil_build_load(ctx, lanes, pointer, "v"), "a"), pointer);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool ok = generated && has_line(assembly, lanes_cases[c].line, NULL);
        char message[120];
        snprintf(message, sizeof(message), "lanes case %zu (arch %d): abs of i32 lanes", c, (int)lanes_cases[c].arch);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The line after the label the ABS branch form prints ("_abs_" in it). */
static const char *after_abs_label(const char *text)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        if (*line != '\t' && end && end[-1] == ':' && strstr(line, "_abs_") && strstr(line, "_abs_") < end)
            return end + 1;
    }
    return NULL;
}

/* Under register pressure: the operand of abs read later (so no printer
 * scratch) but spilled, reloaded into the result's register; test and
 * branch then, never cmovs from the register it overwrote.  On x86-64 the
 * skip path also clears the upper half, which a 32-bit result zero-extended
 * to 64 bits relies on (its ZEXT prints nothing): `after_label` is the
 * move onto itself expected there, NULL for none checked. */
static void test_abs_reload(anvil_arch_t arch, anvil_cpu_model_t cpu, int count, const char *after_label)
{
    enum { MOST = 24 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "reload");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *result = after_label ? i64 : i32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *values[MOST];
    for (int i = 0; i < count && i < MOST; i++) {
        anvil_value_t *index = anvil_const_i32(ctx, i);
        values[i] = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "at"), "v");
    }
    anvil_value_t *absolute = anvil_build_abs(ctx, values[0], "abs");
    anvil_value_t *product = values[1];
    for (int round = 0; round < 3; round++)
        for (int i = 2; i < count && i < MOST; i++)
            product = anvil_build_mul(ctx, product, anvil_build_xor(ctx, values[i], values[i - 1], "x"), "p");
    if (after_label) {
        anvil_value_t *mixed = anvil_build_zext(ctx, anvil_build_xor(ctx, product, values[0], "m"), i64, "u");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_zext(ctx, absolute, i64, "w"), mixed, "r"));
    } else
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_xor(ctx, product, absolute, "y"), values[0], "r"));
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, "\tjns ", "_abs_") &&
              !has_line(assembly, "\tcmovsl ", NULL);
    const char *next = ok ? after_abs_label(assembly) : NULL;
    if (after_label) {
        const char *source = next && strncmp(next, after_label, strlen(after_label)) == 0 ? next + strlen(after_label) : NULL;
        const char *comma = source ? strchr(source, ',') : NULL;
        size_t name = comma ? (size_t)(comma - source) : 0;
        ok = comma && strncmp(comma, ", ", 2) == 0 && strncmp(comma + 2, source, name) == 0 && comma[2 + name] == '\n';
    }
    char message[120];
    snprintf(message, sizeof(message), "arch %d: abs of an operand reloaded into the result's register branches", (int)arch);
    CHECK(ok, message);
    if (!ok)
        fprintf(stderr, "%s\n", assembly ? assembly : "(no assembly)");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The sign-spread absolute value (a register pair on PowerPC 32-bit)
 * under every allocation failure: the select stays, or the whole rewrite
 * is there; the IR verifies either way. */
static void test_abs_allocation(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 80 && !completed; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC32, NULL);
        anvil_module_t *module = NULL;
        anvil_func_t *func = build(ctx, &module, ABS64);
        anvil_instr_t *select = func->entry->last->operands[0]->data.instr;
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t status = anvil_pass_const_fold(func);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        bool valid = anvil_func_verify(func, error, sizeof(error)) && (select->op == ANVIL_OP_SELECT || select->op == ANVIL_OP_SUB);
        completed = select->op == ANVIL_OP_SUB && status == ANVIL_PASS_RUN_CHANGED;
        char message[300];
        snprintf(message, sizeof(message), "abs under allocation failure %zu: status %d, %s", allowance, (int)status, error);
        CHECK(valid, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "abs rewrite completes once allocation succeeds");
}

/* MachineIR on i386 with BMI1: a constant (15: neither the AND's identity
 * nor zero, which fold) defined first, then eight products live across
 * ~c & c.  The allocator spills the constant and
 * rematerializes it at each reader; the AND's copy, which the AND takes as
 * an immediate, is never printed, so no andn may read its register. */
static void test_complement_rematerialized(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("f");
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), constant = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    bool built = anvil_mir_set_live_in(fn, x, true) && anvil_mir_set_fixed_reg(fn, x, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, constant, 15);
    anvil_mir_vreg_t values[8];
    anvil_mir_vreg_t previous = x;
    for (int i = 0; i < 8; i++) {
        values[i] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t factors[] = {previous, x};
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, values[i], factors, 2);
        previous = values[i];
    }
    anvil_mir_vreg_t inverse = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), cleared = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t one[] = {constant}, both[] = {constant, inverse};
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_NOT, inverse, one, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_AND, cleared, both, 2);
    anvil_mir_vreg_t sum = cleared;
    for (int i = 0; i < 8; i++) {
        anvil_mir_vreg_t next = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), terms[] = {sum, values[i]};
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, next, terms, 2);
        sum = next;
    }
    anvil_mir_vreg_t ret[] = {sum};
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret, 1);
    anvil_mir_func_set_cpu_features(fn, ANVIL_FEATURE_X86_BMI1 | ANVIL_FEATURE_X86_CMOV);
    char *text = NULL;
    size_t length = 0;
    bool ok = built && anvil_x86_regalloc_mir(fn) && anvil_x86_emit_mir(fn, &text, &length) && text && has_line(text, "\tandl $15", NULL) &&
              !has_line(text, "\tandn", NULL);
    CHECK(ok, "no andn reads a rematerialized constant the AND takes as an immediate");
    if (!ok)
        fprintf(stderr, "%s\n", text ? text : "(no assembly)");
    free(text);
    anvil_mir_func_destroy(fn);
}

/* MachineIR on i386 whose CPU features have CMOV, printed with a feature
 * set that lacks it: the printer takes the ABS row the allocator planned
 * its scratch for (the MIR's features, cmovs), never the sar form, whose
 * scratch the allocator may not have kept free. */
static void test_abs_row_follows_mir_features(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("f");
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), kept = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t absolute = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t operand[] = {x}, terms[] = {absolute, kept}, ret[] = {sum};
    bool built = anvil_mir_set_live_in(fn, x, true) && anvil_mir_set_fixed_reg(fn, x, 0) && anvil_mir_set_live_in(fn, kept, true) &&
                 anvil_mir_set_fixed_reg(fn, kept, 2) && anvil_mir_add_scalar(fn, ANVIL_OP_ABS, absolute, operand, 1, 32) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, terms, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret, 1);
    anvil_mir_func_set_cpu_features(fn, ANVIL_FEATURE_X86_CMOV);
    char *text = NULL;
    size_t length = 0;
    bool ok = built && anvil_x86_regalloc_mir(fn) && anvil_x86_emit_mir_features(fn, NULL, ANVIL_ABI_SYSV, ANVIL_SYNTAX_GAS, 0, &text, &length) && text &&
              has_line(text, "\tcmovsl ", NULL) && !has_line(text, "\tsarl ", NULL);
    CHECK(ok, "i386 ABS prints the row the MIR's features chose, not the printer's");
    if (!ok)
        fprintf(stderr, "%s\n", text ? text : "(no assembly)");
    free(text);
    anvil_mir_func_destroy(fn);
}

/* Under register pressure, a constant 5 read by a NOT and by a MUL whose
 * product an ADD reads, rematerialized next to the MUL, which takes it as
 * a shift and add (ARM64) or an immediate (PowerPC).  The multiply-add
 * fold (madd, maddld) must not read the copy's register, which nothing
 * writes. */
static anvil_mir_func_t *multiply_add_pressure(void)
{
    enum { CHAIN = 28 };
    anvil_mir_func_t *fn = anvil_mir_func_create("f");
    if (!fn)
        return NULL;
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), five = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    bool built = anvil_mir_set_live_in(fn, x, true) && anvil_mir_set_fixed_reg(fn, x, 3) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, five, 5);
    anvil_mir_vreg_t values[CHAIN];
    anvil_mir_vreg_t previous = x;
    for (int i = 0; i < CHAIN; i++) {
        values[i] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t factors[] = {previous, x};
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, values[i], factors, 2);
        previous = values[i];
    }
    anvil_mir_vreg_t inverse = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), product = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t one[] = {five}, factors[] = {previous, five}, terms[] = {product, inverse};
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_NOT, inverse, one, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, product, factors, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, terms, 2);
    for (int i = 0; i < CHAIN; i++) {
        anvil_mir_vreg_t next = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), pair[] = {sum, values[i]};
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, next, pair, 2);
        sum = next;
    }
    anvil_mir_vreg_t ret[] = {sum};
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret, 1);
    if (!built) {
        anvil_mir_func_destroy(fn);
        return NULL;
    }
    return fn;
}

static void test_multiply_add_rematerialized(void)
{
    anvil_mir_func_t *fn = multiply_add_pressure();
    char *text = NULL;
    size_t length = 0;
    bool ok = fn && anvil_arm64_regalloc_mir(fn) && anvil_arm64_emit_mir(fn, &text, &length) && text && has_line(text, "\tadd x", ", lsl #2") &&
              !has_line(text, "\tmadd", NULL);
    CHECK(ok, "ARM64: no madd reads a rematerialized constant the MUL takes as a shift and add");
    if (!ok)
        fprintf(stderr, "%s\n", text ? text : "(no assembly)");
    free(text);
    anvil_mir_func_destroy(fn);
    fn = multiply_add_pressure();
    text = NULL;
    anvil_cpu_features_t power9 = anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER9);
    ok = fn && anvil_ppc_regalloc_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, power9) &&
         anvil_ppc_emit_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, power9, &text, &length) && text && has_line(text, "\tmulli ", ", 5") &&
         !has_line(text, "\tmaddld", NULL);
    CHECK(ok, "PowerPC POWER9: no maddld reads a rematerialized constant the MUL takes as an immediate");
    if (!ok)
        fprintf(stderr, "%s\n", text ? text : "(no assembly)");
    free(text);
    anvil_mir_func_destroy(fn);
}

/* ARM64: a walk over u64 words whose pointer a folded operation reads
 * (n = ~p then n & q as bic; p & ~0xff0 under an insert of the loaded word
 * as bfi; p << 3 as eor's shifted operand) before the load through it: the
 * load must not write the pointer back (post-index) ahead of the fold. */
static void test_post_index_folds(void)
{
    static const struct {
        int shape;
        const char *fold;
        const char *operands;
    } walks[] = {{0, "\tbic x", NULL}, {1, "\tbfi x", ", #4, #8"}, {2, "\teor x", ", lsl #3"}};
    for (size_t w = 0; w < sizeof(walks) / sizeof(walks[0]); w++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "walk");
        anvil_type_t *u64 = anvil_type_u64(ctx), *pointer = anvil_type_ptr(ctx, u64);
        anvil_type_t *params[] = {pointer, pointer, u64};
        anvil_func_t *func = anvil_func_create(module, "walk", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header");
        anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *at = anvil_build_phi(ctx, pointer, "p"), *sum = anvil_build_phi(ctx, u64, "s");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, at, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *address = anvil_build_ptrtoint(ctx, at, u64, "address"), *next_sum;
        if (walks[w].shape == 0) {
            anvil_value_t *inverse = anvil_build_not(ctx, address, "n");
            anvil_value_t *value = anvil_build_load(ctx, u64, at, "v");
            next_sum = anvil_build_add(ctx, sum, anvil_build_add(ctx, value, anvil_build_and(ctx, inverse, anvil_func_get_param(func, 2), "m"), "t"), "s2");
        } else if (walks[w].shape == 1) {
            anvil_value_t *kept = anvil_build_and(ctx, address, anvil_const_u64(ctx, ~UINT64_C(0xff0)), "kept");
            anvil_value_t *value = anvil_build_load(ctx, u64, at, "v");
            anvil_value_t *field = anvil_build_and(ctx, anvil_build_shl(ctx, value, anvil_const_u64(ctx, 4), "vs"), anvil_const_u64(ctx, 0xff0), "field");
            anvil_value_t *mixed = anvil_build_xor(ctx, value, anvil_build_or(ctx, kept, field, "i"), "x");
            next_sum = anvil_build_add(ctx, anvil_build_mul(ctx, sum, anvil_const_u64(ctx, 3), "s3"), mixed, "s2");
        } else {
            anvil_value_t *shifted = anvil_build_shl(ctx, address, anvil_const_u64(ctx, 3), "t");
            anvil_value_t *value = anvil_build_load(ctx, u64, at, "v");
            next_sum = anvil_build_add(ctx, anvil_build_mul(ctx, sum, anvil_const_u64(ctx, 3), "s3"), anvil_build_xor(ctx, value, shifted, "x"), "s2");
        }
        anvil_value_t *one = anvil_const_i64(ctx, 1);
        anvil_value_t *next = anvil_build_gep(ctx, u64, at, &one, 1, "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(at, anvil_func_get_param(func, 0), entry);
        anvil_phi_add_incoming(at, next, body);
        anvil_phi_add_incoming(sum, anvil_const_u64(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, walks[w].fold, walks[w].operands) &&
                  !has_line(assembly, "\tldr x", "], #8");
        char message[160];
        snprintf(message, sizeof(message), "walk %zu: no post-indexed load ahead of a fold reading the pointer", w);
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : "(no assembly)");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* u32 f(u32 *p, u64 n): h += p[i] & mask over the n elements (u64 p and
 * h for a 64-bit mask): a loop around the AND. */
static char *generate_masked_loop(anvil_arch_t arch, bool wide, uint64_t mask)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *u64 = anvil_type_u64(ctx), *element = wide ? u64 : anvil_type_u32(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "masks");
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), u64};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, element, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
    anvil_block_t *done = anvil_block_create(func, "done");
    anvil_value_t *zero = wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u64, "i"), *h = anvil_build_phi(ctx, element, "h");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, n, "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, p, &i, 1, "at"), "x");
    anvil_value_t *masked = anvil_build_and(ctx, x, wide ? anvil_const_u64(ctx, mask) : anvil_const_u32(ctx, (uint32_t)mask), "masked");
    anvil_value_t *next_h = anvil_build_add(ctx, h, masked, "h1"), *next_i = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "i1");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), entry);
    anvil_phi_add_incoming(i, next_i, body);
    anvil_phi_add_incoming(h, zero, entry);
    anvil_phi_add_incoming(h, next_h, body);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, h);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* A mask PowerPC prints in two instructions in place (a 32-bit one wrapping
 * on 64-bit PowerPC, rlwinm and the high word's clear; a 64-bit one no form
 * takes) stays in a register in a loop, hoisted out of it: one AND an
 * iteration.  PowerPC 32's wrapping rlwinm is one instruction and stays. */
static void test_masks_in_loops(void)
{
    static const struct {
        anvil_arch_t arch;
        bool wide;
        uint64_t mask;
        const char *line, *operands, *absent, *absent_operands;
    } loops[] = {
        {ANVIL_ARCH_PPC64, false, 0xffffffdfu, "\tand ", NULL, "\trlwinm ", ", 0, 27, 25"},
        {ANVIL_ARCH_PPC64LE, false, 0xffffffdfu, "\tand ", NULL, "\trlwinm ", ", 0, 27, 25"},
        {ANVIL_ARCH_PPC64, true, UINT64_C(0xff000000000000ff), "\tand ", NULL, "\trldicl ", ", 8, 48"},
        {ANVIL_ARCH_PPC32, false, 0xffffffdfu, "\trlwinm ", ", 0, 27, 25", NULL, NULL},
    };
    for (size_t c = 0; c < sizeof(loops) / sizeof(loops[0]); c++) {
        char *assembly = generate_masked_loop(loops[c].arch, loops[c].wide, loops[c].mask);
        bool ok = assembly && has_line(assembly, loops[c].line, loops[c].operands) &&
                  (!loops[c].absent || !has_line(assembly, loops[c].absent, loops[c].absent_operands));
        char message[160];
        snprintf(message, sizeof(message), "masked loop %zu (arch %d): `%s`", c, (int)loops[c].arch, loops[c].line);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

int main(void)
{
    test_idioms();
    test_m68k_sign_shift();
    test_masks_in_loops();
    test_builder();
    test_lanes();
    test_abs_reload(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 8, NULL);
    test_abs_reload(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 18, "\tmovl ");
    test_abs_allocation();
    test_complement_rematerialized();
    test_abs_row_follows_mir_features();
    test_multiply_add_rematerialized();
    test_post_index_folds();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("bit_idiom_regression: all passed\n");
    return 0;
}
