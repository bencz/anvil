/* Defects the csmith differential runner (tests/fuzz_csmith.py) found, each
 * built through the API in a module of its own on every target (i386 both
 * as its default, the pentium4, and as the i486), at -O0 to -O3:
 *   - an element address of a global whose own type is a pointer: the GEP's
 *     source type is the global's object type, as for loads and stores;
 *   - an 8-bit value sign-extended to 16 bits: x86-64 printed movsbl with a
 *     16-bit destination, which no assembler accepts;
 *   - a caller near the inliner's size limit with many calls whose copies
 *     fold away: each fixpoint iteration made room for a few more copies,
 *     and the pipeline failed to converge (-O2 and -O3);
 *   - a value with two views in its register, spilled alone to relieve a
 *     scratch shortage (i386 pentium4, -O1): the allocation verifier
 *     rejected the function;
 *   - orders of an exact truncation compared in the wide type of the other
 *     signedness: the verifier rejected the strength reduction (-O2);
 *   - a chain of slots each holding the address of the next: mem2reg
 *     promoted one link per pass manager iteration, and a chain longer than
 *     the iteration limit failed to converge (-O2 and -O3). */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/host.h"

static int failures;

static void fail(const char *target, const char *message, const char *text)
{
    fprintf(stderr, "[FAIL] %s: %s\n%s\n", target, message, text ? text : "");
    failures++;
}

/* i32 *gp; i32 **address(void) { return &gp; } i32 read(void) { return *gp; } */
static bool build_pointer_global(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_value_t *global = anvil_module_add_global(mod, "gp", pointer, ANVIL_LINK_INTERNAL);
    anvil_value_t *zero = anvil_const_i64(ctx, 0);

    anvil_func_t *address = anvil_func_create(mod, "address", anvil_type_func(ctx, anvil_type_ptr(ctx, pointer), NULL, 0, false),
                                              ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(address));
    anvil_value_t *slot = anvil_build_gep(ctx, pointer, global, &zero, 1, "slot");
    if (!slot)
        return false;
    anvil_build_ret(ctx, slot);

    anvil_func_t *read = anvil_func_create(mod, "read", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(read));
    slot = anvil_build_gep(ctx, pointer, global, &zero, 1, "slot");
    if (!slot)
        return false;
    anvil_value_t *target = anvil_build_load(ctx, pointer, slot, "target");
    return anvil_build_ret(ctx, anvil_build_load(ctx, i32, target, "value"));
}

