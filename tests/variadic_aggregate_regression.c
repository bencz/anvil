/* Aggregates as unnamed (variadic) arguments: the call-site attribute API,
 * its verification, and every target's va_arg of an aggregate; the
 * variadic prologue of every ABI with a register save area. */
#include <anvil/anvil.h>
#include <anvil/anvil_debug.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef struct { anvil_arch_t arch; anvil_abi_t abi; } target_t;

/* long sink(int n, ...): reads one struct { long long a, b; } with va_arg;
 * caller(): sink(1, pair) with the pair BYVAL at the call site. */
static void test_target(const target_t *t)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    CHECK(ctx && anvil_ctx_set_target(ctx, t->arch) == ANVIL_OK && anvil_ctx_set_abi(ctx, t->abi) == ANVIL_OK, "target should be selectable");
    anvil_module_t *mod = anvil_module_create(ctx, "variadic_aggregates");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *fields[] = { i64, i64 };
    anvil_type_t *pair = anvil_type_struct(ctx, "pair", fields, 2);
    anvil_type_t *named[] = { i32 };
    anvil_type_t *sink_type = anvil_type_func(ctx, i64, named, 1, true);

    anvil_func_t *sink = anvil_func_create(mod, "sink", sink_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(sink));
    anvil_type_t *cursor = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_value_t *storage = anvil_build_alloca(ctx, cursor, "ap");
    anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), storage);
    anvil_value_t *slot = anvil_build_va_arg(ctx, storage, pair, "pair.slot");
    CHECK(slot != NULL, "va_arg of an aggregate should build on every target");
    if (slot) {
        anvil_value_t *second = anvil_build_struct_gep(ctx, pair, slot, 1, "second");
        anvil_build_ret(ctx, anvil_build_load(ctx, i64, second, "b"));
    }

    anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *object = anvil_build_alloca(ctx, pair, "object");
    anvil_value_t *args[] = { anvil_const_i32(ctx, 1), object };
    anvil_param_attr_t attrs[] = { ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL };
    anvil_value_t *result = NULL;
    CHECK(anvil_build_call_attrs(ctx, anvil_func_get_value(sink), args, attrs, 2, "r", &result) && anvil_build_ret(ctx, result),
          "an unnamed aggregate should pass BYVAL");

    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "variadic aggregates should generate code");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    unsigned integers, floats;  /* named i64 and f64 parameters */
    unsigned starts;            /* va_start (each read once) */
    const char *present[4];
    const char *absent[3];
    const char *each;           /* printed once for each va_start */
} prologue_case_t;

static size_t occurrences(const char *text, const char *pattern)
{
    size_t count = 0;
    for (const char *at = strstr(text, pattern); at; at = strstr(at + 1, pattern))
        count++;
    return count;
}

/* double prologue(named i64s, named f64s, ...): one va_start per cursor,
 * the sum of one double va_arg from each. The prologue homes only the
 * registers past the named arguments, for every va_start with a save area
 * of its own, and guards the FPR saves by the caller's hint where the ABI
 * has one; va_start stores adjacent counters in one store where the ABI's
 * layout allows. */
static void test_variadic_prologue(const prologue_case_t *c)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    CHECK(ctx && anvil_ctx_set_target(ctx, c->arch) == ANVIL_OK && anvil_ctx_set_abi(ctx, c->abi) == ANVIL_OK, "target should be selectable");
    anvil_module_t *mod = anvil_module_create(ctx, "variadic_prologue");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *named[16];
    unsigned count = 0;
    while (count < c->integers)
        named[count++] = anvil_type_i64(ctx);
    while (count < c->integers + c->floats)
        named[count++] = f64;
    anvil_func_t *fn = anvil_func_create(mod, "prologue", anvil_type_func(ctx, f64, named, count, true), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *sum = anvil_const_f64(ctx, 0.0);
    for (unsigned start = 0; start < c->starts; start++) {
        anvil_value_t *storage = anvil_build_alloca(ctx, anvil_type_ptr(ctx, anvil_type_i8(ctx)), "ap");
        anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), storage);
        anvil_value_t *slot = anvil_build_va_arg(ctx, storage, f64, "slot");
        CHECK(slot != NULL, "va_arg of a double should build");
        if (slot)
            sum = anvil_build_fadd(ctx, sum, anvil_build_load(ctx, f64, slot, "value"), "sum");
    }
    CHECK(anvil_build_ret(ctx, sum), "the sum should return");

    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "a variadic callee should generate code");
    if (text && c->each && occurrences(text, c->each) != c->starts) {
        fprintf(stderr, "[FAIL] variadic prologue prints '%s' %zu times for %u va_start:\n%s\n", c->each, occurrences(text, c->each), c->starts, text);
        failures++;
    }
    for (size_t i = 0; text && i < sizeof(c->present) / sizeof(c->present[0]) && c->present[i]; i++) {
        if (!strstr(text, c->present[i])) {
            fprintf(stderr, "[FAIL] variadic prologue lacks '%s':\n%s\n", c->present[i], text);
            failures++;
        }
    }
    for (size_t i = 0; text && i < sizeof(c->absent) / sizeof(c->absent[0]) && c->absent[i]; i++) {
        if (strstr(text, c->absent[i])) {
            fprintf(stderr, "[FAIL] variadic prologue has '%s':\n%s\n", c->absent[i], text);
            failures++;
        }
    }
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A va_list that counts the registers each class took (PowerPC 32, s390x):
 * va_arg of an int, a long long and a double reads a register slot while
 * the class has one, else the overflow area.  A long long takes a register
 * pair at an even count on PowerPC 32 only (a doubleword register on
 * s390x); an 8-byte value aligns the overflow pointer on PowerPC 32.  The
 * count computes in its field's type (`count_type`: PowerPC 32's byte),
 * never truncated back for its store, which the next va_arg would extend
 * again. */
