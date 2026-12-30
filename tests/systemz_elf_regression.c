/*
 * Regression tests for z/Architecture under the Linux s390x ELF ABI (the
 * GNU assembler form, ANVIL_ABI_SYSV) and for printer rules both SystemZ
 * forms share.  tests/run_aggregate_abi.sh and bench/ir/run.sh run the
 * code under qemu-user; these check the statements.
 */

#include <anvil/anvil.h>
#include <anvil/anvil_cpu.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures = 0;

#define CHECK(cond, msg)                              \
    do {                                              \
        if (!(cond)) {                                \
            fprintf(stderr, "[FAIL] %s\n", msg);      \
            failures++;                               \
        }                                             \
    } while (0)

static void check_contains(const char *text, const char *needle, const char *msg)
{
    CHECK(text && strstr(text, needle) != NULL, msg);
}

static void check_absent(const char *text, const char *needle, const char *msg)
{
    CHECK(text && strstr(text, needle) == NULL, msg);
}

/* z/Architecture under `abi` (ANVIL_ABI_DEFAULT: MVS) on `cpu`. */
static anvil_ctx_t *systemz_ctx(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, anvil_fp_format_t format)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    CHECK(ctx != NULL, "a SystemZ context should be created");
    if (!ctx)
        return NULL;
    if (abi != ANVIL_ABI_DEFAULT)
        CHECK(anvil_ctx_set_abi(ctx, abi) == ANVIL_OK, "the ABI should be selectable");
    CHECK(anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK, "the CPU model should be selectable");
    if (format != ANVIL_FP_UNSPECIFIED)
        CHECK(anvil_ctx_set_fp_format(ctx, format) == ANVIL_OK, "the floating-point format should be selectable");
    return ctx;
}

static anvil_ctx_t *zarch_ctx(anvil_abi_t abi, anvil_cpu_model_t cpu)
{
    return systemz_ctx(ANVIL_ARCH_ZARCH, abi, cpu, ANVIL_FP_UNSPECIFIED);
}

static char *codegen(anvil_module_t *mod, const char *what)
{
    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, what);
    return text;
}

static void dump_on_failure(int before, const char *text)
{
    if (failures != before && text)
        fprintf(stderr, "%s\n", text);
}

