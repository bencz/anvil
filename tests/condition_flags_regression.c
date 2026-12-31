/* Conditions read from the flags on every target: one compare read by two
 * selects and a branch is printed once and never re-tested as a boolean
 * (anvil_mir_isel_flag_readers; SystemZ in HLASM and in the Linux s390x
 * GNU as form alike), an instruction between its readers that
 * would change the flags moves before it or after the last
 * (anvil_mir_gather_flag_readers), a compare with its own readers among
 * them included, and an x86 add printed as lea stays; a ZEXT reader is
 * materialized from the flags (ARM64: cinc where an add reads it); an x86
 * select of a constant moves it into the destination; x86 vector FCMPs
 * take the planned predicates;
 * x & c tested against zero prints as a test under the mask
 * (anvil_mir_isel_and_test); ARM64 selects of x + 1, ~x and -x print
 * csinc, csinv and csneg, -(a < b) csetm, and a difference tested against
 * zero subs; every FCMP predicate feeds a select and a branch from the
 * flags; an i386 PIC symbol address (an add) and a SystemZ spill slot
 * beyond a 12-bit displacement (an add) between readers are never read as
 * the compare's flags; SITOFP and UITOFP of a constant fold, under HFP only
 * where exact; MachineIR gathering sinks no add reading a fixed register
 * (one rises) and leaves one reading a reader's result before a branch
 * where it is; an x86 select of a constant on an FP compare moves it into
 * the destination after the compare where codes decide the register arm
 * (ogt, une), else keeps a register (oeq with the constant in the else
 * arm); atomic operations (x86 lock forms, ARM64 exclusive loops and LSE,
 * PowerPC reservation loops), ARM64 pre-index and post-index accesses,
 * PowerPC update forms and sibling calls between or after a compare's
 * readers leave every reader the compare's flags, recomputed where the
 * form changes them. */
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_x86_64_mir.h"
#include "asm_text.h"

#include <stdlib.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef enum {
    SHARED,       /* c = a < b; *p = c ? x : y; return c ? y + 1 : x (32-bit) */
    SHARED_ZERO,  /* c = a < b; *p = c ? x : 0; c ? return y : return x */
    SHARED_FP,    /* c = a <= b (f64); *p = c ? x : y; return c ? y : x */
    AND_TEST,     /* (x & 0xf0) != 0 ? y : z (32-bit) */
    AND_TEST_ADD, /* t = x & 0xf0; u = y + z; t == 0 ? u : z */
    INC_SELECT,   /* a < b ? x + 1 : y (64-bit) */
    NOT_SELECT,   /* a < b ? ~x : y */
    NEG_SELECT,   /* a < b ? -x : y */
    MASK,         /* -(i64)(a < b) */
    SUB_ZERO,     /* a - b == 0 ? x : y */
    SHARED_SYMBOL, /* c = a < b; *p = c ? x : y; q = &g; return c ? y : x (32-bit) */
    FP_INC_SELECT, /* a one b (f64) ? x + 1 : y (64-bit): two condition codes on ARM64 */
    COUNT_SELECT,  /* c = a < b; n = x + (i64)c; *p = c ? x : y; return n (64-bit) */
    COUNT_CLAMP,   /* c = a > b (f64); n = x + (i64)c; *p = c ? b : (a < 0 ? 0 : a); return n */
    SELECT_CHAIN,  /* c = a < b; s_k = c ? x + k : y (k = 1..7), acc = acc * 3 + s_k; return acc */
    LEA_BETWEEN,   /* c = a < b; s = c ? x : y; t = s + y; return ((c ? t : x) ^ s) + y */
    IMM_SELECT,    /* a < b ? x : 5 */
    SHIFT_FIRST,   /* t = x << 3; return t + (i64)(a < b) */
    SHIFT_COUNT,   /* c = a < b; t = x << 3; n = t + (i64)c; *p = c ? x : y; return n */
    ZEXT_STORE,    /* c = a < b; *p = (i32)c; return c ? y : x (32-bit) */
    IMM_FIRST,     /* a < b ? 5 : x */
    FP_IMM_SELECT, /* a oeq b (f64) ? x : 5: no codes decide oeq on x86 */
    FP_IMM_ONE,    /* a ogt b (f64) ? x : 5: one condition code */
    FP_IMM_TWO,    /* a une b (f64) ? x : 5: two condition codes */
    ATOMIC_ADD,    /* c = a < b; *p = c ? x : y; o = atomic *p += 1; return (c ? y : x) + o (32-bit) */
    ATOMIC_UNUSED, /* the same returning c ? y : x, the add's result unused */
    ATOMIC_OR,     /* the same with o = atomic *p |= 1 */
    ATOMIC_AND,    /* the same with o = atomic *p &= 1 */
    ATOMIC_SWAP,   /* the same with o = atomic exchange of *p and 1 */
    ATOMIC_CMPXCHG, /* the same with o = cmpxchg(p, x, y) */
    ATOMIC_WIDE,   /* ATOMIC_ADD on 64 bits */
    SIBLING,       /* c = a < b; return g(c ? x : y, 0, c ? y : x), g defined too large to inline */
} shape_t;

static void build(anvil_ctx_t *ctx, anvil_module_t **module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    bool wide = shape >= INC_SELECT && shape != SHARED_SYMBOL && (shape < SELECT_CHAIN || shape == SHIFT_FIRST || shape == SHIFT_COUNT || shape == ATOMIC_WIDE);
    anvil_type_t *word = wide ? i64 : i32;
    bool fp = shape == SHARED_FP || shape == FP_INC_SELECT || shape == COUNT_CLAMP || shape == FP_IMM_SELECT || shape == FP_IMM_ONE ||
              shape == FP_IMM_TWO;
    anvil_type_t *params[5] = { fp ? f64 : word, fp ? f64 : word, word, word, anvil_type_ptr(ctx, shape == COUNT_CLAMP ? f64 : word) };
    *module = anvil_module_create(ctx, "conditions");
    anvil_func_t *func = anvil_func_create(*module, "f", anvil_type_func(ctx, word, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *x = anvil_func_get_param(func, 2);
    anvil_value_t *y = anvil_func_get_param(func, 3), *p = anvil_func_get_param(func, 4);
    anvil_value_t *one = wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1), *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *shifted = shape == SHIFT_FIRST ? anvil_build_shl(ctx, x, anvil_const_i64(ctx, 3), "t") : NULL;
    anvil_fcmp_pred_t pred = shape == SHARED_FP ? ANVIL_FCMP_OLE : shape == COUNT_CLAMP ? ANVIL_FCMP_OGT : shape == FP_IMM_SELECT ? ANVIL_FCMP_OEQ :
                             shape == FP_IMM_ONE ? ANVIL_FCMP_OGT : shape == FP_IMM_TWO ? ANVIL_FCMP_UNE : ANVIL_FCMP_ONE;
    anvil_value_t *c = fp ? anvil_build_fcmp(ctx, pred, a, b, "c") : anvil_build_cmp_lt(ctx, a, b, "c");
    switch (shape) {
    case SHARED:
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_build_add(ctx, y, one, "t"), x, "r"));
        break;
    case SHARED_ZERO: {
        anvil_block_t *then = anvil_block_create(func, "then"), *otherwise = anvil_block_create(func, "else");
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, zero, "s"), p);
        anvil_build_br_cond(ctx, c, then, otherwise);
        anvil_set_insert_point(ctx, then);
        anvil_build_ret(ctx, y);
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_ret(ctx, x);
        break;
    }
    case SHARED_FP:
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_build_ret(ctx, anvil_build_select(ctx, c, y, x, "r"));
        break;
    case AND_TEST:
        anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_ne(ctx, anvil_build_and(ctx, a, anvil_const_i32(ctx, 0xf0), "t"), zero, "n"), x, y, "r"));
        break;
    case AND_TEST_ADD: {
        anvil_value_t *t = anvil_build_and(ctx, a, anvil_const_i32(ctx, 0xf0), "t");
        anvil_value_t *u = anvil_build_add(ctx, x, y, "u");
        anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_eq(ctx, t, zero, "z"), u, y, "r"));
        break;
    }
    case INC_SELECT:
    case FP_INC_SELECT:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_build_add(ctx, x, one, "t"), y, "r"));
        break;
    case NOT_SELECT:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_build_not(ctx, x, "t"), y, "r"));
        break;
    case NEG_SELECT:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_build_neg(ctx, x, "t"), y, "r"));
        break;
    case MASK:
        anvil_build_ret(ctx, anvil_build_neg(ctx, anvil_build_zext(ctx, c, i64, "w"), "m"));
        break;
    case SUB_ZERO:
        anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_eq(ctx, anvil_build_sub(ctx, a, b, "d"), zero, "z"), x, y, "r"));
        break;
    case SHARED_SYMBOL: {
        /* The global's address between the selects: i386 PIC adds the
         * GOT's offset, which changes the flags. */
        anvil_value_t *global = anvil_module_add_global(*module, "g", i32, ANVIL_LINK_EXTERNAL);
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_build_store(ctx, x, global);
        anvil_build_ret(ctx, anvil_build_select(ctx, c, y, x, "r"));
        break;
    }
    case COUNT_SELECT: {
        anvil_value_t *n = anvil_build_add(ctx, x, anvil_build_zext(ctx, c, i64, "w"), "n");
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_build_ret(ctx, n);
        break;
    }
    case COUNT_CLAMP: {
        anvil_value_t *n = anvil_build_add(ctx, x, anvil_build_zext(ctx, c, i64, "w"), "n");
        anvil_value_t *zero_fp = anvil_const_f64(ctx, 0.0);
        anvil_value_t *floor = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, zero_fp, "l"), zero_fp, a, "floor");
        anvil_build_store(ctx, anvil_build_select(ctx, c, b, floor, "s"), p);
        anvil_build_ret(ctx, n);
        break;
    }
    case SELECT_CHAIN: {
        /* Each sum reads a select and sinks after the last one. */
        anvil_value_t *acc = zero;
        for (int k = 1; k <= 7; k++) {
            anvil_value_t *s = anvil_build_select(ctx, c, anvil_build_add(ctx, x, anvil_const_i32(ctx, k), "t"), y, "s");
            acc = anvil_build_add(ctx, anvil_build_mul(ctx, acc, anvil_const_i32(ctx, 3), "m"), s, "acc");
        }
        anvil_build_ret(ctx, acc);
        break;
    }
    case LEA_BETWEEN: {
        anvil_value_t *s = anvil_build_select(ctx, c, x, y, "s");
        anvil_value_t *t = anvil_build_add(ctx, s, y, "t");
        anvil_value_t *r = anvil_build_select(ctx, c, t, x, "r");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_xor(ctx, r, s, "e"), y, "v"));
        break;
    }
    case IMM_SELECT:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, x, anvil_const_i32(ctx, 5), "r"));
        break;
    case SHIFT_FIRST:
        anvil_build_ret(ctx, anvil_build_add(ctx, shifted, anvil_build_zext(ctx, c, i64, "w"), "n"));
        break;
    case SHIFT_COUNT: {
        anvil_value_t *t = anvil_build_shl(ctx, x, anvil_const_i64(ctx, 3), "t");
        anvil_value_t *n = anvil_build_add(ctx, t, anvil_build_zext(ctx, c, i64, "w"), "n");
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_build_ret(ctx, n);
        break;
    }
    case ZEXT_STORE:
        anvil_build_store(ctx, anvil_build_zext(ctx, c, i32, "w"), p);
        anvil_build_ret(ctx, anvil_build_select(ctx, c, y, x, "r"));
        break;
    case IMM_FIRST:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_const_i32(ctx, 5), x, "r"));
        break;
    case FP_IMM_SELECT:
    case FP_IMM_ONE:
    case FP_IMM_TWO:
        anvil_build_ret(ctx, anvil_build_select(ctx, c, x, anvil_const_i32(ctx, 5), "r"));
        break;
    case ATOMIC_ADD:
    case ATOMIC_UNUSED:
    case ATOMIC_OR:
    case ATOMIC_AND:
    case ATOMIC_SWAP:
    case ATOMIC_CMPXCHG:
    case ATOMIC_WIDE: {
        static const anvil_atomic_rmw_t operations[] = {[ATOMIC_ADD - ATOMIC_ADD] = ANVIL_ATOMIC_ADD, [ATOMIC_UNUSED - ATOMIC_ADD] = ANVIL_ATOMIC_ADD,
                                                        [ATOMIC_OR - ATOMIC_ADD] = ANVIL_ATOMIC_OR, [ATOMIC_AND - ATOMIC_ADD] = ANVIL_ATOMIC_AND,
                                                        [ATOMIC_SWAP - ATOMIC_ADD] = ANVIL_ATOMIC_EXCHANGE, [ATOMIC_WIDE - ATOMIC_ADD] = ANVIL_ATOMIC_ADD};
        anvil_build_store(ctx, anvil_build_select(ctx, c, x, y, "s"), p);
        anvil_value_t *old = shape == ATOMIC_CMPXCHG ? anvil_build_atomic_cmpxchg(ctx, p, x, y, ANVIL_ORDER_SEQ_CST, ANVIL_ORDER_SEQ_CST, "old")
                                                     : anvil_build_atomic_rmw(ctx, operations[shape - ATOMIC_ADD], p, one, ANVIL_ORDER_SEQ_CST, "old");
        anvil_value_t *r = anvil_build_select(ctx, c, y, x, "r");
        anvil_build_ret(ctx, shape == ATOMIC_UNUSED ? r : anvil_build_add(ctx, r, old, "sum"));
        break;
    }
    case SIBLING: {
        /* g is defined here, as PowerPC64 makes sibling calls only to
         * functions binding locally. */
        anvil_func_t *callee = anvil_func_create(*module, "g", anvil_type_func(ctx, word, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *args[3] = {anvil_build_select(ctx, c, x, y, "s"), zero, anvil_build_select(ctx, c, y, x, "t")}, *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 3, "r", &result);
        anvil_build_ret(ctx, result);
        anvil_set_insert_point(ctx, callee->entry);
        anvil_value_t *value = anvil_func_get_param(callee, 0);
        for (int i = 0; i < 80; i++)
            value = anvil_build_xor(ctx, anvil_build_mul(ctx, value, anvil_func_get_param(callee, 2), "m"), anvil_const_i32(ctx, i), "x");
        anvil_build_store(ctx, value, anvil_module_add_global(*module, "sink", word, ANVIL_LINK_EXTERNAL));
        anvil_build_ret(ctx, value);
        break;
    }
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bool pic;
    shape_t shape;
    const char *line;      /* a line starting so is printed ... */
    int times;             /* ... this many times (0: at least once) */
    const char *absent[2]; /* lines starting so are not */
} condition_case_t;

