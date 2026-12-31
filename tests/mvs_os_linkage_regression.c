/*
 * Regression tests for the OS linkage of MVS and z/OS (ANVIL_ABI_MVS_OS) on
 * the four HLASM forms: the save area chained at the caller's next
 * available byte, R1 addressing a list of argument values (ANVIL_CC_MVS_OS)
 * or of their addresses (ANVIL_CC_MVS_OS_REF), results in R15 (R15 and R0
 * for a 64-bit integer on the 31-bit forms) or F0, an aggregate result at
 * the address R0 carries.  doc/MAINFRAME.md states the contract; tests/
 * run_tk5.py runs the S/370 form under MVS 3.8.
 *
 * Run with --print to print each form's code.
 */

#include <anvil/anvil.h>
#include <anvil/anvil_cpu.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static bool print = false;

#define CHECK(cond, msg)                                           \
    do {                                                           \
        if (!(cond)) {                                             \
            fprintf(stderr, "[FAIL] %s: %s\n", form->name, msg);   \
            failures++;                                            \
        }                                                          \
    } while (0)

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *name;
    bool wide;          /* 64-bit registers and addresses (an F4SA) */
    bool fpr_saved;     /* F8 to F15 kept across calls */
} form_t;

/* The literals of the last entry's high-order bit and of its clearing. */
static const char list_end[] = "=F'-2147483648'", address_mask[] = "=F'2147483647'";

static const form_t forms[] = {
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, "S/370", false, false},
    {ANVIL_ARCH_S370_XA, ANVIL_CPU_GENERIC, "S/370-XA", false, false},
    {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, "S/390 G5", false, true},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, "z/Architecture z10", true, true},
};

static anvil_ctx_t *os_ctx(const form_t *form)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(form->arch, NULL);
    CHECK(ctx != NULL, "a context should be created");
    if (!ctx)
        return NULL;
    CHECK(anvil_ctx_set_abi(ctx, ANVIL_ABI_MVS_OS) == ANVIL_OK, "the OS linkage should be selectable");
    CHECK(anvil_ctx_set_cpu(ctx, form->cpu) == ANVIL_OK, "the CPU model should be selectable");
    return ctx;
}

static char *codegen(const form_t *form, anvil_ctx_t *ctx, anvil_module_t *mod, const char *what)
{
    char *text = NULL;
    size_t length = 0;
    anvil_error_t error = anvil_module_codegen(mod, &text, &length);
    CHECK(error == ANVIL_OK && text != NULL, what);
    if (error != ANVIL_OK)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    if (text && print)
        printf("==== %s: %s\n%s", form->name, what, text);
    return text;
}

static void expect(const form_t *form, const char *text, const char *needle, const char *msg)
{
    CHECK(text && strstr(text, needle) != NULL, msg);
}

static void reject(const form_t *form, const char *text, const char *needle, const char *msg)
{
    CHECK(text && strstr(text, needle) == NULL, msg);
}

/* The count of `needle` in `text`. */
static size_t occurrences(const char *text, const char *needle)
{
    size_t count = 0;
    for (const char *at = text ? strstr(text, needle) : NULL; at; at = strstr(at + 1, needle))
        count++;
    return count;
}

static void dump_on_failure(int before, const char *text)
{
    if (failures != before && text && !print)
        fprintf(stderr, "%s\n", text);
}

/* Entry and return: the registers saved in the caller's area, the new area
 * taken at its next available byte, the chains, the next available byte
 * moved past the frame; a leaf's arguments read through R1; the result in
 * R15. */
static void test_entry_and_return(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "linkage");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32, i32};
    anvil_func_t *sum = anvil_func_create(mod, "sum3", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(sum));
    anvil_value_t *partial = anvil_build_add(ctx, anvil_func_get_param(sum, 0), anvil_func_get_param(sum, 1), "partial");
    anvil_build_ret(ctx, anvil_build_add(ctx, partial, anvil_func_get_param(sum, 2), "total"));
    char *text = codegen(form, ctx, mod, "a leaf reading three words");
    if (form->wide) {
        expect(form, text, "STMG  R14,R12,8(R13)", "the F4SA keeps R14 to R12 from offset 8");
        expect(form, text, "LG    R15,136(,R13)", "the frame comes from the F4SA's next available byte");
        expect(form, text, "STG   R13,128(,R15)", "the new area's back chain is at 128");
        expect(form, text, "MVC   4(4,R15),=X'C6F4E2C1'", "the new area is marked F4SA");
        expect(form, text, "STG   R15,136(,R13)", "the next available byte moves past the frame");
        expect(form, text, "LG    R13,128(,R13)", "the return takes the back chain");
        expect(form, text, "LG    R14,8(,R13)", "the return reloads R14");
        expect(form, text, "LMG   R0,R12,24(R13)", "the return keeps R15 (the result) out of the reload");
        expect(form, text, ",4(,R1)", "a word argument is the low half of its 8-byte slot");
        expect(form, text, ",12(,R1)", "the second word argument is in the second slot");
        expect(form, text, ",20(,R1)", "the third word argument is in the third slot");
        expect(form, text, "LGR   R13,R15", "R13 addresses the new area");
    } else {
        expect(form, text, "STM   R14,R12,12(R13)", "the caller's area keeps R14 to R12");
        expect(form, text, "L     R15,76(,R13)", "the frame comes from the caller's next available byte at 76");
        expect(form, text, "ST    R13,4(,R15)", "the new area's back chain is at 4");
        expect(form, text, "ST    R15,8(,R13)", "the caller's forward chain is at 8");
        expect(form, text, "ST    R15,76(,R13)", "the next available byte moves past the frame");
        expect(form, text, "L     R13,4(,R13)", "the return takes the back chain");
        expect(form, text, "L     R14,12(,R13)", "the return reloads R14");
        expect(form, text, "LM    R0,R12,20(R13)", "the return keeps R15 (the result) out of the reload");
        expect(form, text, ",0(,R1)", "the first argument is the list's first word");
        expect(form, text, ",8(,R1)", "the third argument is the list's third word");
        expect(form, text, "LR    R13,R15", "R13 addresses the new area");
    }
    expect(form, text, "BR    R14", "the function returns through R14");
    reject(form, text, address_mask, "a list of values has no address to clear");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A call: the values stored in the frame's outgoing area at their offsets,
 * R1 addressing it, R15 the entry point and R14 the return address; no
 * high-order bit on a list of values. */