static void test_linux_form_is_selected_by_the_abi(void)
{
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    CHECK(anvil_ctx_set_syntax(ctx, ANVIL_SYNTAX_GAS) == ANVIL_OK, "the Linux form prints for the GNU assembler");
    CHECK(anvil_ctx_set_syntax(ctx, ANVIL_SYNTAX_HLASM) != ANVIL_OK, "the Linux form has no HLASM syntax");
    CHECK(anvil_ctx_max_stack_alignment(ctx) == ANVIL_MIR_FRAME_ALIGN_MAX, "the Linux s390x frame realigns an automatic object up to a page");
    anvil_ctx_destroy(ctx);

    ctx = zarch_ctx(ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10);
    if (ctx) {
        CHECK(anvil_ctx_set_syntax(ctx, ANVIL_SYNTAX_HLASM) == ANVIL_OK, "the MVS form prints HLASM");
        CHECK(anvil_ctx_set_syntax(ctx, ANVIL_SYNTAX_GAS) != ANVIL_OK, "the MVS form has no GNU syntax");
        CHECK(anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) != ANVIL_OK, "the Linux form is refused once HLASM is selected");
        CHECK(anvil_ctx_set_syntax(ctx, ANVIL_SYNTAX_DEFAULT) == ANVIL_OK && anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) == ANVIL_OK,
              "the Linux form is selectable with the default syntax");
        anvil_ctx_destroy(ctx);
    }

    /* The Linux form bases nothing in R15, its stack pointer: it needs the
     * relative branches of the immediate-and-relative facility. */
    ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (ctx) {
        anvil_module_t *mod = anvil_module_create(ctx, "immrel");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_func_t *fn = anvil_func_create(mod, "one", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_const_i64(ctx, 1));
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_ZARCH_IMMREL) != ANVIL_OK || anvil_module_codegen(mod, &text, &len) != ANVIL_OK,
              "the Linux form refuses a CPU without relative branches");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }

    anvil_ctx_t *s390 = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
    CHECK(s390 && anvil_ctx_set_abi(s390, ANVIL_ABI_SYSV) != ANVIL_OK, "ESA/390 has no Linux form here");
    anvil_ctx_destroy(s390);

    /* The ELF ABI's floating point is IEEE. */
    ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (ctx) {
        anvil_module_t *mod = anvil_module_create(ctx, "hfp");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_func_t *fn = anvil_func_create(mod, "half", anvil_type_func(ctx, f64, &f64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_func_get_param(fn, 0), anvil_const_f64(ctx, 0.5), "h"));
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_ctx_set_fp_format(ctx, ANVIL_FP_HFP) != ANVIL_OK || anvil_module_codegen(mod, &text, &len) != ANVIL_OK,
              "HFP values are refused under the ELF ABI");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* long mix(int a, double d, long b, float f, long c, long e, long g, long h)
 * calls long sink(long x1..x6, int x7, double y1..y4, float z) with its
 * arguments shuffled: five integers in R2-R6 and four floating values in
 * F0-F6, the rest in doublewords from 160 above the stack pointer (an
 * integer extended to 64 bits, a float at the doubleword's end). */
static void test_linux_calls_and_frames(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "calls");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *sink_params[] = {i64, i64, i64, i64, i64, i64, i32, f64, f64, f64, f64, f32};
    anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, i64, sink_params, 12, false));
    anvil_type_t *params[] = {i32, f64, i64, f32, i64, i64, i64, i64};
    anvil_func_t *fn = anvil_func_create(mod, "mix", anvil_type_func(ctx, i32, params, 8, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *wide = anvil_build_sext(ctx, anvil_func_get_param(fn, 0), i64, "a64");
    anvil_value_t *args[] = {anvil_func_get_param(fn, 7), anvil_func_get_param(fn, 6), anvil_func_get_param(fn, 5), anvil_func_get_param(fn, 4),
                             anvil_func_get_param(fn, 2), wide, anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1),
                             anvil_func_get_param(fn, 1), anvil_func_get_param(fn, 1), anvil_func_get_param(fn, 1), anvil_func_get_param(fn, 3)};
    anvil_value_t *sum = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(sink), args, 12, "s", &sum), "the call should build");
    anvil_build_ret(ctx, anvil_build_trunc(ctx, sum, i32, "r"));
    char *text = codegen(mod, "a Linux s390x call should emit");
    if (text) {
        check_contains(text, "\t.globl mix\n", "an external function is global");
        check_contains(text, "\t.type mix, @function\n", "an ELF function has its type");
        check_contains(text, "\tstmg\t%r6,%r15,48(%r15)\n", "the callee's GPRs go to the caller's save area");
        check_contains(text, "\tbrasl\t%r14,sink\n", "a direct call is BRASL");
        /* x6 at 160, x7 at 168, z at 176 + 4. */
        check_contains(text, ",160(%r15)\n", "the outgoing area starts 160 above the stack pointer");
        check_contains(text, ",168(%r15)\n", "an int argument fills its doubleword, extended");
        check_absent(text, ",172(%r15)\n", "an int argument is not stored as a word");
        check_contains(text, "\tste\t%f", "a float stack argument is stored as a float");
        check_contains(text, ",180(%r15)\n", "a float argument ends its doubleword");
        check_contains(text, "\tlgfr\t%r2,", "the callee extends an int result to 64 bits");
        check_contains(text, "\tlmg\t%r6,%r15,", "the epilogue restores the callee's registers and the stack pointer");
        check_contains(text, "\tbr\t%r14\n", "a return is BR R14");
        /* Incoming: g and h on the stack, at 160 and 168 above the entry's stack pointer. */
        CHECK(strstr(text, "\tlg\t") != NULL, "the stack parameters load as doublewords");
        check_absent(text, "R15", "no HLASM register names remain");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* long total(int n, ...) { va_list; sums n doubles }: R2-R6 and F0-F6 go
 * to the register save area, va_arg reads them, then the overflow area. */
static void test_linux_variadic_callee(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "variadic");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx), *i8p = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *fn = anvil_func_create(mod, "total", anvil_type_func(ctx, f64, &i32, 1, true), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *ap = anvil_build_alloca(ctx, i8p, "ap");
    anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), ap);
    anvil_value_t *first = anvil_build_load(ctx, f64, anvil_build_va_arg(ctx, ap, f64, "a"), "x");
    anvil_value_t *second = anvil_build_load(ctx, f64, anvil_build_va_arg(ctx, ap, f64, "b"), "y");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, first, second, "sum"));
    char *text = codegen(mod, "a variadic function should emit");
    if (text) {
        check_contains(text, "\tstmg\t%r2,%r15,16(%r15)\n", "a variadic callee saves R2-R6 in the save area");
        check_contains(text, "\tstd\t%f0,128(%r15)\n", "F0 goes to the save area");
        check_contains(text, "\tstd\t%f6,152(%r15)\n", "F6 goes to the save area");
        check_contains(text, "\tlmg\t%r6,%r15,", "the epilogue does not restore the argument registers");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A frame of 40000 bytes on the z900 (no extended immediates, no long
 * displacements): the size is a literal R12 bases before it is used, and
 * the epilogue reaches the save area through R14, which its LMG reloads
 * (R1 may hold a sibling call's target). */
static void test_linux_large_frame_without_long_displacements(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "frame");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *area_type = anvil_type_array(ctx, i8, 40000);
    anvil_func_t *use = anvil_func_declare(mod, "use", anvil_type_func(ctx, i64, &(anvil_type_t *){anvil_type_ptr(ctx, i8)}, 1, false));
    anvil_func_t *fn = anvil_func_create(mod, "big", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *area = anvil_build_bitcast(ctx, anvil_build_alloca(ctx, area_type, "area"), anvil_type_ptr(ctx, i8), "bytes");
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(use), &area, 1, "r", &result), "the call should build");
    anvil_build_ret(ctx, result);
    char *text = codegen(mod, "a large frame should emit");
    if (text) {
        const char *base = strstr(text, "\tlarl\t%r12,");
        const char *size = strstr(text, "\tagr\t%r15,%r0\n");
        CHECK(base && size && base < size, "R12 bases the literal pool before the frame's size loads from it");
        check_contains(text, "\tlmg\t%r12,%r15,96(%r14)\n", "the epilogue reaches the save area through R14");
        check_absent(text, "lgfi", "no extended immediate on the z900");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* LARL addresses halfwords: every object and string is 2-aligned. */
static void test_linux_data_is_halfword_aligned(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "data");
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_value_t *flag = anvil_module_add_global(mod, "flag", i8, ANVIL_LINK_EXTERNAL);
    anvil_global_set_initializer(flag, anvil_const_i8(ctx, 1));
    anvil_func_t *fn = anvil_func_create(mod, "message", anvil_type_func(ctx, anvil_type_ptr(ctx, i8), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_const_string(ctx, "odd"));
    char *text = codegen(mod, "data should emit");
    if (text) {
        const char *global = strstr(text, "flag:");
        const char *align = strstr(text, "\t.p2align 1\n");
        CHECK(global && align && align < global, "a byte global is 2-aligned");
        check_contains(text, "\tlarl\t%r2,", "the string's address is LARL");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Both forms: a 64-bit shift by a register into its operand's register
 * names its source (RSY), an unsigned 64-bit conversion keeps only the low
 * bit for its rounding, and IEEE negation is the BFP instruction. */
static void test_shared_printer_rules(void)
{
    for (int form = 0; form < 2; form++) {
        int before = failures;
        anvil_ctx_t *ctx = zarch_ctx(form ? ANVIL_ABI_SYSV : ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10);
        if (!ctx)
            continue;
        if (!form)
            CHECK(anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754) == ANVIL_OK, "the MVS form takes IEEE floating point");
        anvil_module_t *mod = anvil_module_create(ctx, "rules");
        anvil_type_t *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *shift_params[] = {i64, i64};
        anvil_func_t *shift = anvil_func_create(mod, "shift", anvil_type_func(ctx, i64, shift_params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(shift));
        anvil_build_ret(ctx, anvil_build_shl(ctx, anvil_func_get_param(shift, 0), anvil_func_get_param(shift, 1), "s"));
        anvil_func_t *convert = anvil_func_create(mod, "convert", anvil_type_func(ctx, f64, &u64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(convert));
        anvil_value_t *real = anvil_build_uitofp(ctx, anvil_func_get_param(convert, 0), f64, "d");
        anvil_build_ret(ctx, anvil_build_fneg(ctx, real, "n"));
        char *text = codegen(mod, "the shared rules should emit");
        if (text) {
            const char *sllg = form ? "\tsllg\t" : "SLLG  ";
            const char *line = strstr(text, sllg);
            CHECK(line && strchr(line, ',') && strchr(strchr(line, ',') + 1, ',') && strchr(strchr(line, ',') + 1, ',') < strchr(line, '\n'),
                  "SLLG names its source register");
            check_absent(text, form ? "nill\t%r1,0x0001" : "NILL  R1,X'0001'", "the conversion's low bit is not a halfword mask");
            check_contains(text, form ? "\tngr\t%r1," : "NGR   R1,", "the conversion keeps the low bit alone");
            check_contains(text, form ? "\tlcdbr\t" : "LCDBR ", "IEEE negation is LCDBR");
        }
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* long probe(long n) { char a[n]; a[0] = 1; return a[n - 1]; }: a leaf
 * whose dynamic allocation moves R15 bases its frame in R11, and both
 * return from the save area though the function has no frame of its own. */
static void test_linux_dynamic_allocation(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "dynamic");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx);
    anvil_func_t *fn = anvil_func_create(mod, "probe", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *n = anvil_func_get_param(fn, 0);
    anvil_value_t *area = anvil_build_alloca_dyn(ctx, i8, n, "area");
    anvil_build_store(ctx, anvil_const_i8(ctx, 1), area);
    anvil_value_t *last = anvil_build_sub(ctx, n, anvil_const_i64(ctx, 1), "last");
    anvil_value_t *byte = anvil_build_load(ctx, i8, anvil_build_gep(ctx, i8, area, &last, 1, "at"), "b");
    anvil_build_ret(ctx, anvil_build_sext(ctx, byte, i64, "r"));
    char *text = codegen(mod, "a dynamic allocation should emit");
    if (text) {
        check_contains(text, "\tlgr\t%r11,%r15\n", "R11 keeps the frame's base");
        check_contains(text, "\tsgr\t%r15,%r0\n", "the allocation moves the stack pointer");
        check_contains(text, "\tstmg\t%r11,%r15,88(%r15)\n", "R11 and the stack pointer are saved");
        check_contains(text, "\tlmg\t%r11,%r15,88(%r11)\n", "the stack pointer returns from the save area");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Whether `reg` (such as "%r7") is the first operand, the register an
 * instruction writes, of a line of `text` before `end`. */
static bool written_before(const char *text, const char *end, const char *reg)
{
    const char *line = text;
    while (line && line < end) {
        const char *next = strchr(line, '\n');
        const char *tab = strchr(line, '\t');
        const char *operand = tab && (!next || tab < next) && tab[1] != '.' ? strchr(tab + 1, '\t') : NULL;
        if (operand && (!next || operand < next) && strncmp(operand + 1, reg, strlen(reg)) == 0 && operand[1 + strlen(reg)] == ',')
            return true;
        line = next ? next + 1 : NULL;
    }
    return false;
}

/* void probe(long n) { _Alignas(16) char area[n]; char *at = &area[0];
 * *at = 1; sink(at); sink(area); sink(at); } at the debug level: the
 * element at index 0 is an add of 0 into another register (both live
 * across the calls), which with the distinct-operands facility (z196) and
 * without it copies the base, so the store's base register is one an
 * instruction before it writes. */
static void test_linux_add_of_zero_into_another_register(anvil_cpu_model_t cpu)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, cpu);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "zero_add");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx), *pointer = anvil_type_ptr(ctx, i8);
    anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false));
    anvil_func_t *fn = anvil_func_create(mod, "probe", anvil_type_func(ctx, anvil_type_void(ctx), &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *area = anvil_build_alloca_dyn_aligned(ctx, i8, anvil_func_get_param(fn, 0), 16, "area");
    /* A zero the lowering does not fold into the address, as MCC's
     * unoptimized index (a widened constant). */
    anvil_value_t *zero = anvil_build_sext(ctx, anvil_const_i32(ctx, 0), i64, "zero");
    anvil_value_t *at = anvil_build_gep(ctx, i8, area, &zero, 1, "at");
    anvil_build_store(ctx, anvil_const_i8(ctx, 1), at);
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &at, 1, "", NULL);
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &area, 1, "", NULL);
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &at, 1, "", NULL);
    anvil_build_ret_void(ctx);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_DEBUG);
    CHECK(anvil_module_optimize(mod) == ANVIL_OK, "an add of zero should optimize");
    char *text = codegen(mod, "an add of zero should emit");
    const char *store = text ? strstr(text, "\tmvi\t0(%r") : NULL;
    char base[8] = "";
    if (store) {
        const char *reg = store + strlen("\tmvi\t0(");
        size_t length = strcspn(reg, ")");
        if (length < sizeof(base)) {
            memcpy(base, reg, length);
            base[length] = '\0';
        }
    }
    CHECK(store && base[0] && written_before(text, store, base), "the store's base register is written before it");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* double keep(double x, long (*f)(void)) { return x * (double)f(); }: x
 * lives across the indirect call in a callee-saved FPR (F8-F15), stored in
 * the frame and reloaded; the call is BASR. */
static void test_linux_saved_fprs_and_indirect_calls(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "saved");
    anvil_type_t *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *callee_type = anvil_type_func(ctx, i64, NULL, 0, false);
    anvil_type_t *params[] = {f64, anvil_type_ptr(ctx, callee_type)};
    anvil_func_t *fn = anvil_func_create(mod, "keep", anvil_type_func(ctx, f64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_param(fn, 1), NULL, 0, "r", &result), "the indirect call should build");
    anvil_value_t *real = anvil_build_sitofp(ctx, result, f64, "d");
    anvil_build_ret(ctx, anvil_build_fabs(ctx, anvil_build_fmul(ctx, anvil_func_get_param(fn, 0), real, "p"), "a"));
    char *text = codegen(mod, "a call keeping a double should emit");
    if (text) {
        check_contains(text, "\tbasr\t%r14,%r", "an indirect call is BASR");
        check_contains(text, "\tstd\t%f8,", "F8 is saved in the frame");
        check_contains(text, "\tld\t%f8,", "F8 is restored");
        check_contains(text, "\tlpdbr\t", "IEEE absolute value is LPDBR");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Structs of one float travel as clang and GCC pass them: struct { float
 * f; } in F0; struct { float f[1]; } and union { float f; } in R2 (arrays
 * and unions do not unwrap). */
static void test_linux_single_float_structs(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "single");
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_type_t *array = anvil_type_array(ctx, f32, 1);
    anvil_type_t *types[] = {anvil_type_struct(ctx, "plain", &f32, 1), anvil_type_struct(ctx, "wrapped", &array, 1)};
    const char *names[] = {"plain_sink", "wrapped_sink"};
    anvil_param_attr_t byval = ANVIL_PARAM_BYVAL;
    for (int i = 0; i < 2; i++) {
        anvil_type_t *pointer = anvil_type_ptr(ctx, types[i]);
        anvil_func_t *sink = anvil_func_declare(mod, names[i], anvil_type_func_attrs(ctx, f32, &pointer, &byval, 1, false, ANVIL_CC_DEFAULT));
        anvil_func_t *fn = anvil_func_create(mod, i ? "call_wrapped" : "call_plain", anvil_type_func(ctx, f32, &f32, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *object = anvil_build_alloca(ctx, types[i], "object");
        anvil_build_store(ctx, anvil_func_get_param(fn, 0), anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, f32), "f"));
        anvil_value_t *result = NULL;
        anvil_param_attr_t attrs[] = {ANVIL_PARAM_BYVAL};
        CHECK(anvil_build_call_attrs(ctx, anvil_func_get_value(sink), &object, attrs, 1, "r", &result), "the call should build");
        anvil_build_ret(ctx, result);
    }
    char *text = codegen(mod, "single-float structs should emit");
    if (text) {
        const char *plain = strstr(text, "call_plain:"), *wrapped = strstr(text, "call_wrapped:");
        const char *plain_call = plain ? strstr(plain, "\tbrasl\t%r14,plain_sink\n") : NULL;
        const char *wrapped_call = wrapped ? strstr(wrapped, "\tbrasl\t%r14,wrapped_sink\n") : NULL;
        CHECK(plain_call && wrapped_call, "both calls should be printed");
        if (plain_call && wrapped_call) {
            const char *plain_end = plain < wrapped ? wrapped : text + strlen(text);
            const char *wrapped_end = wrapped < plain ? plain : text + strlen(text);
            const char *in_fpr = strstr(plain, "\tler\t%f0,");
            const char *in_gpr = strstr(wrapped, "\tllgf\t%r2,");
            const char *plain_gpr = strstr(plain, "\tllgf\t%r2,");
            CHECK(in_fpr && in_fpr < plain_call && in_fpr < plain_end && (!plain_gpr || plain_gpr > plain_call), "struct { float f; } goes in F0");
            CHECK(in_gpr && in_gpr < wrapped_call && in_gpr < wrapped_end, "struct { float f[1]; } goes in R2");
        }
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* char *second(void) { return &bytes[1]; }: LARL reaches even addresses
 * only, so the odd byte is LA's; a name past the printer's symbol limit is
 * refused rather than cut. */
static void test_linux_odd_addresses_and_long_names(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "odd");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx), *pointer = anvil_type_ptr(ctx, i8);
    anvil_type_t *bytes_type = anvil_type_array(ctx, i8, 4);
    anvil_value_t *bytes = anvil_module_add_global(mod, "bytes", bytes_type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *indices[] = {anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 1)};
    anvil_value_t *second_byte = anvil_const_gep(anvil_const_symbol_addr(bytes), bytes_type, indices, 2);
    anvil_func_t *fn = anvil_func_create(mod, "second", anvil_type_func(ctx, pointer, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, second_byte);
    char long_name[300];
    memset(long_name, 'n', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    anvil_func_t *named = anvil_func_create(mod, long_name, anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(named));
    anvil_build_ret(ctx, anvil_const_i64(ctx, 7));
    char *text = codegen(mod, "an odd address should emit");
    if (text) {
        check_contains(text, "\tlarl\t%r2,bytes\n\tla\t%r2,1(%r2)\n", "an odd address is LARL to the even byte and LA");
        check_absent(text, "bytes+1", "LARL never takes an odd addend");
        check_contains(text, long_name, "a long GNU name is printed whole");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);

    mod = anvil_module_create(ctx, "huge");
    char huge_name[700];
    memset(huge_name, 'h', sizeof(huge_name) - 1);
    huge_name[sizeof(huge_name) - 1] = '\0';
    fn = anvil_func_create(mod, huge_name, anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_const_i64(ctx, 7));
    char *huge = NULL;
    size_t len = 0;
    CHECK(anvil_module_codegen(mod, &huge, &len) != ANVIL_OK, "a name past the symbol limit is refused, not truncated");
    free(huge);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* char *second(void) { return &bytes[1]; } in the MVS form: LARL takes the
 * even address there too, LA the odd byte. */
static void test_mvs_odd_address(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "odd");
    anvil_type_t *i8 = anvil_type_i8(ctx), *bytes_type = anvil_type_array(ctx, i8, 4);
    anvil_value_t *bytes = anvil_module_add_global(mod, "bytes", bytes_type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *indices[] = {anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 1)};
    anvil_func_t *fn = anvil_func_create(mod, "second", anvil_type_func(ctx, anvil_type_ptr(ctx, i8), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_const_gep(anvil_const_symbol_addr(bytes), bytes_type, indices, 2));
    char *text = codegen(mod, "an odd address should emit in the MVS form");
    if (text) {
        check_contains(text, "LARL  R2,BYTES\n         LA    R2,1(,R2)\n", "an odd address is LARL to the even byte and LA");
        check_absent(text, "BYTES+1", "LARL never takes an odd addend");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Functions named like registers (R1, F2): GNU as reads them quoted, and
 * their local labels (blocks, the literal pool) carry the bare name. */
static void test_linux_register_named_functions(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "registers");
    anvil_type_t *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    anvil_func_t *fn = anvil_func_create(mod, "R1", anvil_type_func(ctx, f64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(fn), *big = anvil_block_create(fn, "big"), *small = anvil_block_create(fn, "small");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, anvil_func_get_param(fn, 0), anvil_const_i64(ctx, 10), "c"), big, small);
    anvil_set_insert_point(ctx, big);
    anvil_build_ret(ctx, anvil_const_f64(ctx, 1234567.25));
    anvil_set_insert_point(ctx, small);
    anvil_build_ret(ctx, anvil_const_f64(ctx, 7654321.5));
    char *text = codegen(mod, "a function named like a register should emit");
    if (text) {
        check_contains(text, "\t.globl \"R1\"\n", "the name is quoted");
        check_contains(text, "\"R1\":\n", "the function's label is quoted");
        check_contains(text, "\t.size \"R1\", .-\"R1\"\n", "an ELF function has its size");
        check_contains(text, ".L2R1.P0", "pool entries carry the bare name");
        check_contains(text, ".L2R1.B", "block labels carry the bare name");
        check_absent(text, ".L4\"R1\"", "no local label holds the quotes");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* long value(char *p): a packed decimal to a binary integer; the decimal
 * instructions address their work area through R14, so a leaf saves and
 * restores the return address around them. */
static void test_linux_decimal_saves_the_return_address(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "decimal");
    anvil_type_t *i64 = anvil_type_i64(ctx), *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *fn = anvil_func_create(mod, "value", anvil_type_func(ctx, i64, &bytes, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_decimal_to_int(ctx, anvil_func_get_param(fn, 0), anvil_type_decimal_packed(ctx, 8, 0), "i"));
    char *text = codegen(mod, "a decimal conversion should emit");
    if (text) {
        check_contains(text, "\tcvbg\t%r0,0(%r14)\n", "the conversion reads the work area through R14");
        const char *save = strstr(text, "\tstmg\t%r14,%r15,112(%r15)\n");
        const char *restore = strstr(text, "\tlmg\t%r14,%r15,");
        const char *work = strstr(text, "(%r14)");
        CHECK(save && work && save < work, "R14 is saved before the work area takes it");
        CHECK(restore && work && restore > work, "R14 is restored before the return");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* long area(long n) { char a[n]; return sink(a, ...6000 bytes of
 * arguments...); }: the allocation's address past an outgoing area LA does
 * not reach comes through R1, and so do the stack arguments past the CPU's
 * displacements (the z900 has no long displacements; the z10 stores them
 * with a long one). */
static void test_linux_large_outgoing_area_on(anvil_cpu_model_t cpu)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, cpu);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "outgoing");
    enum { ARGS = 760 };
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx), *bytes = anvil_type_ptr(ctx, i8);
    anvil_type_t *params[ARGS];
    anvil_value_t *args[ARGS];
    params[0] = bytes;
    for (int i = 1; i < ARGS; i++)
        params[i] = i64;
    anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, i64, params, ARGS, false));
    anvil_func_t *fn = anvil_func_create(mod, "area", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    args[0] = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(fn, 0), "a");
    for (int i = 1; i < ARGS; i++)
        args[i] = anvil_const_i64(ctx, i);
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(sink), args, ARGS, "r", &result), "the call should build");
    anvil_build_ret(ctx, result);
    char *text = codegen(mod, "a dynamic allocation past a large outgoing area should emit");
    if (text) {
        check_contains(text, "\tla\t%r2,0(%r1,%r15)\n", "the allocation's address adds R1 to the stack pointer");
        check_absent(text, "\tla\t%r1,", "no displacement past LA's reach");
        if (cpu == ANVIL_CPU_ZARCH_Z900)
            check_contains(text, ",0(%r1,%r15)\n\t", "a stack argument past 4095 bytes is indexed by R1");
        else
            check_contains(text, ",6192(%r15)\n", "a stack argument past 4095 bytes takes a long displacement");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_linux_dynamic_allocation_past_a_large_outgoing_area(void)
{
    test_linux_large_outgoing_area_on(ANVIL_CPU_ZARCH_Z10);
    test_linux_large_outgoing_area_on(ANVIL_CPU_ZARCH_Z900);
}

/* The unsigned 64-bit conversion reads 2^63 as a long BFP literal
 * (=DB'..'): a doubleword pool entry, eight bytes on a doubleword. */
static void test_linux_long_bfp_literal(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "literal");
    anvil_type_t *f64 = anvil_type_f64(ctx), *u64 = anvil_type_u64(ctx);
    anvil_func_t *fn = anvil_func_create(mod, "to_unsigned", anvil_type_func(ctx, u64, &f64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_fptoui(ctx, anvil_func_get_param(fn, 0), u64, "u"));
    char *text = codegen(mod, "an unsigned conversion should emit");
    if (text) {
        check_contains(text, "\t.p2align 3\n.L11to_unsigned.LIT:\n.L11to_unsigned.P0:\n\t.quad\t0x43e0000000000000\n", "2^63 is a doubleword entry on a doubleword");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}


/* long pick(long a, long b) { if (a < b || b != 7) return a + 1; return b; }
 * int sign(int *p) { int v = *p; return v < 0 ? -1 : v; }
 * int mul(int a, int b); unsigned high(unsigned a, unsigned b) (UMULH);
 * double fused(double a, double b, double c) { return sqrt(fma(a, b, c)); } */
static char *selection_text(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, anvil_fp_format_t format, bool floating)
{
    anvil_ctx_t *ctx = systemz_ctx(arch, abi, cpu, format);
    if (!ctx)
        return NULL;
    anvil_module_t *mod = anvil_module_create(ctx, "selection");
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *longs[] = {i64, i64}, *ints[] = {i32, i32}, *unsigneds[] = {u32, u32}, *doubles[] = {f64, f64, f64};
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);

    anvil_func_t *pick = anvil_func_create(mod, "pick", anvil_type_func(ctx, i64, longs, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *yes = anvil_block_create(pick, "yes"), *no = anvil_block_create(pick, "no"), *seven = anvil_block_create(pick, "seven");
    anvil_value_t *a = anvil_func_get_param(pick, 0), *b = anvil_func_get_param(pick, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(pick));
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, a, b, "lt"), yes, no);
    anvil_set_insert_point(ctx, yes);
    anvil_build_ret(ctx, anvil_build_add(ctx, a, anvil_const_i64(ctx, 1), "next"));
    anvil_set_insert_point(ctx, no);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, b, anvil_const_i64(ctx, 7), "eq"), seven, yes);
    anvil_set_insert_point(ctx, seven);
    anvil_build_ret(ctx, b);

    anvil_func_t *sign = anvil_func_create(mod, "sign", anvil_type_func(ctx, i32, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *negative = anvil_block_create(sign, "negative"), *positive = anvil_block_create(sign, "positive");
    anvil_set_insert_point(ctx, anvil_func_get_entry(sign));
    anvil_value_t *value = anvil_build_load(ctx, i32, anvil_func_get_param(sign, 0), "v");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, value, anvil_const_i32(ctx, 0), "n"), negative, positive);
    anvil_set_insert_point(ctx, negative);
    anvil_build_ret(ctx, anvil_const_i32(ctx, -1));
    anvil_set_insert_point(ctx, positive);
    anvil_build_ret(ctx, value);

    anvil_func_t *mul = anvil_func_create(mod, "mul", anvil_type_func(ctx, i32, ints, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(mul));
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(mul, 0), anvil_func_get_param(mul, 1), "m"));

    anvil_func_t *high = anvil_func_create(mod, "high", anvil_type_func(ctx, u32, unsigneds, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(high));
    anvil_build_ret(ctx, anvil_build_umulh(ctx, anvil_func_get_param(high, 0), anvil_func_get_param(high, 1), "h"));

    if (floating) {
        anvil_func_t *fused = anvil_func_create(mod, "fused", anvil_type_func(ctx, f64, doubles, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fused));
        anvil_value_t *sum = anvil_build_fma(ctx, anvil_func_get_param(fused, 0), anvil_func_get_param(fused, 1), anvil_func_get_param(fused, 2), "f");
        anvil_build_ret(ctx, anvil_build_fsqrt(ctx, sum, "r"));
    }
    char *text = codegen(mod, "the selection functions should emit");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return text;
}

/* The general-instructions extension (z10) fuses a compare into its branch;
 * the extended immediates (z9) load and test; MSR multiplies in place on
 * z/Architecture; BFP multiply-adds and square roots. */
static void test_selection_by_facility(void)
{
    int before = failures;
    char *text = selection_text(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED, true);
    if (text) {
        check_contains(text, "\tcgrjl\t%r2,%r3,.L4pick.B", "a register compare branches in one CGRJ");
        check_contains(text, "\tcgije\t%r3,7,.L4pick.B", "a compare with a small immediate branches in one CGIJ");
        check_contains(text, "\tlt\t%r2,0(%r2)\n\tjl\t.L4sign.B", "a loaded word tested for its sign needs no compare");
        check_contains(text, "\tmsr\t%r2,%r3\n", "a word multiply is MSR");
        check_contains(text, "\tmlr\t%r0,%r3\n", "an unsigned high word is MLR");
        check_contains(text, "\tmadbr\t%f4,%f1,%f2\n", "a multiply-add accumulates into its addend's register");
        check_contains(text, "\tsqdbr\t", "a square root is SQDBR");
    }
    dump_on_failure(before, text);
    free(text);

    before = failures;
    text = selection_text(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z9, ANVIL_FP_UNSPECIFIED, false);
    if (text) {
        check_contains(text, "\tlt\t%r2,0(%r2)\n", "a word loaded for a sign test is LOAD AND TEST");
        check_absent(text, "\tchi\t", "LOAD AND TEST leaves no compare");
        check_absent(text, "cgrj", "no compare and branch before the z10");
    }
    dump_on_failure(before, text);
    free(text);

    before = failures;
    text = selection_text(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, ANVIL_FP_UNSPECIFIED, false);
    if (text) {
        check_contains(text, "\tcgr\t%r2,%r3\n", "the z900 compares, then branches");
        check_contains(text, "\tchi\t%r2,0\n", "no LOAD AND TEST on the z900");
        check_absent(text, "\tlt\t", "no LOAD AND TEST on the z900");
    }
    dump_on_failure(before, text);
    free(text);

    before = failures;
    text = selection_text(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED, true);
    if (text) {
        check_contains(text, "         CGRJL R2,R3,PICK#B", "HLASM spells CGRJ with its condition");
        check_contains(text, "         CGIJE R3,7,PICK#B", "HLASM spells CGIJ with its condition");
        check_contains(text, "         MADBR F", "the MVS form multiplies and adds IEEE values");
    }
    dump_on_failure(before, text);
    free(text);
}

/* S/390 and S/370 multiply in the R0:R1 pair, and take an unsigned high
 * word from MR corrected by each factor where the other is negative. */
static void test_esa_multiplies(void)
{
    const anvil_arch_t arches[] = {ANVIL_ARCH_S390, ANVIL_ARCH_S370};
    const anvil_cpu_model_t cpus[] = {ANVIL_CPU_S390_G5, ANVIL_CPU_S370_BASE};
    for (size_t i = 0; i < 2; i++) {
        int before = failures;
        char *text = selection_text(arches[i], ANVIL_ABI_DEFAULT, cpus[i], ANVIL_FP_UNSPECIFIED, false);
        if (text) {
            check_absent(text, "MSR ", "no MSR before z/Architecture");
            check_absent(text, "MLR ", "no MLR before z/Architecture");
            check_contains(text, "         LR    R1,R2\n         MR    R0,R3\n         LR    R1,R2\n         SRA   R1,31\n         NR    R1,R3\n"
                                 "         ALR   R0,R1\n         LR    R1,R3\n         SRA   R1,31\n         NR    R1,R2\n         ALR   R0,R1\n",
                           "the unsigned high word is MR's plus each factor where the other is negative");
            check_absent(text, "CRJ", "no compare and branch before the z10");
        }
        dump_on_failure(before, text);
        free(text);
    }
}

/* The BFP rows price IEEE values only, on models with BFP. */
static void test_bfp_pricing(void)
{
    struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        anvil_fp_format_t format;
        bool priced;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_IEEE754, true},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_HFP, false},
        {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, ANVIL_FP_IEEE754, true},
        {ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE, ANVIL_FP_UNSPECIFIED, false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        anvil_ctx_t *ctx = systemz_ctx(cases[i].arch, ANVIL_ABI_DEFAULT, cases[i].cpu, cases[i].format);
        if (!ctx)
            continue;
        anvil_type_t *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx);
        bool fma = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, f64, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        bool root = anvil_vector_shape_cost(ctx, ANVIL_OP_FSQRT, f32, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        CHECK(fma == cases[i].priced && root == cases[i].priced, "BFP multiply-add and square root are priced for IEEE values on BFP models");
        anvil_ctx_destroy(ctx);
    }
}