/* SystemZ compares a first argument in place (C, CG: its parameter-list
 * address in its register, systemz_parameter_in_place). */
static const condition_case_t cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SHARED, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SHARED, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHARED, "\tcmp ", 1, {"\tcset", NULL}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, SHARED, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SHARED, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED, "         C     R", 1, {"         LTR", "         CR    "}},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false, SHARED, "         C     R", 1, {"         LTR", "         CR    "}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SHARED_ZERO, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SHARED_ZERO, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHARED_ZERO, "\tcmp ", 1, {"\tcset", "\tcbnz"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SHARED_ZERO, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED_ZERO, "         C     R", 1, {"         LTR", "         CR    "}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SHARED_FP, "\tucomisd ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SHARED_FP, "\tucomisd ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHARED_FP, "\tfcmp ", 1, {"\tcset", NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SHARED_FP, "\tfcmpu ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED_FP, "         CDBR  ", 1, {"         LTR", NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, AND_TEST, "\ttestl $240,", 1, {"\tandl", "\tset"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, AND_TEST, "\ttestl $240,", 1, {"\tandl", "\tset"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, AND_TEST, "\ttst w0, #0xf0", 1, {"\tand ", "\tcmp "}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, AND_TEST, "\tandi. %r0,", 1, {"\tcmpwi", NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, AND_TEST, "\tandi. %r0,", 1, {"\tcmpwi", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, AND_TEST, "         TMLL  ", 1, {"         NILL", "         LTR"}},
    /* The add between the AND and its test would change x86's flags: the
     * AND moves down to its test (anvil_mir_sink_tested_operations) and prints as
     * test there. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, AND_TEST_ADD, "\ttestl $240,", 1, {"\tandl", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, AND_TEST_ADD, "\ttst w0, #0xf0", 1, {"\tand ", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, INC_SELECT, "\tcsinc x0, x3, x2, ge", 1, {"\tadd", "\tcsel"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, NOT_SELECT, "\tcsinv x0, x3, x2, ge", 1, {"\tmvn", "\tcsel"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, NEG_SELECT, "\tcsneg x0, x3, x2, ge", 1, {"\tneg", "\tcsel"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, MASK, "\tcsetm x0, lt", 1, {"\tcset ", "\tneg"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SUB_ZERO, "\tsubs ", 1, {"\tcmp ", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, FP_INC_SELECT, "\tadd x16, x0, #1", 1, {"\tcset", NULL}},
    /* Every select reads the flags of a compare, never those of the add. */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, true, SHARED_SYMBOL, "\taddl $_GLOBAL_OFFSET_TABLE_", 0, {NULL, NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, true, SHARED_SYMBOL, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, false, SHARED, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, SHARED_FP, "\tfcmpu ", 1, {"\tmfcr", "\tcmpwi"}},
    /* A ZEXT reader: the boolean from the flags, the select on them. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, COUNT_SELECT, "\tcmpq ", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, COUNT_SELECT, "\tsetl ", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, COUNT_SELECT, "\tcinc x0, x2, lt", 1, {"\tcset", "\tcmp x16"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, COUNT_SELECT, "\tcmpd ", 1, {"\tcmpwi", "\tcmpdi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, COUNT_SELECT, "         CG    R", 1, {"         CGR   ", NULL}},
    /* The compare's 0 or 1 fills the register: its extension to 64 bits
     * is a copy, no mask or LLGFR changing the condition code. */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, COUNT_SELECT, "         ALGR  ", 1, {"         N     ", "         LLGFR "}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, COUNT_SELECT, "         LOCGHI ", 1, {"         N     ", "         LLGFR "}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, false, COUNT_SELECT, "         CG    R", 1, {"         N     ", "         LLGFR "}},
    /* A stored 0/1 value: set from the flags, which the select reads. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "\tsetl ", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, ZEXT_STORE, "\tsetl ", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "\tcset w", 1, {"\ttst", "\tcbnz"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "\tcmp ", 1, {NULL, NULL}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "\tmfcr", 1, {"\tcmpwi", NULL}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "\tcmpw ", 1, {NULL, NULL}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, false, ZEXT_STORE, "\tcmpw ", 1, {"\tcmpwi", NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, ZEXT_STORE, "\tisel ", 0, {"\tcmpwi", "\tmfcr"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, ZEXT_STORE, "         LOCGR ", 0, {"         LTR", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, ZEXT_STORE, "         C     R", 1, {"         CR    ", NULL}},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "         C     R", 1, {"         LTR", "         CR    "}},
    /* The threshold kernel: the other compare and its select move before
     * the compare read by the count (cinc) and the last select; on POWER9
     * that select is a VSX mask and xxsel, with no fcmpu. */
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, COUNT_CLAMP, "\tcinc x0, x0, gt", 1, {"\tcset", "\tcmp "}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, COUNT_CLAMP, "\tfcmpu ", 1, {"\tcmpwi", "\tcmpdi"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, COUNT_CLAMP, "\txxsel ", 1, {NULL, NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, false, COUNT_CLAMP, "\tfcmpu ", 2, {"\tcmpwi", "\tcmpdi"}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, COUNT_CLAMP, "\tfcmpu ", 2, {"\tcmpwi", NULL}},
    /* Seven selects of one compare, sums of earlier ones sinking after the
     * last. */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SELECT_CHAIN, "\tcmov", 7, {"\ttest", "\tset"}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SELECT_CHAIN, "\tcmov", 7, {"\ttest", "\tset"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SELECT_CHAIN, "\tcmp ", 1, {"\tcset", NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SELECT_CHAIN, "\tcmpw ", 1, {"\tcmpwi", NULL}},
    /* An add printed as lea between two selects keeps the flags. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, LEA_BETWEEN, "\tcmpl ", 1, {"\ttest", "\tset"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, LEA_BETWEEN, "\tcmpl ", 1, {"\ttest", "\tset"}},
    /* A constant arm: moved into the destination, no register of its own. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, IMM_SELECT, "\tmovl $5, %eax", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, IMM_SELECT, "\tmovl $5, %eax", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, IMM_FIRST, "\tmovl $5, %eax", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, IMM_FIRST, "\tmovl $5, %eax", 1, {"\ttest", NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, FP_IMM_SELECT, "\tucomisd ", 1, {"\tset", NULL}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, FP_IMM_SELECT, "\tucomisd ", 1, {"\tset", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, FP_IMM_SELECT, "\tfcmp ", 1, {"\tcset", NULL}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, FP_IMM_SELECT, "\tfcmpu ", 1, {"\tmfcr", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, FP_IMM_SELECT, "         CDBR  ", 1, {"         LTR", NULL}},
    /* A shift and cinc never both claim the add of a condition (cinc read
     * the shift's operand unshifted): the shift first keeps it, cinc first
     * keeps the shift apart. */
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHIFT_FIRST, "\tcset ", 1, {"\tcinc", NULL}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHIFT_COUNT, "\tlsl ", 1, {NULL, NULL}},
};

/* The Linux s390x form (ANVIL_ABI_SYSV), printed for GNU as by the same
 * printer as HLASM: the same flag readers. */
static const condition_case_t gnu_systemz_cases[] = {
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED, "\tcr\t", 1, {"\tltr\t", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED_ZERO, "\tcr\t", 1, {"\tltr\t", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED_FP, "\tcdbr\t", 1, {"\tltr\t", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, AND_TEST, "\ttmll\t", 1, {"\tnill\t", "\tltr\t"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, COUNT_SELECT, "\tcgr\t", 1, {NULL, NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, ZEXT_STORE, "\tlocgr\t", 0, {"\tltr\t", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, ZEXT_STORE, "\tcr\t", 1, {NULL, NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, FP_IMM_SELECT, "\tcdbr\t", 1, {"\tltr\t", NULL}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, COUNT_SELECT, "\tlocghi\t", 1, {"\tn\t", "\tllgfr\t"}},
};

/* In an i386 PIC function: the add of the GOT's offset is never between a
 * compare and a cmov reading it. */
static bool got_add_apart(const char *text)
{
    const char *add = strstr(text, "\taddl $_GLOBAL_OFFSET_TABLE_");
    if (!add)
        return false;
    const char *cmov = strstr(add, "\tcmov"), *compare = strstr(add, "\tcmpl "), *test = strstr(add, "\ttest");
    return !cmov || (compare && compare < cmov) || (test && test < cmov);
}

/* The assembly of `shape` at O2 for the target under `abi` (z/Architecture
 * with IEEE floating point), NULL where code generation fails. */
static char *generate(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, bool pic, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    if (cpu != ANVIL_CPU_GENERIC)
        anvil_ctx_set_cpu(ctx, cpu);
    if (abi != ANVIL_ABI_DEFAULT)
        anvil_ctx_set_abi(ctx, abi);
    if (pic)
        anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC);
    if (arch == ANVIL_ARCH_ZARCH)
        anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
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

static void test_cases(const condition_case_t *table, size_t count, anvil_abi_t abi)
{
    for (size_t c = 0; c < count; c++) {
        const condition_case_t *test = &table[c];
        char *assembly = generate(test->arch, abi, test->cpu, test->pic, test->shape);
        bool generated = assembly != NULL;
        int times = generated ? (int)count_lines(assembly, test->line, NULL) : 0;
        bool ok = generated && (test->times ? times == test->times : times > 0);
        for (int a = 0; a < 2 && ok; a++)
            ok = !test->absent[a] || !has_line(assembly, test->absent[a], NULL);
        if (ok && test->pic && test->arch == ANVIL_ARCH_X86)
            ok = got_add_apart(assembly);
        char message[200];
        snprintf(message, sizeof(message), "case %zu (arch %d, ABI %d, shape %d): `%s` %d time(s), without `%s` `%s`", c, (int)test->arch, (int)abi, (int)test->shape,
                 test->line + 1, test->times, test->absent[0] ? test->absent[0] + 1 : "", test->absent[1] ? test->absent[1] + 1 : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

/* SystemZ: the mnemonic of an assembly line, NULL for a label or a
 * comment. */
static bool hlasm_mnemonic(const char *line, char *mnemonic, size_t size)
{
    if (line[0] != ' ')
        return false;
    while (*line == ' ')
        line++;
    size_t n = 0;
    while (line[n] && line[n] != ' ' && line[n] != '\n' && n + 1 < size) {
        mnemonic[n] = line[n];
        n++;
    }
    mnemonic[n] = '\0';
    return n > 0 && line[0] != '*';
}

/* Which mnemonics set the flags its readers may read (the compares), which
 * change them otherwise, and which read them, on one target (an entry
 * ending in '*' names a prefix; with `records`, a mnemonic ending in '.'
 * changes CR0).  Flag-setting arithmetic counts as a change: a reader
 * after it fails the walk, which these cases never expect.  Calls and the
 * atomics' store-conditional instructions change them.  The readers are
 * the conditional moves and sets selects print; a branch may read a
 * setter of its own (an exclusive loop's store, a counter's add): the
 * reader right after one of `swaps` (a SystemZ compare-and-swap, whose
 * loop branches on it) reads that one's flags. */
typedef struct {
    bool hlasm;
    bool records;
    const char *const *setters;
    const char *const *writers;
    const char *const *readers;
    const char *const *swaps;
} flag_rules_t;

static const char *const x86_setters[] = {"cmpb", "cmpw", "cmpl", "cmpq", "test*", "ucomis*", "comis*", "fucomi*", NULL};
static const char *const x86_writers[] = {"lock", "xor*", "add*", "sub*", "and*", "or*", "neg*", "inc*", "dec*", "sh*", "sa*", "ro*", "rc*", "imul*",
                                          "mul*", "div*", "idiv*", "popcnt*", "lzcnt*", "tzcnt*", "bs*", "bt*", "bextr*", "bls*", "bzhi*", "ptest",
                                          "cmpxchg*", "xadd*", "sahf", "adc*", "sbb*", "call*", NULL};
static const char *const x86_readers[] = {"cmov*", "set*", "adc*", "sbb*", NULL};
static const char *const arm64_setters[] = {"cmp", "cmn", "tst", "fcmp", "fcmpe", "ccmp", NULL};
static const char *const arm64_writers[] = {"adds", "subs", "ands", "bics", "adcs", "sbcs", "negs", "stxr*", "stlxr*", "stxp", "stlxp", "bl", "blr", NULL};
static const char *const arm64_readers[] = {"csel", "cset", "csetm", "csinc", "csinv", "csneg", "cinc", "cinv", "cneg", "fcsel", "adc", "sbc", "ccmp", NULL};
/* PowerPC's condition-register logic combines the compare's bits. */
static const char *const ppc_setters[] = {"cmp*", "fcmp*", "cr*", NULL};
static const char *const ppc_writers[] = {"mtcr", "mtcrf", "mtocrf", "mcrf", "bl", "bctrl", NULL};
static const char *const ppc_readers[] = {"isel", "bc", "mfcr", "setb*", "setnb*", NULL};
static const char *const hlasm_setters[] = {"CR", "CGR", "C", "CG", "CH", "CHI", "CGHI", "CFI", "CGFI", "CGFR", "CLR", "CLGR", "CL", "CLG", "CLFI", "CLGFI",
                                            "CLGFR", "CLI", "CLC", "CLM", "CDBR", "CEBR", "CXBR", "CDR", "CER", "LTR", "LTGR", "LT", "LTG", "LTGFR", "LTDBR",
                                            "LTEBR", "LTDR", "LTER", "TM*", NULL};
static const char *const hlasm_writers[] = {"A*", "S", "SY", "SH", "SHY", "SP", "SR*", "SG*", "SL*", "SDBR", "SEBR", "SDR", "SER", "N*", "O*", "X*", "LC*",
                                            "LP*", "LN*", "RISBG", "ICM*", "ZAP", "CS", "CSG", "TRT", "MVCL*", "FLOGR", "POPCNT", "CFDBR", "CFEBR",
                                            "CGDBR", "CGEBR", "CLFDBR", "CLGDBR", "BALR", "BASR", "BAL", "BAS", "BRASL", NULL};
/* Branches on condition: by mask, or by the extended mnemonics the printer
 * spells them with (relative J..., long relative JG..., based B...). */
static const char *const hlasm_readers[] = {"LOC*", "SEL*", "BRC", "BRCL", "BC", "JE", "JNE", "JL", "JNL", "JH", "JNH", "JO", "JNO", "JGE", "JGNE", "JGL",
                                            "JGNL", "JGH", "JGNH", "JGO", "JGNO", "BE", "BNE", "BL", "BNL", "BH", "BNH", "BO", "BNO", NULL};

static const char *const no_swaps[] = {NULL};
static const char *const hlasm_swaps[] = {"CS", "CSG", NULL};

static const flag_rules_t x86_rules = {false, false, x86_setters, x86_writers, x86_readers, no_swaps};
static const flag_rules_t arm64_rules = {false, false, arm64_setters, arm64_writers, arm64_readers, no_swaps};
static const flag_rules_t ppc_rules = {false, true, ppc_setters, ppc_writers, ppc_readers, no_swaps};
static const flag_rules_t hlasm_rules = {true, false, hlasm_setters, hlasm_writers, hlasm_readers, hlasm_swaps};

static const flag_rules_t *flag_rules(anvil_arch_t arch)
{
    switch (arch) {
    case ANVIL_ARCH_X86:
    case ANVIL_ARCH_X86_64:
        return &x86_rules;
    case ANVIL_ARCH_ARM64:
        return &arm64_rules;
    case ANVIL_ARCH_PPC32:
    case ANVIL_ARCH_PPC64:
    case ANVIL_ARCH_PPC64LE:
        return &ppc_rules;
    default:
        return &hlasm_rules;
    }
}

static bool mnemonic_in(const char *mnemonic, const char *const *list)
{
    for (; *list; list++) {
        size_t length = strlen(*list);
        if ((*list)[length - 1] == '*' ? strncmp(mnemonic, *list, length - 1) == 0 : strcmp(mnemonic, *list) == 0)
            return true;
    }
    return false;
}

/* The mnemonic of an instruction line: tab-led and no directive for the GNU
 * assembler. */
static bool line_mnemonic(const flag_rules_t *rules, const char *line, char *mnemonic, size_t size)
{
    if (rules->hlasm)
        return hlasm_mnemonic(line, mnemonic, size);
    if (line[0] != '\t' || line[1] == '.')
        return false;
    size_t n = 0;
    for (line++; line[n] && line[n] != ' ' && line[n] != '\t' && line[n] != '\n' && n + 1 < size; n++)
        mnemonic[n] = line[n];
    mnemonic[n] = '\0';
    return n > 0;
}

/* Walking the text in order, every flag reader follows a setter with
 * nothing changing the flags between (-1 otherwise); the readers counted.
 * With a `form`: *forms the instruction lines holding it, and *between
 * whether one lies after a reader and before another. */
static int flag_readers_hold(const char *text, const flag_rules_t *rules, const char *form, int *forms, bool *between)
{
    bool valid = false, after_reader = false, inside = false, after_swap = false;
    int readers = 0, seen = 0;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        char mnemonic[24];
        if (!line_mnemonic(rules, line, mnemonic, sizeof(mnemonic)))
            continue;
        char held[160];
        size_t span = strcspn(line, "\n");
        snprintf(held, sizeof(held), "%.*s", (int)(span < sizeof(held) ? span : sizeof(held) - 1), line);
        if (form && strstr(held, form)) {
            seen++;
            after_reader |= readers > 0;
        }
        if (mnemonic_in(mnemonic, rules->readers) && !after_swap) {
            if (!valid)
                return -1;
            inside |= after_reader;
            readers++;
        }
        after_swap = mnemonic_in(mnemonic, rules->swaps);
        size_t length = strlen(mnemonic);
        if (mnemonic_in(mnemonic, rules->setters))
            valid = true;
        else if (mnemonic_in(mnemonic, rules->writers) || (rules->records && mnemonic[length - 1] == '.'))
            valid = false;
    }
    if (forms)
        *forms = seen;
    if (between)
        *between = inside;
    return readers;
}

/* Each table finds a reader after an instruction changing the flags. */
static void test_flag_rules(void)
{
    static const struct {
        const flag_rules_t *rules;
        const char *text;
    } lost[] = {
        {&x86_rules, "\tcmpl %esi, %edi\n\tcmovll %edx, %eax\n\tlock addl %ecx, (%rdx)\n\tcmovll %ecx, %edx\n"},
        {&x86_rules, "\tcmpl %esi, %edi\n\tsetl %al\n\tadcl $0, %edx\n\tcmovll %ecx, %edx\n"},
        {&arm64_rules, "\tcmp w0, w1\n\tcsel w2, w3, w4, lt\n\tstlxr w5, w6, [x7]\n\tcsel w2, w4, w3, lt\n"},
        {&arm64_rules, "\tcmp w0, w1\n\tadds w5, w5, #1\n\tcsel w2, w4, w3, lt\n"},
        {&ppc_rules, "\tcmpw 0, %r3, %r4\n\tisel %r5, %r6, %r7, 0\n\tstwcx. %r8, 0, %r9\n\tisel %r5, %r7, %r6, 0\n"},
        {&hlasm_rules, "         CR    R2,R3\n         LOCGR R4,R5,4\n         AR    R6,R7\n         LOCGR R4,R6,4\n"},
        {&hlasm_rules, "         CR    R2,R3\n         BALR  R14,R15\n         LOCGR R4,R6,4\n"},
        {&hlasm_rules, "         CR    R2,R3\n         CS    R0,R1,0(R14)\n         BRC   4,LOOP\n         LOCGR R4,R6,4\n"},
    };
    for (size_t k = 0; k < sizeof(lost) / sizeof(lost[0]); k++) {
        char message[80];
        snprintf(message, sizeof(message), "flag rules %zu: a reader after a change of the flags is found", k);
        CHECK(flag_readers_hold(lost[k].text, lost[k].rules, NULL, NULL, NULL) == -1, message);
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    const char *form; /* a line holding this, the form (its last instruction for a loop) ... */
    bool between;     /* ... lies between two readers of the compare (NULL form: code generation fails) */
} form_case_t;

/* Forms between or after a compare's readers.  Atomics change the flags
 * (anvil_mir_isel_leaves_explicit_flags lists none), so a reader after
 * one tests the condition again; the form is the last instruction of an
 * exclusive or reservation loop, which changes them itself (ARM64 stlxr is
 * taken to), so the compare inside a cmpxchg's loop is not one the readers
 * read; so is SystemZ's CS loop (its CS sets the condition code), and its
 * interlocked forms set it too.  The 31-bit SystemZ forms and i386 print
 * no 64-bit atomics.  Sibling calls: the readers stay before the jump; the MVS linkage
 * makes none, its call stays after them. */
static const form_case_t form_cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ATOMIC_ADD, "\tlock xadd", true},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ATOMIC_UNUSED, "\tlock add", true},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ATOMIC_OR, "\tlock cmpxchg", true},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ATOMIC_CMPXCHG, "\tlock cmpxchg", true},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ATOMIC_WIDE, "\tlock xadd", true},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ATOMIC_ADD, "\tlock xadd", true},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ATOMIC_UNUSED, "\tlock add", true},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ATOMIC_AND, "\tlock cmpxchg", true},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ATOMIC_CMPXCHG, "\tlock cmpxchg", true},
    /* No 64-bit atomic on i386 (no cmpxchg8b loop). */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ATOMIC_WIDE, NULL, false},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ATOMIC_ADD, "\tstlxr ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ATOMIC_UNUSED, "\tstlxr ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ATOMIC_CMPXCHG, "\tstlxr ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ATOMIC_WIDE, "\tstlxr ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, ATOMIC_ADD, "\tldaddal ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, ATOMIC_UNUSED, "\tldaddal ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, ATOMIC_AND, "\tldclral ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, ATOMIC_SWAP, "\tswpal ", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, ATOMIC_CMPXCHG, "\tcasal ", true},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, ATOMIC_ADD, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, ATOMIC_UNUSED, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, ATOMIC_CMPXCHG, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, ATOMIC_ADD, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, ATOMIC_UNUSED, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, ATOMIC_CMPXCHG, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, ATOMIC_WIDE, "\tstdcx. ", true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ATOMIC_UNUSED, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ATOMIC_CMPXCHG, "\tstwcx. ", true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, ATOMIC_WIDE, "\tstdcx. ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_ADD, " LAAL ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_UNUSED, " LAAL ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_OR, " LAO ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_SWAP, " CS ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_CMPXCHG, " CS ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ATOMIC_WIDE, " LAALG ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ATOMIC_AND, " CS ", true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ATOMIC_WIDE, " CSG ", true},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, ATOMIC_ADD, " CS ", true},
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, ATOMIC_CMPXCHG, " CS ", true},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, ATOMIC_WIDE, NULL, false},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, SIBLING, "\tjmp g", false},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, SIBLING, "\tjmp g", false},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, SIBLING, "\tb g", false},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, SIBLING, "\tb g", false},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, SIBLING, "\tb g", false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, SIBLING, "\tb g", false},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, SIBLING, " BALR ", false},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, SIBLING, " BALR ", false},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, SIBLING, " BALR ", false},
    {ANVIL_ARCH_S370_XA, ANVIL_CPU_GENERIC, SIBLING, " BALR ", false},
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, SIBLING, " BALR ", false},
};