static void test_value_call(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "calls");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_type_t *two = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *callee = anvil_func_declare(mod, "pair", two);
    anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0), anvil_const_i32(ctx, 7)};
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "r", &result), "the call should build");
    anvil_build_ret(ctx, anvil_build_add(ctx, result, anvil_const_i32(ctx, 1), "next"));
    char *text = codegen(form, ctx, mod, "a call with a list of two values");
    if (form->wide) {
        expect(form, text, ",152(,R13)", "the first value's slot opens the outgoing area at 152");
        expect(form, text, ",160(,R13)", "the second value's slot follows at 160");
        expect(form, text, "LA    R1,152(,R13)", "R1 addresses the list");
        expect(form, text, "LARL  R15,PAIR", "R15 holds the entry point");
    } else {
        expect(form, text, ",88(,R13)", "the first value opens the outgoing area at 88");
        expect(form, text, ",92(,R13)", "the second value follows at 92");
        expect(form, text, "LA    R1,88(,R13)", "R1 addresses the list");
        expect(form, text, "L     R15,=V(PAIR)", "R15 holds the entry point");
    }
    expect(form, text, "R14,R15\n", "the call branches to R15, R14 the return address");
    reject(form, text, list_end, "a list of values has no high-order bit");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* ANVIL_CC_MVS_OS_REF: the list holds the arguments' addresses, the last
 * one's high-order bit set on the 31-bit forms (none in AMODE 64); the
 * callee reads each value through its address, the bit cleared. */
static void test_reference_list(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "byref");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_type_t *ref = anvil_type_func_cc(ctx, i32, params, 2, false, ANVIL_CC_MVS_OS_REF);
    CHECK(anvil_type_func_cc_value(ref) == ANVIL_CC_MVS_OS_REF, "the reference list is a convention of its own");
    anvil_func_t *callee = anvil_func_declare(mod, "cobprog", ref);
    anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0), anvil_func_get_param(caller, 1)};
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "r", &result), "the call should build");
    anvil_build_ret(ctx, result);
    anvil_func_t *defined = anvil_func_create(mod, "refsum", ref, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(defined));
    anvil_build_ret(ctx, anvil_build_sub(ctx, anvil_func_get_param(defined, 0), anvil_func_get_param(defined, 1), "d"));
    char *text = codegen(form, ctx, mod, "a list of addresses");
    if (form->wide) {
        reject(form, text, list_end, "AMODE 64 marks no last entry");
        reject(form, text, address_mask, "AMODE 64 clears no high-order bit");
        expect(form, text, "LG    R3,8(,R1)", "the callee loads each entry's address");
        expect(form, text, "STG   R2,160(,R13)", "the caller stores the second address in the second slot");
    } else {
        CHECK(occurrences(text, list_end) == 1, "only the last entry carries the high-order bit");
        CHECK(occurrences(text, address_mask) == 2, "the callee clears the high-order bit of each entry");
        expect(form, text, "ST    R2,92(,R13)", "the caller stores the second address in the second word");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A 64-bit integer: two words of the list on the 31-bit forms, returned in
 * R15 (high) and R0 (low); one slot and R15 on z/Architecture.  A double in
 * F0, read from the list at its offset. */
static void test_wide_and_floating(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "wide");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *pair_params[] = {i32, i64};
    anvil_func_t *wide = anvil_func_create(mod, "addwide", anvil_type_func(ctx, i64, pair_params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(wide));
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_sext(ctx, anvil_func_get_param(wide, 0), i64, "w"), anvil_func_get_param(wide, 1), "s"));
    anvil_type_t *float_params[] = {i32, f64};
    anvil_func_t *scaled = anvil_func_create(mod, "scale", anvil_type_func(ctx, f64, float_params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(scaled));
    anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_func_get_param(scaled, 1), anvil_func_get_param(scaled, 1), "square"));
    char *text = codegen(form, ctx, mod, "a 64-bit integer and a double");
    if (form->wide) {
        expect(form, text, ",8(,R1)", "the 64-bit integer has the second slot");
        expect(form, text, ",8(,R1)\n         MDBR", "the double is read from its slot");
        expect(form, text, "LDR   F0,F", "the double returns in F0");
    } else {
        expect(form, text, ",4(,R1)", "the 64-bit integer's high word follows the word");
        expect(form, text, ",8(,R1)", "its low word follows the high one");
        expect(form, text, "LR    R0,R", "the low word returns in R0");
        expect(form, text, "LM    R1,R12,24(R13)", "the return keeps R15 and R0 out of the reload");
        expect(form, text, ",4(,R1)\n", "the double is read from offset 4: list entries are word-aligned");
        expect(form, text, "LDR   F0,F", "the double returns in F0");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* An aggregate result: the caller passes the receiver's address in R0, the
 * callee returns it in R15; an aggregate argument (BYVAL) is copied into the
 * list. */
static void test_aggregates(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "records");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = {i32, i32, i32};
    anvil_type_t *record = anvil_type_struct(ctx, "triple", fields, 3);
    anvil_type_t *ptr = anvil_type_ptr(ctx, record);
    anvil_type_t *make_params[] = {ptr, i32};
    anvil_param_attr_t make_attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_PLAIN};
    anvil_type_t *make_type = anvil_type_func_attrs(ctx, anvil_type_void(ctx), make_params, make_attrs, 2, false, ANVIL_CC_DEFAULT);
    anvil_func_t *make = anvil_func_create(mod, "make", make_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(make));
    anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 1)};
    anvil_build_store(ctx, anvil_func_get_param(make, 1), anvil_build_gep(ctx, record, anvil_func_get_param(make, 0), index, 2, "middle"));
    anvil_build_ret_void(ctx);
    anvil_type_t *take_params[] = {ptr};
    anvil_param_attr_t take_attrs[] = {ANVIL_PARAM_BYVAL};
    anvil_type_t *take_type = anvil_type_func_attrs(ctx, i32, take_params, take_attrs, 1, false, ANVIL_CC_DEFAULT);
    anvil_func_t *take = anvil_func_declare(mod, "take", take_type);
    anvil_type_t *use_params[] = {i32};
    anvil_func_t *use = anvil_func_create(mod, "use", anvil_type_func(ctx, i32, use_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(use));
    anvil_value_t *local = anvil_build_alloca(ctx, record, "local");
    anvil_value_t *make_args[] = {local, anvil_func_get_param(use, 0)};
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(make), make_args, 2, NULL, NULL), "the aggregate-result call should build");
    anvil_value_t *take_args[] = {local};
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(take), take_args, 1, "r", &result), "the by-value call should build");
    anvil_build_ret(ctx, result);
    char *text = codegen(form, ctx, mod, "an aggregate result and argument");
    const char *copy = form->wide ? "LGR   " : "LR    ";
    char needle[32];
    snprintf(needle, sizeof(needle), "%sR2,R0\n", copy);
    expect(form, text, needle, "the callee takes the receiver's address from R0");
    snprintf(needle, sizeof(needle), "%sR15,R2\n", copy);
    expect(form, text, needle, "the callee returns the receiver's address in R15");
    snprintf(needle, sizeof(needle), "%sR0,R3\n", copy);
    expect(form, text, needle, "the caller passes the receiver's address in R0");
    if (form->wide) {
        expect(form, text, "L     R3,4(,R1)", "the callee reads the word from the low half of its slot");
        expect(form, text, "L     R3,8(,R3)\n         STG   R2,152(,R13)\n         ST    R3,160(,R13)",
               "the record's last word, read whole, starts the second slot");
    } else {
        expect(form, text, "L     R3,0(,R1)", "the callee reads the word from the list");
        expect(form, text, "ST    R3,96(,R13)", "the record's three words fill the list");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A variadic definition walks the list from its first unnamed slot; a
 * dynamic allocation takes the next available byte and moves it. */
static void test_variadic_and_dynamic(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "varargs");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *first = anvil_func_create(mod, "first", anvil_type_func(ctx, i32, params, 1, true), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(first));
    anvil_value_t *cursor = anvil_build_alloca(ctx, anvil_type_ptr(ctx, i8), "ap");
    anvil_value_t *start = anvil_build_va_start(ctx, "start");
    anvil_build_store(ctx, start, cursor);
    anvil_value_t *value = anvil_build_load(ctx, i32, anvil_build_va_arg(ctx, cursor, i32, "at"), "v");
    anvil_build_ret(ctx, anvil_build_add(ctx, value, anvil_func_get_param(first, 0), "s"));
    anvil_type_t *buffer_params[] = {i32};
    anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, anvil_type_void(ctx), (anvil_type_t *[]){anvil_type_ptr(ctx, i8)}, 1, false));
    anvil_func_t *buffer = anvil_func_create(mod, "buffer", anvil_type_func(ctx, anvil_type_void(ctx), buffer_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(buffer));
    anvil_value_t *bytes = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(buffer, 0), "bytes");
    anvil_value_t *sink_args[] = {bytes};
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(sink), sink_args, 1, NULL, NULL), "the call should build");
    anvil_build_ret_void(ctx);
    char *text = codegen(form, ctx, mod, "a variadic definition and a dynamic allocation");
    expect(form, text, ",R1\n", "the cursor starts from the list's address");
    /* The prologue reads and moves the next available byte; the allocation
     * does again. */
    CHECK(occurrences(text, form->wide ? ",136(,R13)" : ",76(,R13)") == 6, "the allocation takes the next available byte and moves it");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Floating-point registers F8 to F15, where the model has them, are kept
 * across a call: a function using one saves and restores it in its frame. */