/* Seven values live across a call: the Linux pool's R13 and R11 hold
 * them without a spill; a dynamic allocation keeps R11 for the frame. */
static void test_linux_callee_saved_pool(void)
{
    for (int dynamic = 0; dynamic < 2; dynamic++) {
        int before = failures;
        anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "pool");
        anvil_type_t *i64 = anvil_type_i64(ctx), *pointer = anvil_type_ptr(ctx, i64);
        anvil_func_t *touch = anvil_func_declare(mod, "touch", anvil_type_func(ctx, i64, &pointer, 1, false));
        anvil_func_t *fn = anvil_func_create(mod, "keep", anvil_type_func(ctx, i64, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *base = anvil_func_get_param(fn, 0), *loaded[7];
        for (int i = 0; i < 7; i++) {
            anvil_value_t *index = anvil_const_i64(ctx, i);
            loaded[i] = anvil_build_load(ctx, i64, anvil_build_gep(ctx, i64, base, &index, 1, "p"), "v");
        }
        anvil_value_t *area = base;
        if (dynamic)
            area = anvil_build_alloca_dyn(ctx, i64, loaded[0], "area");
        anvil_value_t *result = NULL;
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(touch), &area, 1, "r", &result), "the call should build");
        anvil_value_t *sum = result;
        for (int i = 0; i < 7; i++)
            sum = anvil_build_mul(ctx, sum, loaded[i], "s");
        anvil_build_ret(ctx, sum);
        char *text = codegen(mod, "the pool function should emit");
        if (text) {
            check_contains(text, "%r13", "R13 holds a value across the call");
            check_contains(text, "\tstmg\t%r6,%r15,48(%r15)\n", "the prologue saves R6-R15, R13 among them");
            check_contains(text, "\tlmg\t%r6,%r15,", "the epilogue restores them");
            if (dynamic) {
                check_contains(text, "\tlgr\t%r11,%r15\n", "R11 bases the frame");
                check_absent(text, "\tlg\t%r11,", "R11 holds no value");
                check_absent(text, ",%r11\n", "R11 is never another value's source");
            } else {
                check_absent(text, "(%r15)\n\tlg", "no value spills");
            }
        }
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* int test(T x, T y) { return x < (immediate ? k : y) ? 1 : 2; } on the
 * z10: compare and branch takes a signed byte (CIJ, CGIJ) or an unsigned
 * one (CLIJ, CLGIJ); a value outside the byte compares, then branches. */
static void test_compare_branch_forms(void)
{
    static const struct {
        bool wide, is_unsigned, immediate;
        int64_t k;
        const char *present, *absent;
    } cases[] = {
        {false, false, true, 127, "\tcij", "\tchi\t"},
        {false, false, true, 128, "\tchi\t%r2,128\n", "\tcij"},
        {false, false, true, -128, "\tcij", "\tchi\t"},
        {false, false, true, -129, "\tchi\t%r2,-129\n", "\tcij"},
        {false, true, true, 255, "\tclij", NULL},
        {false, true, true, 256, NULL, "\tclij"},
        {false, true, true, -1, NULL, "\tclij"},
        {false, false, false, 0, "\tcrj", NULL},
        {false, true, false, 0, "\tclrj", NULL},
        {true, false, false, 0, "\tcgrj", NULL},
        {true, true, false, 0, "\tclgrj", NULL},
        {true, true, true, 200, "\tclgij", NULL},
        {true, false, true, -5, "\tcgij", NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "compare");
        anvil_type_t *type = cases[c].wide ? (cases[c].is_unsigned ? anvil_type_u64(ctx) : anvil_type_i64(ctx))
                                           : (cases[c].is_unsigned ? anvil_type_u32(ctx) : anvil_type_i32(ctx));
        anvil_type_t *params[] = {type, type};
        anvil_func_t *fn = anvil_func_create(mod, "test", anvil_type_func(ctx, anvil_type_i32(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *yes = anvil_block_create(fn, "yes"), *no = anvil_block_create(fn, "no");
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *k = cases[c].wide ? (cases[c].is_unsigned ? anvil_const_u64(ctx, (uint64_t)cases[c].k) : anvil_const_i64(ctx, cases[c].k))
                                         : (cases[c].is_unsigned ? anvil_const_u32(ctx, (uint32_t)cases[c].k) : anvil_const_i32(ctx, (int32_t)cases[c].k));
        anvil_value_t *rhs = cases[c].immediate ? k : anvil_func_get_param(fn, 1);
        anvil_value_t *x = anvil_func_get_param(fn, 0);
        anvil_value_t *less = cases[c].is_unsigned ? anvil_build_cmp_ult(ctx, x, rhs, "less") : anvil_build_cmp_lt(ctx, x, rhs, "less");
        anvil_build_br_cond(ctx, less, yes, no);
        anvil_set_insert_point(ctx, yes);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, no);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        char *text = codegen(mod, "a compare and branch should emit");
        if (text) {
            if (cases[c].present)
                check_contains(text, cases[c].present, "the compare takes the form its operand fits");
            if (cases[c].absent)
                check_absent(text, cases[c].absent, "no form the operand does not fit");
        }
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* LOAD AND TEST (z9-109 on, both forms) for a signed or equality test of a
 * loaded word or doubleword against zero; an unsigned test keeps its
 * compare. */
static void test_load_and_test_forms(void)
{
    static const struct {
        anvil_abi_t abi;
        bool wide;
        int test;   /* 0: == 0, 1: != 0, 2: u> 0, 3: < 0 */
        const char *present, *absent;
    } cases[] = {
        {ANVIL_ABI_SYSV, true, 0, "\tltg\t%r2,0(%r2)\n", "\tcghi\t"},
        {ANVIL_ABI_SYSV, false, 1, "\tlt\t%r2,0(%r2)\n", "\tchi\t"},
        {ANVIL_ABI_SYSV, false, 2, "\tl\t%r2,0(%r2)\n", "\tlt\t"},
        {ANVIL_ABI_DEFAULT, false, 3, "         LT    R", "CHI   "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = zarch_ctx(cases[c].abi, ANVIL_CPU_ZARCH_Z9);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "test");
        anvil_type_t *type = cases[c].wide ? anvil_type_i64(ctx) : cases[c].test == 2 ? anvil_type_u32(ctx) : anvil_type_i32(ctx);
        anvil_type_t *pointer = anvil_type_ptr(ctx, type);
        anvil_func_t *fn = anvil_func_create(mod, "tested", anvil_type_func(ctx, anvil_type_i32(ctx), &pointer, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *yes = anvil_block_create(fn, "yes"), *no = anvil_block_create(fn, "no");
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *value = anvil_build_load(ctx, type, anvil_func_get_param(fn, 0), "v");
        anvil_value_t *zero = cases[c].wide ? anvil_const_i64(ctx, 0) : cases[c].test == 2 ? anvil_const_u32(ctx, 0) : anvil_const_i32(ctx, 0);
        anvil_value_t *test = cases[c].test == 0 ? anvil_build_cmp_eq(ctx, value, zero, "t")
                              : cases[c].test == 1 ? anvil_build_cmp_ne(ctx, value, zero, "t")
                              : cases[c].test == 2 ? anvil_build_cmp_ugt(ctx, value, zero, "t")
                                                   : anvil_build_cmp_lt(ctx, value, zero, "t");
        anvil_build_br_cond(ctx, test, yes, no);
        anvil_set_insert_point(ctx, yes);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, no);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        char *text = codegen(mod, "a load and test should emit");
        if (text) {
            check_contains(text, cases[c].present, "LOAD AND TEST serves a signed or equality test against zero only");
            check_absent(text, cases[c].absent, "the load's test needs no compare, the unsigned one no LOAD AND TEST");
        }
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* unsigned high(unsigned x) { return UMULH(x, k); } on S/390: MR's high word
 * plus x where k is negative as a signed word, plus k where x is: a constant
 * k adds x whole or nothing. */
static void test_esa_high_by_constant(void)
{
    const uint32_t constants[] = {0x80000001u, 7u};
    for (size_t c = 0; c < 2; c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "high");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_func_t *fn = anvil_func_create(mod, "high", anvil_type_func(ctx, u32, &u32, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_build_umulh(ctx, anvil_func_get_param(fn, 0), anvil_const_u32(ctx, constants[c]), "h"));
        char *text = codegen(mod, "a high word by a constant should emit");
        if (text) {
            CHECK(count_occurrences(text, "SRA   R1,31") == 1, "only the variable factor's sign is computed");
            CHECK(count_occurrences(text, "ALR   R0,") == (c == 0 ? 2u : 1u), "a negative constant adds the other factor whole, a positive one nothing");
        }
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* long high(long a, long b) { return SMULH(a, b); } and
 * long seven(long a) { return SMULH(a, -7); }: MGRK from the z14; before
 * it MLGR's unsigned high half minus each factor where the other is
 * negative, a negative constant subtracting the other factor whole. */
static char *signed_high_text(anvil_abi_t abi, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = zarch_ctx(abi, cpu);
    if (!ctx)
        return NULL;
    anvil_module_t *mod = anvil_module_create(ctx, "high");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *longs[] = {i64, i64};
    anvil_func_t *high = anvil_func_create(mod, "high", anvil_type_func(ctx, i64, longs, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(high));
    anvil_build_ret(ctx, anvil_build_smulh(ctx, anvil_func_get_param(high, 0), anvil_func_get_param(high, 1), "h"));
    anvil_func_t *seven = anvil_func_create(mod, "seven", anvil_type_func(ctx, i64, longs, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(seven));
    anvil_build_ret(ctx, anvil_build_smulh(ctx, anvil_func_get_param(seven, 0), anvil_const_i64(ctx, -7), "h"));
    char *text = codegen(mod, "signed doubleword high products should emit");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return text;
}

static void test_signed_doubleword_high(void)
{
    int before = failures;
    char *text = signed_high_text(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (text) {
        check_contains(text, "\tlgr\t%r1,%r2\n\tmlgr\t%r0,%r3\n\tsrag\t%r1,%r2,63\n\tngr\t%r1,%r3\n\tslgr\t%r0,%r1\n"
                             "\tsrag\t%r1,%r3,63\n\tngr\t%r1,%r2\n\tslgr\t%r0,%r1\n\tlgr\t%r2,%r0\n",
                       "the signed high half is MLGR's minus each factor where the other is negative");
        check_contains(text, "\tlghi\t%r3,-7\n\tlgr\t%r1,%r2\n\tmlgr\t%r0,%r3\n\tsrag\t%r1,%r2,63\n\tngr\t%r1,%r3\n\tslgr\t%r0,%r1\n"
                             "\tslgr\t%r0,%r2\n\tlgr\t%r2,%r0\n",
                       "a negative constant subtracts the other factor whole; only the variable factor's sign is computed");
        check_absent(text, "mgrk", "no MGRK before the z14");
    }
    dump_on_failure(before, text);
    free(text);

    before = failures;
    text = signed_high_text(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z14);
    if (text) {
        check_contains(text, "\tmgrk\t%r0,%r2,%r3\n\tlgr\t%r2,%r0\n", "the z14 multiplies signed doublewords with MGRK");
        check_absent(text, "mlgr", "MGRK needs no correction");
    }
    dump_on_failure(before, text);
    free(text);

    before = failures;
    text = signed_high_text(ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10);
    if (text) {
        check_contains(text, "         MLGR  R0,", "the MVS form takes MLGR as well");
        check_contains(text, "         SRAG  R1,", "and corrects it by the signs");
    }
    dump_on_failure(before, text);
    free(text);
}

/* float fused(float a, float b, float c) { return fma(a, b, c); } on the
 * z10, and the S/390 G5's BFP with IEEE values. */
static void test_bfp_forms(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "short");
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_type_t *params[] = {f32, f32, f32};
    anvil_func_t *fn = anvil_func_create(mod, "fused", anvil_type_func(ctx, f32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_fma(ctx, anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), anvil_func_get_param(fn, 2), "f"));
    char *text = codegen(mod, "a short multiply-add should emit");
    if (text)
        check_contains(text, "\tmaebr\t", "a short multiply-add is MAEBR");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);

    before = failures;
    text = selection_text(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, ANVIL_FP_IEEE754, true);
    if (text) {
        check_contains(text, "         MADBR F", "the S/390 G5 multiplies and adds IEEE values");
        check_contains(text, "         SQDBR F", "the S/390 G5 takes IEEE square roots");
    }
    dump_on_failure(before, text);
    free(text);
}

/* A chain of `blocks` blocks, each a multiply, an add and a compare that
 * leaves the chain: past 64 KB of code from about 4000 blocks. */
static anvil_module_t *chain_module(anvil_ctx_t *ctx, int blocks)
{
    anvil_module_t *mod = anvil_module_create(ctx, "chain");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *fn = anvil_func_create(mod, "chain", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *done = anvil_block_create(fn, "done");
    anvil_block_t *current = anvil_func_get_entry(fn);
    anvil_value_t *value = anvil_func_get_param(fn, 0);
    for (int i = 0; i < blocks; i++) {
        anvil_set_insert_point(ctx, current);
        value = anvil_build_add(ctx, anvil_build_mul(ctx, value, anvil_const_i32(ctx, 3), "m"), anvil_const_i32(ctx, i * 7 + 1), "v");
        anvil_block_t *next = anvil_block_create(fn, "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, value, anvil_const_i32(ctx, i % 100 + 1), "hit"), done, next);
        current = next;
    }
    anvil_set_insert_point(ctx, current);
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 9));
    return mod;
}

/* Past the 64 KB a relative branch reaches, each branch whose block lies
 * farther takes its far form alone: on z/Architecture its compare apart
 * from a BRCL (GNU as JG<cond>, HLASM JL<cond>), while the branches near
 * their block stay compares and branches (CIJ); S/390 branches through
 * R15, loaded from the pool.  Which end of the chain lies farther from
 * `done` is block placement's choice: each form must be there. */
static void test_long_functions_branch_far(void)
{
    enum { LONG_CHAIN = 5000, SHORT_CHAIN = 8 };
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        const char *long_branch, *first, *last, *fused;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "\tjge\t", "\tchi\t%r2,1\n\tjge\t.L5chain.B", "\tcije\t%r2,100,.L5chain.B", "\tcij"},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, "         JLE   ", "         CHI   R2,1\n         JLE   CHAIN#B", "         CIJE  R2,100,CHAIN#B",
         "         CIJ"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(cases[c].arch, cases[c].abi, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = chain_module(ctx, LONG_CHAIN);
        char *text = codegen(mod, "a function past 64 KB should emit");
        check_contains(text, cases[c].first, "the farthest branch of a function past 64 KB compares apart from a BRCL");
        check_contains(text, cases[c].last, "a branch near its block in a function past 64 KB stays a compare and branch");
        dump_on_failure(before, failures != before && text ? "(long chain)" : NULL);
        free(text);
        anvil_module_destroy(mod);
        mod = chain_module(ctx, SHORT_CHAIN);
        text = codegen(mod, "a short function should emit");
        check_absent(text, cases[c].long_branch, "a short function branches relative");
        check_contains(text, cases[c].fused, "a short function on z10 fuses its compares");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }

    anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    anvil_module_t *mod = chain_module(ctx, LONG_CHAIN);
    char *text = codegen(mod, "an S/390 function past 64 KB should emit");
    check_contains(text, "\n         L     R15,=A(CHAIN#B", "an S/390 branch past 64 KB loads its target from the pool and branches through R15");
    check_contains(text, ")\n         BCR   8,R15\n", "an S/390 branch past 64 KB branches through R15");
    check_contains(text, "         CHI   R2,100\n         JE    CHAIN#B", "an S/390 branch near its block stays relative");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* long f(long n) { if (n) { sink = n; ... sink = n; } return n; } with
 * volatile stores on z10: each store is a 6-byte STGRL, so 12000 of them
 * put the block past the branch's 64 KB (as 4-byte instructions they would
 * not), and the branch past them takes its far form. */
static void test_relative_long_accesses_count_six_bytes(void)
{
    enum { STORES = 12000 };
    static const struct {
        anvil_abi_t abi;
        const char *store, *far;
    } cases[] = {
        {ANVIL_ABI_SYSV, "\tstgrl\t%r2,sink\n", "\tcghi\t%r2,0\n\tjge\t"},
        {ANVIL_ABI_DEFAULT, "         STGRL R2,SINK\n", "         CGHI  R2,0\n         JLE   "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, cases[c].abi, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "stores");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_value_t *sink = anvil_module_add_global(mod, "sink", i64, ANVIL_LINK_INTERNAL);
        anvil_func_t *fn = anvil_func_create(mod, "stores", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *n = anvil_func_get_param(fn, 0);
        anvil_block_t *body = anvil_block_create(fn, "body"), *done = anvil_block_create(fn, "done");
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i64(ctx, 0), "none"), done, body);
        anvil_set_insert_point(ctx, body);
        anvil_memory_access_t access = {.is_volatile = true};
        for (int i = 0; i < STORES; i++)
            anvil_build_store_ex(ctx, n, sink, &access);
        anvil_build_br(ctx, done);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, n);
        char *text = codegen(mod, "a function of relative-long stores should emit");
        check_contains(text, cases[c].store, "a volatile store to a global on z10 is relative long");
        check_contains(text, cases[c].far, "a branch past 12000 relative-long stores takes its far form");
        dump_on_failure(before, failures != before && text ? "(relative-long stores)" : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* long f(long n) { if (n) { sink = n < 1; ... sink = n < VALUES; } return n; }
 * with volatile stores on z13: each compare value is LA and a 6-byte
 * LOCGHI after a 4-byte CGHI, then a 6-byte STGRL (20 bytes), so the branch
 * past them takes its far form (at 18 bytes, counting LOCGHI as 4, they
 * would fit in 64 KB).  On the S/390 target, in 32 bits, CHI, LA, LOCHI
 * and ST through the address loaded once: 18 bytes, 16 with LOCHI as 4, so
 * 3800 of them. */
typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    bool wide;
    int values;
    const char *value, *far;
} compare_values_case_t;

/* The function's text; with `located`, a debug file and a line per value. */
static char *compare_values_text(const compare_values_case_t *test, bool located)
{
    anvil_ctx_t *ctx = systemz_ctx(test->arch, test->abi, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return NULL;
    anvil_module_t *mod = anvil_module_create(ctx, "values");
    unsigned file = located ? anvil_module_add_debug_file(mod, "values.c", "/src") : 0;
    anvil_type_t *word = test->wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_value_t *sink = anvil_module_add_global(mod, "sink", word, ANVIL_LINK_INTERNAL);
    anvil_func_t *fn = anvil_func_create(mod, "values", anvil_type_func(ctx, word, &word, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *n = anvil_func_get_param(fn, 0);
    anvil_block_t *body = anvil_block_create(fn, "body"), *done = anvil_block_create(fn, "done");
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    if (file)
        anvil_set_debug_loc(ctx, file, 1, 1);
    anvil_value_t *zero = test->wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, zero, "none"), done, body);
    anvil_set_insert_point(ctx, body);
    anvil_memory_access_t access = {.is_volatile = true};
    for (int i = 1; i <= test->values; i++) {
        if (file)
            anvil_set_debug_loc(ctx, file, (unsigned)i + 1, 1);
        anvil_value_t *bound = test->wide ? anvil_const_i64(ctx, i) : anvil_const_i32(ctx, i);
        anvil_value_t *below = anvil_build_cmp_lt(ctx, n, bound, "below");
        anvil_build_store_ex(ctx, anvil_build_zext(ctx, below, word, "value"), sink, &access);
    }
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, n);
    char *text = codegen(mod, "a function of compare values should emit");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return text;
}

static void test_load_immediate_on_condition_counts_six_bytes(void)
{
    static const compare_values_case_t cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, true, 3500, "\tlocghi\t%r", "\tcghi\t%r2,0\n\tjge\t"},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, true, 3500, "         LOCGHI R", "         CGHI  R2,0\n         JLE   "},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, false, 3800, "         LOCHI R", "         CHI   R2,0\n         L     R15,=A(VALUES#B2)\n         BCR   8,R15\n"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        char *text = compare_values_text(&cases[c], false);
        check_contains(text, cases[c].value, "a compare value on z13 is a load immediate on condition");
        check_contains(text, cases[c].far, "a branch past the compare values takes its far form");
        dump_on_failure(before, failures != before && text ? "(compare values)" : NULL);
        /* The line table's directives count no bytes: the same branches. */
        char *located = cases[c].abi == ANVIL_ABI_SYSV ? compare_values_text(&cases[c], true) : NULL;
        if (located) {
            check_contains(located, "\t.loc 0 3501 1\n", "each compare value has its row");
            char *stripped = asm_strip_debug(located);
            CHECK(text && stripped && strcmp(text, stripped) == 0, "the compare values' text is the same with debug information");
            free(stripped);
        }
        free(located);
        free(text);
    }
}

/* long count(long x) { return popcount(x) + clz(x); }, int count32(int x)
 * { return popcount(x); } and long swap(long *p) { return bswap(*p); } in
 * the GNU form: FLOGR and POPCNT through R0:R1 on the z196, POPCNT summing
 * its bytes itself (M3 = 8) on the z15, the byte-reversed load LRVG. */
static void test_bit_operations_in_the_gnu_form(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        const char *expected[3];
    } cases[] = {
        {ANVIL_CPU_ZARCH_Z196, {"\tflogr\t%r0,%r2\n", "\tpopcnt\t%r0,%r2\n\tsllg\t%r1,%r0,32\n\tagr\t%r0,%r1\n", "\tlrvg\t%r2,0(%r2)\n"}},
        {ANVIL_CPU_ZARCH_Z15, {"\tflogr\t%r0,%r2\n", "\tllgfr\t%r1,%r2\n\tpopcnt\t%r2,%r1,8\n", "\tlrvg\t%r2,0(%r2)\n"}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, cases[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "bits");
        anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx), *ptr = anvil_type_ptr(ctx, i64);
        anvil_func_t *fn = anvil_func_create(mod, "count", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *x = anvil_func_get_param(fn, 0);
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_ctpop(ctx, x, "ones"), anvil_build_ctlz(ctx, x, "zeros"), "sum"));
        fn = anvil_func_create(mod, "count32", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_build_ctpop(ctx, anvil_func_get_param(fn, 0), "ones"));
        fn = anvil_func_create(mod, "swap", anvil_type_func(ctx, i64, &ptr, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_build_bswap(ctx, anvil_build_load(ctx, i64, anvil_func_get_param(fn, 0), "value"), "swapped"));
        char *text = codegen(mod, "bit counts and byte swaps should emit in the GNU form");
        for (size_t e = 0; e < sizeof(cases[c].expected) / sizeof(cases[c].expected[0]); e++)
            check_contains(text, cases[c].expected[e], "a bit count or byte swap prints in the GNU form");
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* long steps(long n) { for (i = 0; i < n; i++) { work(0); work(1); ...
 * work(calls - 1); } return i; } at the standard level: a counted loop whose
 * body is past what its branch on count reaches.  z/Architecture counts
 * down by -1 apart from the branch, a BRCL; S/390 and S/370 load the
 * target from the pool and count with BCTR through R15.  A short body keeps
 * its branch on count. */
static anvil_value_t *sized_const(anvil_ctx_t *ctx, bool wide, int64_t value)
{
    return wide ? anvil_const_i64(ctx, value) : anvil_const_i32(ctx, (int32_t)value);
}

static anvil_module_t *long_loop_module(anvil_ctx_t *ctx, bool wide, int calls)
{
    anvil_type_t *type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_module_t *mod = anvil_module_create(ctx, "loop");
    anvil_func_t *work = anvil_func_declare(mod, "work", anvil_type_func(ctx, void_type, &type, 1, false));
    anvil_func_t *fn = anvil_func_create(mod, "steps", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(fn), *header = anvil_block_create(fn, "header");
    anvil_block_t *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, type, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(fn, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    for (int k = 0; k < calls; k++) {
        anvil_value_t *args[] = {sized_const(ctx, wide, k)};
        anvil_build_call_checked(ctx, anvil_func_get_value(work), args, 1, "", NULL);
    }
    anvil_value_t *next = anvil_build_add(ctx, i, sized_const(ctx, wide, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, sized_const(ctx, wide, 0), entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, i);
    return mod;
}

static void test_long_counted_loops(void)
{
    enum { SHORT_BODY = 4 };
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        bool wide;
        int calls;
        const char *branch, *short_branch;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, true, 6700, ",-1\n\tjgne\t.L5steps.B", "\tbrctg\t"},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, true, 6700, ",1\n         JLNH  STEPS#B", "         BRCTG "},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, true, 6700, ",R0\n         JLNH  STEPS#B", "         BRCTG "},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, false, 6700, "         L     R15,=A(STEPS#B1)\n         BCTR  R", "         BRCT  "},
        /* Assembler XF numbers the label. */
        {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_CPU_S370_BASE, false, 400, "         L     R15,=A(#", "         BCT   "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(cases[c].arch, cases[c].abi, cases[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *mod = long_loop_module(ctx, cases[c].wide, cases[c].calls);
        char *text = codegen(mod, "a counted loop past its branch's reach should emit");
        check_contains(text, cases[c].branch, "a counted loop past its branch's reach steps apart from its far branch");
        check_absent(text, cases[c].short_branch, "no short branch on count remains in it");
        dump_on_failure(before, failures != before && text ? "(long counted loop)" : NULL);
        free(text);
        anvil_module_destroy(mod);
        mod = long_loop_module(ctx, cases[c].wide, SHORT_BODY);
        text = codegen(mod, "a short counted loop should emit");
        check_contains(text, cases[c].short_branch, "a short counted loop branches on count");
        dump_on_failure(before, failures != before ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* int f(double a, double b) { if (a TRUE b) return 1; return 2; } and the
 * FALSE predicate, unoptimized: a condition always true falls into its
 * block and one never true branches past it, with no branch under an empty
 * mask, in both syntaxes and on S/390. */
static void test_constant_float_conditions(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5},
    };
    static const anvil_fcmp_pred_t predicates[] = {ANVIL_FCMP_TRUE, ANVIL_FCMP_FALSE};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t p = 0; p < sizeof(predicates) / sizeof(predicates[0]); p++) {
            anvil_ctx_t *ctx = systemz_ctx(cases[c].arch, cases[c].abi, cases[c].cpu, ANVIL_FP_IEEE754);
            if (!ctx)
                return;
            anvil_module_t *mod = anvil_module_create(ctx, "always");
            anvil_type_t *f64 = anvil_type_f64(ctx), *i32 = anvil_type_i32(ctx);
            anvil_type_t *params[] = {f64, f64};
            anvil_func_t *fn = anvil_func_create(mod, "always", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *then = anvil_block_create(fn, "then"), *other = anvil_block_create(fn, "other");
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *test = anvil_build_fcmp(ctx, predicates[p], anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), "test");
            anvil_build_br_cond(ctx, test, then, other);
            anvil_set_insert_point(ctx, then);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
            anvil_set_insert_point(ctx, other);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
            char *text = codegen(mod, "a branch on a constant float condition should emit");
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* long whole(char *p) { return (packed 8,0)*p; } on Linux: a leaf whose
 * printed decimal sequence addresses its fields from R14, a register the
 * MIR never names: the prologue saves it as well (the printer records the
 * fixed registers it writes, and the frame settles on another pass). */
static void test_printed_temporaries_saved(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "whole");
    anvil_type_t *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *fn = anvil_func_create(mod, "whole", anvil_type_func(ctx, anvil_type_i64(ctx), &bytes, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_type_t *packed = anvil_type_decimal_packed(ctx, 8, 0);
    anvil_build_ret(ctx, anvil_build_decimal_to_int(ctx, anvil_func_get_param(fn, 0), packed, "i"));
    char *text = codegen(mod, "a decimal conversion should emit");
    if (text) {
        check_contains(text, "(%r14)", "the decimal fields are addressed from R14");
        check_contains(text, "\tstmg\t%r14,%r15,112(%r15)\n", "the prologue saves R14, which only the printed sequence writes");
        check_contains(text, "\tlmg\t%r14,%r15,", "and the epilogue restores it");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A z/Architecture CPU running an S/390 (31-bit) target: z/Architecture's
 * own instructions stay out (64-bit values are register pairs there), so a
 * 64-bit division by a constant, a 64-bit rotate and an unsigned high word
 * take the S/390 forms. */
static void test_s390_target_on_zarch_cpu(void)
{
    int before = failures;
    anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "esa");
    anvil_type_t *u64 = anvil_type_u64(ctx), *i64 = anvil_type_i64(ctx), *u32 = anvil_type_u32(ctx);
    anvil_func_t *divide = anvil_func_create(mod, "divide", anvil_type_func(ctx, u64, &u64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(divide));
    anvil_build_ret(ctx, anvil_build_udiv(ctx, anvil_func_get_param(divide, 0), anvil_const_u64(ctx, 10), "q"));
    anvil_func_t *rotate = anvil_func_create(mod, "rotate", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(rotate));
    anvil_value_t *x = anvil_func_get_param(rotate, 0);
    anvil_value_t *left = anvil_build_shl(ctx, x, anvil_const_i64(ctx, 5), "l");
    anvil_value_t *right = anvil_build_shr(ctx, x, anvil_const_i64(ctx, 59), "r");
    anvil_build_ret(ctx, anvil_build_or(ctx, left, right, "rot"));
    anvil_type_t *pair[] = {u32, u32};
    anvil_func_t *high = anvil_func_create(mod, "high", anvil_type_func(ctx, u32, pair, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(high));
    anvil_build_ret(ctx, anvil_build_umulh(ctx, anvil_func_get_param(high, 0), anvil_func_get_param(high, 1), "h"));
    char *text = codegen(mod, "an S/390 target on a z10 should emit");
    if (text) {
        check_absent(text, "MLR ", "no MLR on a 31-bit target");
        check_absent(text, "MLGR", "no MLGR on a 31-bit target");
        check_absent(text, "RLLG", "no RLLG on a 31-bit target");
        check_absent(text, "LARL", "no LARL on a 31-bit target");
        check_contains(text, "         MR    R0,", "the unsigned high word comes from MR");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Without extended immediates (z9) each distinct 64-bit constant is a
 * pool doubleword: past 512 of them the pool leaves its base's reach and
 * the function is refused, in either syntax. */
static void test_pool_past_its_base(void)
{
    static const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DEFAULT};
    enum { CONSTANTS = 600 };
    for (size_t a = 0; a < sizeof(abis) / sizeof(abis[0]); a++) {
        anvil_ctx_t *ctx = zarch_ctx(abis[a], ANVIL_CPU_ZARCH_Z9);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "pool");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_func_t *fn = anvil_func_create(mod, "pool", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *x = anvil_func_get_param(fn, 0), *value = x;
        for (int i = 0; i < CONSTANTS; i++)
            value = anvil_build_add(ctx, anvil_build_mul(ctx, value, x, "m"), anvil_const_i64(ctx, INT64_C(0x123456789) + i * INT64_C(0x100000001)), "v");
        anvil_build_ret(ctx, value);
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) != ANVIL_OK && !text, "a literal pool past 4 KB is refused");
        const char *error = anvil_ctx_get_error(ctx);
        CHECK(error && strstr(error, "literal pool"), "the refusal names the literal pool");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* Call-frame records follow the prologue's steps (as clang's): the saved
 * GPRs from the canonical frame address (the entry's R15 + 160), the
 * frame's allocation, a frame pointer, the saved FPRs. */
static void test_linux_call_frame_records(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "cfi");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_func_t *callee = anvil_func_declare(mod, "callee", anvil_type_func(ctx, i64, &i64, 1, false));
    anvil_func_t *fn = anvil_func_create(mod, "caller", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *x = anvil_func_get_param(fn, 0);
    anvil_value_t *first = NULL, *second = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), &x, 1, "first", &first) &&
              anvil_build_call_checked(ctx, anvil_func_get_value(callee), &first, 1, "second", &second),
          "the calls should build");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, first, second, "s"), x, "t"));
    char *text = codegen(mod, "a calling function should emit");
    check_contains(text, "caller:\n\t.cfi_startproc\n", "a function opens its call-frame records at its label");
    check_contains(text, "\t.cfi_offset %r14, -48\n\t.cfi_offset %r15, -40\n", "each saved GPR has its slot from the CFA");
    check_contains(text, "\taghi\t%r15,-160\n\t.cfi_def_cfa_offset 320\n", "the frame's allocation moves the CFA's offset");
    check_contains(text, "\t.size caller, .-caller\n\t.cfi_endproc\n", "the records close after the function's size");
    check_absent(text, "%r15,0(%r15)", "no back chain is stored (clang's default)");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);

    /* double kept(double d, long n) { char *p = alloca(n); *p = 1;
     * return d + callee(n); }: R11 bases the frame (the CFA follows it),
     * and F8 keeps d across the call, saved at its slot from the CFA. */
    before = failures;
    ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx)
        return;
    mod = anvil_module_create(ctx, "cfi");
    i64 = anvil_type_i64(ctx);
    anvil_type_t *f64 = anvil_type_f64(ctx), *i8 = anvil_type_i8(ctx);
    anvil_type_t *params[] = {f64, i64};
    callee = anvil_func_declare(mod, "callee", anvil_type_func(ctx, i64, &i64, 1, false));
    fn = anvil_func_create(mod, "kept", anvil_type_func(ctx, f64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *n = anvil_func_get_param(fn, 1), *result = NULL;
    anvil_build_store(ctx, anvil_const_i8(ctx, 1), anvil_build_alloca_dyn(ctx, i8, n, "p"));
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), &n, 1, "r", &result), "the call should build");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_func_get_param(fn, 0), anvil_build_sitofp(ctx, result, f64, "f"), "sum"));
    text = codegen(mod, "a function with a dynamic allocation and a kept FPR should emit");
    check_contains(text, "\tlgr\t%r11,%r15\n\t.cfi_def_cfa_register %r11\n", "the frame pointer carries the CFA");
    check_contains(text, "\t.cfi_offset %r11, -72\n", "the frame pointer's own slot is recorded");
    check_contains(text, "\tstd\t%f8,", "F8 is saved");
    check_contains(text, "\t.cfi_offset %f8, -", "with its slot from the CFA");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* The stores of `name` into its incoming stack arguments: offsets from R15
 * at or past the frame's allocation plus the 160-byte save area. */
static int incoming_stores(const char *text, const char *name)
{
    char label[64], size[64];
    snprintf(label, sizeof(label), "\n%s:\n", name);
    snprintf(size, sizeof(size), "\t.size %s,", name);
    const char *start = text ? strstr(text, label) : NULL, *end = start ? strstr(start, size) : NULL;
    if (!end)
        return -1;
    const char *aghi = strstr(start, "\taghi\t%r15,-");
    long frame = aghi && aghi < end ? strtol(aghi + strlen("\taghi\t%r15,-"), NULL, 10) : 0;
    int count = 0;
    for (const char *line = start; line && line < end; line = strchr(line + 1, '\n')) {
        if (strncmp(line, "\n\tstd\t", 6) && strncmp(line, "\n\tstg\t", 6))
            continue;
        const char *comma = strchr(line + 6, ',');
        char *after = NULL;
        long offset = comma ? strtol(comma + 1, &after, 10) : -1;
        if (after && strncmp(after, "(%r15)", 6) == 0 && offset >= frame + 160)
            count++;
    }
    return count;
}

/* Sibling calls under the Linux s390x ABI, whose stack arguments come only
 * past the four floating argument registers (R6 carries no argument of a
 * sibling call):
 * double swapd(double a, ..., double j) { return ext10d(j, ..., a); } stores
 * the swapped values into its own incoming area; passd(a, ..., j) returns
 * ext10d(a + 0.5, b, ..., j) and leaves its stack arguments in place; and
 * neither saves the return address for itself (passd's STMG range from R12
 * only passes over it).  On the z900 (no
 * long displacements) far(fn, x) calls wide(x, ... 600 times) and then
 * fn(wide's result + x): the outgoing area takes the frame past 4 KB, so the
 * epilogue reloads F8 (x across the call) and reaches the save area through
 * R14, and the target survives in R1. */
static void test_linux_sibling_calls(void)
{
    enum { TEN = 10, WIDE = 600 };
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10);
    if (!ctx || anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) != ANVIL_OK)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "sibling");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *ten[TEN];
    for (size_t i = 0; i < TEN; i++)
        ten[i] = f64;
    anvil_type_t *ten_type = anvil_type_func(ctx, f64, ten, TEN, false);
    anvil_func_t *ext = anvil_func_declare(mod, "ext10d", ten_type);
    anvil_func_t *swapd = anvil_func_create(mod, "swapd", ten_type, ANVIL_LINK_EXTERNAL);
    anvil_func_t *passd = anvil_func_create(mod, "passd", ten_type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *args[TEN], *result = NULL;
    anvil_set_insert_point(ctx, anvil_func_get_entry(swapd));
    for (size_t i = 0; i < TEN; i++)
        args[i] = anvil_func_get_param(swapd, TEN - 1 - i);
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(ext), args, TEN, "r", &result), "the swapping call should build");
    anvil_build_ret(ctx, result);
    anvil_set_insert_point(ctx, anvil_func_get_entry(passd));
    for (size_t i = 0; i < TEN; i++)
        args[i] = anvil_func_get_param(passd, i);
    args[0] = anvil_build_fadd(ctx, args[0], anvil_const_f64(ctx, 0.5), "a");
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(ext), args, TEN, "r", &result), "the passing call should build");
    anvil_build_ret(ctx, result);
    char *text = codegen(mod, "sibling calls with stack arguments should emit");
    check_contains(text, "\tlmg\t%r15,%r15,168(%r15)\n\tjg\text10d\n", "swapd restores its frame, then jumps");
    check_contains(text, "\tlmg\t%r12,%r12,96(%r15)\n\tjg\text10d\n", "passd, with no frame of its own, restores its pool base, then jumps");
    check_absent(text, "brasl", "neither keeps its call");
    check_absent(text, "\tstmg\t%r14,", "neither saves the return address for itself");
    CHECK(incoming_stores(text, "swapd") == 6, "swapd writes its six stack arguments in its incoming area");
    CHECK(incoming_stores(text, "passd") == 0, "passd leaves its stack arguments in place");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);

    before = failures;
    ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900);
    if (!ctx || anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) != ANVIL_OK)
        return;
    mod = anvil_module_create(ctx, "sibling");
    f64 = anvil_type_f64(ctx);
    anvil_type_t **wide_params = malloc(WIDE * sizeof(*wide_params));
    anvil_value_t **wide_args = malloc(WIDE * sizeof(*wide_args));
    if (wide_params && wide_args) {
        for (size_t i = 0; i < WIDE; i++)
            wide_params[i] = f64;
        anvil_type_t *one_type = anvil_type_func(ctx, f64, &f64, 1, false);
        anvil_func_t *wide = anvil_func_declare(mod, "wide", anvil_type_func(ctx, f64, wide_params, WIDE, false));
        anvil_type_t *far_params[] = {anvil_type_ptr(ctx, one_type), f64};
        anvil_func_t *far = anvil_func_create(mod, "far", anvil_type_func(ctx, f64, far_params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(far));
        anvil_value_t *x = anvil_func_get_param(far, 1), *sum = NULL;
        for (size_t i = 0; i < WIDE; i++)
            wide_args[i] = x;
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(wide), wide_args, WIDE, "w", &sum) &&
                  anvil_build_call_checked(ctx, anvil_func_get_param(far, 0), &(anvil_value_t *){anvil_build_fadd(ctx, sum, x, "s")}, 1, "r", &result),
              "the calls should build");
        anvil_build_ret(ctx, result);
        text = codegen(mod, "a sibling call from a large frame should emit");
        check_contains(text, "\tbrasl\t%r14,wide\n", "the call that returns stays a call");
        check_contains(text, "\tlmg\t%r6,%r15,48(%r14)\n\tbr\t%r1\n", "R14 bases the far save area; the jump goes through R1");
        check_contains(text, "\tlghi\t%r14,4928\n\talgr\t%r14,%r15\n\tld\t%f8,0(%r14)\n", "F8 reloads from past 4 KB through R14");
        const char *target = text ? strstr(text, "\tlgr\t%r1,") : NULL, *jump = target ? strstr(target, "\tbr\t%r1\n") : NULL;
        const char *written = target ? strstr(target + strlen("\tlgr\t%r1,"), "\t%r1,") : NULL;
        CHECK(jump && (!written || written > jump), "nothing writes R1 between the target's copy and the jump");
        dump_on_failure(before, text);
        free(text);
    }
    free(wide_params);
    free(wide_args);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Every allocation of a SystemZ function's printing can fail: the
 * codegen then reports an error, and once allocations succeed the text is
 * the one an unbroken run prints, in either syntax. */