static void test_form_cases(void)
{
    for (size_t k = 0; k < sizeof(form_cases) / sizeof(form_cases[0]); k++) {
        const form_case_t *test = &form_cases[k];
        char *assembly = generate(test->arch, ANVIL_ABI_DEFAULT, test->cpu, false, test->shape);
        int forms = 0;
        bool between = false;
        int readers = assembly && test->form ? flag_readers_hold(assembly, flag_rules(test->arch), test->form, &forms, &between) : -1;
        bool ok = test->form ? readers >= 2 && forms > 0 && between == test->between : !assembly;
        char message[200];
        snprintf(message, sizeof(message), "form case %zu (arch %d, shape %d): every reader reads its compare's flags, `%s` %s between readers", k,
                 (int)test->arch, (int)test->shape, test->form ? test->form : "(no code)", test->between ? "printed" : "not");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bool pre;         /* the add before the first access (else after it) */
    bool load;        /* the first access a load (else a store) */
    uint16_t bits;    /* the accessed values' width */
    const char *form; /* a line holding this: the access written back ... */
    bool between;     /* ... lies between the readers */
} writeback_case_t;

/* Accesses that write their base back, between two readers of a compare:
 * ARM64 pre-index and post-index, PowerPC update forms (isel readers and
 * branch selects).  Neither changes the flags, so the one compare serves
 * both readers.  PowerPC updates before the access only: an add after the
 * first access becomes the second store's update, after the last reader.
 * x86 and SystemZ have no such form (their add between readers is
 * test_cases' LEA_BETWEEN and gathered_add). */
static const writeback_case_t writeback_cases[] = {
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true, false, 32, ", #4]!", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 32, "], #4", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true, true, 64, ", #8]!", true},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, true, 64, "], #8", true},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, true, false, 32, "\tstwu ", true},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, false, false, 32, "\tstwu ", false},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, true, true, 32, "\tlwzu ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, true, false, 32, "\tstwu ", true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, false, false, 32, "\tstwu ", false},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, true, true, 64, "\tldu ", true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, true, false, 64, "\tstdu ", true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, true, 64, "\tstdu ", false},
};

