/* Generates functions that pass and return structs and unions by value
 * (BYVAL / SRET parameters), and narrow integers, for one target;
 * tests/aggregate_abi_shim.c, compiled by the platform C compiler, calls
 * them and is called by them.  Integers are pointer-sized, besides the
 * narrow ones, so the same harness serves every target. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include "target_name.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char *message, anvil_ctx_t *ctx)
{
    fprintf(stderr, "aggregate ABI generator: %s%s%s\n", message,
            ctx ? ": " : "", ctx ? anvil_ctx_get_error(ctx) : "");
    return 1;
}

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    anvil_type_t *word;     /* pointer-sized integer (C long) */
    anvil_type_t *f32, *f64;
} gen_t;

static anvil_value_t *word_const(gen_t *g, long value)
{
    return anvil_type_size(g->word) == 4 ? anvil_const_i32(g->ctx, (int32_t)value)
                                         : anvil_const_i64(g->ctx, value);
}

/* An int as a C long: itself where long is 32 bits. */
static anvil_value_t *int_word(gen_t *g, anvil_value_t *value)
{
    return anvil_type_size(g->word) == 4 ? value : anvil_build_sext(g->ctx, value, g->word, "word");
}

static anvil_type_t *record(gen_t *g, const char *name, anvil_type_t **fields,
                            size_t count, bool is_union)
{
    anvil_type_t *type = anvil_type_named_struct(g->ctx, name);
    bool ok = type && (is_union ? anvil_type_union_set_body(type, fields, count)
                                : anvil_type_struct_set_body(type, fields, count, false));
    return ok ? type : NULL;
}

static anvil_func_t *function(gen_t *g, const char *name, anvil_type_t *ret,
                              anvil_type_t **params, const anvil_param_attr_t *attrs,
                              size_t count, bool define)
{
    anvil_type_t *type = anvil_type_func_attrs(g->ctx, ret, params, attrs, count,
                                               false, ANVIL_CC_DEFAULT);
    anvil_func_t *func = !type ? NULL : define
        ? anvil_func_create(g->mod, name, type, ANVIL_LINK_EXTERNAL)
        : anvil_func_declare(g->mod, name, type);
    if (func && define)
        anvil_set_insert_point(g->ctx, anvil_func_get_entry(func));
    return func;
}

/* An integer converted to `type` as C converts it: extended by its own
 * signedness, truncated, or kept. */
static anvil_value_t *convert(gen_t *g, anvil_value_t *value, anvil_type_t *from, anvil_type_t *type)
{
    size_t from_size = anvil_type_size(from), size = anvil_type_size(type);
    if (from_size < size)
        return anvil_type_is_signed(from) ? anvil_build_sext(g->ctx, value, type, "wide") : anvil_build_zext(g->ctx, value, type, "wide");
    if (from_size > size)
        return anvil_build_trunc(g->ctx, value, type, "narrow");
    return from == type ? value : anvil_build_bitcast(g->ctx, value, type, "same");
}

static anvil_value_t *field(gen_t *g, anvil_type_t *rec, anvil_value_t *ptr,
                            unsigned index, anvil_type_t *type)
{
    anvil_value_t *address = anvil_build_struct_gep(g->ctx, rec, ptr, index, "field");
    return address ? anvil_build_load(g->ctx, type, address, "value") : NULL;
}

/* The floating member of `rec`, a union of one or a record of such a
 * union (`inner`). */
static anvil_value_t *member(gen_t *g, anvil_type_t *rec, anvil_type_t *inner, anvil_value_t *ptr)
{
    anvil_value_t *address = anvil_build_struct_gep(g->ctx, rec, ptr, 0, "member");
    return address && !anvil_type_is_union(rec) ? anvil_build_struct_gep(g->ctx, inner, address, 0, "inner") : address;
}

static bool set_field(gen_t *g, anvil_type_t *rec, anvil_value_t *ptr,
                      unsigned index, anvil_value_t *value)
{
    anvil_value_t *address = anvil_build_struct_gep(g->ctx, rec, ptr, index, "field");
    return address && anvil_build_store(g->ctx, value, address);
}