/* i16 widen(i8 x) { return x; } i16 widen_load(i8 *p) { return *p; } */
static bool build_sign_extension(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i8 = anvil_type_i8(ctx);
    anvil_type_t *i16 = anvil_type_i16(ctx);
    anvil_type_t *byte_param[] = { i8 };
    anvil_type_t *pointer_param[] = { anvil_type_ptr(ctx, i8) };

    anvil_func_t *widen = anvil_func_create(mod, "widen", anvil_type_func(ctx, i16, byte_param, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(widen));
    anvil_build_ret(ctx, anvil_build_sext(ctx, anvil_func_get_param(widen, 0), i16, "wide"));

    anvil_func_t *widen_load = anvil_func_create(mod, "widen_load", anvil_type_func(ctx, i16, pointer_param, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(widen_load));
    anvil_value_t *byte = anvil_build_load(ctx, i8, anvil_func_get_param(widen_load, 0), "byte");
    return anvil_build_ret(ctx, anvil_build_sext(ctx, byte, i16, "wide"));
}

/* internal i32 fold(i32 a) { 40 adds of a }; i32 many(void) { sum of fold(k) for 400 constants k } */
enum { FOLD_ADDS = 40, FOLD_CALLS = 400 };

static bool build_folding_calls(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *param[] = { i32 };
    anvil_func_t *fold = anvil_func_create(mod, "fold", anvil_type_func(ctx, i32, param, 1, false), ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fold));
    anvil_value_t *a = anvil_func_get_param(fold, 0);
    anvil_value_t *total = a;
    for (int k = 0; k < FOLD_ADDS; k++)
        total = anvil_build_add(ctx, total, a, "t");
    anvil_build_ret(ctx, total);

    anvil_func_t *many = anvil_func_create(mod, "many", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(many));
    anvil_value_t *sum = anvil_const_i32(ctx, 0);
    for (int k = 0; k < FOLD_CALLS; k++) {
        anvil_value_t *argument = anvil_const_i32(ctx, k);
        anvil_value_t *result = NULL;
        if (!anvil_build_call_checked(ctx, anvil_func_get_value(fold), &argument, 1, "r", &result))
            return false;
        sum = anvil_build_add(ctx, sum, result, "sum");
    }
    return anvil_build_ret(ctx, sum);
}

/* MCC's -O1 IR of samples/mcc/tests/exec/csmith_view_spill_c99.c: p (0 on every path) has views,
 * its 16-bit and 8-bit truncations and the truncation of its unsigned copy, which share its register;
 * on i386 relieving a scratch shortage spilled p alone, leaving views defined apart in one register. */
static bool build_view_spill(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i8 = anvil_type_i8(ctx), *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *pair[] = { i16, i16 }, *word[] = { i32 }, *byte[] = { i8 }, *half[] = { i16 };
    anvil_value_t *sub = anvil_func_get_value(anvil_func_declare(mod, "sub16", anvil_type_func(ctx, i16, pair, 2, false)));
    anvil_value_t *shift = anvil_func_get_value(anvil_func_declare(mod, "shift32", anvil_type_func(ctx, i32, word, 1, false)));
    anvil_value_t *shift_byte = anvil_func_get_value(anvil_func_declare(mod, "shift8", anvil_type_func(ctx, i8, byte, 1, false)));
    anvil_value_t *add = anvil_func_get_value(anvil_func_declare(mod, "add16", anvil_type_func(ctx, i16, half, 1, false)));
    anvil_value_t *counter = anvil_module_add_global(mod, "counter", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *wide = anvil_module_add_global(mod, "wide", i64, ANVIL_LINK_EXTERNAL);

    anvil_func_t *func = anvil_func_create(mod, "views", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *outer = anvil_block_create(func, "outer"), *body = anvil_block_create(func, "body"), *latch = anvil_block_create(func, "latch");
    anvil_block_t *inner = anvil_block_create(func, "inner"), *inner_body = anvil_block_create(func, "inner.body");
    anvil_block_t *inner_latch = anvil_block_create(func, "inner.latch"), *inner_end = anvil_block_create(func, "inner.end");
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
    anvil_build_br(ctx, outer);

    anvil_set_insert_point(ctx, outer);
    anvil_value_t *carried = anvil_build_phi(ctx, i16, "carried");
    anvil_value_t *p = anvil_build_phi(ctx, i32, "p");
    anvil_build_br(ctx, body);

    anvil_set_insert_point(ctx, body);
    anvil_value_t *zero = anvil_const_i64(ctx, 0);
    anvil_value_t *address = anvil_build_gep(ctx, i32, counter, &zero, 1, "address");
    anvil_value_t *arguments[] = { anvil_build_trunc(ctx, p, i16, "low"), anvil_build_trunc(ctx, anvil_build_bitcast(ctx, p, anvil_type_u32(ctx), "u"), i16, "masked") };
    anvil_value_t *ignored = NULL;
    if (!address || !anvil_build_call_checked(ctx, sub, arguments, 2, "difference", &ignored))
        return false;
    anvil_build_br(ctx, inner);

    anvil_set_insert_point(ctx, latch);
    anvil_build_br(ctx, outer);

    anvil_set_insert_point(ctx, inner);
    anvil_value_t *target = anvil_build_phi(ctx, pointer, "target");
    anvil_value_t *value = anvil_build_phi(ctx, i16, "value");
    anvil_build_br_cond(ctx, anvil_const_i1(ctx, false), inner_body, inner_end);

    anvil_set_insert_point(ctx, inner_body);
    anvil_value_t *compare = anvil_build_cmp_ge(ctx, anvil_const_i64(ctx, 0), anvil_build_load(ctx, i64, wide, "wide.value"), "compare");
    anvil_value_t *flag = anvil_build_zext(ctx, compare, i32, "flag");
    anvil_value_t *narrow = anvil_build_trunc(ctx, p, i8, "narrow");
    if (!anvil_build_call_checked(ctx, shift, &flag, 1, "shifted", &ignored) || !anvil_build_call_checked(ctx, shift_byte, &narrow, 1, "byte", &ignored))
        return false;
    anvil_build_load(ctx, i32, target, "read");
    anvil_build_br(ctx, inner_latch);

    anvil_set_insert_point(ctx, inner_latch);
    anvil_value_t *next = NULL;
    if (!anvil_build_call_checked(ctx, add, &value, 1, "next", &next))
        return false;
    anvil_build_br(ctx, inner);

    anvil_set_insert_point(ctx, inner_end);
    anvil_build_br(ctx, latch);

    anvil_phi_add_incoming(carried, anvil_const_i16(ctx, -23679), entry);
    anvil_phi_add_incoming(carried, value, latch);
    anvil_phi_add_incoming(p, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(p, anvil_const_i32(ctx, 0), latch);
    anvil_phi_add_incoming(target, address, body);
    anvil_phi_add_incoming(target, slot, inner_latch);
    anvil_phi_add_incoming(value, carried, body);
    return anvil_phi_add_incoming(value, next, inner_latch);
}

/* i32 sign_of_remainder(u32 x, i8 y) { i8 r = trunc(x % 2); return (r < 0) + (r > y) + (r == -1); }:
 * the truncation of the remainder is exact, and the orders on the signed narrow value must stay
 * orders of a signed type (the wide remainder is unsigned); the equality may compare the wide one. */
static bool build_mixed_sign_compare(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = { u32, i8 };
    anvil_func_t *func = anvil_func_create(mod, "sign_of_remainder", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *remainder = anvil_build_umod(ctx, anvil_func_get_param(func, 0), anvil_const_u32(ctx, 2), "remainder");
    anvil_value_t *narrow = anvil_build_trunc(ctx, remainder, i8, "narrow");
    anvil_value_t *negative = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, narrow, anvil_const_i8(ctx, 0), "negative"), i32, "n");
    anvil_value_t *above = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, narrow, anvil_func_get_param(func, 1), "above"), i32, "a");
    anvil_value_t *minus_one = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, narrow, anvil_const_i8(ctx, -1), "minus_one"), i32, "m");
    return anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, negative, above, "sum"), minus_one, "total"));
}