/* c = a < b; s = c ? x : y; then q = p + k and an access at q, or an
 * access at p and q = p + k (q in p's register; the access a store of s,
 * or a load of v); t = c ? y : x; *q = t; s and v kept.  k is the
 * values' width in bytes. */
static void test_writeback_between_readers(const writeback_case_t *test)
{
    bool ppc = test->arch != ANVIL_ARCH_ARM64;
    uint16_t pointer_bits = test->arch == ANVIL_ARCH_PPC32 ? 32 : 64, bits = test->bits;
    anvil_mir_func_t *fn = anvil_mir_func_create("f");
    anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, pointer_bits), q = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, pointer_bits);
    anvil_mir_vreg_t step = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, pointer_bits), c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits);
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits), y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits);
    anvil_mir_vreg_t s = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits), t = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits);
    anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, bits);
    anvil_mir_vreg_t arguments[] = {p, a, b, x, y}, compared[] = {a, b}, first[] = {c, x, y}, second[] = {c, y, x}, advance[] = {p, step};
    anvil_mir_vreg_t stored_first[] = {s, test->pre ? q : p}, loaded_from = test->pre ? q : p, stored_second[] = {t, q}, kept[] = {s, v};
    /* Arguments from the first argument register on (ARM64 x0, PowerPC r3). */
    int base = ppc ? 3 : 0;
    bool built = fn != NULL;
    for (int k = 0; k < 5 && built; k++)
        built = anvil_mir_set_live_in(fn, arguments[k], true) && anvil_mir_set_fixed_reg(fn, arguments[k], base + k);
    built = built && anvil_mir_set_fixed_reg(fn, q, base) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, step, bits / 8) &&
            anvil_mir_set_registerless(fn, step, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, c, compared, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, s, first, 3);
    bool access = false;
    for (int part = 0; part < 2 && built; part++) {
        if ((part == 0) == test->pre)
            built = anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, q, advance, 2);
        else if (test->load)
            built = (access = anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, v, &loaded_from, 1));
        else
            built = (access = anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored_first, 2));
    }
    built = built && access && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, t, second, 3) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored_second, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, test->load ? 2 : 1) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_verify(fn, NULL, 0);
    char *assembly = NULL;
    size_t length = 0;
    anvil_cpu_features_t features = anvil_cpu_model_features(test->cpu);
    if (built)
        anvil_mir_func_set_cpu_features(fn, features);
    bool printed = false;
    if (built && ppc) {
        anvil_ppc_variant_t variant = test->arch == ANVIL_ARCH_PPC32 ? ANVIL_PPC_VARIANT_PPC32
                                      : test->arch == ANVIL_ARCH_PPC64 ? ANVIL_PPC_VARIANT_PPC64 : ANVIL_PPC_VARIANT_PPC64LE;
        printed = anvil_ppc_regalloc_mir_features(fn, variant, features) && anvil_ppc_emit_mir_features(fn, variant, features, &assembly, &length);
    } else if (built) {
        printed = anvil_arm64_regalloc_mir(fn) && anvil_arm64_emit_mir(fn, &assembly, &length);
    }
    int forms = 0;
    bool between = false;
    int readers = printed ? flag_readers_hold(assembly, flag_rules(test->arch), test->form, &forms, &between) : -1;
    bool ok = readers == 2 && forms == 1 && between == test->between && count_lines(assembly, "\tcmp", NULL) == 1;
    char message[200];
    snprintf(message, sizeof(message), "writeback case (arch %d, cpu %d, %s, %s, %u bits): `%s` with two readers of one compare", (int)test->arch,
             (int)test->cpu, test->pre ? "add first" : "add after", test->load ? "load" : "store", (unsigned)bits, test->form);
    CHECK(ok, message);
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_mir_func_destroy(fn);
}

/* Whether a line of `text` starts with `start` and ends with `ending`. */
static bool has_line_ending(const char *text, const char *start, const char *ending)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        size_t length = strcspn(line, "\n"), tail = strlen(ending);
        if (strncmp(line, start, strlen(start)) == 0 && length >= tail && strncmp(line + length - tail, ending, tail) == 0)
            return true;
    }
    return false;
}

/* c = a pred b (f64) as a value: stored as a byte, widened to 64 bits and
 * added, on every target and predicate (the result's known width is 1:
 * the printers leave it 0 or 1 in the whole register).  The form that
 * sets it is printed, a line starting with one of `clean` (and ending with
 * `ending`): a set from the flags zero-extended, an isel or a conditional
 * load between 0 and 1, a CR bit moved down, a load of 1 around a branch.
 * The C values run in MCC condition_flags_c99. */
static void test_fp_compare_values(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *const clean[3], const char *ending)
{
    for (anvil_fcmp_pred_t pred = ANVIL_FCMP_OEQ; pred < ANVIL_FCMP_TRUE; pred++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        if (!ctx) {
            CHECK(false, "target context");
            return;
        }
        if (cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, cpu);
        if (arch == ANVIL_ARCH_ZARCH)
            anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_type_t *f64 = anvil_type_f64(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx);
        anvil_type_t *params[4] = {f64, f64, i64, anvil_type_ptr(ctx, i8)};
        anvil_module_t *module = anvil_module_create(ctx, "values");
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i64, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *c = anvil_build_fcmp(ctx, pred, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "c");
        anvil_build_store(ctx, anvil_build_zext(ctx, c, i8, "byte"), anvil_func_get_param(func, 3));
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 2), anvil_build_zext(ctx, c, i64, "wide"), "n"));
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool formed = false;
        for (int k = 0; k < 3 && ok; k++)
            formed |= clean[k] && (ending ? has_line_ending(assembly, clean[k], ending) : has_line(assembly, clean[k], NULL));
        char message[120];
        snprintf(message, sizeof(message), "an FCMP value (arch %d, predicate %d) is a whole 0 or 1", (int)arch, (int)pred);
        CHECK(ok && formed, message);
        if (!(ok && formed) && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A frame beyond a 12-bit displacement, on z196 (load on condition): a
 * spill slot's address between a compare and the selects that read it.
 * Within LAY's 20-bit displacement (z990 on) it is one LAY, which keeps the
 * condition code, so every select reads the compare and nothing tests a
 * value again.  Beyond it, it is LGFI and ALGR, which sets the condition
 * code (systemz_keeps_flags): the condition's value is set from the
 * compare, and each select tests it again (LTR).  Every reader reads a
 * setter either way. */
static void test_far_frame(int frame_bytes, bool slot_add_sets_cc)
{
    enum { VALUES = 24 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_ZARCH_Z196);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *i64 = anvil_type_i64(ctx), *ptr = anvil_type_ptr(ctx, i64);
    anvil_type_t *params[3] = { i64, i64, ptr };
    anvil_module_t *module = anvil_module_create(ctx, "far");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *p = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, func->entry);
    anvil_type_t *array = anvil_type_array(ctx, i64, (size_t)frame_bytes / 8);
    anvil_value_t *buffer = anvil_build_alloca(ctx, array, "buffer");
    anvil_value_t *values[VALUES];
    for (int v = 0; v < VALUES; v++) {
        anvil_value_t *index = anvil_const_i64(ctx, v);
        values[v] = anvil_build_load(ctx, i64, anvil_build_gep(ctx, i64, p, &index, 1, "at"), "v");
        anvil_value_t *element[2] = { anvil_const_i64(ctx, 0), index };
        anvil_build_store(ctx, values[v], anvil_build_gep(ctx, array, buffer, element, 2, "slot"));
    }
    anvil_type_t *use_params[1] = { anvil_type_ptr(ctx, array) };
    anvil_func_t *use = anvil_func_declare(module, "use", anvil_type_func(ctx, anvil_type_void(ctx), use_params, 1, false));
    anvil_value_t *ignored = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(use), &buffer, 1, "", &ignored);
    anvil_value_t *c = anvil_build_cmp_lt(ctx, a, b, "c");
    anvil_value_t *sum = anvil_const_i64(ctx, 0);
    for (int v = 0; v + 1 < VALUES; v += 2) {
        anvil_value_t *index = anvil_const_i64(ctx, VALUES + v);
        anvil_build_store(ctx, anvil_build_select(ctx, c, values[v], values[v + 1], "s"), anvil_build_gep(ctx, i64, p, &index, 1, "out"));
    }
    for (int v = 0; v < VALUES; v++)
        sum = anvil_build_add(ctx, sum, values[v], "sum");
    anvil_build_ret(ctx, sum);
    char *assembly = NULL;
    size_t length = 0;
    anvil_error_t error = anvil_module_codegen(module, &assembly, &length);
    int retests = 0;
    bool ok = error == ANVIL_OK && assembly &&
              flag_readers_hold(assembly, &hlasm_rules, "         LTR   ", &retests, NULL) == VALUES / 2 + (slot_add_sets_cc ? 1 : 0) &&
              (retests > 0) == slot_add_sets_cc;
    CHECK(ok, slot_add_sets_cc ? "zarch: selects past a spill slot beyond LAY's reach test the condition again"
                               : "zarch: selects past a spill slot within LAY's reach read the compare");
    if (error != ANVIL_OK)
        fprintf(stderr, "%s: %s\n", anvil_error_string(error), anvil_ctx_get_error(ctx));
    else if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Every FCMP predicate read by a select and a branch: the flags each
 * time, never a boolean tested again (`retest`). */