static void test_kept_fprs(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "kept");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {f64};
    anvil_func_t *opaque = anvil_func_declare(mod, "opaque", anvil_type_func(ctx, f64, params, 1, false));
    anvil_func_t *twice = anvil_func_create(mod, "twice", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(twice));
    anvil_value_t *x = anvil_func_get_param(twice, 0);
    anvil_value_t *args[] = {x};
    anvil_value_t *first = NULL, *second = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(opaque), args, 1, "a", &first), "the call should build");
    args[0] = first;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(opaque), args, 1, "b", &second), "the call should build");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_build_fadd(ctx, first, second, "s"), x, "t"));
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    char *text = codegen(form, ctx, mod, "values live across calls in floating-point registers");
    /* The prologue ends storing the next available byte; the saves follow. */
    const char *end = text ? strstr(text, form->wide ? "STG   R15,136(,R13)\n" : "ST    R15,76(,R13)\n") : NULL;
    const char *saves = end ? strchr(end, '\n') + 1 : NULL;
    size_t saved = 0;
    bool kept_only = true, in_frame = true;
    for (const char *line = saves; line && strncmp(line, "         STD   F", 16) == 0; line = strchr(line, '\n') + 1) {
        saved++;
        kept_only = kept_only && atoi(line + 16) >= 8;
        /* Each save at a frame byte from R13, reloaded from the same one. */
        const char *operand = strchr(line, ',');
        const char *eol = strchr(line, '\n');
        char restore[64];
        int length = operand && eol ? (int)(eol - line) - 16 : -1;
        in_frame = in_frame && operand && eol && operand[1] != '-' && length > 0 && length < 48 && strncmp(eol - 6, "(,R13)", 6) == 0;
        if (in_frame) {
            snprintf(restore, sizeof(restore), "         LD    F%.*s\n", length, line + 16);
            in_frame = strstr(text, restore) != NULL;
        }
    }
    if (form->fpr_saved) {
        CHECK(saved > 0, "a kept register is saved in the frame");
        CHECK(kept_only, "only F8 to F15 are saved");
        CHECK(in_frame, "each kept register is saved at a frame byte from R13 and reloaded from it");
        expect(form, text, "LD    F", "and restored before the return");
    } else {
        CHECK(end && saved == 0, "a model without F8 to F15 saves no floating-point register");
    }
    expect(form, text, "BR    R14", "the function returns");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Values narrower than a slot: a char, a short and a flag at the slot's end,
 * a float at the start of a doubleword's low word (z/Architecture), an
 * aggregate of three bytes at the slot's end; integer results extended to
 * a register (R15 is a return code), and zero from a function with no
 * result. */