static void test_save_area_va_arg(anvil_arch_t arch, bool pairs, const char *count_type, const char *what)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    CHECK(ctx && anvil_ctx_set_target(ctx, arch) == ANVIL_OK && anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) == ANVIL_OK, what);
    anvil_module_t *mod = anvil_module_create(ctx, "save_area_va_arg");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *f64 = anvil_type_f64(ctx);
    anvil_func_t *fn = anvil_func_create(mod, "sum", anvil_type_func(ctx, i64, &i32, 1, true), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *ap = anvil_build_alloca(ctx, anvil_type_ptr(ctx, anvil_type_i8(ctx)), "ap");
    anvil_build_store(ctx, anvil_build_va_start(ctx, "start"), ap);
    anvil_value_t *a = anvil_build_va_arg(ctx, ap, i32, "a"), *b = anvil_build_va_arg(ctx, ap, i64, "b"), *c = anvil_build_va_arg(ctx, ap, f64, "c");
    CHECK(a && b && c, what);
    if (a && b && c) {
        anvil_value_t *sum = anvil_build_add(ctx, anvil_build_sext(ctx, anvil_build_load(ctx, i32, a, "av"), i64, "aw"),
                                             anvil_build_load(ctx, i64, b, "bv"), "ab");
        anvil_build_ret(ctx, anvil_build_add(ctx, sum, anvil_build_fptosi(ctx, anvil_build_load(ctx, f64, c, "cv"), i64, "cw"), "abc"));
        char *dump = NULL;
        size_t length = 0;
        FILE *out = open_memstream(&dump, &length);
        if (out) {
            anvil_dump_func(out, fn);
            fclose(out);
        }
        CHECK(dump && strstr(dump, "va.register.available") && strstr(dump, "va.overflow.selected") && strstr(dump, "va.count.selected"),
              "va_arg chooses between a register slot and the overflow area and updates the count");
        CHECK(dump && (strstr(dump, "va.count.even") != NULL) == pairs, "only a register pair rounds the count to even");
        CHECK(dump && (strstr(dump, "va.overflow.aligned") != NULL) == pairs, "only PowerPC 32 aligns the overflow area for 8 bytes");
        char selected[64];
        snprintf(selected, sizeof(selected), "va.count.selected = select %s ", count_type);
        CHECK(dump && strstr(dump, selected) && !strstr(dump, " = trunc "), "the register count computes in its own type");
        free(dump);
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "the save-area va_arg should generate code");
        free(text);
    }
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_call_site_rules(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    anvil_ctx_set_target(ctx, ANVIL_ARCH_X86_64);
    anvil_module_t *mod = anvil_module_create(ctx, "call_site_rules");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *named[] = { i32 };
    anvil_func_t *callee = anvil_func_declare(mod, "callee", anvil_type_func(ctx, i32, named, 1, true));
    anvil_func_t *fn = anvil_func_create(mod, "rules", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *one = anvil_const_i32(ctx, 1), *result = NULL;

    anvil_value_t *scalar_args[] = { one, one };
    anvil_param_attr_t byval_scalar[] = { ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL };
    CHECK(!anvil_build_call_attrs(ctx, anvil_func_get_value(callee), scalar_args, byval_scalar, 2, "bad", &result),
          "BYVAL needs a pointer to an aggregate");
    anvil_param_attr_t contradict[] = { ANVIL_PARAM_BYVAL, ANVIL_PARAM_PLAIN };
    CHECK(!anvil_build_call_attrs(ctx, anvil_func_get_value(callee), scalar_args, contradict, 2, "bad", &result),
          "a declared parameter keeps its type's attribute");
    anvil_param_attr_t sret[] = { ANVIL_PARAM_PLAIN, ANVIL_PARAM_SRET };
    CHECK(!anvil_build_call_attrs(ctx, anvil_func_get_value(callee), scalar_args, sret, 2, "bad", &result),
          "an unnamed argument cannot be SRET");
    CHECK(anvil_build_call_attrs(ctx, anvil_func_get_value(callee), scalar_args, NULL, 2, "plain", &result) && anvil_build_ret(ctx, result),
          "no attributes is a plain call");
    char error[256] = { 0 };
    CHECK(anvil_module_verify(mod, error, sizeof(error)), "rejected builds leave a verifiable module");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    static const target_t targets[] = {
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV }, { ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64 }, { ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN },
        { ANVIL_ARCH_X86, ANVIL_ABI_SYSV }, { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV }, { ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV }, { ANVIL_ARCH_PPC64, ANVIL_ABI_SYSV }, { ANVIL_ARCH_PPC64LE, ANVIL_ABI_SYSV },
        { ANVIL_ARCH_S370, ANVIL_ABI_MVS }, { ANVIL_ARCH_S390, ANVIL_ABI_MVS }, { ANVIL_ARCH_ZARCH, ANVIL_ABI_MVS },
        { ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV },
        { ANVIL_ARCH_M68K, ANVIL_ABI_SYSV },
    };
    /* One i64 and one f64 named: gp_offset 8 and fp_offset 64 (SysV),
     * gr_offs -56 and vr_offs -112 (AAPCS64), counters 2 and 1 (PowerPC
     * 32-bit, the i64 a register pair). With every register named, no
     * guard and no save. */
    static const prologue_case_t prologues[] = {
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, 1, 1, 1, { "movups %xmm1, ", "movq %rsi, ", "movl $8, ", "movl $64, " }, { "movups %xmm0, ", "movq %rdi, " },
          "\ttestb %al, %al\n\tje " },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, 1, 1, 2, { "movups %xmm7, " }, { "movq %rdi, " }, "\ttestb %al, %al\n\tje " },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, 6, 8, 1, { "movl $48, ", "movl $176, " }, { "testb %al", "movups %xmm", "movq %r9, " }, NULL },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, 1, 1, 1, { "movups %xmm7, ", "movq %r9, " }, { "movups %xmm0, " }, "\ttestb %al, %al\n\tje " },
        { ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, 1, 1, 1, { "movq %r8, ", "movq %r9, " }, { "movq %rcx, ", "movq %rdx, " }, NULL },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, 1, 1, 1, { "stp x1, x2, [x16, #40]", "stp q1, q2, [x16, #112]", "str q7, [x16, #208]" }, { "q0, [", "x0, [x16" },
          "\tstr x16, [x17, #24]\n" },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, 1, 1, 2, { "str x7, [x16, #88]" }, { NULL }, "\tstp q1, q2, [x16, #112]\n" },
        { ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, 8, 8, 1, { NULL }, { "[x16, #", "stp q", "str q" }, NULL },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV, 1, 1, 1, { "stfd %f2, ", "stw %r5, ", ", 513\n" }, { "stfd %f1, " }, "\tbne 1, .Lprologue_va_" },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV, 1, 1, 2, { "stfd %f8, " }, { NULL }, "\tbne 1, .Lprologue_va_" },
        { ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV, 0, 8, 1, { "stw %r3, " }, { "bne 1,", "stfd %f8, " }, NULL },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_SYSV, 1, 1, 1, { "std %r5, ", "std %r10, " }, { "std %r3, ", "std %r4, " }, NULL },
        { ANVIL_ARCH_PPC64, ANVIL_ABI_SYSV, 1, 1, 2, { "std %r10, " }, { NULL }, NULL },
    };
    test_call_site_rules();
    test_save_area_va_arg(ANVIL_ARCH_PPC32, true, "u8", "PowerPC 32 SysV should be selectable");
    test_save_area_va_arg(ANVIL_ARCH_ZARCH, false, "i64", "Linux s390x should be selectable");
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++)
        test_target(&targets[i]);
    for (size_t i = 0; i < sizeof(prologues) / sizeof(prologues[0]); i++)
        test_variadic_prologue(&prologues[i]);
    if (failures) {
        fprintf(stderr, "%d variadic aggregate check(s) failed\n", failures);
        return 1;
    }
    printf("variadic aggregate regression tests passed\n");
    return 0;
}