static void test_fp_predicates(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, const char *retest)
{
    for (int pred = ANVIL_FCMP_FALSE; pred <= ANVIL_FCMP_TRUE; pred++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        if (!ctx) {
            CHECK(false, "target context");
            return;
        }
        if (cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, cpu);
        if (abi != ANVIL_ABI_DEFAULT)
            anvil_ctx_set_abi(ctx, abi);
        if (arch == ANVIL_ARCH_ZARCH)
            anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "predicates");
        anvil_type_t *f64 = anvil_type_f64(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[4] = { f64, f64, i32, i32 };
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *x = anvil_func_get_param(func, 2), *y = anvil_func_get_param(func, 3);
        anvil_block_t *then = anvil_block_create(func, "then"), *otherwise = anvil_block_create(func, "else");
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *selected = anvil_build_select(ctx, anvil_build_fcmp(ctx, (anvil_fcmp_pred_t)pred, a, b, "s"), x, y, "v");
        anvil_build_br_cond(ctx, anvil_build_fcmp(ctx, (anvil_fcmp_pred_t)pred, b, a, "c"), then, otherwise);
        anvil_set_insert_point(ctx, then);
        anvil_build_ret(ctx, selected);
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_ret(ctx, anvil_build_add(ctx, selected, x, "w"));
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && !has_line(assembly, retest, NULL);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: FCMP predicate %d read by a select and a branch from the flags", (int)arch, pred);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* sitofp of a constant: folded; under HFP only where exact. */
static void test_int_to_fp(anvil_arch_t arch, int64_t value, bool single, bool is_signed, bool folded)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    anvil_module_t *module = anvil_module_create(ctx, "convert");
    anvil_type_t *type = single ? anvil_type_f32(ctx) : anvil_type_f64(ctx);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *constant_value = is_signed ? anvil_const_i64(ctx, value) : anvil_const_u64(ctx, (uint64_t)value);
    anvil_build_ret(ctx, is_signed ? anvil_build_sitofp(ctx, constant_value, type, "v") : anvil_build_uitofp(ctx, constant_value, type, "v"));
    anvil_pass_const_fold(func);
    anvil_instr_t *ret = func->entry->last;
    anvil_value_t *result = ret && ret->num_operands ? ret->operands[0] : NULL;
    bool constant = result && anvil_value_is_const_float(result);
    char message[160];
    snprintf(message, sizeof(message), "arch %d: %s %lld to f%d %s", (int)arch, is_signed ? "sitofp" : "uitofp", (long long)value, single ? 32 : 64,
             folded ? "folds" : "stays");
    double expected = is_signed ? (single ? (double)(float)value : (double)value) : (single ? (double)(float)(uint64_t)value : (double)(uint64_t)value);
    CHECK(constant == folded && (!constant || anvil_const_float_value(result) == expected), message);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Lines of `text` starting with `start` that combine two different
 * registers: two operands, or three whose sources differ (a three-operand
 * OR of one source twice is a register copy). */
static int count_combining(const char *text, const char *start)
{
    int count = 0;
    size_t length = strlen(start);
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (strncmp(line, start, length) != 0)
            continue;
        char operands[3][32] = {{0}};
        int found = sscanf(line + length, " %31[^,\n], %31[^,\n], %31[^,\n]", operands[0], operands[1], operands[2]);
        count += found == 2 || (found == 3 && strcmp(operands[1], operands[2]) != 0);
    }
    return count;
}

/* Vector FCMP on four floats: the predicates anvil_mir_vector_fcmp plans
 * from the target's table (x86 SSE, PowerPC VSX), `first` and `second`
 * (NULL: one compare), each a line's start, two compares joined by an
 * `or_line` that combines them. */
static void test_vector_fcmp(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_fcmp_pred_t pred, const char *first, const char *second,
                             const char *or_line)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "lanes");
    anvil_type_t *lanes = anvil_type_vector(ctx, anvil_type_f32(ctx), 4), *ptr = anvil_type_ptr(ctx, lanes);
    anvil_type_t *params[3] = { ptr, ptr, ptr };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *a = anvil_build_load(ctx, lanes, anvil_func_get_param(func, 0), "a"), *b = anvil_build_load(ctx, lanes, anvil_func_get_param(func, 1), "b");
    anvil_build_store(ctx, anvil_build_select(ctx, anvil_build_fcmp(ctx, pred, a, b, "m"), a, b, "r"), anvil_func_get_param(func, 2));
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && count_lines(assembly, first, NULL) == 1u + (second && !strcmp(first, second)) &&
              (!second || count_lines(assembly, second, NULL) >= 1) && (!second || count_combining(assembly, or_line) >= 1);
    char message[160];
    snprintf(message, sizeof(message), "arch %d: vector FCMP %d as `%s` `%s`", (int)arch, (int)pred, first + 1, second ? second + 1 : "");
    CHECK(ok, message);
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A condition stored as an 8-bit zero extension and returned as an 8-bit
 * sign extension: i1 to i8 lowers to a copy, then the negation for the
 * sign (an 8-bit ZEXT into 8 bits failed MachineIR verification). */
static void test_bool_to_byte(anvil_arch_t arch, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    anvil_ctx_set_opt_level(ctx, level);
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[3] = { i32, i32, anvil_type_ptr(ctx, i8) };
    anvil_module_t *module = anvil_module_create(ctx, "bytes");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i8, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *c = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "c");
    anvil_build_store(ctx, anvil_build_zext(ctx, c, i8, "z"), anvil_func_get_param(func, 2));
    anvil_build_ret(ctx, anvil_build_sext(ctx, c, i8, "s"));
    char *assembly = NULL;
    size_t length = 0;
    char message[96];
    snprintf(message, sizeof(message), "i1 to i8 extensions (arch %d, level %d)", (int)arch, (int)level);
    CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static bool keeps_no_flags(void *user, const anvil_mir_func_t *func, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)func;
    (void)index;
    (void)info;
    return false;
}

typedef enum {
    GATHER_RISE,   /* t = x + y; u = c ? s : y */
    GATHER_SINK,   /* t = x + s; u = c ? s : y */
    GATHER_BRANCH, /* t = s + y; a branch on c */
} gather_shape_t;

/* An x86 select of a constant on an FP compare (`shape`) whose codes decide
 * the register arm: the constant needs no register, so its mov comes after
 * the compare (a register would be set before it). */
static void test_constant_after_compare(anvil_arch_t arch, anvil_cpu_model_t cpu, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    if (cpu != ANVIL_CPU_GENERIC)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = NULL;
    build(ctx, &module, shape);
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *compare = generated ? strstr(assembly, "\tucomisd ") : NULL, *constant = generated ? strstr(assembly, "\tmovl $5, ") : NULL;
    char message[96];
    snprintf(message, sizeof(message), "constant arm after the FP compare (arch %d, shape %d)", (int)arch, (int)shape);
    CHECK(compare && constant > compare, message);
    if (!(compare && constant > compare) && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* An arm of `x` or of a constant (`ARM_X` for x). */
enum { ARM_X = 1000 };

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bool fp;             /* the compare a ogt b (f64) ... */
    bool two;            /* ... or a one b (two codes on ARM64), else a < b in the arms' width */
    uint16_t bits;       /* the arms' width */
    int then_arm, else_arm;
    const char *start;   /* a line starting so ... */
    const char *holding; /* ... and holding this is printed */
    const char *absent;  /* no line starts so */
} constant_arm_case_t;

/* Selects of a constant arm, per target and CPU features: ARM64 takes 0,
 * 1 and -1 from the zero register (csel, csinc, csinv) where one condition
 * code decides; PowerPC isel reads r0 as 0 in its first source and takes
 * 0 from r0 in its second (another constant keeps a register); POWER10 sets
 * 0 and 1 or -1 with setbc and its kin (the IR turns c ? -1 : 0 into the
 * negation of c); SystemZ z13 loads a 16-bit constant on the condition
 * (LOCGHI, LOCHI on the S/390 target's 32-bit registers).  CPUs without those keep a register or a branch (x86 a branch
 * past the constant, R130). */
static const constant_arm_case_t constant_arm_cases[] = {
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 32, ARM_X, 0, "\tcsel ", "wzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 64, 0, ARM_X, "\tcsel ", "xzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 64, ARM_X, 1, "\tcsinc ", "xzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 32, 1, ARM_X, "\tcsinc ", "wzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 64, -1, ARM_X, "\tcsinv ", "xzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 32, ARM_X, -1, "\tcsinv ", "wzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 8, ARM_X, 1, "\tcsinc ", "wzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 8, ARM_X, -1, "\tcsel ", NULL, "\tcsinv"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true, false, 32, ARM_X, 0, "\tcsel ", "wzr", "\tmov"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true, true, 32, ARM_X, 1, "\tmov ", "#1", "\tcsinc"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, false, 32, 0, ARM_X, "\tisel ", ", 0, %r", "\tli"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, false, 64, ARM_X, 0, "\tli %r0, 0", NULL, "\tsetbc"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, false, 32, ARM_X, 7, "\tli ", ", 7", "\tsetbc"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, true, false, 64, 0, ARM_X, "\tisel ", ", 0, %r", "\tli"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, false, false, 32, 0, ARM_X, "\tisel ", ", 0, %r", "\tli"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, false, false, 32, 1, 0, "\tsetbc ", NULL, "\tisel"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, false, false, 32, 0, 1, "\tsetbc", NULL, "\tisel"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, false, false, 64, -1, 0, "\tsetbc", NULL, "\tisel"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, false, false, 32, 0, -1, "\tsetnbc", NULL, "\tisel"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, false, false, 32, ARM_X, 5, "\tli ", ", 5", "\tisel"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, false, false, 32, 5, ARM_X, "\tli ", ", 5", "\tisel"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, false, 64, ARM_X, 5, "         LOCGHI", ",5,", "         LGHI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, false, 32, -3, ARM_X, "         LOCGHI", ",-3,", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, true, false, 64, 0, ARM_X, "         LOCGHI", ",0,", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, false, 64, 9, -3, "         LOCGHI", ",9,", "         LOCGR"},
    {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z13, false, false, 64, ARM_X, 7, "         LOCHI", ",7,", "         LOCG"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, false, 32, 5, -9, "\tmov ", "#-9", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, false, 64, ARM_X, 5, "         LOCGR", NULL, "         LOCGHI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, false, false, 64, ARM_X, 5, "         LGHI", NULL, "         LOC"},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false, false, 32, ARM_X, 5, "         LA", NULL, "         LOC"},
    {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z13, false, false, 32, ARM_X, 5, "         LOCHI", ",5,", "         LOCG"},
    {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z196, false, false, 32, ARM_X, 5, "         LOCR", NULL, "         LOCHI"},
    {ANVIL_ARCH_S370_XA, ANVIL_CPU_GENERIC, false, false, 32, ARM_X, 5, "         LA", NULL, "         LOC"},
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, false, false, 32, ARM_X, 5, "         LA", NULL, "         LOC"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, false, 64, ARM_X, 0, "\tcmov", NULL, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, false, 32, 0, ARM_X, "\tmovl $0, ", NULL, "\tcmov"},
};

/* The same in the Linux s390x form (GNU as). */
static const constant_arm_case_t gnu_constant_arm_cases[] = {
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, false, 64, ARM_X, 5, "\tlocghi\t", ",5,", "\tlghi"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, false, false, 64, 9, -3, "\tlocghi\t", ",9,", "\tlocgr"},
};

static anvil_value_t *constant_arm(anvil_ctx_t *ctx, uint16_t bits, int value)
{
    return bits == 8 ? anvil_const_i8(ctx, (int8_t)value) : bits == 32 ? anvil_const_i32(ctx, value) : anvil_const_i64(ctx, value);
}