#define CHAIN_LINKS 14

/* i32 chain(i32 v) { i32 s0 = v; i32 *s1 = &s0; i32 **s2 = &s1; ...; return *...*s14; }:
 * one mem2reg run promotes the whole chain (a second finds nothing left). */
static bool build_pointer_chain(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *types[CHAIN_LINKS + 1];
    anvil_value_t *slots[CHAIN_LINKS + 1];
    anvil_func_t *func = anvil_func_create(mod, "chain", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    types[0] = i32;
    for (size_t link = 0; link <= CHAIN_LINKS; link++) {
        if (link)
            types[link] = anvil_type_ptr(ctx, types[link - 1]);
        slots[link] = anvil_build_alloca(ctx, types[link], "slot");
    }
    anvil_build_store(ctx, anvil_func_get_param(func, 0), slots[0]);
    for (size_t link = 1; link <= CHAIN_LINKS; link++)
        anvil_build_store(ctx, slots[link - 1], slots[link]);
    anvil_value_t *value = slots[CHAIN_LINKS];
    for (size_t link = CHAIN_LINKS + 1; link-- > 0;)
        value = anvil_build_load(ctx, types[link], value, "link");
    if (!anvil_build_ret(ctx, value))
        return false;
    return anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_UNCHANGED;
}

int main(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        const char *triple; /* NULL: no assembler here (HLASM) */
        const char *cpu;    /* NULL: the architecture's default */
    } targets[] = {
        { ANVIL_ARCH_X86_64, "x86-64", "x86_64-linux-gnu", NULL },
        { ANVIL_ARCH_X86, "i386", "i386-linux-gnu", NULL },
        { ANVIL_ARCH_X86, "i386 i486", "i386-linux-gnu", "i486" },
        { ANVIL_ARCH_ARM64, "ARM64", "aarch64-linux-gnu", NULL },
        { ANVIL_ARCH_PPC32, "PPC32", "powerpc-linux-gnu", NULL },
        { ANVIL_ARCH_PPC64, "PPC64", "powerpc64-linux-gnu", NULL },
        { ANVIL_ARCH_PPC64LE, "PPC64LE", "powerpc64le-linux-gnu", NULL },
        { ANVIL_ARCH_S370, "S/370", NULL, NULL },
        { ANVIL_ARCH_S370_XA, "S/370-XA", NULL, NULL },
        { ANVIL_ARCH_S390, "S/390", NULL, NULL },
        { ANVIL_ARCH_ZARCH, "z/Architecture", NULL, NULL },
    };
    static const struct {
        const char *name;
        bool (*build)(anvil_ctx_t *ctx, anvil_module_t *mod);
    } cases[] = {
        { "GEP over a pointer-typed global", build_pointer_global },
        { "8-bit to 16-bit sign extension", build_sign_extension },
        { "calls folding away near the inliner's limit", build_folding_calls },
        { "two views of a value spilled for scratch registers", build_view_spill },
        { "orders of an exact truncation into the other signedness", build_mixed_sign_compare },
        { "a chain of slots holding each other's addresses", build_pointer_chain },
    };
    static const anvil_opt_level_t levels[] = { ANVIL_OPT_NONE, ANVIL_OPT_BASIC, ANVIL_OPT_STANDARD, ANVIL_OPT_AGGRESSIVE };
    bool unassembled[sizeof(targets) / sizeof(targets[0])] = { false };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
                if (!ctx || anvil_ctx_set_opt_level(ctx, levels[l]) != ANVIL_OK ||
                    (targets[t].cpu && anvil_ctx_set_cpu_by_name(ctx, targets[t].cpu) != ANVIL_OK)) {
                    fail(targets[t].name, "target unavailable", NULL);
                    anvil_ctx_destroy(ctx);
                    continue;
                }
                anvil_module_t *mod = anvil_module_create(ctx, "csmith");
                char *text = NULL;
                size_t length = 0;
                if (!mod || !cases[c].build(ctx, mod))
                    fail(targets[t].name, cases[c].name, anvil_ctx_get_error(ctx));
                else if (anvil_module_codegen(mod, &text, &length) != ANVIL_OK || !text)
                    fail(targets[t].name, cases[c].name, anvil_ctx_get_error(ctx));
                else if (targets[t].triple) {
                    int assembled = anvil_test_host.cross_assemble(text, targets[t].triple);
                    if (assembled > 0)
                        fail(targets[t].name, cases[c].name, text);
                    unassembled[t] |= assembled < 0;
                }
                free(text);
                anvil_module_destroy(mod);
                anvil_ctx_destroy(ctx);
            }
        }
    }
    if (failures) {
        fprintf(stderr, "%d csmith regression check(s) failed\n", failures);
        return 1;
    }
    printf("csmith regression checks passed (x86-64, i386 default and i486, ARM64, PPC32, PPC64, PPC64LE, S/370, S/370-XA, S/390, z/Architecture)\n");
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++)
        if (unassembled[t])
            printf("csmith regression: %s compiled but not assembled (no %s assembler here)\n", targets[t].name, targets[t].triple);
    return 0;
}