static void test_narrow_values(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "narrow");
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *i16 = anvil_type_i16(ctx);
    anvil_type_t *i1 = anvil_type_i1(ctx);
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_type_t *small_params[] = {i8, i16, i1};
    anvil_func_t *mix = anvil_func_create(mod, "mix", anvil_type_func(ctx, i16, small_params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(mix));
    anvil_value_t *wide_char = anvil_build_sext(ctx, anvil_func_get_param(mix, 0), i16, "c");
    anvil_value_t *flag = anvil_build_zext(ctx, anvil_func_get_param(mix, 2), i16, "b");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, wide_char, anvil_func_get_param(mix, 1), "cs"), flag, "csb"));
    anvil_type_t *float_params[] = {f32};
    anvil_func_t *half = anvil_func_create(mod, "half", anvil_type_func(ctx, f32, float_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(half));
    anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_func_get_param(half, 0), anvil_func_get_param(half, 0), "twice"));
    anvil_type_t *bytes[] = {i8, i8, i8};
    anvil_type_t *rgb = anvil_type_struct(ctx, "rgb", bytes, 3);
    anvil_type_t *rgb_ptr = anvil_type_ptr(ctx, rgb);
    anvil_param_attr_t byval[] = {ANVIL_PARAM_BYVAL};
    anvil_type_t *paint_type = anvil_type_func_attrs(ctx, anvil_type_void(ctx), &rgb_ptr, byval, 1, false, ANVIL_CC_DEFAULT);
    anvil_func_t *paint = anvil_func_declare(mod, "paint", paint_type);
    anvil_func_t *quiet = anvil_func_create(mod, "quiet", anvil_type_func(ctx, anvil_type_void(ctx), small_params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(quiet));
    anvil_value_t *color = anvil_build_alloca(ctx, rgb, "color");
    anvil_value_t *first[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 0)};
    anvil_build_store(ctx, anvil_func_get_param(quiet, 0), anvil_build_gep(ctx, rgb, color, first, 2, "red"));
    anvil_value_t *paint_args[] = {color};
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(paint), paint_args, 1, NULL, NULL), "the by-value call should build");
    anvil_build_ret_void(ctx);
    char *text = codegen(form, ctx, mod, "narrow values");
    if (form->wide) {
        expect(form, text, ",7(,R1)", "a char is the last byte of its slot");
        expect(form, text, ",14(,R1)", "a short the last halfword of its slot");
        expect(form, text, ",23(,R1)", "a flag the last byte of its slot");
        expect(form, text, ",4(,R1)\n         AEBR", "a float is the low word of its slot");
        expect(form, text, ",7(,R2)\n         LG    R2,0(,R2)\n         STG   R2,152(,R13)", "a three-byte aggregate ends its slot");
        expect(form, text, "LGHR  R2,R2\n         LGR   R15,R2", "a short result is extended to the register");
        expect(form, text, "LGHI  R15,0\n", "a function with no result returns zero");
    } else {
        expect(form, text, ",3(,R1)", "a char is the last byte of its word");
        expect(form, text, ",6(,R1)", "a short the last halfword of its word");
        expect(form, text, ",11(,R1)", "a flag the last byte of its word");
        expect(form, text, ",0(,R1)\n         AE", "a float fills its word");
        expect(form, text, ",3(,R2)\n         L     R2,0(,R2)\n         ST    R2,88(,R13)", "a three-byte aggregate ends its word");
        expect(form, text, "SRA   R2,16\n         LR    R15,R2", "a short result is extended to the register");
        expect(form, text, "LA    R15,0\n", "a function with no result returns zero");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* ANVIL_CC_MVS_OS_REF by kind: a pointer is its own entry (by reference),
 * another value's entry the address of a copy (a 64-bit integer's two
 * words on the 31-bit forms, an aggregate's bytes); a variadic call is
 * a list like another, a variadic definition is refused. */
static void test_reference_kinds(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "kinds");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *i32_ptr = anvil_type_ptr(ctx, i32);
    anvil_type_t *fields[] = {i32, i32};
    anvil_type_t *record = anvil_type_struct(ctx, "pairrec", fields, 2);
    anvil_type_t *record_ptr = anvil_type_ptr(ctx, record);
    anvil_type_t *params[] = {i32_ptr, i64, record_ptr};
    anvil_param_attr_t attrs[] = {ANVIL_PARAM_PLAIN, ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL};
    anvil_type_t *ref = anvil_type_func_attrs(ctx, i32, params, attrs, 3, false, ANVIL_CC_MVS_OS_REF);
    anvil_func_t *update = anvil_func_create(mod, "update", ref, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(update));
    anvil_value_t *low = anvil_build_trunc(ctx, anvil_func_get_param(update, 1), i32, "low");
    anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 1)};
    anvil_value_t *second = anvil_build_load(ctx, i32, anvil_build_gep(ctx, record, anvil_func_get_param(update, 2), index, 2, "second.at"), "second");
    anvil_build_store(ctx, anvil_build_add(ctx, low, second, "sum"), anvil_func_get_param(update, 0));
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, i32, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *counter = anvil_build_alloca(ctx, i32, "counter");
    anvil_build_store(ctx, anvil_const_i32(ctx, 5), counter);
    anvil_value_t *rec = anvil_build_alloca(ctx, record, "rec");
    anvil_value_t *args[] = {counter, anvil_func_get_param(caller, 0), rec};
    anvil_value_t *status = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(update), args, 3, "status", &status), "the call should build");
    anvil_type_t *varref = anvil_type_func_cc(ctx, i32, &i32, 1, true, ANVIL_CC_MVS_OS_REF);
    anvil_func_t *open = anvil_func_declare(mod, "openv", varref);
    anvil_value_t *open_args[] = {status, anvil_const_i32(ctx, 2)};
    anvil_value_t *opened = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(open), open_args, 2, "opened", &opened), "a variadic call of a list of addresses builds");
    anvil_build_ret(ctx, anvil_build_add(ctx, opened, anvil_build_load(ctx, i32, counter, "count"), "r"));
    char *text = codegen(form, ctx, mod, "a list of addresses of every kind");
    expect(form, text, "AL    R3,4(,R4)\n         ST    R3,0(,R2)", "the callee stores through the pointer its entry is");
    if (form->wide) {
        expect(form, text, "LG    R3,8(,R1)\n         LG    R3,0(,R3)", "the callee reads the 64-bit integer through its entry");
        expect(form, text, "LA    R3,176(,R13)", "the caller's counter is in its frame");
        expect(form, text, "STG   R3,152(,R13)", "the counter's address is the first entry, no copy");
    } else {
        expect(form, text, "L     R3,4(,R3)", "the callee reads the 64-bit integer's low word through its entry");
        expect(form, text, "LA    R4,104(,R13)", "the caller's counter is in its frame");
        expect(form, text, "ST    R4,88(,R13)", "the counter's address is the first entry, no copy");
        CHECK(occurrences(text, list_end) == 2, "each call marks its last entry");
        CHECK(occurrences(text, address_mask) == 3, "the callee clears the high-order bit of its three entries");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);

    mod = anvil_module_create(ctx, "variadic_ref");
    anvil_func_t *refused = anvil_func_create(mod, "refused", varref, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(refused));
    anvil_build_ret(ctx, anvil_func_get_param(refused, 0));
    char *none = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(mod, &none, &length) == ANVIL_ERR_CODEGEN && !none, "a variadic definition of a list of addresses is refused");
    const char *error = anvil_ctx_get_error(ctx);
    CHECK(error && strstr(error, "no variable arguments"), "the error says why");
    free(none);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* The calling conventions of the OS linkage belong to it: the arena and
 * Linux s390x take neither. */