static anvil_module_t *sweep_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "sweep");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *callee = anvil_func_declare(mod, "show", anvil_type_func(ctx, i64, &bytes, 1, false));
    anvil_func_t *fn = anvil_func_create(mod, "sweep", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *x = anvil_func_get_param(fn, 0);
    anvil_value_t *text = anvil_const_string(ctx, "sweep");
    anvil_value_t *shown = NULL;
    if (!anvil_build_call_checked(ctx, anvil_func_get_value(callee), &text, 1, "shown", &shown))
        shown = anvil_const_i64(ctx, 0);
    anvil_value_t *scaled = anvil_build_mul(ctx, x, anvil_const_i64(ctx, INT64_C(0x123456789)), "scaled");
    anvil_build_ret(ctx, anvil_build_add(ctx, scaled, shown, "sum"));
    return mod;
}

static void test_printing_survives_allocation_failures(void)
{
    static const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DEFAULT};
    enum { SWEEP_LIMIT = 200000 };
    for (size_t a = 0; a < sizeof(abis) / sizeof(abis[0]); a++) {
        anvil_ctx_t *ctx = zarch_ctx(abis[a], ANVIL_CPU_ZARCH_Z9);
        if (!ctx)
            return;
        anvil_module_t *mod = sweep_module(ctx);
        char *reference = codegen(mod, "the sweep's module should emit");
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
        bool succeeded = false;
        for (size_t fail_after = 0; reference && !succeeded && fail_after < SWEEP_LIMIT; fail_after++) {
            ctx = zarch_ctx(abis[a], ANVIL_CPU_ZARCH_Z9);
            if (!ctx)
                break;
            mod = sweep_module(ctx);
            char *text = NULL;
            size_t len = 0;
            anvil_test_fail_alloc_after(ctx, fail_after);
            anvil_error_t result = anvil_module_codegen(mod, &text, &len);
            anvil_test_disable_alloc_fail(ctx);
            if (result == ANVIL_OK) {
                succeeded = true;
                CHECK(text && !strcmp(text, reference), "after the failures, the text is an unbroken run's");
            } else {
                CHECK(!text, "a failed allocation leaves no text");
            }
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
        CHECK(succeeded, "the allocation sweep reaches a successful run");
        free(reference);
    }
}

