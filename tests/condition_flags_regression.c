/* Conditions read from the flags on every target: one compare read by two
 * selects and a branch is printed once and never re-tested as a boolean
 * (anvil_mir_isel_flag_readers), an instruction between its readers that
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
 * arm). */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_opt.h"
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
} shape_t;

static void build(anvil_ctx_t *ctx, anvil_module_t **module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    bool wide = shape >= INC_SELECT && shape != SHARED_SYMBOL && (shape < SELECT_CHAIN || shape == SHIFT_FIRST || shape == SHIFT_COUNT);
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
    }
}

/* Lines starting with `start`. */
static int count_lines(const char *text, const char *start)
{
    int count = 0;
    size_t length = strlen(start);
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        count += strncmp(line, start, length) == 0;
    return count;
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

static const condition_case_t cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SHARED, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SHARED, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHARED, "\tcmp ", 1, {"\tcset", NULL}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, false, SHARED, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SHARED, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED, "         CR    ", 1, {"         LTR", NULL}},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false, SHARED, "         CR    ", 1, {"         LTR", NULL}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, SHARED_ZERO, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, SHARED_ZERO, "\tcmpl ", 1, {"\tset", "\ttest"}},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, SHARED_ZERO, "\tcmp ", 1, {"\tcset", "\tcbnz"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, SHARED_ZERO, "\tcmpw ", 1, {"\tmfcr", "\tcmpwi"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, SHARED_ZERO, "         CR    ", 1, {"         LTR", NULL}},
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
    /* The add between the AND and its test changes x86's flags: the AND
     * prints as and, then the flags of its result are tested. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, AND_TEST_ADD, "\tandl $240,", 1, {"\ttestl $240", NULL}},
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
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, COUNT_SELECT, "         CGR   ", 1, {NULL, NULL}},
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
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, ZEXT_STORE, "         CR    ", 1, {NULL, NULL}},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false, ZEXT_STORE, "         CR    ", 1, {"         LTR", NULL}},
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

static void test_cases(void)
{
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const condition_case_t *test = &cases[c];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (!ctx) {
            CHECK(false, "target context");
            continue;
        }
        if (test->cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, test->cpu);
        if (test->pic)
            anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIC);
        if (test->arch == ANVIL_ARCH_ZARCH)
            anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = NULL;
        build(ctx, &module, test->shape);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        int times = generated ? count_lines(assembly, test->line) : 0;
        bool ok = generated && (test->times ? times == test->times : times > 0);
        for (int a = 0; a < 2 && ok; a++)
            ok = !test->absent[a] || !has_line(assembly, test->absent[a], NULL);
        if (ok && test->pic && test->arch == ANVIL_ARCH_X86)
            ok = got_add_apart(assembly);
        char message[200];
        snprintf(message, sizeof(message), "case %zu (arch %d, shape %d): `%s` %d time(s), without `%s` `%s`", c, (int)test->arch, (int)test->shape,
                 test->line + 1, test->times, test->absent[0] ? test->absent[0] + 1 : "", test->absent[1] ? test->absent[1] + 1 : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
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

/* A SystemZ condition reader after an add with no compare between them
 * reads the add's condition code. */
static bool hlasm_reads_compare(const char *text)
{
    bool added = false;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        char op[16];
        if (!hlasm_mnemonic(line, op, sizeof(op)))
            continue;
        if (op[0] == 'C' || strncmp(op, "LT", 2) == 0 || strncmp(op, "TM", 2) == 0)
            added = false;
        else if (strcmp(op, "AR") == 0 || strcmp(op, "AGR") == 0 || strcmp(op, "ALR") == 0 || strcmp(op, "ALGR") == 0)
            added = true;
        else if (added && (strncmp(op, "LOC", 3) == 0 || strcmp(op, "BRC") == 0 || (op[0] == 'J' && op[1] != '\0')))
            return false;
    }
    return true;
}

/* A frame beyond a 12-bit displacement: a spill slot's address is an add,
 * which sets the condition code, between a compare and the selects that
 * read it (systemz_keeps_flags). */