static void test_constant_arms(const constant_arm_case_t *table, size_t count, anvil_abi_t abi)
{
    for (size_t k = 0; k < count; k++) {
        const constant_arm_case_t *test = &table[k];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (!ctx) {
            CHECK(false, "target context");
            continue;
        }
        if (test->cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, test->cpu);
        if (abi != ANVIL_ABI_DEFAULT)
            anvil_ctx_set_abi(ctx, abi);
        if (test->arch == ANVIL_ARCH_ZARCH)
            anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_type_t *word = test->bits == 8 ? anvil_type_i8(ctx) : test->bits == 32 ? anvil_type_i32(ctx) : anvil_type_i64(ctx);
        anvil_type_t *f64 = anvil_type_f64(ctx), *params[3] = {test->fp ? f64 : word, test->fp ? f64 : word, word};
        anvil_module_t *module = anvil_module_create(ctx, "arms");
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, word, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *x = anvil_func_get_param(func, 2);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *c = test->fp ? anvil_build_fcmp(ctx, test->two ? ANVIL_FCMP_ONE : ANVIL_FCMP_OGT, a, b, "c") : anvil_build_cmp_lt(ctx, a, b, "c");
        anvil_value_t *then_value = test->then_arm == ARM_X ? x : constant_arm(ctx, test->bits, test->then_arm);
        anvil_value_t *else_value = test->else_arm == ARM_X ? x : constant_arm(ctx, test->bits, test->else_arm);
        anvil_build_ret(ctx, anvil_build_select(ctx, c, then_value, else_value, "r"));
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, test->start, test->holding) &&
                  (!test->absent || !has_line(assembly, test->absent, NULL));
        char message[200];
        snprintf(message, sizeof(message), "constant arm case %zu (arch %d, cpu %d): `%s` holding `%s`, no `%s`", k, (int)test->arch, (int)test->cpu,
                 test->start, test->holding ? test->holding : "", test->absent ? test->absent : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

typedef struct {
    anvil_cpu_model_t cpu;
    bool less;         /* c = a < b, else a >= b (isel reads the negated bit) */
    int64_t then_arm, else_arm;
    bool zero_stored;  /* the 0 arm stored too: it keeps a register */
    const char *start; /* a line starting so ... */
    const char *holding;
    const char *absent; /* no line starts so */
} ppc_select_case_t;

/* PowerPC selects of 0 and 1 or -1, built in MachineIR (the IR turns
 * c ? 1 : 0 into an extension of c): POWER10 sets them with setbc and its
 * kin, both orientations; where the 0 arm keeps a register (stored too),
 * a 1 or -1 isel would read first is loaded on the branch path, never
 * read as isel's zero, and one it reads second is loaded into r0.  A
 * 32-bit arm of all ones held as an unsigned constant is -1 there, and
 * on the branch path without isel one li. */
static const ppc_select_case_t ppc_select_cases[] = {
    {ANVIL_CPU_PPC64_POWER10, true, 1, 0, false, "\tsetbc ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, false, 1, 0, false, "\tsetbcr ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, 0, 1, false, "\tsetbcr ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, -1, 0, false, "\tsetnbc ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, false, 0, -1, false, "\tsetnbc ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, 0, -1, false, "\tsetnbcr ", NULL, "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, 1, 0, true, "\tli ", ", 1", "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, false, 0, 1, true, "\tli ", ", 1", "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, -1, 0, true, "\tli ", ", -1", "\tisel"},
    {ANVIL_CPU_PPC64_POWER10, true, 0, 1, true, "\tisel ", "%r0", "\tsetbc"},
    {ANVIL_CPU_PPC64_POWER9, true, 0, 1, false, "\tisel ", NULL, "\tsetbc"},
    {ANVIL_CPU_PPC64_POWER10, true, UINT32_MAX, 0, false, "\tsetnbc ", NULL, "\tsetbc "},
    {ANVIL_CPU_PPC64_POWER10, true, 0, UINT32_MAX, false, "\tsetnbcr ", NULL, "\tsetbcr "},
    {ANVIL_CPU_PPC64_970, true, UINT32_MAX, 0, false, "\tli ", ", -1", "\tlis "},
};

static void test_ppc_select_mir(const ppc_select_case_t *test)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("f");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t yes = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), no = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t s = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t arguments[] = {a, b, p}, compared[] = {a, b}, arms[] = {c, yes, no}, stored[] = {s, p};
    anvil_mir_vreg_t zero_stored[] = {test->then_arm == 0 ? yes : no, p};
    bool built = fn != NULL;
    for (int k = 0; k < 3 && built; k++)
        built = anvil_mir_set_live_in(fn, arguments[k], true) && anvil_mir_set_fixed_reg(fn, arguments[k], 3 + k);
    built = built && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, yes, test->then_arm) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, no, test->else_arm) &&
            anvil_mir_add_instr(fn, test->less ? ANVIL_MIR_OP_CMP_LT : ANVIL_MIR_OP_CMP_GE, c, compared, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, s, arms, 3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
            (!test->zero_stored || anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, zero_stored, 2)) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_verify(fn, NULL, 0);
    char *assembly = NULL;
    size_t length = 0;
    anvil_cpu_features_t features = anvil_cpu_model_features(test->cpu);
    if (built)
        anvil_mir_func_set_cpu_features(fn, features);
    bool printed = built && anvil_ppc_regalloc_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, features) &&
                   anvil_ppc_emit_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, features, &assembly, &length);
    bool ok = printed && has_line(assembly, test->start, test->holding) && !has_line(assembly, test->absent, NULL);
    char message[200];
    snprintf(message, sizeof(message), "PowerPC select (cpu %d, %s ? %lld : %lld%s): `%s` holding `%s`, no `%s`", (int)test->cpu, test->less ? "a < b" : "a >= b",
             (long long)test->then_arm, (long long)test->else_arm, test->zero_stored ? ", 0 stored" : "", test->start, test->holding ? test->holding : "", test->absent);
    CHECK(ok, message);
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_mir_func_destroy(fn);
}

typedef enum { ADJACENT_LT, ADJACENT_GT, ADJACENT_GE, ADJACENT_LE, ADJACENT_ULT, ADJACENT_UGT } adjacent_pred_t;

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    uint16_t bits;
    adjacent_pred_t pred;
    int64_t bound;
    const char *compare; /* the compare printed */
    bool zero_in_r0;     /* the 0 arm still loaded into r0 */
    bool value;          /* the compare's value returned, no select */
} adjacent_case_t;

/* a pred c ? x : 0 on PowerPC with isel: where x < c as x <= c - 1 (and
 * the like) makes the set CR bit pick the 0 arm, isel reads it from r0 as
 * zero, so no li loads it; not where c - 1 or c + 1 leaves the compare's
 * immediate range, nor where the 0 arm is already isel's first source.
 * The compare's value alike (li 1 and isel with r0 as 0), but where
 * ISA 3.1 sets it by setbc in either polarity. */
static const adjacent_case_t adjacent_cases[] = {
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_LT, 10, "\tcmpwi 0, %r3, 9\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_GT, 10, "\tcmpwi 0, %r3, 11\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_GT, -5, "\tcmpwi 0, %r3, -4\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_ULT, 100, "\tcmplwi 0, %r3, 99\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_UGT, 65535, "\tcmplwi 0, %r3, 65535\n", true, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_LT, -32768, "\tcmpwi 0, %r3, -32768\n", true, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_GE, 10, "\tcmpwi 0, %r3, 10\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_LE, 10, "\tcmpwi 0, %r3, 10\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 64, ADJACENT_LT, 10, "\tcmpdi 0, %r3, 9\n", false, false},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, 64, ADJACENT_UGT, 7, "\tcmpldi 0, %r3, 8\n", false, false},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, 32, ADJACENT_LT, 10, "\tcmpwi 0, %r3, 9\n", false, false},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_LT, 10, "\tcmpwi 0, %r3, 9\n", false, true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 32, ADJACENT_GE, 10, "\tcmpwi 0, %r3, 10\n", false, true},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, 32, ADJACENT_LT, 10, "\tcmpwi 0, %r3, 10\n", false, true},
};

static void test_isel_adjacent_constant(const adjacent_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    bool is_unsigned = test->pred == ADJACENT_ULT || test->pred == ADJACENT_UGT;
    anvil_type_t *word = test->bits == 32 ? (is_unsigned ? anvil_type_u32(ctx) : anvil_type_i32(ctx)) : (is_unsigned ? anvil_type_u64(ctx) : anvil_type_i64(ctx));
    anvil_type_t *params[2] = {word, word};
    anvil_module_t *module = anvil_module_create(ctx, "adjacent");
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, word, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *bound = test->bits == 32 ? (is_unsigned ? anvil_const_u32(ctx, (uint32_t)test->bound) : anvil_const_i32(ctx, (int32_t)test->bound))
                                            : (is_unsigned ? anvil_const_u64(ctx, (uint64_t)test->bound) : anvil_const_i64(ctx, test->bound));
    anvil_value_t *zero = test->bits == 32 ? (is_unsigned ? anvil_const_u32(ctx, 0) : anvil_const_i32(ctx, 0)) : (is_unsigned ? anvil_const_u64(ctx, 0) : anvil_const_i64(ctx, 0));
    anvil_value_t *c = test->pred == ADJACENT_LT    ? anvil_build_cmp_lt(ctx, a, bound, "c")
                       : test->pred == ADJACENT_GT  ? anvil_build_cmp_gt(ctx, a, bound, "c")
                       : test->pred == ADJACENT_GE  ? anvil_build_cmp_ge(ctx, a, bound, "c")
                       : test->pred == ADJACENT_LE  ? anvil_build_cmp_le(ctx, a, bound, "c")
                       : test->pred == ADJACENT_ULT ? anvil_build_cmp_ult(ctx, a, bound, "c")
                                                    : anvil_build_cmp_ugt(ctx, a, bound, "c");
    anvil_build_ret(ctx, test->value ? anvil_build_zext(ctx, c, word, "r") : anvil_build_select(ctx, c, x, zero, "r"));
    char *assembly = NULL;
    size_t length = 0;
    bool printed = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool ok = printed && strstr(assembly, test->compare) && (test->value || has_line(assembly, "\tisel ", NULL)) &&
              has_line(assembly, "\tli %r0, 0", NULL) == test->zero_in_r0;
    char message[200];
    snprintf(message, sizeof(message), "isel adjacent constant (arch %d, %u bits, predicate %d, %lld): `%s`, 0 %s r0", (int)test->arch, test->bits, (int)test->pred,
             (long long)test->bound, test->compare, test->zero_in_r0 ? "in" : "not in");
    CHECK(ok, message);
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* MachineIR gathering with a hook keeping no flags: a, b, x and y set,
 * then c = a < b; s = c ? x : y; the add t of `shape`; and its last
 * reader.  The add rises before the compare, a fixed register read
 * included; it sinks after the last reader where it reads s, except where
 * it reads a fixed register (sinking would stretch that register's live
 * range); before a branch it can do neither.  The function verifies either
 * way.  The index the add ends at, SIZE_MAX on a failure. */
static anvil_mir_func_t *gather_function(bool fixed_operand, gather_shape_t shape)
{
    bool branch = shape == GATHER_BRANCH;
    anvil_mir_func_t *func = anvil_mir_func_create("gather");
    if (!func)
        return NULL;
    anvil_mir_block_t entry = anvil_mir_current_block(func);
    anvil_mir_block_t yes = branch ? anvil_mir_add_block(func, "yes") : entry, no = branch ? anvil_mir_add_block(func, "no") : entry;
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64), y = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 8), s = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t t = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t compared[] = {a, b}, first[] = {c, x, y}, added[] = {shape == GATHER_RISE ? x : s, shape == GATHER_SINK ? x : y};
    bool built = anvil_mir_set_current_block(func, entry) && anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, a, 1) && anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, b, 2) &&
                 anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, x, 3) && anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, y, 4) &&
                 (!fixed_operand || anvil_mir_set_fixed_reg(func, x, 0)) &&
                 anvil_mir_add_instr(func, ANVIL_MIR_OP_CMP_LT, c, compared, 2) && anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, s, first, 3) &&
                 anvil_mir_add_instr(func, ANVIL_MIR_OP_ADD, t, added, 2);
    if (branch) {
        built = built && anvil_mir_add_cond_branch(func, c, yes, no) && anvil_mir_set_current_block(func, yes) &&
                anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &t, 1) && anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) &&
                anvil_mir_set_current_block(func, no) && anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    } else {
        anvil_mir_vreg_t u = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t second[] = {c, s, y}, kept[] = {t, u};
        built = built && anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, u, second, 3) && anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 2) &&
                anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    }
    if (!built) {
        anvil_mir_func_destroy(func);
        return NULL;
    }
    return func;
}