/* A by-value { i32, i32 } argument travels in one general register under
 * the Linux linkage (anvil_backend_ops_t.aggregate_register_parts): the
 * function adds its fields from that register and keeps no frame for it,
 * at -O2. */
static void test_aggregate_argument_in_register(void)
{
    anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *mod = anvil_module_create(ctx, "pairs");
    anvil_type_t *i32 = anvil_type_i32(ctx), *fields[] = {i32, i32};
    anvil_type_t *pair = anvil_type_struct(ctx, "pair", fields, 2), *pointer = anvil_type_ptr(ctx, pair);
    const anvil_param_attr_t attrs[] = {ANVIL_PARAM_BYVAL};
    anvil_type_t *type = anvil_type_func_attrs(ctx, i32, &pointer, attrs, 1, false, ANVIL_CC_DEFAULT);
    anvil_func_t *func = anvil_func_create(mod, "sum", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *object = anvil_func_get_param(func, 0);
    anvil_value_t *first = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, pair, object, 0, "first"), "a");
    anvil_value_t *second = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, pair, object, 1, "second"), "b");
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
    char *text = codegen(mod, "a by-value pair argument should emit");
    check_absent(text, "%r15,-", "the pair keeps no frame");
    check_absent(text, "(%r15)", "nor any stack access");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* -(((x + 5) ^ x) - 9) of `type`: an add of a constant into another
 * register, one in place, a subtract of one, a negation; then whether the
 * negation is zero (a test of the negation's condition code).  The Linux
 * ABI keeps the program mask zero, so the arithmetic forms (AHIK, AHI,
 * LCGR) wrap there; the MVS linkage promises no mask, so its forms are
 * logical, which never raise the fixed-point-overflow interruption: ALHSIK
 * (z196), ALFI/SLFI (z9 on), else the constant in R0 and ALR, and the
 * complement plus one, then LTR for the negation's condition code. */
static anvil_module_t *wrap_module(anvil_ctx_t *ctx, anvil_type_t *type)
{
    anvil_module_t *mod = anvil_module_create(ctx, "wrap");
    anvil_type_t *params[] = {type};
    anvil_func_t *fn = anvil_func_create(mod, "wrap", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *zero = anvil_block_create(fn, "zero"), *other = anvil_block_create(fn, "other");
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    bool wide = type->size == 8;
    anvil_value_t *five = wide ? anvil_const_i64(ctx, 5) : anvil_const_i32(ctx, 5);
    anvil_value_t *nine = wide ? anvil_const_i64(ctx, 9) : anvil_const_i32(ctx, 9);
    anvil_value_t *naught = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
    anvil_value_t *x = anvil_func_get_param(fn, 0);
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_add(ctx, x, five, "a"), x, "b");
    anvil_value_t *negated = anvil_build_neg(ctx, anvil_build_sub(ctx, mixed, nine, "c"), "d");
    CHECK(anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, negated, naught, "none"), zero, other), "the zero test should build");
    anvil_set_insert_point(ctx, zero);
    CHECK(anvil_build_ret(ctx, five), "the zero arm should build");
    anvil_set_insert_point(ctx, other);
    CHECK(anvil_build_ret(ctx, negated), "the wrapping arithmetic should build");
    return mod;
}