int main(int argc, char **argv)
{
    bool optimize = argc == 4 && strcmp(argv[3], "-O2") == 0;
    if (argc != 3 && !optimize) return fail("usage: aggregate_abi_codegen <target> <out.s> [-O2]", NULL);
    /* The CPU model each name selects (NULL: the default), or the one named after it and '-' (m68k-5206); i386 tests
     * the SSE2 unit whatever the default model. */
    static const struct { const char *name; anvil_arch_t arch; anvil_abi_t abi; const char *cpu; } targets[] = {
        { "x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, NULL }, { "i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "pentium4" },
        { "aarch64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, NULL }, { "ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, NULL },
        { "ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, NULL }, { "ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, NULL },
        { "s390x", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, NULL }, { "m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, NULL }
    };
    size_t chosen = sizeof(targets) / sizeof(targets[0]);
    const char *cpu_name = NULL;
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        const char *named;
        if (target_name_matches(argv[1], targets[i].name, &named)) {
            chosen = i;
            cpu_name = named ? named : targets[i].cpu;
        }
    }
    if (chosen == sizeof(targets) / sizeof(targets[0])) return fail("unknown target", NULL);
    anvil_arch_t arch = targets[chosen].arch;

    gen_t g = { anvil_ctx_create_for_target(arch, NULL), NULL, NULL, NULL, NULL };
    if (!g.ctx) return fail("cannot create context", NULL);
    if (targets[chosen].abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(g.ctx, targets[chosen].abi) != ANVIL_OK)
        return fail("cannot select the ABI", g.ctx);
    anvil_cpu_model_t cpu;
    if (cpu_name && (!anvil_cpu_model_lookup(arch, cpu_name, &cpu) || anvil_ctx_set_cpu(g.ctx, cpu) != ANVIL_OK))
        return fail("cannot select the CPU model", g.ctx);
    if (!anvil_ctx_supports_param_attr(g.ctx, ANVIL_PARAM_BYVAL) ||
        !anvil_ctx_supports_param_attr(g.ctx, ANVIL_PARAM_SRET)) {
        printf("aggregate ABI: target %s does not lower BYVAL/SRET yet\n", argv[1]);
        return 2;
    }
    g.mod = anvil_module_create(g.ctx, "aggregate_abi");
    const anvil_arch_info_t *info = anvil_ctx_get_arch_info(g.ctx);
    g.word = info && info->ptr_size == 4 ? anvil_type_i32(g.ctx) : anvil_type_i64(g.ctx);
    g.f32 = anvil_type_f32(g.ctx);
    g.f64 = anvil_type_f64(g.ctx);
    anvil_type_t *i8 = anvil_type_i8(g.ctx);

    /* struct pair { long a; double b; }  struct small { char a, b, c; }
     * struct big { long a, b, c; }        struct hfa { float x, y, z; }
     * (small holds signed chars: plain char is unsigned on some targets)
     * union num { float f[2]; double d; } */
    anvil_type_t *pair_f[] = { g.word, g.f64 };
    anvil_type_t *small_f[] = { i8, i8, i8 };
    anvil_type_t *big_f[] = { g.word, g.word, g.word };
    anvil_type_t *hfa_f[] = { g.f32, g.f32, g.f32 };
    anvil_type_t *num_f[] = { anvil_type_array(g.ctx, g.f32, 2), g.f64 };
    anvil_type_t *pair = record(&g, "pair", pair_f, 2, false);
    anvil_type_t *small = record(&g, "small", small_f, 3, false);
    anvil_type_t *big = record(&g, "big", big_f, 3, false);
    anvil_type_t *hfa = record(&g, "hfa", hfa_f, 3, false);
    anvil_type_t *num = record(&g, "num", num_f, 2, true);
    if (!pair || !small || !big || !hfa || !num) return fail("cannot build records", g.ctx);
    anvil_type_t *pair_p = anvil_type_ptr(g.ctx, pair), *small_p = anvil_type_ptr(g.ctx, small);
    anvil_type_t *big_p = anvil_type_ptr(g.ctx, big), *hfa_p = anvil_type_ptr(g.ctx, hfa);
    anvil_type_t *num_p = anvil_type_ptr(g.ctx, num);
    anvil_type_t *void_t = anvil_type_void(g.ctx);
    const anvil_param_attr_t BV = ANVIL_PARAM_BYVAL, SR = ANVIL_PARAM_SRET, PL = ANVIL_PARAM_PLAIN;

    /* double anvil_sum_pair(struct pair p) { return p.a + p.b; } */
    {
        anvil_type_t *ps[] = { pair_p }; anvil_param_attr_t as[] = { BV };
        anvil_func_t *f = function(&g, "anvil_sum_pair", g.f64, ps, as, 1, true);
        anvil_value_t *p = f ? anvil_func_get_param(f, 0) : NULL;
        anvil_value_t *a = p ? field(&g, pair, p, 0, g.word) : NULL;
        anvil_value_t *b = p ? field(&g, pair, p, 1, g.f64) : NULL;
        if (!a || !b || !anvil_build_ret(g.ctx, anvil_build_fadd(g.ctx,
                anvil_build_sitofp(g.ctx, a, g.f64, "af"), b, "sum")))
            return fail("anvil_sum_pair", g.ctx);
    }
    /* struct pair anvil_make_pair(long seed) { return (struct pair){seed, seed * 0.5}; } */
    {
        anvil_type_t *ps[] = { pair_p, g.word }; anvil_param_attr_t as[] = { SR, PL };
        anvil_func_t *f = function(&g, "anvil_make_pair", void_t, ps, as, 2, true);
        anvil_value_t *r = f ? anvil_func_get_param(f, 0) : NULL;
        anvil_value_t *seed = f ? anvil_func_get_param(f, 1) : NULL;
        anvil_value_t *half = seed ? anvil_build_fmul(g.ctx, anvil_build_sitofp(g.ctx, seed, g.f64, "sf"),
                                                      anvil_const_f64(g.ctx, 0.5), "half") : NULL;
        if (!half || !set_field(&g, pair, r, 0, seed) || !set_field(&g, pair, r, 1, half) ||
            !anvil_build_ret_void(g.ctx))
            return fail("anvil_make_pair", g.ctx);
    }
    /* long anvil_press_small(long, long, long, long, long, struct small s, long t)
     * { return x1 + 2*x5 + s.a*100 + s.b*1000 + s.c*10000 + 7*t; } */
    {
        anvil_type_t *ps[] = { g.word, g.word, g.word, g.word, g.word, small_p, g.word };
        anvil_param_attr_t as[] = { PL, PL, PL, PL, PL, BV, PL };
        anvil_func_t *f = function(&g, "anvil_press_small", g.word, ps, as, 7, true);
        if (!f) return fail("anvil_press_small", g.ctx);
        anvil_value_t *s = anvil_func_get_param(f, 5);
        anvil_value_t *acc = anvil_build_add(g.ctx, anvil_func_get_param(f, 0),
            anvil_build_mul(g.ctx, anvil_func_get_param(f, 4), word_const(&g, 2), "x5"), "acc");
        static const long weights[] = { 100, 1000, 10000 };
        for (unsigned i = 0; i < 3; i++) {
            anvil_value_t *byte = field(&g, small, s, i, i8);
            anvil_value_t *wide = anvil_build_sext(g.ctx, byte, g.word, "wide");
            acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx, wide,
                    word_const(&g, weights[i]), "w"), "acc");
        }
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx, anvil_func_get_param(f, 6),
                word_const(&g, 7), "t"), "acc");
        if (!anvil_build_ret(g.ctx, acc)) return fail("anvil_press_small", g.ctx);
    }
    /* long c_sum_big(struct big b);  struct big c_make_big(long seed);
     * long anvil_big_roundtrip(struct big b, long seed)
     * { return c_sum_big(b) * 3 + c_sum_big(c_make_big(seed)); } */
    {
        anvil_type_t *sum_ps[] = { big_p }; anvil_param_attr_t sum_as[] = { BV };
        anvil_func_t *c_sum = function(&g, "c_sum_big", g.word, sum_ps, sum_as, 1, false);
        anvil_type_t *make_ps[] = { big_p, g.word }; anvil_param_attr_t make_as[] = { SR, PL };
        anvil_func_t *c_make = function(&g, "c_make_big", void_t, make_ps, make_as, 2, false);
        anvil_type_t *ps[] = { big_p, g.word }; anvil_param_attr_t as[] = { BV, PL };
        anvil_func_t *f = function(&g, "anvil_big_roundtrip", g.word, ps, as, 2, true);
        if (!c_sum || !c_make || !f) return fail("anvil_big_roundtrip", g.ctx);
        anvil_value_t *made = anvil_build_alloca(g.ctx, big, "made");
        anvil_value_t *copy = anvil_build_alloca(g.ctx, big, "copy");
        anvil_value_t *b = anvil_func_get_param(f, 0);
        for (unsigned i = 0; i < 3; i++)
            if (!set_field(&g, big, copy, i, field(&g, big, b, i, g.word)))
                return fail("anvil_big_roundtrip copy", g.ctx);
        anvil_value_t *make_args[] = { made, anvil_func_get_param(f, 1) };
        anvil_value_t *first = NULL, *second = NULL, *ignored = NULL;
        anvil_value_t *sum_copy[] = { copy }, *sum_made[] = { made };
        if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_make), make_args, 2, "", &ignored) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_sum), sum_copy, 1, "a", &first) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_sum), sum_made, 1, "b", &second) ||
            !anvil_build_ret(g.ctx, anvil_build_add(g.ctx, anvil_build_mul(g.ctx, first,
                word_const(&g, 3), "x3"), second, "sum")))
            return fail("anvil_big_roundtrip", g.ctx);
    }
    /* struct hfa anvil_make_hfa(float v) { return (struct hfa){v, v*2, v*3}; } */
    {
        anvil_type_t *ps[] = { hfa_p, g.f32 }; anvil_param_attr_t as[] = { SR, PL };
        anvil_func_t *f = function(&g, "anvil_make_hfa", void_t, ps, as, 2, true);
        if (!f) return fail("anvil_make_hfa", g.ctx);
        anvil_value_t *r = anvil_func_get_param(f, 0), *v = anvil_func_get_param(f, 1);
        for (unsigned i = 0; i < 3; i++)
            if (!set_field(&g, hfa, r, i, anvil_build_fmul(g.ctx, v, anvil_const_f32(g.ctx, (float)(i + 1)), "m")))
                return fail("anvil_make_hfa", g.ctx);
        if (!anvil_build_ret_void(g.ctx)) return fail("anvil_make_hfa", g.ctx);
    }
    /* double anvil_hfa_dot(struct hfa a, struct hfa b) */
    {
        anvil_type_t *ps[] = { hfa_p, hfa_p }; anvil_param_attr_t as[] = { BV, BV };
        anvil_func_t *f = function(&g, "anvil_hfa_dot", g.f64, ps, as, 2, true);
        if (!f) return fail("anvil_hfa_dot", g.ctx);
        anvil_value_t *acc = anvil_const_f32(g.ctx, 0.0f);
        for (unsigned i = 0; i < 3; i++)
            acc = anvil_build_fadd(g.ctx, acc, anvil_build_fmul(g.ctx,
                field(&g, hfa, anvil_func_get_param(f, 0), i, g.f32),
                field(&g, hfa, anvil_func_get_param(f, 1), i, g.f32), "p"), "acc");
        if (!anvil_build_ret(g.ctx, anvil_build_fpext(g.ctx, acc, g.f64, "wide")))
            return fail("anvil_hfa_dot", g.ctx);
    }
    /* double anvil_union_double(union num u) { return u.d; }
     * union num anvil_make_union(float a, float b) { union num u; u.f[0]=a; u.f[1]=b; return u; } */
    {
        anvil_type_t *ps[] = { num_p }; anvil_param_attr_t as[] = { BV };
        anvil_func_t *f = function(&g, "anvil_union_double", g.f64, ps, as, 1, true);
        if (!f || !anvil_build_ret(g.ctx, field(&g, num, anvil_func_get_param(f, 0), 1, g.f64)))
            return fail("anvil_union_double", g.ctx);
        anvil_type_t *mps[] = { num_p, g.f32, g.f32 }; anvil_param_attr_t mas[] = { SR, PL, PL };
        anvil_func_t *m = function(&g, "anvil_make_union", void_t, mps, mas, 3, true);
        if (!m) return fail("anvil_make_union", g.ctx);
        anvil_value_t *floats = anvil_build_struct_gep(g.ctx, num, anvil_func_get_param(m, 0), 0, "f");
        for (unsigned i = 0; i < 2; i++) {
            anvil_value_t *index[] = { anvil_const_i64(g.ctx, 0), anvil_const_i64(g.ctx, i) };
            anvil_value_t *slot = anvil_build_gep(g.ctx, num_f[0], floats, index, 2, "slot");
            if (!slot || !anvil_build_store(g.ctx, anvil_func_get_param(m, 1 + i), slot))
                return fail("anvil_make_union", g.ctx);
        }
        if (!anvil_build_ret_void(g.ctx)) return fail("anvil_make_union", g.ctx);
    }

    /* union fu { float f; }; struct wu { union fu u; }; union du { double d; }: one floating member through a union
     * (m68k returns these in d0 or d0:d1, a struct { float } in fp0).
     * union fu anvil_make_fu(float v) { return (union fu){v * 2}; }  struct wu anvil_make_wu(float v) { ... v * 3 ... }
     * union du anvil_make_du(double v) { return (union du){v * 4}; }
     * long anvil_call_unions(void) { return (long)c_make_fu(1.5f).f + 10 * (long)c_make_wu(2.5f).u.f + 100 * (long)c_make_du(3.5).d; }
     * with c_make_fu, c_make_wu, c_make_du the C ones (factors 2, 3, 4). */
    {
        anvil_type_t *fu_f[] = { g.f32 }, *du_f[] = { g.f64 };
        anvil_type_t *fu = record(&g, "fu", fu_f, 1, true), *du = record(&g, "du", du_f, 1, true);
        anvil_type_t *wu_f[] = { fu };
        anvil_type_t *wu = fu ? record(&g, "wu", wu_f, 1, false) : NULL;
        if (!fu || !du || !wu) return fail("cannot build the unions of one floating member", g.ctx);
        anvil_type_t *types[] = { fu, wu, du }, *values[] = { g.f32, g.f32, g.f64 };
        static const char *const makers[] = { "anvil_make_fu", "anvil_make_wu", "anvil_make_du" };
        static const char *const callees[] = { "c_make_fu", "c_make_wu", "c_make_du" };
        anvil_param_attr_t make_as[] = { SR, PL };
        anvil_func_t *c_makers[3];
        for (unsigned i = 0; i < 3; i++) {
            anvil_type_t *ps[] = { anvil_type_ptr(g.ctx, types[i]), values[i] };
            c_makers[i] = function(&g, callees[i], void_t, ps, make_as, 2, false);
            anvil_func_t *make = function(&g, makers[i], void_t, ps, make_as, 2, true);
            if (!c_makers[i] || !make) return fail(makers[i], g.ctx);
            anvil_value_t *factor = values[i] == g.f32 ? anvil_const_f32(g.ctx, (float)(i + 2)) : anvil_const_f64(g.ctx, (double)(i + 2));
            anvil_value_t *scaled = anvil_build_fmul(g.ctx, anvil_func_get_param(make, 1), factor, "scaled");
            if (!anvil_build_store(g.ctx, scaled, member(&g, types[i], fu, anvil_func_get_param(make, 0))) || !anvil_build_ret_void(g.ctx))
                return fail(makers[i], g.ctx);
        }
        anvil_func_t *call = function(&g, "anvil_call_unions", g.word, NULL, NULL, 0, true);
        if (!call) return fail("anvil_call_unions", g.ctx);
        anvil_value_t *total = word_const(&g, 0);
        static const double inputs[] = { 1.5, 2.5, 3.5 };
        static const long weights[] = { 1, 10, 100 };
        for (unsigned i = 0; i < 3; i++) {
            anvil_value_t *slot = anvil_build_alloca(g.ctx, types[i], "made"), *ignored = NULL;
            anvil_value_t *input = values[i] == g.f32 ? anvil_const_f32(g.ctx, (float)inputs[i]) : anvil_const_f64(g.ctx, inputs[i]);
            anvil_value_t *args[] = { slot, input };
            if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_makers[i]), args, 2, "made", &ignored))
                return fail("anvil_call_unions", g.ctx);
            anvil_value_t *value = anvil_build_load(g.ctx, values[i], member(&g, types[i], fu, slot), "value");
            anvil_value_t *whole = anvil_build_fptosi(g.ctx, value, g.word, "whole");
            total = anvil_build_add(g.ctx, total, anvil_build_mul(g.ctx, whole, word_const(&g, weights[i]), "term"), "total");
        }
        if (!anvil_build_ret(g.ctx, total)) return fail("anvil_call_unions", g.ctx);
    }

    /* long anvil_mixed(double d, long a, float f, long b)
     * { return a + 100*b + 10000*(long)d + 1000000*(long)f; }
     * Floating arguments take parameter slots of their own on some ABIs. */
    anvil_type_t *mixed_ps[] = { g.f64, g.word, g.f32, g.word };
    {
        anvil_func_t *f = function(&g, "anvil_mixed", g.word, mixed_ps, NULL, 4, true);
        if (!f) return fail("anvil_mixed", g.ctx);
        anvil_value_t *acc = anvil_build_add(g.ctx, anvil_func_get_param(f, 1),
            anvil_build_mul(g.ctx, anvil_func_get_param(f, 3), word_const(&g, 100), "b"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx,
            anvil_build_fptosi(g.ctx, anvil_func_get_param(f, 0), g.word, "d"), word_const(&g, 10000), "dm"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx,
            anvil_build_fptosi(g.ctx, anvil_func_get_param(f, 2), g.word, "f"), word_const(&g, 1000000), "fm"), "acc");
        if (!anvil_build_ret(g.ctx, acc)) return fail("anvil_mixed", g.ctx);
    }
    /* long anvil_spill(long a1, ..., long a9, double d, struct small s)
     * { return a1 + 10*a8 + 100*a9 + 1000*(long)d + s.a + 7*s.b + 13*s.c; }
     * a9, and on most ABIs s, arrive on the stack. */
    anvil_type_t *spill_ps[11];
    anvil_param_attr_t spill_as[11] = { 0 };
    for (unsigned i = 0; i < 9; i++) spill_ps[i] = g.word;
    spill_ps[9] = g.f64;
    spill_ps[10] = small_p;
    spill_as[10] = BV;
    {
        anvil_func_t *f = function(&g, "anvil_spill", g.word, spill_ps, spill_as, 11, true);
        if (!f) return fail("anvil_spill", g.ctx);
        anvil_value_t *acc = anvil_build_add(g.ctx, anvil_func_get_param(f, 0),
            anvil_build_mul(g.ctx, anvil_func_get_param(f, 7), word_const(&g, 10), "a8"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx, anvil_func_get_param(f, 8), word_const(&g, 100), "a9"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx,
            anvil_build_fptosi(g.ctx, anvil_func_get_param(f, 9), g.word, "d"), word_const(&g, 1000), "dm"), "acc");
        static const long weights[] = { 1, 7, 13 };
        for (unsigned i = 0; i < 3; i++)
            acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx,
                anvil_build_sext(g.ctx, field(&g, small, anvil_func_get_param(f, 10), i, i8), g.word, "w"),
                word_const(&g, weights[i]), "m"), "acc");
        if (!anvil_build_ret(g.ctx, acc)) return fail("anvil_spill", g.ctx);
    }
    /* long anvil_call_c(void): the same shapes called from ANVIL code.
     * { struct small s = {1, -2, 3}; struct hfa h = c_make_hfa(2.0f);
     *   struct pair p = c_make_pair(5);
     *   return c_mixed(2.0, 3, 5.0f, 7) + c_spill(1, ..., 9, 4.0, s)
     *        + (long)c_hfa_sum(h) + p.a + (long)(p.b * 2.0); } */
    {
        anvil_func_t *c_mixed = function(&g, "c_mixed", g.word, mixed_ps, NULL, 4, false);
        anvil_func_t *c_spill = function(&g, "c_spill", g.word, spill_ps, spill_as, 11, false);
        anvil_type_t *mh_ps[] = { hfa_p, g.f32 }; anvil_param_attr_t mh_as[] = { SR, PL };
        anvil_func_t *c_make_hfa = function(&g, "c_make_hfa", void_t, mh_ps, mh_as, 2, false);
        anvil_type_t *hs_ps[] = { hfa_p }; anvil_param_attr_t hs_as[] = { BV };
        anvil_func_t *c_hfa_sum = function(&g, "c_hfa_sum", g.f64, hs_ps, hs_as, 1, false);
        anvil_type_t *mp_ps[] = { pair_p, g.word }; anvil_param_attr_t mp_as[] = { SR, PL };
        anvil_func_t *c_make_pair = function(&g, "c_make_pair", void_t, mp_ps, mp_as, 2, false);
        anvil_func_t *f = function(&g, "anvil_call_c", g.word, NULL, NULL, 0, true);
        if (!c_mixed || !c_spill || !c_make_hfa || !c_hfa_sum || !c_make_pair || !f)
            return fail("anvil_call_c", g.ctx);
        anvil_value_t *s = anvil_build_alloca(g.ctx, small, "s");
        anvil_value_t *h = anvil_build_alloca(g.ctx, hfa, "h");
        anvil_value_t *p = anvil_build_alloca(g.ctx, pair, "p");
        static const int8_t bytes[] = { 1, -2, 3 };
        for (unsigned i = 0; i < 3; i++)
            if (!set_field(&g, small, s, i, anvil_const_i8(g.ctx, bytes[i])))
                return fail("anvil_call_c small", g.ctx);
        anvil_value_t *mixed_args[] = { anvil_const_f64(g.ctx, 2.0), word_const(&g, 3),
                                        anvil_const_f32(g.ctx, 5.0f), word_const(&g, 7) };
        anvil_value_t *spill_args[11];
        for (unsigned i = 0; i < 9; i++) spill_args[i] = word_const(&g, i + 1);
        spill_args[9] = anvil_const_f64(g.ctx, 4.0);
        spill_args[10] = s;
        anvil_value_t *mh_args[] = { h, anvil_const_f32(g.ctx, 2.0f) };
        anvil_value_t *hs_args[] = { h };
        anvil_value_t *mp_args[] = { p, word_const(&g, 5) };
        anvil_value_t *r_mixed = NULL, *r_spill = NULL, *r_hsum = NULL, *ignored = NULL;
        if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_mixed), mixed_args, 4, "m", &r_mixed) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_spill), spill_args, 11, "s", &r_spill) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_make_hfa), mh_args, 2, "", &ignored) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_hfa_sum), hs_args, 1, "h", &r_hsum) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_make_pair), mp_args, 2, "", &ignored))
            return fail("anvil_call_c calls", g.ctx);
        anvil_value_t *acc = anvil_build_add(g.ctx, r_mixed, r_spill, "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_fptosi(g.ctx, r_hsum, g.word, "hs"), "acc");
        acc = anvil_build_add(g.ctx, acc, field(&g, pair, p, 0, g.word), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_fptosi(g.ctx, anvil_build_fmul(g.ctx,
            field(&g, pair, p, 1, g.f64), anvil_const_f64(g.ctx, 2.0), "b2"), g.word, "pb"), "acc");
        if (!anvil_build_ret(g.ctx, acc)) return fail("anvil_call_c", g.ctx);
    }

    /* Records with an over-aligned member (C's _Alignas), padding where a
     * member ends: struct tpad { _Alignas(16) char c; }, struct fpad {
     * _Alignas(16) float f; }, struct dpad { _Alignas(16) double d; }.  The
     * padding travels in no register (SysV NO_CLASS eightbyte) and makes no
     * homogeneous float aggregate (AAPCS64, ELFv2).  Only where the stack
     * keeps 16-byte alignment (anvil_ctx_max_stack_alignment). */
    if (anvil_ctx_max_stack_alignment(g.ctx) >= 16) {
        size_t pad_aligns[] = {16};
        anvil_type_t *tpad_f[] = {i8}, *fpad_f[] = {g.f32}, *dpad_f[] = {g.f64};
        anvil_type_t *tpad = anvil_type_named_struct(g.ctx, "tpad"), *fpad = anvil_type_named_struct(g.ctx, "fpad");
        anvil_type_t *dpad = anvil_type_named_struct(g.ctx, "dpad");
        if (!anvil_type_struct_set_body_aligned(tpad, tpad_f, pad_aligns, 1) || !anvil_type_struct_set_body_aligned(fpad, fpad_f, pad_aligns, 1) ||
            !anvil_type_struct_set_body_aligned(dpad, dpad_f, pad_aligns, 1))
            return fail("cannot build over-aligned records", g.ctx);
        anvil_type_t *tpad_p = anvil_type_ptr(g.ctx, tpad), *fpad_p = anvil_type_ptr(g.ctx, fpad), *dpad_p = anvil_type_ptr(g.ctx, dpad);

        /* long anvil_take_tpad(long x, struct tpad t, double d, long y)
         * { return x + 10 * t.c + 100 * (long)d + 1000 * y; } */
        anvil_type_t *tpad_ps[] = {g.word, tpad_p, g.f64, g.word};
        anvil_param_attr_t tpad_as[] = {PL, BV, PL, PL};
        anvil_func_t *f = function(&g, "anvil_take_tpad", g.word, tpad_ps, tpad_as, 4, true);
        if (!f) return fail("anvil_take_tpad", g.ctx);
        anvil_value_t *acc = anvil_build_add(g.ctx, anvil_func_get_param(f, 0),
            anvil_build_mul(g.ctx, anvil_build_sext(g.ctx, field(&g, tpad, anvil_func_get_param(f, 1), 0, i8), g.word, "c"), word_const(&g, 10), "c10"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx, anvil_build_fptosi(g.ctx, anvil_func_get_param(f, 2), g.word, "d"), word_const(&g, 100), "d100"), "acc");
        acc = anvil_build_add(g.ctx, acc, anvil_build_mul(g.ctx, anvil_func_get_param(f, 3), word_const(&g, 1000), "y1000"), "acc");
        if (!anvil_build_ret(g.ctx, acc)) return fail("anvil_take_tpad", g.ctx);

        /* long anvil_take_fpad(struct fpad f, long y) { return (long)(f.f * 4) + 100 * y; }
         * long anvil_take_dpad(struct dpad d, long y) { return (long)(d.d * 4) + 100 * y; } */
        anvil_type_t *rec[] = {fpad, dpad}, *recp[] = {fpad_p, dpad_p}, *elem[] = {g.f32, g.f64};
        const char *names[] = {"anvil_take_fpad", "anvil_take_dpad"};
        for (unsigned i = 0; i < 2; i++) {
            anvil_type_t *ps[] = {recp[i], g.word};
            anvil_param_attr_t as[] = {BV, PL};
            anvil_func_t *take = function(&g, names[i], g.word, ps, as, 2, true);
            if (!take) return fail(names[i], g.ctx);
            anvil_value_t *value = field(&g, rec[i], anvil_func_get_param(take, 0), 0, elem[i]);
            anvil_value_t *scaled = anvil_build_fmul(g.ctx, value, i == 0 ? anvil_const_f32(g.ctx, 4.0f) : anvil_const_f64(g.ctx, 4.0), "x4");
            anvil_value_t *sum = anvil_build_add(g.ctx, anvil_build_fptosi(g.ctx, scaled, g.word, "v"),
                                                 anvil_build_mul(g.ctx, anvil_func_get_param(take, 1), word_const(&g, 100), "y100"), "sum");
            if (!anvil_build_ret(g.ctx, sum)) return fail(names[i], g.ctx);
        }

        /* struct fpad anvil_make_fpad(float v) { return (struct fpad){v * 3}; } */
        anvil_type_t *make_ps[] = {fpad_p, g.f32};
        anvil_param_attr_t make_as[] = {SR, PL};
        anvil_func_t *make = function(&g, "anvil_make_fpad", void_t, make_ps, make_as, 2, true);
        if (!make || !set_field(&g, fpad, anvil_func_get_param(make, 0), 0,
                                anvil_build_fmul(g.ctx, anvil_func_get_param(make, 1), anvil_const_f32(g.ctx, 3.0f), "v3")) ||
            !anvil_build_ret_void(g.ctx))
            return fail("anvil_make_fpad", g.ctx);

        /* long c_take_tpad(long, struct tpad, double, long); struct dpad c_make_dpad(double);
         * long c_take_dpad(struct dpad, long);
         * long anvil_call_pads(void)
         * { return c_take_tpad(1, (struct tpad){5}, 2.0, 3) + c_take_dpad(c_make_dpad(2.5), 7); } */
        anvil_func_t *c_tpad = function(&g, "c_take_tpad", g.word, tpad_ps, tpad_as, 4, false);
        anvil_type_t *dmake_ps[] = {dpad_p, g.f64};
        anvil_func_t *c_dmake = function(&g, "c_make_dpad", void_t, dmake_ps, make_as, 2, false);
        anvil_type_t *dtake_ps[] = {dpad_p, g.word};
        anvil_param_attr_t dtake_as[] = {BV, PL};
        anvil_func_t *c_dtake = function(&g, "c_take_dpad", g.word, dtake_ps, dtake_as, 2, false);
        anvil_func_t *call = function(&g, "anvil_call_pads", g.word, NULL, NULL, 0, true);
        if (!c_tpad || !c_dmake || !c_dtake || !call) return fail("anvil_call_pads", g.ctx);
        anvil_value_t *t = anvil_build_alloca(g.ctx, tpad, "t"), *d = anvil_build_alloca(g.ctx, dpad, "d");
        if (!set_field(&g, tpad, t, 0, anvil_const_i8(g.ctx, 5))) return fail("anvil_call_pads", g.ctx);
        anvil_value_t *tpad_args[] = {word_const(&g, 1), t, anvil_const_f64(g.ctx, 2.0), word_const(&g, 3)};
        anvil_value_t *dmake_args[] = {d, anvil_const_f64(g.ctx, 2.5)};
        anvil_value_t *dtake_args[] = {d, word_const(&g, 7)};
        anvil_value_t *first = NULL, *second = NULL, *ignored = NULL;
        if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_tpad), tpad_args, 4, "t", &first) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_dmake), dmake_args, 2, "", &ignored) ||
            !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_dtake), dtake_args, 2, "d", &second) ||
            !anvil_build_ret(g.ctx, anvil_build_add(g.ctx, first, second, "sum")))
            return fail("anvil_call_pads", g.ctx);

        /* Registers of one class exhausted, the other's still free:
         * long anvil_exhaust(long a1..a7, struct dd p, struct fpad f)
         * { return a1 + 2 * a7 + (long)(p.a * 10 + p.b * 100) + (long)(f.f * 1000); }
         * long anvil_call_exhaust(void) { return c_exhaust(1, 2, 3, 4, 5, 6, 7, (struct dd){1.5, 2.5}, (struct fpad){3.5}); } */
        anvil_type_t *dd_f[] = {g.f64, g.f64};
        anvil_type_t *dd = record(&g, "dd", dd_f, 2, false);
        if (!dd) return fail("cannot build dd", g.ctx);
        anvil_type_t *dd_p = anvil_type_ptr(g.ctx, dd);
        anvil_type_t *ex_ps[] = {g.word, g.word, g.word, g.word, g.word, g.word, g.word, dd_p, fpad_p};
        anvil_param_attr_t ex_as[] = {PL, PL, PL, PL, PL, PL, PL, BV, BV};
        anvil_func_t *ex = function(&g, "anvil_exhaust", g.word, ex_ps, ex_as, 9, true);
        if (!ex) return fail("anvil_exhaust", g.ctx);
        anvil_value_t *pv = anvil_func_get_param(ex, 7), *fv = anvil_func_get_param(ex, 8);
        anvil_value_t *mixed = anvil_build_fadd(g.ctx, anvil_build_fmul(g.ctx, field(&g, dd, pv, 0, g.f64), anvil_const_f64(g.ctx, 10.0), "a10"),
                                                anvil_build_fmul(g.ctx, field(&g, dd, pv, 1, g.f64), anvil_const_f64(g.ctx, 100.0), "b100"), "ab");
        anvil_value_t *ex_sum = anvil_build_add(g.ctx, anvil_func_get_param(ex, 0),
                                                anvil_build_mul(g.ctx, anvil_func_get_param(ex, 6), word_const(&g, 2), "a7"), "s");
        ex_sum = anvil_build_add(g.ctx, ex_sum, anvil_build_fptosi(g.ctx, mixed, g.word, "abw"), "s");
        ex_sum = anvil_build_add(g.ctx, ex_sum, anvil_build_fptosi(g.ctx, anvil_build_fmul(g.ctx, field(&g, fpad, fv, 0, g.f32), anvil_const_f32(g.ctx, 1000.0f), "f1000"), g.word, "fw"), "s");
        if (!anvil_build_ret(g.ctx, ex_sum)) return fail("anvil_exhaust", g.ctx);
        anvil_func_t *c_ex = function(&g, "c_exhaust", g.word, ex_ps, ex_as, 9, false);
        anvil_func_t *call_ex = function(&g, "anvil_call_exhaust", g.word, NULL, NULL, 0, true);
        if (!c_ex || !call_ex) return fail("anvil_call_exhaust", g.ctx);
        anvil_value_t *pd = anvil_build_alloca(g.ctx, dd, "p"), *pf = anvil_build_alloca(g.ctx, fpad, "f");
        if (!set_field(&g, dd, pd, 0, anvil_const_f64(g.ctx, 1.5)) || !set_field(&g, dd, pd, 1, anvil_const_f64(g.ctx, 2.5)) ||
            !set_field(&g, fpad, pf, 0, anvil_const_f32(g.ctx, 3.5f)))
            return fail("anvil_call_exhaust", g.ctx);
        anvil_value_t *ex_args[] = {word_const(&g, 1), word_const(&g, 2), word_const(&g, 3), word_const(&g, 4), word_const(&g, 5),
                                    word_const(&g, 6), word_const(&g, 7), pd, pf};
        anvil_value_t *ex_result = NULL;
        if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_ex), ex_args, 9, "r", &ex_result) || !anvil_build_ret(g.ctx, ex_result))
            return fail("anvil_call_exhaust", g.ctx);

        /* Over-aligned aggregates as unnamed arguments, d2 an HFA without
         * padding (struct d2 { _Alignas(16) double d[2]; }):
         * long anvil_va_pads(long n, ...)
         * { tpad t; fpad f; d2 d; long y (va_arg, in order); return t.c + (long)(f.f * 10) + (long)(d.d[0] * 100 + d.d[1] * 1000) + 10000 * y; }
         * long anvil_call_va_pads(void) { return c_va_pads(4, (tpad){5}, (fpad){1.5}, (d2){{2.0, 3.0}}, 7L); } */
        anvil_type_t *d2_f[] = {anvil_type_array(g.ctx, g.f64, 2)};
        anvil_type_t *d2 = anvil_type_named_struct(g.ctx, "d2");
        if (!anvil_type_struct_set_body_aligned(d2, d2_f, pad_aligns, 1)) return fail("cannot build d2", g.ctx);
        anvil_type_t *va_ps[] = {g.word};
        anvil_func_t *va = anvil_func_create(g.mod, "anvil_va_pads", anvil_type_func(g.ctx, g.word, va_ps, 1, true), ANVIL_LINK_EXTERNAL);
        if (!va) return fail("anvil_va_pads", g.ctx);
        anvil_set_insert_point(g.ctx, anvil_func_get_entry(va));
        anvil_value_t *ap = anvil_build_alloca(g.ctx, anvil_type_ptr(g.ctx, i8), "ap");
        anvil_build_store(g.ctx, anvil_build_va_start(g.ctx, "start"), ap);
        anvil_value_t *vt = anvil_build_va_arg(g.ctx, ap, tpad, "t"), *vf = anvil_build_va_arg(g.ctx, ap, fpad, "f");
        anvil_value_t *vd = anvil_build_va_arg(g.ctx, ap, d2, "d"), *vy = anvil_build_va_arg(g.ctx, ap, g.word, "y");
        if (!vt || !vf || !vd || !vy) return fail("anvil_va_pads va_arg", g.ctx);
        anvil_value_t *d0_index = anvil_const_i32(g.ctx, 0), *d1_index = anvil_const_i32(g.ctx, 1);
        anvil_value_t *dbase = anvil_build_bitcast(g.ctx, vd, anvil_type_ptr(g.ctx, g.f64), "dd");
        anvil_value_t *d0 = anvil_build_load(g.ctx, g.f64, anvil_build_gep(g.ctx, g.f64, dbase, &d0_index, 1, "d0p"), "d0");
        anvil_value_t *d1 = anvil_build_load(g.ctx, g.f64, anvil_build_gep(g.ctx, g.f64, dbase, &d1_index, 1, "d1p"), "d1");
        anvil_value_t *va_sum = anvil_build_sext(g.ctx, field(&g, tpad, vt, 0, i8), g.word, "tc");
        va_sum = anvil_build_add(g.ctx, va_sum, anvil_build_fptosi(g.ctx, anvil_build_fmul(g.ctx, field(&g, fpad, vf, 0, g.f32), anvil_const_f32(g.ctx, 10.0f), "f10"), g.word, "fw"), "s");
        anvil_value_t *dsum = anvil_build_fadd(g.ctx, anvil_build_fmul(g.ctx, d0, anvil_const_f64(g.ctx, 100.0), "d100"),
                                               anvil_build_fmul(g.ctx, d1, anvil_const_f64(g.ctx, 1000.0), "d1000"), "ds");
        va_sum = anvil_build_add(g.ctx, va_sum, anvil_build_fptosi(g.ctx, dsum, g.word, "dw"), "s");
        va_sum = anvil_build_add(g.ctx, va_sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, vy, "yv"), word_const(&g, 10000), "y"), "s");
        if (!anvil_build_ret(g.ctx, va_sum)) return fail("anvil_va_pads", g.ctx);
        anvil_func_t *c_va = anvil_func_declare(g.mod, "c_va_pads", anvil_type_func(g.ctx, g.word, va_ps, 1, true));
        anvil_func_t *call_va = function(&g, "anvil_call_va_pads", g.word, NULL, NULL, 0, true);
        if (!c_va || !call_va) return fail("anvil_call_va_pads", g.ctx);
        anvil_value_t *at = anvil_build_alloca(g.ctx, tpad, "t"), *af = anvil_build_alloca(g.ctx, fpad, "f"), *ad = anvil_build_alloca(g.ctx, d2, "d");
        anvil_value_t *ad0 = anvil_build_bitcast(g.ctx, ad, anvil_type_ptr(g.ctx, g.f64), "ad0");
        if (!set_field(&g, tpad, at, 0, anvil_const_i8(g.ctx, 5)) || !set_field(&g, fpad, af, 0, anvil_const_f32(g.ctx, 1.5f)) ||
            !anvil_build_store(g.ctx, anvil_const_f64(g.ctx, 2.0), ad0) ||
            !anvil_build_store(g.ctx, anvil_const_f64(g.ctx, 3.0), anvil_build_gep(g.ctx, g.f64, ad0, &d1_index, 1, "ad1")))
            return fail("anvil_call_va_pads", g.ctx);
        anvil_value_t *va_args[] = {word_const(&g, 4), at, af, ad, word_const(&g, 7)};
        anvil_param_attr_t va_as[] = {PL, BV, BV, BV, PL};
        anvil_value_t *va_result = NULL;
        if (!anvil_build_call_attrs(g.ctx, anvil_func_get_value(c_va), va_args, va_as, 5, "r", &va_result) || !anvil_build_ret(g.ctx, va_result))
            return fail("anvil_call_va_pads", g.ctx);

        /* A 16-aligned aggregate read from registers after stack arguments
         * left the overflow area 8 off a quadword, then more stack
         * arguments (and on ELFv2 d2, an HFA, at an odd doubleword):
         * long anvil_va_after(long n, ...)
         * { long a[8] (va_arg); d2 d; long y, z; return sum(a[i] * (i + 1)) + (long)(d.d[0] * 100 + d.d[1] * 1000) + 10000 * y + 100000 * z; }
         * long anvil_call_va_after(void) { return c_va_after(0, 1, 2, 3, 4, 5, 6, 7, 8, (d2){{2, 3}}, 9, 10); } */
        anvil_func_t *after = anvil_func_create(g.mod, "anvil_va_after", anvil_type_func(g.ctx, g.word, va_ps, 1, true), ANVIL_LINK_EXTERNAL);
        if (!after) return fail("anvil_va_after", g.ctx);
        anvil_set_insert_point(g.ctx, anvil_func_get_entry(after));
        anvil_value_t *after_ap = anvil_build_alloca(g.ctx, anvil_type_ptr(g.ctx, i8), "ap");
        anvil_build_store(g.ctx, anvil_build_va_start(g.ctx, "start"), after_ap);
        anvil_value_t *after_sum = word_const(&g, 0);
        for (long i = 0; i < 8; i++) {
            anvil_value_t *slot = anvil_build_va_arg(g.ctx, after_ap, g.word, "a");
            if (!slot) return fail("anvil_va_after va_arg", g.ctx);
            after_sum = anvil_build_add(g.ctx, after_sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, slot, "av"), word_const(&g, i + 1), "aw"), "s");
        }
        anvil_value_t *after_d = anvil_build_bitcast(g.ctx, anvil_build_va_arg(g.ctx, after_ap, d2, "d"), anvil_type_ptr(g.ctx, g.f64), "dd");
        anvil_value_t *after_y = anvil_build_va_arg(g.ctx, after_ap, g.word, "y"), *after_z = anvil_build_va_arg(g.ctx, after_ap, g.word, "z");
        if (!after_d || !after_y || !after_z) return fail("anvil_va_after va_arg", g.ctx);
        anvil_value_t *after_d0 = anvil_build_load(g.ctx, g.f64, anvil_build_gep(g.ctx, g.f64, after_d, &d0_index, 1, "d0p"), "d0");
        anvil_value_t *after_d1 = anvil_build_load(g.ctx, g.f64, anvil_build_gep(g.ctx, g.f64, after_d, &d1_index, 1, "d1p"), "d1");
        anvil_value_t *after_ds = anvil_build_fadd(g.ctx, anvil_build_fmul(g.ctx, after_d0, anvil_const_f64(g.ctx, 100.0), "d100"),
                                                   anvil_build_fmul(g.ctx, after_d1, anvil_const_f64(g.ctx, 1000.0), "d1000"), "ds");
        after_sum = anvil_build_add(g.ctx, after_sum, anvil_build_fptosi(g.ctx, after_ds, g.word, "dw"), "s");
        after_sum = anvil_build_add(g.ctx, after_sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, after_y, "yv"), word_const(&g, 10000), "y"), "s");
        after_sum = anvil_build_add(g.ctx, after_sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, after_z, "zv"), word_const(&g, 100000), "z"), "s");
        if (!anvil_build_ret(g.ctx, after_sum)) return fail("anvil_va_after", g.ctx);
        anvil_func_t *c_after = anvil_func_declare(g.mod, "c_va_after", anvil_type_func(g.ctx, g.word, va_ps, 1, true));
        anvil_func_t *call_after = function(&g, "anvil_call_va_after", g.word, NULL, NULL, 0, true);
        if (!c_after || !call_after) return fail("anvil_call_va_after", g.ctx);
        anvil_value_t *after_object = anvil_build_alloca(g.ctx, d2, "d");
        anvil_value_t *after_object0 = anvil_build_bitcast(g.ctx, after_object, anvil_type_ptr(g.ctx, g.f64), "d0");
        if (!anvil_build_store(g.ctx, anvil_const_f64(g.ctx, 2.0), after_object0) ||
            !anvil_build_store(g.ctx, anvil_const_f64(g.ctx, 3.0), anvil_build_gep(g.ctx, g.f64, after_object0, &d1_index, 1, "d1")))
            return fail("anvil_call_va_after", g.ctx);
        anvil_value_t *after_args[12];
        anvil_param_attr_t after_as[12];
        for (long i = 0; i < 12; i++) {
            after_args[i] = i == 9 ? after_object : word_const(&g, i < 9 ? i : i - 1);
            after_as[i] = i == 9 ? BV : PL;
        }
        anvil_value_t *after_result = NULL;
        if (!anvil_build_call_attrs(g.ctx, anvil_func_get_value(c_after), after_args, after_as, 12, "r", &after_result) ||
            !anvil_build_ret(g.ctx, after_result))
            return fail("anvil_call_va_after", g.ctx);
    }

    {
        /* Ordinary records as unnamed arguments, in registers and past them
         * (one int, one float, one passed by reference where the ABI does):
         * long anvil_va_records(long n, ...)
         * { one_int i; one_float f; big b; long a[6]; one_int j; long y (va_arg, in order);
         *   return i.i + (long)(f.f * 10) + 100 * (b.a + 3 * b.b + 7 * b.c) + 1000 * sum(a[k] * (k + 1)) + 1000000 * j.i + 10000000 * y; }
         * long anvil_call_va_records(void) { return c_va_records(0, (one_int){3}, (one_float){1.5f}, (big){1, 2, 3}, 1, ..., 6, (one_int){4}, 7); } */
        anvil_type_t *i32 = anvil_type_i32(g.ctx), *byte_pointer = anvil_type_ptr(g.ctx, anvil_type_i8(g.ctx));
        anvil_type_t *one_int_f[] = {i32}, *one_float_f[] = {g.f32}, *big_f[] = {g.word, g.word, g.word};
        anvil_type_t *one_int = record(&g, "one_int", one_int_f, 1, false), *one_float = record(&g, "one_float", one_float_f, 1, false);
        anvil_type_t *big = record(&g, "va_big", big_f, 3, false);
        if (!one_int || !one_float || !big) return fail("cannot build the variadic records", g.ctx);
        anvil_type_t *records_ps[] = {g.word};
        anvil_func_t *records = anvil_func_create(g.mod, "anvil_va_records", anvil_type_func(g.ctx, g.word, records_ps, 1, true), ANVIL_LINK_EXTERNAL);
        if (!records) return fail("anvil_va_records", g.ctx);
        anvil_set_insert_point(g.ctx, anvil_func_get_entry(records));
        anvil_value_t *ap = anvil_build_alloca(g.ctx, byte_pointer, "ap");
        anvil_build_store(g.ctx, anvil_build_va_start(g.ctx, "start"), ap);
        anvil_value_t *vi = anvil_build_va_arg(g.ctx, ap, one_int, "i"), *vf = anvil_build_va_arg(g.ctx, ap, one_float, "f");
        anvil_value_t *vb = anvil_build_va_arg(g.ctx, ap, big, "b");
        if (!vi || !vf || !vb) return fail("anvil_va_records va_arg", g.ctx);
        anvil_value_t *sum = int_word(&g, field(&g, one_int, vi, 0, i32));
        anvil_value_t *tenths = anvil_build_fmul(g.ctx, field(&g, one_float, vf, 0, g.f32), anvil_const_f32(g.ctx, 10.0f), "f10");
        sum = anvil_build_add(g.ctx, sum, anvil_build_fptosi(g.ctx, tenths, g.word, "fw"), "s");
        anvil_value_t *bsum = anvil_build_add(g.ctx, field(&g, big, vb, 0, g.word),
                                              anvil_build_add(g.ctx, anvil_build_mul(g.ctx, field(&g, big, vb, 1, g.word), word_const(&g, 3), "b3"),
                                                              anvil_build_mul(g.ctx, field(&g, big, vb, 2, g.word), word_const(&g, 7), "b7"), "bb"),
                                              "bs");
        sum = anvil_build_add(g.ctx, sum, anvil_build_mul(g.ctx, bsum, word_const(&g, 100), "b100"), "s");
        for (long k = 0; k < 6; k++) {
            anvil_value_t *slot = anvil_build_va_arg(g.ctx, ap, g.word, "a");
            if (!slot) return fail("anvil_va_records va_arg", g.ctx);
            sum = anvil_build_add(g.ctx, sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, slot, "av"), word_const(&g, (k + 1) * 1000), "aw"), "s");
        }
        anvil_value_t *vj = anvil_build_va_arg(g.ctx, ap, one_int, "j"), *vy = anvil_build_va_arg(g.ctx, ap, g.word, "y");
        if (!vj || !vy) return fail("anvil_va_records va_arg", g.ctx);
        anvil_value_t *jw = int_word(&g, field(&g, one_int, vj, 0, i32));
        sum = anvil_build_add(g.ctx, sum, anvil_build_mul(g.ctx, jw, word_const(&g, 1000000), "j"), "s");
        sum = anvil_build_add(g.ctx, sum, anvil_build_mul(g.ctx, anvil_build_load(g.ctx, g.word, vy, "yv"), word_const(&g, 10000000), "y"), "s");
        if (!anvil_build_ret(g.ctx, sum)) return fail("anvil_va_records", g.ctx);

        anvil_func_t *c_records = anvil_func_declare(g.mod, "c_va_records", anvil_type_func(g.ctx, g.word, records_ps, 1, true));
        anvil_func_t *call_records = function(&g, "anvil_call_va_records", g.word, NULL, NULL, 0, true);
        if (!c_records || !call_records) return fail("anvil_call_va_records", g.ctx);
        anvil_value_t *oi = anvil_build_alloca(g.ctx, one_int, "i"), *of = anvil_build_alloca(g.ctx, one_float, "f");
        anvil_value_t *ob = anvil_build_alloca(g.ctx, big, "b"), *oj = anvil_build_alloca(g.ctx, one_int, "j");
        if (!set_field(&g, one_int, oi, 0, anvil_const_i32(g.ctx, 3)) || !set_field(&g, one_float, of, 0, anvil_const_f32(g.ctx, 1.5f)) ||
            !set_field(&g, big, ob, 0, word_const(&g, 1)) || !set_field(&g, big, ob, 1, word_const(&g, 2)) || !set_field(&g, big, ob, 2, word_const(&g, 3)) ||
            !set_field(&g, one_int, oj, 0, anvil_const_i32(g.ctx, 4)))
            return fail("anvil_call_va_records", g.ctx);
        anvil_value_t *records_args[12];
        anvil_param_attr_t records_as[12];
        for (int i = 0; i < 12; i++) {
            anvil_value_t *object = i == 1 ? oi : i == 2 ? of : i == 3 ? ob : i == 10 ? oj : NULL;
            records_args[i] = object ? object : word_const(&g, i == 0 ? 0 : i == 11 ? 7 : i - 3);
            records_as[i] = object ? BV : PL;
        }
        anvil_value_t *records_result = NULL;
        if (!anvil_build_call_attrs(g.ctx, anvil_func_get_value(c_records), records_args, records_as, 12, "r", &records_result) ||
            !anvil_build_ret(g.ctx, records_result))
            return fail("anvil_call_va_records", g.ctx);
    }

    {
        /* A float HFA split between the last FPR and memory (ELFv2):
         * long anvil_split(double x1..x12, struct hf4 h, long z)
         * { return (long)(x1 + x12) + (long)(h.f[0] * 10 + h.f[1] * 100 + h.f[2] * 1000 + h.f[3] * 10000) + 100000 * z; }
         * long anvil_call_split(void) { return c_split(1, 0, ..., 0, 2, (hf4){1, 2, 3, 4}, 5); } */
        anvil_type_t *hf4_f[] = {anvil_type_array(g.ctx, g.f32, 4)};
        anvil_type_t *hf4 = record(&g, "hf4", hf4_f, 1, false);
        if (!hf4) return fail("cannot build hf4", g.ctx);
        anvil_type_t *split_ps[14];
        anvil_param_attr_t split_as[14];
        for (int i = 0; i < 14; i++) {
            split_ps[i] = i < 12 ? g.f64 : i == 12 ? anvil_type_ptr(g.ctx, hf4) : g.word;
            split_as[i] = i == 12 ? BV : PL;
        }
        anvil_func_t *split = function(&g, "anvil_split", g.word, split_ps, split_as, 14, true);
        if (!split) return fail("anvil_split", g.ctx);
        anvil_value_t *hf = anvil_build_bitcast(g.ctx, anvil_func_get_param(split, 12), anvil_type_ptr(g.ctx, g.f32), "hf");
        anvil_value_t *split_f = anvil_build_fptosi(g.ctx, anvil_build_fadd(g.ctx, anvil_func_get_param(split, 0), anvil_func_get_param(split, 11), "x"), g.word, "xw");
        anvil_value_t *hsum = anvil_const_f32(g.ctx, 0.0f);
        static const float weights[] = {10.0f, 100.0f, 1000.0f, 10000.0f};
        for (int i = 0; i < 4; i++) {
            anvil_value_t *index = anvil_const_i32(g.ctx, i);
            anvil_value_t *member = anvil_build_load(g.ctx, g.f32, anvil_build_gep(g.ctx, g.f32, hf, &index, 1, "hp"), "h");
            hsum = anvil_build_fadd(g.ctx, hsum, anvil_build_fmul(g.ctx, member, anvil_const_f32(g.ctx, weights[i]), "hw"), "hs");
        }
        split_f = anvil_build_add(g.ctx, split_f, anvil_build_fptosi(g.ctx, hsum, g.word, "hsw"), "s");
        split_f = anvil_build_add(g.ctx, split_f, anvil_build_mul(g.ctx, anvil_func_get_param(split, 13), word_const(&g, 100000), "z"), "s");
        if (!anvil_build_ret(g.ctx, split_f)) return fail("anvil_split", g.ctx);
        anvil_func_t *c_split = function(&g, "c_split", g.word, split_ps, split_as, 14, false);
        anvil_func_t *call_split = function(&g, "anvil_call_split", g.word, NULL, NULL, 0, true);
        if (!c_split || !call_split) return fail("anvil_call_split", g.ctx);
        anvil_value_t *h_object = anvil_build_alloca(g.ctx, hf4, "h");
        anvil_value_t *h0 = anvil_build_bitcast(g.ctx, h_object, anvil_type_ptr(g.ctx, g.f32), "h0");
        anvil_value_t *split_args[14];
        for (int i = 0; i < 4; i++) {
            anvil_value_t *index = anvil_const_i32(g.ctx, i);
            if (!anvil_build_store(g.ctx, anvil_const_f32(g.ctx, (float)(i + 1)), anvil_build_gep(g.ctx, g.f32, h0, &index, 1, "hp")))
                return fail("anvil_call_split", g.ctx);
        }
        for (int i = 0; i < 12; i++)
            split_args[i] = anvil_const_f64(g.ctx, i == 0 ? 1.0 : i == 11 ? 2.0 : 0.0);
        split_args[12] = h_object;
        split_args[13] = word_const(&g, 5);
        anvil_value_t *split_result = NULL;
        if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_split), split_args, 14, "r", &split_result) || !anvil_build_ret(g.ctx, split_result))
            return fail("anvil_call_split", g.ctx);
    }

    /* Narrow integers, whose extension some ABIs leave to the caller (the
     * PowerPC ELF ABIs, to the register) and some to nobody:
     *   long anvil_narrow_params(signed char a, unsigned char b, short c,
     *                            unsigned short d, int e, unsigned f)
     *   { return a + 3 * b + 5 * c + 7 * d + 9 * e + 11 * f; }
     *   T anvil_narrow_T(long x) { return (T)x; }   for each of the six
     *   long anvil_call_narrow(long x)
     *   { return c_narrow_params((signed char)x, ..., (unsigned)x)
     *          + 1 * c_narrow_s8(x) + 3 * c_narrow_u8(x) + ... + 11 * c_narrow_u32(x); }
     * all in wrapping pointer-sized arithmetic. */
    {
        anvil_type_t *narrow[] = { i8, anvil_type_u8(g.ctx), anvil_type_i16(g.ctx), anvil_type_u16(g.ctx), anvil_type_i32(g.ctx), anvil_type_u32(g.ctx) };
        static const char *const names[] = { "s8", "u8", "s16", "u16", "s32", "u32" };
        enum { NARROW_TYPES = 6 };
        anvil_type_t *word_ps[] = { g.word };
        anvil_func_t *c_params = function(&g, "c_narrow_params", g.word, narrow, NULL, NARROW_TYPES, false);
        anvil_func_t *params = function(&g, "anvil_narrow_params", g.word, narrow, NULL, NARROW_TYPES, true);
        if (!c_params || !params)
            return fail("anvil_narrow_params", g.ctx);
        anvil_value_t *sum = word_const(&g, 0);
        for (unsigned i = 0; i < NARROW_TYPES; i++) {
            anvil_value_t *wide = convert(&g, anvil_func_get_param(params, i), narrow[i], g.word);
            sum = anvil_build_add(g.ctx, sum, anvil_build_mul(g.ctx, wide, word_const(&g, 2 * i + 1), "term"), "sum");
        }
        if (!anvil_build_ret(g.ctx, sum))
            return fail("anvil_narrow_params", g.ctx);
        anvil_func_t *c_results[NARROW_TYPES];
        for (unsigned i = 0; i < NARROW_TYPES; i++) {
            char name[32];
            snprintf(name, sizeof(name), "c_narrow_%s", names[i]);
            c_results[i] = function(&g, name, narrow[i], word_ps, NULL, 1, false);
            snprintf(name, sizeof(name), "anvil_narrow_%s", names[i]);
            anvil_func_t *result = function(&g, name, narrow[i], word_ps, NULL, 1, true);
            if (!c_results[i] || !result || !anvil_build_ret(g.ctx, convert(&g, anvil_func_get_param(result, 0), g.word, narrow[i])))
                return fail("anvil_narrow results", g.ctx);
        }
        anvil_func_t *call = function(&g, "anvil_call_narrow", g.word, word_ps, NULL, 1, true);
        anvil_value_t *x = call ? anvil_func_get_param(call, 0) : NULL;
        anvil_value_t *args[NARROW_TYPES], *total = NULL;
        for (unsigned i = 0; x && i < NARROW_TYPES; i++)
            args[i] = convert(&g, x, g.word, narrow[i]);
        if (!x || !anvil_build_call_checked(g.ctx, anvil_func_get_value(c_params), args, NARROW_TYPES, "params", &total))
            return fail("anvil_call_narrow", g.ctx);
        for (unsigned i = 0; i < NARROW_TYPES; i++) {
            anvil_value_t *one[] = { x }, *result = NULL;
            if (!anvil_build_call_checked(g.ctx, anvil_func_get_value(c_results[i]), one, 1, "result", &result))
                return fail("anvil_call_narrow", g.ctx);
            anvil_value_t *wide = convert(&g, result, narrow[i], g.word);
            total = anvil_build_add(g.ctx, total, anvil_build_mul(g.ctx, wide, word_const(&g, 2 * i + 1), "term"), "total");
        }
        if (!anvil_build_ret(g.ctx, total))
            return fail("anvil_call_narrow", g.ctx);
    }

    /* unsigned long long anvil_double_bits(double), double anvil_bits_double(unsigned long long): a double's image
     * both ways (a floating register's against a register pair on the 32-bit targets); unsigned anvil_float_bits(float)
     * and float anvil_bits_float(unsigned): a float's (the high word of a SystemZ floating register). */
    {
        anvil_type_t *u64 = anvil_type_u64(g.ctx);
        anvil_type_t *double_p[] = { g.f64 }, *bits_p[] = { u64 };
        anvil_func_t *to_bits = function(&g, "anvil_double_bits", u64, double_p, NULL, 1, true);
        if (!to_bits || !anvil_build_ret(g.ctx, anvil_build_bitcast(g.ctx, anvil_func_get_param(to_bits, 0), u64, "bits")))
            return fail("anvil_double_bits", g.ctx);
        anvil_func_t *from_bits = function(&g, "anvil_bits_double", g.f64, bits_p, NULL, 1, true);
        if (!from_bits || !anvil_build_ret(g.ctx, anvil_build_bitcast(g.ctx, anvil_func_get_param(from_bits, 0), g.f64, "value")))
            return fail("anvil_bits_double", g.ctx);
        anvil_type_t *u32 = anvil_type_u32(g.ctx);
        anvil_type_t *float_p[] = { g.f32 }, *word_p[] = { u32 };
        anvil_func_t *to_word = function(&g, "anvil_float_bits", u32, float_p, NULL, 1, true);
        if (!to_word || !anvil_build_ret(g.ctx, anvil_build_bitcast(g.ctx, anvil_func_get_param(to_word, 0), u32, "bits")))
            return fail("anvil_float_bits", g.ctx);
        anvil_func_t *from_word = function(&g, "anvil_bits_float", g.f32, word_p, NULL, 1, true);
        if (!from_word || !anvil_build_ret(g.ctx, anvil_build_bitcast(g.ctx, anvil_func_get_param(from_word, 0), g.f32, "value")))
            return fail("anvil_bits_float", g.ctx);
    }

    char *output = NULL;
    size_t length = 0;
    if (optimize && (anvil_ctx_set_opt_level(g.ctx, ANVIL_OPT_STANDARD) != ANVIL_OK || anvil_module_optimize(g.mod) != ANVIL_OK))
        return fail("optimize", g.ctx);
    if (anvil_module_codegen(g.mod, &output, &length) != ANVIL_OK)
        return fail("codegen", g.ctx);
    FILE *out = fopen(argv[2], "w");
    if (!out || fwrite(output, 1, length, out) != length || fclose(out) != 0)
        return fail("cannot write output", NULL);
    free(output);
    anvil_module_destroy(g.mod);
    anvil_ctx_destroy(g.ctx);
    return 0;
}