static size_t gathered_add(bool fixed_operand, gather_shape_t shape)
{
    anvil_mir_func_t *func = gather_function(fixed_operand, shape);
    char error[256] = {0};
    size_t at = SIZE_MAX;
    if (func && anvil_mir_gather_flag_readers(func, keeps_no_flags, NULL) && anvil_mir_verify(func, error, sizeof(error))) {
        for (size_t index = 0; index < anvil_mir_num_instrs(func) && at == SIZE_MAX; index++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(func, index, &info) && info.op == ANVIL_MIR_OP_ADD)
                at = index;
        }
    } else if (error[0]) {
        fprintf(stderr, "gather: %s\n", error);
    }
    anvil_mir_func_destroy(func);
    return at;
}

/* Each allocation of the gathering failing in turn (anvil_mir_calloc):
 * false, with the instructions where they were and the function verifying;
 * once all succeed, the add moves. */
static void test_gather_allocation_failure(gather_shape_t shape)
{
    bool failed = false, moved = false;
    for (size_t successes = 0; successes < 16 && !moved; successes++) {
        anvil_mir_func_t *func = gather_function(false, shape);
        if (!func) {
            CHECK(false, "gathering function built");
            return;
        }
        size_t count = anvil_mir_num_instrs(func);
        anvil_mir_opcode_t before[16];
        for (size_t index = 0; index < count && index < 16; index++) {
            anvil_mir_instr_info_t info;
            before[index] = anvil_mir_get_instr_info(func, index, &info) ? info.op : ANVIL_MIR_OP_INVALID;
        }
        anvil_mir_test_fail_alloc_after(func, successes);
        bool gathered = anvil_mir_gather_flag_readers(func, keeps_no_flags, NULL);
        bool same = anvil_mir_num_instrs(func) == count;
        for (size_t index = 0; index < count && index < 16 && same; index++) {
            anvil_mir_instr_info_t info;
            same = anvil_mir_get_instr_info(func, index, &info) && info.op == before[index];
        }
        char message[120];
        snprintf(message, sizeof(message), "gathering failing after %zu allocations leaves the function as it was", successes);
        if (!gathered) {
            failed = true;
            CHECK(same && anvil_mir_verify(func, NULL, 0), message);
        } else {
            moved = !same && anvil_mir_verify(func, NULL, 0);
        }
        anvil_mir_func_destroy(func);
    }
    CHECK(failed && moved, "the gathering fails on each allocation, then moves the add");
}

/* s = a < b ? x : k (or k : x) with the constant k fixed in a register
 * after the registerless marking, as the spill materialization adds one:
 * the select takes k in place, so its MOV prints nothing
 * (anvil_mir_isel_in_place) and the select must print k itself, never
 * read the register (ARM64 csel of wzr, PowerPC isel's 0 source, SystemZ
 * z13 LOCGHI). */
static void test_constant_arm_fixed_after_marking(void)
{
    static const struct {
        anvil_arch_t arch;
        bool then_constant;
        int64_t constant;
        int fixed;
        int live_in;         /* a, b, p and x arrive from here on, -1: set by MOVs */
        const char *reg;     /* the fixed register as printed */
        const char *loaded;  /* the end of a line loading it, when it is */
        const char *start;   /* a line starting so ... */
        const char *holding; /* ... and holding this is printed */
    } cases[] = {
        {ANVIL_ARCH_ARM64, false, 0, 12, -1, "x12", "x12, #0", "\tcsel ", "zr"},
        {ANVIL_ARCH_PPC64LE, true, 0, 9, 3, "%r9", "%r9, 0", "\tisel ", ", 0, %r"},
        {ANVIL_ARCH_ZARCH, false, 5, 5, -1, "R5", "R5,5", "         LOCGHI", ",5,"},
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("f");
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t constant = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t s = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t inputs[] = {a, b, p, x}, compared[] = {a, b}, stored[] = {s, p};
        anvil_mir_vreg_t arms[] = {c, cases[k].then_constant ? constant : x, cases[k].then_constant ? x : constant};
        bool built = fn && anvil_mir_set_fixed_reg(fn, constant, cases[k].fixed);
        for (int i = 0; i < 4 && built; i++)
            built = cases[k].live_in < 0 ? anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, inputs[i], NULL, 0)
                                         : anvil_mir_set_live_in(fn, inputs[i], true) && anvil_mir_set_fixed_reg(fn, inputs[i], cases[k].live_in + i);
        built = built && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, constant, cases[k].constant) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, c, compared, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, s, arms, 3) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        char *assembly = NULL;
        size_t length = 0;
        bool printed = false;
        if (built && cases[k].arch == ANVIL_ARCH_ARM64) {
            printed = anvil_arm64_regalloc_mir(fn) && anvil_arm64_emit_mir(fn, &assembly, &length);
        } else if (built && cases[k].arch == ANVIL_ARCH_PPC64LE) {
            anvil_cpu_features_t features = anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER9);
            anvil_mir_func_set_cpu_features(fn, features);
            printed = anvil_ppc_regalloc_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, features) &&
                      anvil_ppc_emit_mir_features(fn, ANVIL_PPC_VARIANT_PPC64LE, features, &assembly, &length);
        } else if (built) {
            anvil_cpu_features_t features = anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z13);
            anvil_mir_func_set_cpu_features(fn, features);
            printed = anvil_mainframe_regalloc_mir_features(fn, ANVIL_MAINFRAME_VARIANT_ZARCH, features) &&
                      anvil_mainframe_emit_mir_features(fn, ANVIL_MAINFRAME_VARIANT_ZARCH, features, &assembly, &length);
        }
        bool unread = printed && (!strstr(assembly, cases[k].reg) || strstr(assembly, cases[k].loaded));
        bool ok = unread && has_line(assembly, cases[k].start, cases[k].holding);
        char message[160];
        snprintf(message, sizeof(message), "constant arm fixed in %s after the marking (arch %d): `%s` holding `%s`, the register never read unset",
                 cases[k].reg, (int)cases[k].arch, cases[k].start, cases[k].holding);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_mir_func_destroy(fn);
    }
}

/* do { n -= 2; s = (s ^ y) + (s >> 7); } while (n != 0); return s; in
 * the pointer's width (a record form compares the whole register).  The
 * step comes before the arithmetic that changes the flags; it moves
 * down to its test (anvil_mir_sink_tested_operations), where the flags of its own
 * result decide the branch: `expected` is printed, `absent` (a test of n
 * of its own) is not. */
static void test_step_moves_to_its_test(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, const char *expected, const char *absent)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    bool valid = ctx && (cpu == ANVIL_CPU_GENERIC || anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK) && (abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(ctx, abi) == ANVIL_OK);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "steps");
    bool wide = ctx && anvil_ctx_get_arch_info(ctx)->ptr_size == 8;
    anvil_type_t *word = wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
    anvil_type_t *params[] = {word, word, word};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, word, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *loop = anvil_block_create(func, "loop"), *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, loop);
    anvil_set_insert_point(ctx, loop);
    anvil_value_t *n = anvil_build_phi(ctx, word, "n"), *sum = anvil_build_phi(ctx, word, "s");
    anvil_value_t *left = anvil_build_sub(ctx, n, wide ? anvil_const_u64(ctx, 2) : anvil_const_u32(ctx, 2), "left");
    anvil_value_t *mixed = anvil_build_xor(ctx, sum, anvil_func_get_param(func, 2), "mixed");
    anvil_value_t *next = anvil_build_add(ctx, mixed, anvil_build_shr(ctx, sum, wide ? anvil_const_u64(ctx, 7) : anvil_const_u32(ctx, 7), "high"), "next");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, left, wide ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0), "more"), loop, done);
    anvil_phi_add_incoming(n, anvil_func_get_param(func, 0), func->entry);
    anvil_phi_add_incoming(n, left, loop);
    anvil_phi_add_incoming(sum, anvil_func_get_param(func, 1), func->entry);
    anvil_phi_add_incoming(sum, next, loop);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, next);
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, expected) &&
            (!absent || !strstr(assembly, absent));
    char message[160];
    snprintf(message, sizeof(message), "arch %d: a loop's step moves down to its test, which reads its flags", (int)arch);
    CHECK(valid, message);
    if (!valid)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* MachineIR: y = -x (x loaded from g), then a branch on y == 0 at y's
 * width (`widen`: on y zero-extended to 64 bits), y stored to g when it is
 * not zero.  The
 * negation sets the flags its result's zero test reads (x86 `neg`,
 * PowerPC `neg.`): at one width the branch reads them and prints no
 * compare of its own; at another the compare stays. */
static char *negation_test(anvil_arch_t arch, unsigned bits, bool widen)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("f");
    unsigned pointer_bits = 64;
    anvil_mir_vreg_t address = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, (uint16_t)pointer_bits, false);
    anvil_mir_vreg_t x = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, (uint16_t)bits, true);
    anvil_mir_vreg_t y = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, (uint16_t)bits, true);
    anvil_mir_vreg_t tested = widen ? anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 64, false) : y;
    anvil_mir_vreg_t zero = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, widen ? 64 : (uint16_t)bits, false);
    anvil_mir_vreg_t condition = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 8, false);
    anvil_mir_block_t entry = anvil_mir_current_block(mir), on_zero = anvil_mir_add_block(mir, "zero"), otherwise = anvil_mir_add_block(mir, "other");
    anvil_mir_vreg_t stored[] = {y, address}, compared[] = {tested, zero};
    bool built = anvil_mir_set_current_block(mir, entry) && anvil_mir_add_instr_symbol(mir, ANVIL_MIR_OP_SYMBOL_ADDR, address, NULL, 0, "g") &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, x, &address, 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_NEG, y, &x, 1) &&
                 (!widen || anvil_mir_add_instr(mir, ANVIL_MIR_OP_ZEXT, tested, &y, 1)) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, zero, 0) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_EQ, condition, compared, 2) && anvil_mir_add_cond_branch(mir, condition, on_zero, otherwise) &&
                 anvil_mir_set_current_block(mir, on_zero) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) &&
                 anvil_mir_set_current_block(mir, otherwise) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    char *assembly = NULL;
    size_t length = 0;
    bool printed = false;
    if (built && arch == ANVIL_ARCH_X86_64)
        printed = anvil_x86_64_regalloc_mir(mir) && anvil_x86_64_emit_mir(mir, &assembly, &length);
    else if (built)
        printed = anvil_ppc_regalloc_mir_features(mir, ANVIL_PPC_VARIANT_PPC64LE, anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER8)) &&
                  anvil_ppc_emit_mir_features(mir, ANVIL_PPC_VARIANT_PPC64LE, anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER8), &assembly, &length);
    anvil_mir_func_destroy(mir);
    if (!printed) {
        free(assembly);
        return NULL;
    }
    return assembly;
}

static void test_negation_flags(void)
{
    static const struct {
        anvil_arch_t arch;
        unsigned bits;
        bool widen;
        const char *present, *absent;
    } cases[] = {
        {ANVIL_ARCH_X86_64, 64, false, "\tnegq ", "\ttestq "},
        {ANVIL_ARCH_X86_64, 32, false, "\tnegl ", "\ttestl "},
        {ANVIL_ARCH_X86_64, 32, true, "\ttestq ", NULL},
        {ANVIL_ARCH_PPC64LE, 64, false, "\tneg. ", "\tcmpdi "},
        {ANVIL_ARCH_PPC64LE, 32, true, "\tcmpdi ", "\tneg. "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        char *assembly = negation_test(cases[c].arch, cases[c].bits, cases[c].widen);
        bool ok = assembly && strstr(assembly, cases[c].present) && (!cases[c].absent || !strstr(assembly, cases[c].absent));
        char message[160];
        snprintf(message, sizeof(message), "arch %d, %u bits%s: a negation's zero test %s", (int)cases[c].arch, cases[c].bits, cases[c].widen ? ", widened" : "",
                 cases[c].widen ? "at another width keeps its compare" : "reads the negation's flags");
        CHECK(ok, message);
        if (!ok)
            fprintf(stderr, "%s\n", assembly ? assembly : "(not printed)");
        free(assembly);
    }
}

static bool adds_only(const void *user, const anvil_mir_func_t *func, size_t index, const anvil_mir_instr_info_t *info)
{
    (void)user;
    (void)func;
    (void)index;
    return info->op == ANVIL_MIR_OP_ADD;
}

/* t = a OP b; u = a ^ b; if (t == 0): anvil_mir_sink_tested_operations
 * moves an add the hook names down to its compare, past the xor, and
 * leaves a multiply (no target sets usable flags from one) where it is;
 * with no hook nothing moves. */
static void test_tested_operations_follow_the_target(void)
{
    for (int shape = 0; shape < 3; shape++) {
        bool add = shape != 1, hooked = shape != 2;
        anvil_mir_func_t *fn = anvil_mir_func_create("tested");
        anvil_mir_block_t yes = anvil_mir_add_block(fn, "yes"), no = anvil_mir_add_block(fn, "no");
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t t = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), u = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t zero = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t operands[] = {a, b}, tested[] = {t, zero};
        bool built = fn && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, a, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, b, 1) &&
                     anvil_mir_add_instr(fn, add ? ANVIL_MIR_OP_ADD : ANVIL_MIR_OP_MUL, t, operands, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_XOR, u, operands, 2) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, zero, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_EQ, c, tested, 2) &&
                     anvil_mir_add_cond_branch(fn, c, yes, no) && anvil_mir_set_current_block(fn, yes) &&
                     anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &u, 1) && anvil_mir_set_current_block(fn, no) &&
                     anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &t, 1);
        bool sunk = built && anvil_mir_sink_tested_operations(fn, hooked ? adds_only : NULL, NULL);
        anvil_mir_instr_info_t info;
        bool moved = sunk && anvil_mir_get_instr_info(fn, 4, &info) && info.def == t;
        bool kept = sunk && anvil_mir_get_instr_info(fn, 2, &info) && info.def == t;
        char message[128];
        snprintf(message, sizeof(message), "a tested %s %s to its compare", add ? "add" : "multiply", add && hooked ? "moves" : "stays away from");
        CHECK(add && hooked ? moved : kept, message);
        anvil_mir_func_destroy(fn);
    }
}