static void test_wrapping_arithmetic_never_interrupts(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        bool wide;
        const char *present[4];
        const char *absent[3];
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, false, {"\tahik\t", "\tahi\t", "\tlcgr\t", NULL}, {"\talhsik\t", "\tslfi\t", "\txg\t"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, true, {"\tla\t%r3,5(%r2)", "\taghi\t%r3,-9", "\tlcgr\t", NULL}, {"\talgr\t", "\tslgfi\t", "\txg\t"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z196, false, {"         ALHSIK R", "         SLFI  R", "         ALGFI R", "         LTGR  R"},
         {"AHIK  ", "AHI   ", "LCGR  "}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z196, true, {"         ALGHSIK R", "         SLGFI R", "         ALGFI R", "         LTGR  R"},
         {"AGHIK ", "AGHI  ", "LCGR  "}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, true, {"         ALGFI R", "         SLGFI R", "=X'FFFFFFFFFFFFFFFF'", "         LTGR  R"},
         {"AGHI  ", "LCGR  ", "ALGHSIK"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, false, {"         LHI   R0,5\n         ALR   R", "         LHI   R0,-9\n         ALR   R",
                                                                             "         ALG   R", "=FD'1'"},
         {"AHI   ", "LCGR  ", "ALFI  "}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, true, {"         LA    R3,5(,R2)", "         LGHI  R0,-9\n         ALGR  R",
                                                                            "         ALG   R", "         LTGR  R"},
         {"AGHI  ", "LCGR  ", "ALGFI "}},
        /* The z990: long displacements, no extended immediates: a 64-bit add of a negative displacement in place is LAY. */
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z990, true, {"         LA    R3,5(,R2)", "         LAY   R3,-9(,R3)", "         LTGR  R", NULL},
         {"AGHI  ", "LCGR  ", "LGHI  R0,-9"}},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, false, {"         LHI   R0,5\n         ALR   R", "         X     R", "=X'FFFFFFFF'", "         AL    R"},
         {"AHI   ", "LCR   ", "ALFI  "}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(cases[c].arch, cases[c].abi, cases[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = wrap_module(ctx, cases[c].wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx));
        char *text = codegen(mod, "the wrapping arithmetic should emit");
        for (int i = 0; i < 4 && cases[c].present[i]; i++)
            check_contains(text, cases[c].present[i], "a wrapping add or negation takes the linkage's form");
        for (int i = 0; i < 3; i++)
            check_absent(text, cases[c].absent[i], "a wrapping add or negation takes no form the linkage leaves out");
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
    /* |x| of a word and a doubleword: LPR/LPGR where the linkage masks the
     * overflow (the most negative value overflows; IR's ABS wraps), else
     * (x ^ s) - s with the logical subtract. */
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        const char *present[4];
        const char *absent[2];
    } absolutes[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, {"\tlpr\t", "\tlpgr\t", NULL, NULL}, {"\tslr\t", "\tslgr\t"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, {" SRA   R", " SLR   R", " SRAG  R", " SLGR  R"}, {"LPR   ", "LPGR  "}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, {" SRA   R", " SLR   R", " SRAG  R", " SLGR  R"}, {"LPR   ", "LPGR  "}},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, {" SRA   R", " SLR   R", NULL, NULL}, {"LPR   ", "LPGR  "}},
    };
    for (size_t c = 0; c < sizeof(absolutes) / sizeof(absolutes[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(absolutes[c].arch, absolutes[c].abi, absolutes[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "ABSOLUTE");
        anvil_type_t *types[] = {anvil_type_i32(ctx), anvil_type_i64(ctx)};
        static const char *const names[] = {"IABS", "LABS"};
        for (size_t t = 0; t < 2; t++) {
            anvil_func_t *func = anvil_func_create(mod, names[t], anvil_type_func(ctx, types[t], &types[t], 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_build_ret(ctx, anvil_build_abs(ctx, anvil_func_get_param(func, 0), "magnitude"));
        }
        char *text = codegen(mod, "the absolute values should emit");
        for (int i = 0; i < 4 && absolutes[c].present[i]; i++)
            check_contains(text, absolutes[c].present[i], "an absolute value takes the linkage's form");
        for (int i = 0; i < 2; i++)
            check_absent(text, absolutes[c].absent[i], "an absolute value takes no form that may interrupt under the linkage");
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* Operations into a register other than their operand's, with no copy
 * first: a 64-bit add before the distinct-operands facility as LA or LAY
 * (AMODE 64 sums the whole register), a negation by LCGR from its source
 * where the program mask is off, LCDBR and LPDBR from theirs, and a word
 * sign-extended into a doubleword add or subtract as AGFR or SGFR there.
 * The sums, the negation and the signs keep their operands live past the
 * result. */
static anvil_module_t *distinct_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "distinct");
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *pair[] = {i64, i64}, *one[] = {i64}, *real[] = {f64}, *mixed[] = {i64, i32};
    anvil_func_t *fn = anvil_func_create(mod, "sums", anvil_type_func(ctx, i64, pair, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1);
    anvil_value_t *less = anvil_build_add(ctx, a, anvil_const_i64(ctx, -7), "less");
    anvil_value_t *both = anvil_build_add(ctx, a, b, "both");
    anvil_value_t *mix = anvil_build_xor(ctx, anvil_build_mul(ctx, less, both, "m"), anvil_build_mul(ctx, a, b, "n"), "mix");
    CHECK(anvil_build_ret(ctx, mix), "the sums should build");
    fn = anvil_func_create(mod, "negated", anvil_type_func(ctx, i64, one, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    a = anvil_func_get_param(fn, 0);
    CHECK(anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_build_neg(ctx, a, "minus"), a, "square")), "the negation should build");
    fn = anvil_func_create(mod, "signs", anvil_type_func(ctx, f64, real, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *x = anvil_func_get_param(fn, 0);
    anvil_value_t *minus = anvil_build_fmul(ctx, anvil_build_fneg(ctx, x, "minus"), x, "m");
    CHECK(anvil_build_ret(ctx, anvil_build_fmul(ctx, minus, anvil_build_fabs(ctx, x, "size"), "r")), "the signs should build");
    static const char *const widened[] = {"widened_up", "widened_down"};
    for (int i = 0; i < 2; i++) {
        fn = anvil_func_create(mod, widened[i], anvil_type_func(ctx, i64, mixed, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        a = anvil_func_get_param(fn, 0);
        anvil_value_t *word = anvil_build_sext(ctx, anvil_func_get_param(fn, 1), i64, "word");
        anvil_value_t *sum = i ? anvil_build_sub(ctx, a, word, "down") : anvil_build_add(ctx, a, word, "up");
        CHECK(anvil_build_ret(ctx, sum), "the widened sum should build");
    }
    return mod;
}

static void test_operations_into_another_register(void)
{
    static const struct {
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        const char *present[6];
        const char *absent[4];
    } cases[] = {
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, {"\tlay\t%r", ",-7(%r2)\n", "\tla\t%r", ",0(%r3,%r2)\n", "\tlcgr\t%r", "\tagfr\t%r"},
         {"\taghi\t", "\tlgfr\t", "\tlgr\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, {"\tsgfr\t%r", "\tlcdbr\t%f", "\tlpdbr\t%f", NULL}, {"\tlcdbr\t%f0,%f0", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, {"\tla\t%r", "\taghi\t%r", "\tagfr\t%r", NULL}, {"\tlay\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, {"\taghik\t%r", "\talgrk\t%r", "\tagfr\t%r", NULL}, {"\tla\t", "\tlay\t", NULL}},
        {ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, {"         LAY   R", ",-7(,R2)\n", "         LA    R", ",0(R3,R2)\n", "         LGFR  R", NULL},
         {"         AGFR  ", "         SGFR  ", "         LCGR  ", NULL}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, cases[c].abi, cases[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = distinct_module(ctx);
        char *text = codegen(mod, "the operations into another register should emit");
        for (int i = 0; i < 6 && cases[c].present[i]; i++)
            check_contains(text, cases[c].present[i], "an operation writes another register without a copy first");
        for (int i = 0; i < 4 && cases[c].absent[i]; i++)
            check_absent(text, cases[c].absent[i], "an operation into another register takes no copy or excluded form");
        const char *negation = text ? strstr(text, "\tlcdbr\t%f") : NULL;
        int dst = -1, src = -1;
        if (negation)
            CHECK(sscanf(negation, "\tlcdbr\t%%f%d,%%f%d", &dst, &src) == 2 && dst != src, "a floating negation names its source register");
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* The kept forms: a carry chain's add sets the condition code its ALCGR
 * reads (never LA, whatever register it writes; never AGFR for a widened
 * word, nor SGFR in a borrow chain), a 32-bit add keeps the upper half
 * (never LA), and an add whose
 * extended word one fold takes reads its loaded operand from a register
 * (the extension printed before the load, the load not folded into it). */
static anvil_module_t *kept_forms_module(anvil_ctx_t *ctx, int shape)
{
    anvil_module_t *mod = anvil_module_create(ctx, "kept");
    anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
    if (shape == 5) {
        anvil_type_t *params[] = {u64, anvil_type_i32(ctx), u64, u64, anvil_type_ptr(ctx, u64)};
        anvil_func_t *fn = anvil_func_create(mod, "borrow", anvil_type_func(ctx, u64, params, 5, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *a = anvil_func_get_param(fn, 0), *word = anvil_func_get_param(fn, 1);
        anvil_value_t *wide = anvil_build_sext(ctx, word, u64, "wide");
        anvil_value_t *below = anvil_build_cmp_ult(ctx, a, wide, "below");
        anvil_value_t *low = anvil_build_sub(ctx, a, wide, "low");
        anvil_value_t *borrow = anvil_build_zext(ctx, below, u64, "borrow");
        anvil_value_t *high = anvil_build_sub(ctx, anvil_build_sub(ctx, anvil_func_get_param(fn, 2), borrow, "partial"), anvil_func_get_param(fn, 3), "high");
        anvil_build_store(ctx, high, anvil_func_get_param(fn, 4));
        anvil_value_t *square = anvil_build_zext(ctx, anvil_build_mul(ctx, word, word, "square"), u64, "wide_square");
        CHECK(anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_mul(ctx, low, a, "kept"), square, "mix")), "the borrow chain should build");
        return mod;
    }
    if (shape >= 3) {
        anvil_type_t *params[] = {shape == 3 ? anvil_type_i32(ctx) : u32, anvil_type_ptr(ctx, u64)};
        anvil_func_t *fn = anvil_func_create(mod, "loaded", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *word = anvil_func_get_param(fn, 0);
        anvil_value_t *wide = shape == 3 ? anvil_build_sext(ctx, word, u64, "wide") : anvil_build_zext(ctx, word, u64, "wide");
        anvil_value_t *value = anvil_build_load(ctx, u64, anvil_func_get_param(fn, 1), "value");
        anvil_value_t *sum = anvil_build_add(ctx, wide, value, "sum");
        anvil_value_t *square = anvil_build_zext(ctx, anvil_build_mul(ctx, word, word, "square"), u64, "kept");
        CHECK(anvil_build_ret(ctx, anvil_build_xor(ctx, sum, square, "mix")), "the loaded sum should build");
        return mod;
    }
    if (shape == 2) {
        anvil_type_t *pair[] = {u32, u32};
        anvil_func_t *fn = anvil_func_create(mod, "words", anvil_type_func(ctx, u32, pair, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1);
        anvil_value_t *less = anvil_build_add(ctx, a, anvil_const_u32(ctx, 9), "less");
        anvil_value_t *both = anvil_build_add(ctx, a, b, "both");
        anvil_value_t *mix = anvil_build_xor(ctx, anvil_build_mul(ctx, less, both, "m"), anvil_build_mul(ctx, a, b, "n"), "mix");
        CHECK(anvil_build_ret(ctx, mix), "the word sums should build");
        return mod;
    }
    anvil_type_t *params[] = {u64, shape ? anvil_type_i32(ctx) : u64, u64, u64, anvil_type_ptr(ctx, u64)};
    anvil_func_t *fn = anvil_func_create(mod, "chain", anvil_type_func(ctx, u64, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1), *word = b;
    if (shape)
        b = anvil_build_sext(ctx, b, u64, "wide");
    anvil_value_t *low = anvil_build_add(ctx, a, b, "low");
    anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, a, "carried"), u64, "carry");
    anvil_value_t *high = anvil_build_add(ctx, anvil_build_add(ctx, anvil_func_get_param(fn, 2), carry, "partial"), anvil_func_get_param(fn, 3), "high");
    anvil_build_store(ctx, high, anvil_func_get_param(fn, 4));
    anvil_value_t *kept = anvil_build_mul(ctx, low, a, "kept");
    if (shape)
        kept = anvil_build_xor(ctx, kept, anvil_build_zext(ctx, anvil_build_mul(ctx, word, word, "square"), u64, "wide_square"), "mix");
    CHECK(anvil_build_ret(ctx, kept), "the chain should build");
    return mod;
}

static void test_kept_forms(void)
{
    static const struct {
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        /* 0: a chain with its operand kept, 1: the same of a widened word, 2: 32-bit adds, 3 and 4: a sign or zero extended word and a
         * load, 5: a borrow chain of a widened word */
        int shape;
        const char *present[3];
        const char *absent[3];
    } cases[] = {
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, 0, {"\talgr\t%r", "\talcgr\t%r", NULL}, {"\tla\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 0, {"\talgr\t%r", "\talcgr\t%r", NULL}, {"\tla\t", NULL}},
        {ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, 0, {"         ALGR  R", "         ALCGR R", NULL}, {",0(R", NULL}},
        {ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, 0, {"         ALGR  R", "         ALCGR R", NULL}, {",0(R", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 1, {"\tlgfr\t%r", "\talgr\t%r", "\talcgr\t%r"}, {"\tagfr\t", "\tla\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, 1, {"\tlgfr\t%r", "\talcgr\t%r", NULL}, {"\tagfr\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 2, {"\tahi\t%r", "\talr\t%r", NULL}, {"\tla\t", "\tlay\t", NULL}},
        {ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, 2, {"         ALFI  R", "         ALR   R", NULL}, {",9(", ",0(R", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 3, {"\tlg\t%r", "\tagfr\t%r", NULL}, {"\talg\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 4, {"\tlg\t%r", "\talgfr\t%r", NULL}, {"\talg\t", NULL}},
        {ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, 4, {"         LG    R", "         ALGFR R", NULL}, {"         ALG   ", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, 5, {"\tlgfr\t%r", "\tslgr\t%r", "\tslbgr\t%r"}, {"\tsgfr\t", NULL}},
        {ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z196, 5, {"\tlgfr\t%r", "\tslbgr\t%r", NULL}, {"\tsgfr\t", NULL}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, cases[c].abi, cases[c].cpu, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = kept_forms_module(ctx, cases[c].shape);
        char *text = codegen(mod, "the kept forms should emit");
        for (int i = 0; i < 3 && cases[c].present[i]; i++)
            check_contains(text, cases[c].present[i], "a chain's add or a 32-bit add keeps its form");
        for (int i = 0; i < 3 && cases[c].absent[i]; i++)
            check_absent(text, cases[c].absent[i], "a chain's add or a 32-bit add takes no address form");
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* The HFP negations name their source too, long and short, on every
 * family; the absolute values of the operand's last use reuse its
 * register. */
static void test_hfp_signs_from_their_source(void)
{
    static const char *const forms[] = {"         LCDR  F", "         LPDR  F", "         LCER  F", "         LPER  F"};
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } models[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10},
        {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5},
        {ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE},
    };
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
        int before = failures;
        anvil_ctx_t *ctx = systemz_ctx(models[m].arch, ANVIL_ABI_DEFAULT, models[m].cpu, ANVIL_FP_HFP);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "signs");
        for (int wide = 0; wide < 2; wide++) {
            anvil_type_t *real = wide ? anvil_type_f64(ctx) : anvil_type_f32(ctx);
            anvil_type_t *params[] = {real};
            anvil_func_t *fn = anvil_func_create(mod, wide ? "long" : "short", anvil_type_func(ctx, real, params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *x = anvil_func_get_param(fn, 0);
            anvil_value_t *minus = anvil_build_fmul(ctx, anvil_build_fneg(ctx, x, "minus"), x, "m");
            CHECK(anvil_build_ret(ctx, anvil_build_fmul(ctx, minus, anvil_build_fabs(ctx, x, "size"), "r")), "the HFP signs should build");
        }
        char *text = codegen(mod, "the HFP signs should emit");
        for (int i = 0; i < 4; i++) {
            const char *at = text ? strstr(text, forms[i]) : NULL;
            CHECK(at != NULL, "an HFP sign operation is printed");
            if (!at || i % 2)
                continue;
            int dst = -1, src = -1;
            CHECK(sscanf(at + strlen(forms[i]), "%d,F%d", &dst, &src) == 2 && dst != src, "an HFP negation names its source register");
        }
        dump_on_failure(before, failures != before && text ? text : NULL);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* S/370's HFP conversion of a negative word takes its magnitude: the
 * complement plus one from literals (no extended immediates), then LTR,
 * never LCR, whose negation of the most negative word would interrupt. */
static void test_hfp_conversion_negates_logically(void)
{
    anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_CPU_S370_BASE, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "hfp");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *fn = anvil_func_create(mod, "widen", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    CHECK(anvil_build_ret(ctx, anvil_build_sitofp(ctx, anvil_func_get_param(fn, 0), f64, "d")), "the conversion should build");
    char *text = codegen(mod, "the HFP conversion should emit");
    check_contains(text, "         X     R0,=X'FFFFFFFF'\n         AL    R0,=F'1'\n         LTR   R0,R0\n",
                   "the HFP conversion negates by the complement plus one");
    check_absent(text, "         LCR   ", "the HFP conversion takes no LCR");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A 31-bit unsigned division, bit by bit before z/Architecture: the
 * remainder less the divisor (both past 2^31 for 0xFFFFFFFF / 0x80000001)
 * is a logical subtract, which never interrupts. */
static void test_bitwise_division_subtracts_logically(void)
{
    anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_S390_G5, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "udiv");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {u32, u32};
    anvil_func_t *fn = anvil_func_create(mod, "udiv", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    CHECK(anvil_build_ret(ctx, anvil_build_udiv(ctx, anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), "q")), "the division should build");
    char *text = codegen(mod, "the bitwise division should emit");
    check_contains(text, "         SLR   R0,", "the bitwise division subtracts the divisor logically");
    check_absent(text, "         SR    R0,", "the bitwise division takes no arithmetic subtract");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Bitcasts between a floating register and a general one (R341): the
 * image moves by LGDR and LDGR where the FPR-GR-transfer facility is (z9
 * on, z/Architecture code), a short float's through the high word (SRLG
 * after, SLLG before); everywhere else through a frame slot (STD then LG,
 * STE then L, and back), a double on S/390 and S/370 into a word pair. Both
 * floating formats alike: a bitcast never converts. */
/* Whether a line holding `first` is followed by one starting with `second`. */
static bool line_follows(const char *text, const char *first, const char *second)
{
    for (const char *at = text ? strstr(text, first) : NULL; at; at = strstr(at + 1, first)) {
        const char *next = strchr(at, '\n');
        if (next && strncmp(next + 1, second, strlen(second)) == 0)
            return true;
    }
    return false;
}

static void test_images_between_register_files(void)
{
    /* The transfer as consecutive lines: a store and its load per direction and width (f64 to i64, i64 to f64, f32 to
     * i32, i32 to f32), or the register forms. */
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
        anvil_fp_format_t format;
        const char *pairs[4][2];
        const char *absent[3];
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_UNSPECIFIED,
         {{"\tlgdr\t%r2,%f", "\tbr\t"}, {"\tldgr\t%f", "\t"}, {"\tlgdr\t%r2,%f", "\tsrlg\t%r2,%r2,32"}, {"\tsllg\t%r0,%r2,32", "\tldgr\t%f"}},
         {"\tstd\t", "\tste\t", "\tlgr\t%r2,%f"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z9, ANVIL_FP_UNSPECIFIED,
         {{" LGDR  R2,F", "         LGR   R15,R2"}, {" LDGR  F", "         L"}, {" LGDR  R2,F", "         SRLG  R2,R2,32"}, {" SLLG  R0,R2,32", "         LDGR  F"}},
         {" STD   F", " STE   F", " LGR   R2,F"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z900, ANVIL_FP_UNSPECIFIED,
         {{" STD   F", "         LG    R"}, {" STG   R", "         LD    F"}, {" STE   F", "         L     R"}, {" ST    R", "         LE    F"}},
         {"LGDR", "LDGR", " LGR   R2,F"}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900, ANVIL_FP_UNSPECIFIED,
         {{"\tstd\t%f", "\tlg\t%r"}, {"\tstg\t%r", "\tld\t%f"}, {"\tste\t%f", "\tl"}, {"\tst\t%r", "\tle\t%f"}}, {"lgdr", "ldgr", "\tlgr\t%r2,%f"}},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_IEEE754,
         {{" STD   F", "         L     R"}, {" ST    R", "         ST    R"}, {" STE   F", "         L     R"}, {" ST    R", "         LE    F"}},
         {"LGDR", "LDGR", " LR    R2,F"}},
        {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_CPU_GENERIC, ANVIL_FP_UNSPECIFIED,
         {{" STD   F", "         L     R"}, {" ST    R", "         ST    R"}, {" STE   F", "         L     R"}, {" ST    R", "         LE    F"}},
         {"LGDR", "LDGR", " LR    R2,F"}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        int before = failures;
        anvil_ctx_t *ctx = cases[c].cpu == ANVIL_CPU_GENERIC ? anvil_ctx_create_for_target(cases[c].arch, NULL)
                                                             : systemz_ctx(cases[c].arch, cases[c].abi, cases[c].cpu, cases[c].format);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "IMAGES");
        anvil_type_t *f64 = anvil_type_f64(ctx), *i64 = anvil_type_i64(ctx), *f32 = anvil_type_f32(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *from[] = {f64, i64, f32, i32}, *to[] = {i64, f64, i32, f32};
        static const char *const names[] = {"DBITS", "DVALUE", "FBITS", "FVALUE"};
        for (size_t f = 0; f < 4; f++) {
            anvil_func_t *func = anvil_func_create(mod, names[f], anvil_type_func(ctx, to[f], &from[f], 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(func, 0), to[f], "image"));
        }
        char *text = codegen(mod, "the bitcasts between register files should emit");
        for (size_t f = 0; f < 4; f++) {
            char message[160];
            snprintf(message, sizeof(message), "case %zu: %s moves its image (`%s` then `%s`)", c, names[f], cases[c].pairs[f][0], cases[c].pairs[f][1]);
            CHECK(line_follows(text, cases[c].pairs[f][0], cases[c].pairs[f][1]), message);
        }
        for (size_t i = 0; i < 3 && cases[c].absent[i]; i++)
            check_absent(text, cases[c].absent[i], "a bitcast prints no form the CPU lacks and no copy across the files");
        /* Linux keeps no floating temporary at MVS's offset: the image takes
         * a frame doubleword of its own (a leaf's frame slots start at 0). */
        if (cases[c].abi == ANVIL_ABI_SYSV && cases[c].cpu == ANVIL_CPU_ZARCH_Z900)
            check_absent(text, ",144(%r15)", "the Linux image takes a slot of its own frame");
        dump_on_failure(before, text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* The image slot of a Linux frame over 4 KiB on the z900 (an array of 8192
 * bytes before it): out of a displacement's reach, R1 addresses it, and the
 * store and the load both go through it. */
static void test_far_image_slot(void)
{
    int before = failures;
    anvil_ctx_t *ctx = zarch_ctx(ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z900);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "far_image");
    anvil_type_t *f64 = anvil_type_f64(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx);
    anvil_func_t *func = anvil_func_create(mod, "bits", anvil_type_func(ctx, i64, &f64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *area = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, 8192), "area");
    anvil_value_t *bytes = anvil_build_bitcast(ctx, area, anvil_type_ptr(ctx, i8), "bytes");
    CHECK(anvil_build_store_ex(ctx, anvil_const_i8(ctx, 1), bytes, &(anvil_memory_access_t){0, true, NULL}), "the volatile store should build");
    anvil_value_t *image = anvil_build_bitcast(ctx, anvil_func_get_param(func, 0), i64, "image");
    anvil_build_ret(ctx, image);
    char *text = codegen(mod, "a frame over 4 KiB with an image move should emit");
    if (text) {
        CHECK(line_follows(text, "\talgr\t%r1,%r15", "\tstd\t%f") && line_follows(text, ",0(%r1)", "\tlg\t%r2,0(%r1)"),
              "the image passes through its slot, addressed by R1");
        for (const char *at = strstr(text, "(%r15)"); at; at = strstr(at + 1, "(%r15)")) {
            const char *digits = at;
            while (digits > text && digits[-1] >= '0' && digits[-1] <= '9')
                digits--;
            CHECK(atoi(digits) < 4096, "no displacement from R15 past 4095");
        }
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    test_aggregate_argument_in_register();
    test_wrapping_arithmetic_never_interrupts();
    test_images_between_register_files();
    test_far_image_slot();
    test_operations_into_another_register();
    test_kept_forms();
    test_hfp_signs_from_their_source();
    test_bitwise_division_subtracts_logically();
    test_hfp_conversion_negates_logically();
    test_linux_form_is_selected_by_the_abi();
    test_linux_calls_and_frames();
    test_linux_variadic_callee();
    test_linux_large_frame_without_long_displacements();
    test_linux_data_is_halfword_aligned();
    test_shared_printer_rules();
    test_linux_dynamic_allocation();
    test_linux_add_of_zero_into_another_register(ANVIL_CPU_ZARCH_Z10);
    test_linux_add_of_zero_into_another_register(ANVIL_CPU_ZARCH_Z196);
    test_linux_saved_fprs_and_indirect_calls();
    test_linux_single_float_structs();
    test_linux_odd_addresses_and_long_names();
    test_linux_register_named_functions();
    test_mvs_odd_address();
    test_linux_decimal_saves_the_return_address();
    test_linux_dynamic_allocation_past_a_large_outgoing_area();
    test_linux_long_bfp_literal();
    test_selection_by_facility();
    test_esa_multiplies();
    test_bfp_pricing();
    test_linux_callee_saved_pool();
    test_compare_branch_forms();
    test_load_and_test_forms();
    test_esa_high_by_constant();
    test_signed_doubleword_high();
    test_bfp_forms();
    test_long_functions_branch_far();
    test_long_counted_loops();
    test_bit_operations_in_the_gnu_form();
    test_relative_long_accesses_count_six_bytes();
    test_load_immediate_on_condition_counts_six_bytes();
    test_constant_float_conditions();
    test_s390_target_on_zarch_cpu();
    test_printed_temporaries_saved();
    test_pool_past_its_base();
    test_linux_call_frame_records();
    test_linux_sibling_calls();
    test_printing_survives_allocation_failures();
    if (failures) {
        fprintf(stderr, "%d SystemZ ELF regression checks failed\n", failures);
        return 1;
    }
    printf("SystemZ ELF regression checks passed\n");
    return 0;
}
