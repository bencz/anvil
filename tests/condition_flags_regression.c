/* Conditions read from the flags on every target: one compare read by two
 * selects and a branch is printed once and never re-tested as a boolean
 * (anvil_mir_isel_flag_readers), an instruction between its readers that
 * would change the flags moves before it (anvil_mir_gather_flag_readers);
 * x & c tested against zero prints as a test under the mask
 * (anvil_mir_isel_and_test); ARM64 selects of x + 1, ~x and -x print
 * csinc, csinv and csneg, -(a < b) csetm, and a difference tested against
 * zero subs; every FCMP predicate feeds a select and a branch from the
 * flags; an i386 PIC symbol address (an add) and a SystemZ spill slot
 * beyond a 12-bit displacement (an add) between readers are never read as
 * the compare's flags; SITOFP and UITOFP of a constant fold, under HFP only
 * where exact. */
#include "anvil/anvil_internal.h"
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
} shape_t;

static void build(anvil_ctx_t *ctx, anvil_module_t **module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    bool wide = shape >= INC_SELECT && shape != SHARED_SYMBOL;
    anvil_type_t *word = wide ? i64 : i32;
    bool fp = shape == SHARED_FP || shape == FP_INC_SELECT;
    anvil_type_t *params[5] = { fp ? f64 : word, fp ? f64 : word, word, word, anvil_type_ptr(ctx, word) };
    *module = anvil_module_create(ctx, "conditions");
    anvil_func_t *func = anvil_func_create(*module, "f", anvil_type_func(ctx, word, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *x = anvil_func_get_param(func, 2);
    anvil_value_t *y = anvil_func_get_param(func, 3), *p = anvil_func_get_param(func, 4);
    anvil_value_t *one = wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1), *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *c = fp ? anvil_build_fcmp(ctx, shape == SHARED_FP ? ANVIL_FCMP_OLE : ANVIL_FCMP_ONE, a, b, "c") : anvil_build_cmp_lt(ctx, a, b, "c");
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

int main(void)
{
    test_cases();
    test_far_frame();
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