/* SystemZ MachineIR: c = a < b, then an extension of an incoming byte or
 * halfword into 64 bits, then two selects on c: one compare, which both
 * selects read (no LTR of the boolean), and the extension in one
 * instruction (LLGCR/LGBR/LLGHR/LGHR) where the extended-immediate
 * facility is present, `one_form`, else by N or shifts. */
static void test_systemz_extension_between(anvil_cpu_model_t cpu, unsigned bits, bool is_signed, bool one_form)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_cpu_features_t features = anvil_ctx_get_cpu_features(ctx);
    anvil_ctx_destroy(ctx);
    anvil_mir_func_t *func = anvil_mir_func_create("extended");
    anvil_mir_func_set_cpu_features(func, features);
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64), y = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t narrow = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, (uint16_t)bits), wide = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 8), s = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t u = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t compared[] = { a, b }, first[] = { c, x, y }, second[] = { c, y, x }, kept_values[] = { s, u, wide };
    anvil_mir_vreg_t incoming[] = { a, b, x, y, narrow };
    bool built = anvil_mir_set_vreg_signed(func, narrow, is_signed);
    for (unsigned i = 0; i < 5 && built; i++)
        built = anvil_mir_set_live_in(func, incoming[i], true) && anvil_mir_set_fixed_reg(func, incoming[i], 2 + i);
    built = built && anvil_mir_add_instr(func, ANVIL_MIR_OP_CMP_LT, c, compared, 2) &&
            anvil_mir_add_instr(func, is_signed ? ANVIL_MIR_OP_SEXT : ANVIL_MIR_OP_ZEXT, wide, &narrow, 1) &&
            anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, s, first, 3) && anvil_mir_add_instr(func, ANVIL_MIR_OP_SELECT, u, second, 3) &&
            anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept_values, 3) &&
            anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    char *text = NULL;
    size_t length = 0;
    bool emitted = built && anvil_mainframe_regalloc_mir_features(func, ANVIL_MAINFRAME_VARIANT_ZARCH, features) &&
                   anvil_mainframe_emit_mir_features(func, ANVIL_MAINFRAME_VARIANT_ZARCH, features, &text, &length) && text;
    static const char *const forms[2][2] = { { " LLGCR ", " LLGHR " }, { " LGBR ", " LGHR " } };
    const char *form = forms[is_signed][bits == 16];
    bool ok = emitted && count_occurrences(text, form) == (one_form ? 1u : 0u) && count_occurrences(text, " CGR ") == 1 && !count_occurrences(text, " LTR ");
    char message[160];
    snprintf(message, sizeof(message), "SystemZ cpu %d: a %u-bit %s extension between a compare and its selects leaves one compare", (int)cpu, bits,
             is_signed ? "sign" : "zero");
    CHECK(ok, message);
    if (!ok && text)
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_mir_func_destroy(func);
}

int main(void)
{
    test_constant_arm_fixed_after_marking();
    test_cases(cases, sizeof(cases) / sizeof(cases[0]), ANVIL_ABI_DEFAULT);
    test_cases(gnu_systemz_cases, sizeof(gnu_systemz_cases) / sizeof(gnu_systemz_cases[0]), ANVIL_ABI_SYSV);
    test_tested_operations_follow_the_target();
    test_step_moves_to_its_test(ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\tsubq $2, %rdi\n\tj", "\ttestq %rdi");
    test_step_moves_to_its_test(ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, ANVIL_CPU_X86_PENTIUM4, "\tsubl $2, ", "\ttestl");
    test_step_moves_to_its_test(ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\tcbnz x", NULL);
    test_step_moves_to_its_test(ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\taddic. ", "\tcmpwi");
    test_step_moves_to_its_test(ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\taddic. ", "\tcmpdi");
    test_step_moves_to_its_test(ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, ANVIL_CPU_PPC64_POWER9, "\taddic. ", "\tcmpdi");
    test_step_moves_to_its_test(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, "\taghi\t%r", "\tltgr\t");
    /* The MVS linkage's logical forms leave no code for zero alone: the step stays, the test is its own. */
    test_step_moves_to_its_test(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z196, "SLGFI ", "AGHI ");
    test_step_moves_to_its_test(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, " CHI   R", "AHI ");
    test_flag_rules();
    test_negation_flags();
    test_form_cases();
    for (size_t w = 0; w < sizeof(writeback_cases) / sizeof(writeback_cases[0]); w++)
        test_writeback_between_readers(&writeback_cases[w]);
    for (unsigned bits = 8; bits <= 16; bits *= 2)
        for (int is_signed = 0; is_signed < 2; is_signed++) {
            test_systemz_extension_between(ANVIL_CPU_ZARCH_Z196, bits, is_signed, true);
            test_systemz_extension_between(ANVIL_CPU_ZARCH_Z900, bits, is_signed, false);
        }
    const anvil_arch_t byte_archs[] = { ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390, ANVIL_ARCH_S370 };
    for (size_t a = 0; a < sizeof(byte_archs) / sizeof(byte_archs[0]); a++) {
        test_bool_to_byte(byte_archs[a], ANVIL_OPT_NONE);
        test_bool_to_byte(byte_archs[a], ANVIL_OPT_STANDARD);
    }
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_OGT, "\tcmpps $1,", NULL, "\torps ");
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_UGE, "\tcmpps $5,", NULL, "\torps ");
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_ONE, "\tcmpps $1,", "\tcmpps $1,", "\torps ");
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_UEQ, "\tcmpps $0,", "\tcmpps $3,", "\torps ");
    test_vector_fcmp(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_FCMP_ULT, "\tcmpps $6,", NULL, "\torps ");
    test_vector_fcmp(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, ANVIL_FCMP_OGT, "\txvcmpgtsp %vs", NULL, "\txxlor %vs");
    test_vector_fcmp(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, ANVIL_FCMP_ONE, "\txvcmpgtsp %vs", "\txvcmpgtsp %vs", "\txxlor %vs");
    test_far_frame(8192, false);
    test_far_frame(1 << 20, true);
    test_constant_arms(constant_arm_cases, sizeof(constant_arm_cases) / sizeof(constant_arm_cases[0]), ANVIL_ABI_DEFAULT);
    test_constant_arms(gnu_constant_arm_cases, sizeof(gnu_constant_arm_cases) / sizeof(gnu_constant_arm_cases[0]), ANVIL_ABI_SYSV);
    for (size_t k = 0; k < sizeof(ppc_select_cases) / sizeof(ppc_select_cases[0]); k++)
        test_ppc_select_mir(&ppc_select_cases[k]);
    for (size_t k = 0; k < sizeof(adjacent_cases) / sizeof(adjacent_cases[0]); k++)
        test_isel_adjacent_constant(&adjacent_cases[k]);
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *clean[3];
        const char *ending;
    } values[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, {"\tmovzb", "\tmovl $0, ", "\tmovl $1, "}, NULL},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, {"\tmovzb", "\tmovl $0, ", "\tmovl $1, "}, NULL},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, {"\tmovzb", "\tmovl $0, ", "\tmovl $1, "}, NULL},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, {"\tcset ", "\tcsinc ", NULL}, NULL},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, {"\trlwinm ", "\tisel ", NULL}, NULL},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, {"\trlwinm ", "\tisel ", NULL}, NULL},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, {"\tisel ", NULL, NULL}, NULL},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, {"\tsetbc", NULL, NULL}, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, {"         LOCGR ", NULL, NULL}, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, {"         LOCGHI ", NULL, NULL}, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, {"         LA    ", NULL, NULL}, ",1"},
        {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, {"         LA    ", NULL, NULL}, ",1"},
        {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z13, {"         LOCHI ", NULL, NULL}, NULL},
        {ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z196, {"         LOCR  ", NULL, NULL}, NULL},
        {ANVIL_ARCH_S370_XA, ANVIL_CPU_GENERIC, {"         LA    ", NULL, NULL}, ",1"},
        {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, {"         LA    ", NULL, NULL}, ",1"},
    };
    for (size_t v = 0; v < sizeof(values) / sizeof(values[0]); v++)
        test_fp_compare_values(values[v].arch, values[v].cpu, values[v].clean, values[v].ending);
    test_constant_after_compare(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, FP_IMM_ONE);
    test_constant_after_compare(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, FP_IMM_ONE);
    test_constant_after_compare(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, FP_IMM_TWO);
    test_constant_after_compare(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, FP_IMM_TWO);
    CHECK(gathered_add(false, GATHER_RISE) == 4, "an add between a compare's select readers moves before the compare");
    CHECK(gathered_add(true, GATHER_RISE) == 4, "an add reading a fixed register rises before the compare");
    CHECK(gathered_add(false, GATHER_SINK) == 7, "an add reading a select's result sinks after the last reader");
    CHECK(gathered_add(true, GATHER_SINK) == 6, "an add reading a fixed register does not sink");
    CHECK(gathered_add(false, GATHER_BRANCH) == 6, "an add reading a select's result before a branch on the compare stays");
    test_gather_allocation_failure(GATHER_RISE);
    test_gather_allocation_failure(GATHER_SINK);
    test_fp_predicates(ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\tset");
    test_fp_predicates(ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, ANVIL_CPU_X86_PENTIUM4, "\tset");
    test_fp_predicates(ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, ANVIL_CPU_X86_I486, "\tset");
    test_fp_predicates(ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, ANVIL_CPU_PPC64_970, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\tcset");
    test_fp_predicates(ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, ANVIL_CPU_PPC64_POWER9, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z196, "         LTR");
    test_fp_predicates(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, "\tltr\t");
    test_fp_predicates(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "         LTR");
    test_fp_predicates(ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, "         LTR");
    test_int_to_fp(ANVIL_ARCH_X86_64, -7, false, true, true);
    test_int_to_fp(ANVIL_ARCH_X86_64, (INT64_C(1) << 60) + 1, true, true, true);
    test_int_to_fp(ANVIL_ARCH_X86_64, -1, false, false, true);
    test_int_to_fp(ANVIL_ARCH_ARM64, 16777217, true, true, true);
    test_int_to_fp(ANVIL_ARCH_PPC64LE, INT64_MIN + 1, true, false, true);
    test_int_to_fp(ANVIL_ARCH_S370, 1000, true, true, true);
    test_int_to_fp(ANVIL_ARCH_S370, (INT64_C(1) << 24) - 1, true, true, true);
    test_int_to_fp(ANVIL_ARCH_S370, INT64_C(1) << 24, true, true, false);
    test_int_to_fp(ANVIL_ARCH_S370, (INT64_C(1) << 53), false, true, true);
    test_int_to_fp(ANVIL_ARCH_S370, (INT64_C(1) << 53) + 1, false, true, false);
    test_int_to_fp(ANVIL_ARCH_S370, -1, false, false, false);
    if (failures)
        fprintf(stderr, "condition_flags_regression: %d failure(s)\n", failures);
    else
        printf("condition_flags_regression: all passed\n");
    return failures ? 1 : 0;
}