static void test_conventions_belong_to_the_linkage(const form_t *form)
{
    static const anvil_abi_t others[] = {ANVIL_ABI_MVS, ANVIL_ABI_SYSV};
    static const anvil_cc_t ccs[] = {ANVIL_CC_MVS_OS, ANVIL_CC_MVS_OS_REF};
    for (size_t a = 0; a < sizeof(others) / sizeof(others[0]); a++) {
        if (others[a] == ANVIL_ABI_SYSV && !form->wide)
            continue;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(form->arch, NULL);
        if (!ctx || anvil_ctx_set_abi(ctx, others[a]) != ANVIL_OK) {
            CHECK(false, "the other linkage should be selectable");
            anvil_ctx_destroy(ctx);
            continue;
        }
        for (size_t c = 0; c < sizeof(ccs) / sizeof(ccs[0]); c++) {
            anvil_type_t *i32 = anvil_type_i32(ctx);
            CHECK(anvil_type_func_cc(ctx, i32, &i32, 1, false, ccs[c]) == NULL, "another linkage refuses the OS linkage's conventions");
        }
        anvil_ctx_destroy(ctx);
    }
}

/* The values past the last linkage and convention are refused, and the last
 * ones accepted. */
static void test_linkage_ranges(const form_t *form)
{
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_cc_t effective;
    CHECK(anvil_ctx_set_abi(ctx, (anvil_abi_t)ANVIL_ABI_COUNT) == ANVIL_ERR_INVALID_ARG, "a linkage past the last should be refused");
    CHECK(anvil_ctx_get_abi(ctx) == ANVIL_ABI_MVS_OS, "a refused linkage should keep the one selected");
    CHECK(!anvil_cc_resolve(ctx, (anvil_cc_t)ANVIL_CC_COUNT, &effective), "a convention past the last should be refused");
    CHECK(anvil_cc_resolve(ctx, ANVIL_CC_MVS_OS_REF, &effective) && effective == ANVIL_CC_MVS_OS_REF, "the last convention should resolve");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    CHECK(anvil_type_func_cc(ctx, i32, &i32, 1, false, (anvil_cc_t)ANVIL_CC_COUNT) == NULL, "a function type should refuse a convention past the last");
    anvil_ctx_destroy(ctx);
}

/* A variadic call places the unnamed values as the named ones; va_arg reads
 * a word, a double and a 64-bit integer from their slots. */
static void test_variadic_values(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "variadic");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *variadic = anvil_type_func(ctx, f64, &i32, 1, true);
    anvil_func_t *reader = anvil_func_create(mod, "reader", variadic, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(reader));
    anvil_value_t *cursor = anvil_build_alloca(ctx, anvil_type_ptr(ctx, i8), "ap");
    anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), cursor);
    anvil_value_t *word = anvil_build_load(ctx, i32, anvil_build_va_arg(ctx, cursor, i32, "w.at"), "w");
    anvil_value_t *real = anvil_build_load(ctx, f64, anvil_build_va_arg(ctx, cursor, f64, "d.at"), "d");
    anvil_value_t *wide = anvil_build_load(ctx, i64, anvil_build_va_arg(ctx, cursor, i64, "l.at"), "l");
    anvil_value_t *sum = anvil_build_fadd(ctx, anvil_build_sitofp(ctx, word, f64, "wf"), real, "wd");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, sum, anvil_build_sitofp(ctx, wide, f64, "lf"), "all"));
    anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, f64, &f64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *args[] = {anvil_const_i32(ctx, 3), anvil_const_i32(ctx, 4), anvil_func_get_param(caller, 0), anvil_const_i64(ctx, INT64_C(0x100000002))};
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(reader), args, 4, "r", &result), "the variadic call should build");
    anvil_build_ret(ctx, result);
    char *text = codegen(form, ctx, mod, "variadic values");
    if (form->wide) {
        expect(form, text, ",168(,R13)\n         STG", "the double has the third slot");
        expect(form, text, ",176(,R13)", "the 64-bit integer the fourth");
    } else {
        expect(form, text, ",96(,R13)\n         ST", "the double follows the two words");
        expect(form, text, ",104(,R13)", "the 64-bit integer's high word follows the double");
        expect(form, text, ",108(,R13)", "its low word follows the high one");
    }
    expect(form, text, "LD    F", "va_arg reads the double from the list");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A frame past a displacement's reach, and a saved and restored extent: the
 * next available byte moves past the frame by a register's addition, and
 * the extent is that word. */
static void test_large_frame_and_extent(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "large");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *i8_ptr = anvil_type_ptr(ctx, i8);
    anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &i8_ptr, 1, false));
    anvil_func_t *big = anvil_func_create(mod, "big", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(big));
    anvil_value_t *buffer = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, 6000), "buffer");
    anvil_value_t *saved = anvil_build_stack_save(ctx, "saved");
    anvil_value_t *bytes = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(big, 0), "bytes");
    anvil_value_t *sink_args[] = {anvil_build_bitcast(ctx, buffer, i8_ptr, "b")};
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(sink), sink_args, 1, NULL, NULL), "the call should build");
    sink_args[0] = bytes;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(sink), sink_args, 1, NULL, NULL), "the call should build");
    CHECK(anvil_build_stack_restore(ctx, saved), "the restore should build");
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    char *text = codegen(form, ctx, mod, "a large frame and a saved extent");
    expect(form, text, form->wide ? "AGR   R15,R14" : "AR    R15,R14", "the frame's size is added from a register");
    CHECK(occurrences(text, form->wide ? ",136(,R13)" : ",76(,R13)") >= 6, "the extent is the next available byte");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A vector neither enters nor leaves through the list. */
