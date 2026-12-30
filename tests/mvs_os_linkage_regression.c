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
    if (form->fpr_saved) {
        expect(form, text, "STD   F", "a kept register is saved in the frame");
        expect(form, text, "LD    F", "and restored before the return");
    }
    expect(form, text, "BR    R14", "the function returns");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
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
    anvil_build_ret(ctx, anvil_func_get_param(id, 0));
    char *text = codegen(form, ctx, mod, "the default linkage");
    reject(form, text, form->wide ? "LG    R15,136(,R13)" : "L     R15,76(,R13)", "the arena takes no frame at the next available byte");
    dump_on_failure(before, text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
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
        test_default_is_arena(form);
    }
    if (failures) {
        fprintf(stderr, "mvs_os_linkage_regression: %d failure(s)\n", failures);
        return 1;
    }
    puts("mvs_os_linkage_regression: all checks passed");
    return 0;
}