static void test_far_frame(void)
{
    enum { VALUES = 24, FRAME_BYTES = 8192 };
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
    anvil_type_t *array = anvil_type_array(ctx, i64, FRAME_BYTES / 8);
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
    bool ok = error == ANVIL_OK && assembly && hlasm_reads_compare(assembly);
    CHECK(ok, "zarch: selects past a far spill slot read a compare");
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
static void test_fp_predicates(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *retest)
{
    for (int pred = ANVIL_FCMP_FALSE; pred <= ANVIL_FCMP_TRUE; pred++) {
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

/* x86 vector FCMP on four floats: the predicates anvil_mir_vector_fcmp
 * plans from the SSE table, `first` and `second` (NULL: one compare), each
 * a line's start. */
static void test_vector_fcmp(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_fcmp_pred_t pred, const char *first, const char *second)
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
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && count_lines(assembly, first) == 1 + (second && !strcmp(first, second)) &&
              (!second || count_lines(assembly, second) >= 1) && (!second || count_lines(assembly, "\torps ") >= 1);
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

/* MachineIR gathering with a hook keeping no flags: a, b, x and y set,
 * then c = a < b; s = c ? x : y; the add t of `shape`; and its last
 * reader.  The add rises before the compare, a fixed register read
 * included; it sinks after the last reader where it reads s, except where
 * it reads a fixed register (sinking would stretch that register's live
 * range); before a branch it can do neither.  The function verifies either
 * way.  The index the add ends at, SIZE_MAX on a failure. */
static size_t gathered_add(bool fixed_operand, gather_shape_t shape)
{
    bool branch = shape == GATHER_BRANCH;
    anvil_mir_func_t *func = anvil_mir_func_create("gather");
    if (!func)
        return SIZE_MAX;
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
    char error[256] = {0};
    size_t at = SIZE_MAX;
    if (built && anvil_mir_gather_flag_readers(func, keeps_no_flags, NULL) && anvil_mir_verify(func, error, sizeof(error))) {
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

int main(void)
{
    test_cases();
    const anvil_arch_t byte_archs[] = { ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390, ANVIL_ARCH_S370 };
    for (size_t a = 0; a < sizeof(byte_archs) / sizeof(byte_archs[0]); a++) {
        test_bool_to_byte(byte_archs[a], ANVIL_OPT_NONE);
        test_bool_to_byte(byte_archs[a], ANVIL_OPT_STANDARD);
    }
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_OGT, "\tcmpps $1,", NULL);
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_UGE, "\tcmpps $5,", NULL);
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_ONE, "\tcmpps $1,", "\tcmpps $1,");
    test_vector_fcmp(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_FCMP_UEQ, "\tcmpps $0,", "\tcmpps $3,");
    test_vector_fcmp(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_FCMP_ULT, "\tcmpps $6,", NULL);
    test_far_frame();
    test_constant_after_compare(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, FP_IMM_ONE);
    test_constant_after_compare(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, FP_IMM_ONE);
    test_constant_after_compare(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, FP_IMM_TWO);
    test_constant_after_compare(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, FP_IMM_TWO);
    CHECK(gathered_add(false, GATHER_RISE) == 4, "an add between a compare's select readers moves before the compare");
    CHECK(gathered_add(true, GATHER_RISE) == 4, "an add reading a fixed register rises before the compare");
    CHECK(gathered_add(false, GATHER_SINK) == 7, "an add reading a select's result sinks after the last reader");
    CHECK(gathered_add(true, GATHER_SINK) == 6, "an add reading a fixed register does not sink");
    CHECK(gathered_add(false, GATHER_BRANCH) == 6, "an add reading a select's result before a branch on the compare stays");
    test_fp_predicates(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "\tset");
    test_fp_predicates(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "\tset");
    test_fp_predicates(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "\tset");
    test_fp_predicates(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "\tcset");
    test_fp_predicates(ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "\tcmpwi");
    test_fp_predicates(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, "         LTR");
    test_fp_predicates(ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, "         LTR");
    test_fp_predicates(ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, "         LTR");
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