static void test_no_vector_arguments(void)
{
    static const form_t z13 = {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "z/Architecture z13", true, true};
    const form_t *form = &z13;
    /* An argument, then a result; each defined, then called; in a value
     * list, then in an address list. */
    for (int side = 0; side < 8; side++) {
        bool result_side = side % 4 >= 2, call_side = side % 2 == 1;
        anvil_cc_t cc = side >= 4 ? ANVIL_CC_MVS_OS_REF : ANVIL_CC_DEFAULT;
        anvil_ctx_t *ctx = os_ctx(form);
        if (!ctx)
            return;
        anvil_module_t *mod = anvil_module_create(ctx, "vectors");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *v4 = anvil_type_vector(ctx, i32, 4);
        anvil_type_t *lanes_type = result_side ? anvil_type_func_cc(ctx, v4, &i32, 1, false, cc) : anvil_type_func_cc(ctx, i32, &v4, 1, false, cc);
        if (!call_side) {
            anvil_func_t *func = anvil_func_create(mod, "lanes", lanes_type, ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_value_t *param = anvil_func_get_param(func, 0);
            anvil_build_ret(ctx, result_side ? anvil_build_splat(ctx, param, v4, "v") : anvil_const_i32(ctx, 0));
        } else {
            anvil_func_t *callee = anvil_func_declare(mod, "lanes", lanes_type);
            anvil_func_t *func = anvil_func_create(mod, "caller", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_value_t *param = anvil_func_get_param(func, 0);
            anvil_value_t *arg = result_side ? param : anvil_build_splat(ctx, param, v4, "v");
            anvil_value_t *result = NULL;
            CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), &arg, 1, "r", &result), "the call should build");
            anvil_build_ret(ctx, result_side ? param : result);
        }
        const char *reason = result_side ? "returns no vector" : "no vector argument";
        char *text = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_ERR_CODEGEN && !text, "a vector argument or result is refused");
        const char *error = anvil_ctx_get_error(ctx);
        CHECK(error && strstr(error, reason), "the error says why");
        if (!error || !strstr(error, reason))
            fprintf(stderr, "%s %s side, %s: %s\n", result_side ? "result" : "argument", call_side ? "call" : "definition",
                    cc == ANVIL_CC_DEFAULT ? "values" : "addresses", error ? error : "(none)");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* A module of every list the lowering builds: values, a 64-bit integer, an
 * aggregate, and addresses. */
static anvil_module_t *sweep_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "sweep");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *fields[] = {i32, i32, i32};
    anvil_type_t *record = anvil_type_struct(ctx, "trio", fields, 3);
    anvil_type_t *record_ptr = anvil_type_ptr(ctx, record);
    anvil_type_t *params[] = {i32, i64, record_ptr};
    anvil_param_attr_t attrs[] = {ANVIL_PARAM_PLAIN, ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL};
    anvil_func_t *values = anvil_func_declare(mod, "values", anvil_type_func_attrs(ctx, i32, params, attrs, 3, false, ANVIL_CC_DEFAULT));
    anvil_func_t *refs = anvil_func_declare(mod, "refs", anvil_type_func_attrs(ctx, i32, params, attrs, 3, false, ANVIL_CC_MVS_OS_REF));
    anvil_func_t *fn = anvil_func_create(mod, "sweep", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *local = anvil_build_alloca(ctx, record, "local");
    anvil_value_t *args[] = {anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), local};
    anvil_value_t *first = NULL, *second = NULL;
    if (!anvil_build_call_checked(ctx, anvil_func_get_value(values), args, 3, "a", &first) ||
        !anvil_build_call_checked(ctx, anvil_func_get_value(refs), args, 3, "b", &second))
        return mod;
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
    return mod;
}

/* Definitions of every list kind: a value list with an aggregate by value
 * in three slots and one narrower than a slot, an aggregate result under an
 * address list, and a variadic value list. */
static anvil_module_t *definitions_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "defines");
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fields[] = {i32, i32, i32};
    anvil_type_t *record = anvil_type_struct(ctx, "trio", fields, 3);
    anvil_type_t *bytes[] = {i8, i8, i8};
    anvil_type_t *small = anvil_type_struct(ctx, "bytes3", bytes, 3);
    anvil_type_t *record_ptr = anvil_type_ptr(ctx, record), *small_ptr = anvil_type_ptr(ctx, small);
    anvil_value_t *last[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 2)};

    anvil_type_t *pick_params[] = {i32, record_ptr, small_ptr};
    anvil_param_attr_t pick_attrs[] = {ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL, ANVIL_PARAM_BYVAL};
    anvil_func_t *pick = anvil_func_create(mod, "pick", anvil_type_func_attrs(ctx, i32, pick_params, pick_attrs, 3, false, ANVIL_CC_DEFAULT),
                                           ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(pick));
    anvil_value_t *third = anvil_build_load(ctx, i32, anvil_build_gep(ctx, record, anvil_func_get_param(pick, 1), last, 2, "third.at"), "third");
    anvil_value_t *byte = anvil_build_load(ctx, i8, anvil_build_gep(ctx, small, anvil_func_get_param(pick, 2), last, 2, "byte.at"), "byte");
    anvil_value_t *wide = anvil_build_zext(ctx, byte, i32, "wide");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, anvil_func_get_param(pick, 0), third, "partial"), wide, "total"));

    anvil_type_t *i32_ptr = anvil_type_ptr(ctx, i32);
    anvil_type_t *fill_params[] = {record_ptr, i32_ptr};
    anvil_param_attr_t fill_attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_PLAIN};
    anvil_func_t *fill = anvil_func_create(mod, "fill", anvil_type_func_attrs(ctx, anvil_type_void(ctx), fill_params, fill_attrs, 2, false, ANVIL_CC_MVS_OS_REF),
                                           ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fill));
    anvil_value_t *source = anvil_build_load(ctx, i32, anvil_func_get_param(fill, 1), "source");
    anvil_build_store(ctx, source, anvil_build_gep(ctx, record, anvil_func_get_param(fill, 0), last, 2, "into"));
    anvil_build_ret_void(ctx);

    anvil_func_t *first = anvil_func_create(mod, "first", anvil_type_func(ctx, i32, &i32, 1, true), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(first));
    anvil_value_t *list = anvil_build_alloca(ctx, anvil_type_ptr(ctx, i8), "list");
    anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), list);
    anvil_value_t *value = anvil_build_load(ctx, i32, anvil_build_va_arg(ctx, list, i32, "value.at"), "value");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(first, 0), value, "sum"));
    return mod;
}

/* A value list's definitions: an aggregate by value addressed in place in
 * the list (one narrower than a slot at the slot's end); an aggregate
 * result under an address list taken from R0 and returned in R15. */
static void test_definitions(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = definitions_module(ctx);
    char *text = codegen(form, ctx, mod, "definitions of every list kind");
    const char *copy = form->wide ? "LGR   " : "LR    ";
    char needle[64];
    /* The record starts one slot in (its third word 8 bytes on); the
     * 3-byte aggregate follows it, at the end of its slot (its third byte 2
     * on). */
    expect(form, text, form->wide ? "LGHI  R4,8\n" : "LA    R4,4\n", "the record's address is one slot into the list");
    expect(form, text, "L     R4,8(R4,R2)", "the callee reads the record in place");
    expect(form, text, form->wide ? "LGHI  R5,29\n" : "LA    R5,17\n", "the narrow aggregate ends its slot");
    expect(form, text, form->wide ? "LLGC  R2,2(R5,R2)" : "IC    R1,2(R5,R2)", "the callee reads the aggregate in place");
    snprintf(needle, sizeof(needle), "%sR2,R0\n", copy);
    expect(form, text, needle, "the address list's callee takes the receiver from R0");
    snprintf(needle, sizeof(needle), "%sR15,R2\n", copy);
    expect(form, text, needle, "and returns it in R15");
    if (!form->wide)
        CHECK(occurrences(text, address_mask) == 1, "the address list's one entry is cleared");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A function with two blocks past its entry, so its code holds labels of
 * its own. */
static anvil_func_t *branching_function(anvil_ctx_t *ctx, anvil_module_t *mod, const char *name)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(mod, name, anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *yes = anvil_block_create(func, "yes"), *no = anvil_block_create(func, "no");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *param = anvil_func_get_param(func, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, param, anvil_const_i32(ctx, 0), "zero"), yes, no);
    anvil_set_insert_point(ctx, yes);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, no);
    anvil_build_ret(ctx, anvil_build_add(ctx, param, param, "twice"));
    return func;
}

/* Whether a label `text` places (a line "NAME     DS    0H") is placed in
 * `other` too. */
static bool labels_meet(const char *text, const char *other)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        char name[16], directive[8];
        if (line[0] == ' ' || sscanf(line, "%15s %7s", name, directive) != 2 || strcmp(directive, "DS") != 0)
            continue;
        char placed[24];
        snprintf(placed, sizeof(placed), "\n%-8s DS ", name);
        if (strstr(other, placed))
            return true;
    }
    return false;
}

/* Functions printed one at a time keep the labels they have in the
 * module's printing, apart from each other's. */
static void test_functions_printed_alone(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = anvil_module_create(ctx, "alone");
    anvil_func_t *first = branching_function(ctx, mod, "first");
    anvil_func_t *second = branching_function(ctx, mod, "second");
    char *texts[2] = {NULL, NULL};
    size_t lengths[2] = {0, 0};
    anvil_func_t *funcs[] = {first, second};
    for (int i = 0; i < 2; i++)
        CHECK(ctx->backend->ops->codegen_func(ctx->backend, funcs[i], &texts[i], &lengths[i]) == ANVIL_OK && texts[i], "a function prints alone");
    CHECK(texts[0] && texts[1] && !labels_meet(texts[0], texts[1]), "the two functions' labels stay apart");
    dump_on_failure(before, texts[0]);
    dump_on_failure(before, texts[1]);
    free(texts[0]);
    free(texts[1]);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Every allocation the lowering and printing make may fail: the failure is
 * reported with no text, and a later run prints what an unbroken one does. */
static void test_allocation_failures(const form_t *form, anvil_module_t *(*build)(anvil_ctx_t *ctx), const char *what)
{
    enum { SWEEP_LIMIT = 200000 };
    anvil_ctx_t *ctx = os_ctx(form);
    if (!ctx)
        return;
    anvil_module_t *mod = build(ctx);
    char *reference = codegen(form, ctx, mod, what);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    bool succeeded = false;
    for (size_t fail_after = 0; reference && !succeeded && fail_after < SWEEP_LIMIT; fail_after++) {
        ctx = os_ctx(form);
        if (!ctx)
            break;
        mod = build(ctx);
        char *text = NULL;
        size_t length = 0;
        anvil_test_fail_alloc_after(ctx, fail_after);
        anvil_error_t result = anvil_module_codegen(mod, &text, &length);
        anvil_test_disable_alloc_fail(ctx);
        if (result == ANVIL_OK) {
            succeeded = true;
            CHECK(text && strcmp(text, reference) == 0, "after the failures, the text is an unbroken run's");
        } else {
            CHECK(!text, "a failed allocation leaves no text");
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
    CHECK(succeeded, "the sweep reaches a run with no failure");
    free(reference);
}

/* The arena linkage stays the default: no frame is taken at the caller's
 * next available byte. */
static void test_default_is_arena(const form_t *form)
{
    int before = failures;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(form->arch, NULL);
    if (!ctx)
        return;
    CHECK(anvil_ctx_get_abi(ctx) == ANVIL_ABI_MVS, "the arena linkage is the default");
    anvil_module_t *mod = anvil_module_create(ctx, "arena");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *id = anvil_func_create(mod, "ident", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(id));
    anvil_value_t *buffer = anvil_build_alloca_dyn(ctx, i32, anvil_func_get_param(id, 0), "buffer");
    anvil_build_store(ctx, anvil_func_get_param(id, 0), buffer);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, buffer, "back"));
    char *text = codegen(form, ctx, mod, "the default linkage");
    reject(form, text, form->wide ? "LG    R15,136(,R13)" : "L     R15,76(,R13)", "the arena takes no frame at the next available byte");
    /* The arena's save area: its words (the 72-byte area's as doublewords
     * on z/Architecture) chained by the prologue and a dynamic allocation,
     * read back by the return. */
    if (form->wide) {
        expect(form, text, "STG   R11,8(,R2)\n         STG   R2,16(,R11)", "the prologue chains the next area");
        expect(form, text, "STG   R11,8(,R1)\n         STG   R1,16(,R11)", "a dynamic allocation chains the area past it");
        expect(form, text, "LG    R13,8(,R13)\n         LG    R14,24(,R13)\n         LMG   R0,R12,40(R13)", "the return reads the area back");
    } else {
        expect(form, text, "ST    R11,4(,R2)\n         ST    R2,8(,R11)", "the prologue chains the next area");
        expect(form, text, "ST    R11,4(,R1)\n         ST    R1,8(,R11)", "a dynamic allocation chains the area past it");
        expect(form, text, "L     R13,4(,R13)\n         L     R14,12(,R13)\n         LM    R0,R12,20(R13)", "the return reads the area back");
    }
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A call to __gtout and a global my_var, under `abi`: the module's text. */
static char *names_module(const form_t *form, anvil_abi_t abi)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(form->arch, NULL);
    if (!ctx)
        return NULL;
    CHECK(anvil_ctx_set_abi(ctx, abi) == ANVIL_OK, "the linkage should be selectable");
    CHECK(anvil_ctx_set_cpu(ctx, form->cpu) == ANVIL_OK, "the CPU model should be selectable");
    anvil_module_t *mod = anvil_module_create(ctx, "names");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_func_t *streams = anvil_func_declare(mod, "__gtout", anvil_type_func(ctx, pointer, NULL, 0, false));
    anvil_func_t *far = anvil_func_declare(mod, "long_named_function_x", anvil_type_func(ctx, i32, NULL, 0, false));
    anvil_value_t *variable = anvil_module_add_global(mod, "my_var", i32, ANVIL_LINK_EXTERNAL);
    anvil_func_t *user = anvil_func_create(mod, "user", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(user));
    anvil_value_t *stream = NULL, *count = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(streams), NULL, 0, "stream", &stream), "the call should build");
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(far), NULL, 0, "count", &count), "the call should build");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i32, stream, "first"), anvil_build_load(ctx, i32, variable, "value"), "sum");
    anvil_build_ret(ctx, anvil_build_add(ctx, sum, count, "total"));
    char *text = codegen(form, ctx, mod, abi == ANVIL_ABI_MVS_OS ? "the OS linkage's names" : "the arena's names");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return text;
}

/* The OS linkage spells external names as GCCMVS, PDPCLIB and Metal C
 * (NOLONGNAME) do on every form: '_' as '@' (__gtout is @@GTOUT, my_var
 * MY@VAR), a renamed name marked by '$'.  The arena keeps HLASM's spelling
 * ('_' kept, '@' marking a renamed name) where the assembler has '_'; under
 * Assembler XF (S/370), which has none, both spell as GCCMVS. */
static void test_external_names(const form_t *form)
{
    int before = failures;
    bool xf = form->arch == ANVIL_ARCH_S370;
    char *text = names_module(form, ANVIL_ABI_MVS_OS);
    expect(form, text, "EXTRN @@GTOUT", "the OS linkage spells __gtout as GCCMVS does");
    expect(form, text, "ENTRY MY@VAR", "the OS linkage spells my_var as GCCMVS does");
    expect(form, text, "\nMY@VAR   EQU   *", "the label defining my_var spells as its ENTRY");
    expect(form, text, form->wide ? ",MY@VAR\n" : "=A(MY@VAR)", "the reference to my_var spells as its label");
    expect(form, text, "EXTRN LON$1UIE", "the OS linkage marks a renamed name by '$'");
    if (!xf)
        expect(form, text, "LON$1UIE ALIAS C'long_named_function_x'", "the renamed name's ALIAS spells as its EXTRN");
    reject(form, text, "__GTOUT", "no reference keeps the underscores");
    reject(form, text, "MY_VAR", "no label keeps the underscore");
    dump_on_failure(before, text);
    free(text);
    before = failures;
    text = names_module(form, ANVIL_ABI_MVS);
    expect(form, text, xf ? "EXTRN @@GTOUT" : "EXTRN __GTOUT", "the arena keeps its spelling of __gtout");
    expect(form, text, xf ? "ENTRY MY@VAR" : "ENTRY MY_VAR", "the arena keeps its spelling of my_var");
    expect(form, text, xf ? "\nMY@VAR   EQU   *" : "\nMY_VAR   EQU   *", "the label defining my_var spells as its ENTRY");
    expect(form, text, xf ? "EXTRN LON$1UIE" : "EXTRN LON@1UIE", "the arena keeps its mark of a renamed name");
    dump_on_failure(before, text);
    free(text);
}

int main(int argc, char **argv)
{
    for (int a = 1; a < argc; a++)
        print = print || strcmp(argv[a], "--print") == 0;
    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
        const form_t *form = &forms[f];
        test_entry_and_return(form);
        test_value_call(form);
        test_reference_list(form);
        test_wide_and_floating(form);
        test_aggregates(form);
        test_variadic_and_dynamic(form);
        test_kept_fprs(form);
        test_narrow_values(form);
        test_reference_kinds(form);
        test_conventions_belong_to_the_linkage(form);
        test_linkage_ranges(form);
        test_variadic_values(form);
        test_large_frame_and_extent(form);
        test_definitions(form);
        test_functions_printed_alone(form);
        test_allocation_failures(form, sweep_module, "the sweep's module");
        test_allocation_failures(form, definitions_module, "the definitions' module");
        test_default_is_arena(form);
        test_external_names(form);
    }
    test_no_vector_arguments();
    if (failures) {
        fprintf(stderr, "mvs_os_linkage_regression: %d failure(s)\n", failures);
        return 1;
    }
    puts("mvs_os_linkage_regression: all checks passed");
    return 0;
}
