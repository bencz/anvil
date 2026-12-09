/* Generates functions that perform decimal operations (anvil_build_decimal_*)
 * on operands of every encoding, and decimal constants, for one target;
 * tests/decimal_runtime_shim.c, compiled by the platform C compiler, calls
 * them and checks the bytes, linked with runtime/anvil_decimal.c. */
#include <anvil/anvil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char *message, anvil_ctx_t *ctx)
{
    fprintf(stderr, "decimal generator: %s%s%s\n", message, ctx ? ": " : "", ctx ? anvil_ctx_get_error(ctx) : "");
    return 1;
}

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    anvil_type_t *bytes;
    anvil_type_t *i32;
    anvil_type_t *i64;
} gen_t;

static anvil_func_t *function(gen_t *g, const char *name, anvil_type_t *ret, anvil_type_t **params, size_t count)
{
    anvil_type_t *type = anvil_type_func(g->ctx, ret, params, count, false);
    anvil_func_t *func = type ? anvil_func_create(g->mod, name, type, ANVIL_LINK_EXTERNAL) : NULL;
    if (func)
        anvil_set_insert_point(g->ctx, anvil_func_get_entry(func));
    return func;
}

typedef anvil_value_t *(*binary_build)(anvil_ctx_t *, anvil_value_t *, anvil_type_t *, anvil_value_t *, anvil_type_t *, anvil_value_t *,
                                       anvil_type_t *, const char *);

/* int32_t name(void *d, const void *a, const void *b). */
static bool binary(gen_t *g, const char *name, binary_build build, anvil_type_t *d, anvil_type_t *a, anvil_type_t *b)
{
    anvil_type_t *params[] = { g->bytes, g->bytes, g->bytes };
    anvil_func_t *func = function(g, name, g->i32, params, 3);
    anvil_value_t *result = func ? build(g->ctx, anvil_func_get_param(func, 0), d, anvil_func_get_param(func, 1), a,
                                         anvil_func_get_param(func, 2), b, "overflow")
                                 : NULL;
    return result && anvil_build_ret(g->ctx, result);
}

static bool constant(gen_t *g, const char *name, anvil_type_t *type, const char *literal)
{
    anvil_value_t *global = anvil_module_add_global(g->mod, name, type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *value = anvil_const_decimal(g->ctx, type, literal);
    return global && value && anvil_global_set_initializer(global, value);
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return fail("usage: decimal_runtime_codegen <target> <out.s>", NULL);
    static const struct {
        const char *name;
        anvil_arch_t arch;
        anvil_abi_t abi;
    } targets[] = {
        { "x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT }, { "i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT },
        { "aarch64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT }, { "ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT },
        { "ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT },   { "ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT },
        { "win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64 },
    };
    size_t chosen = sizeof targets / sizeof targets[0];
    for (size_t i = 0; i < sizeof targets / sizeof targets[0]; i++)
        if (strcmp(argv[1], targets[i].name) == 0)
            chosen = i;
    if (chosen == sizeof targets / sizeof targets[0])
        return fail("unknown target", NULL);
    gen_t g = { anvil_ctx_create_for_target(targets[chosen].arch), NULL, NULL, NULL, NULL };
    if (!g.ctx || (targets[chosen].abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(g.ctx, targets[chosen].abi) != ANVIL_OK))
        return fail("no context", g.ctx);
    g.mod = anvil_module_create(g.ctx, "decimal");
    g.bytes = anvil_type_ptr(g.ctx, anvil_type_i8(g.ctx));
    g.i32 = anvil_type_i32(g.ctx);
    g.i64 = anvil_type_i64(g.ctx);
    anvil_type_t *packed_7_2 = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *packed_15_3 = anvil_type_decimal_packed(g.ctx, 15, 3);
    anvil_type_t *packed_9_4 = anvil_type_decimal_packed(g.ctx, 9, 4);
    anvil_type_t *packed_5_3 = anvil_type_decimal_packed(g.ctx, 5, 3);
    anvil_type_t *packed_18_2 = anvil_type_decimal_packed(g.ctx, 18, 2);
    anvil_type_t *zoned_9_3 = anvil_type_decimal_zoned(g.ctx, 9, 3);
    anvil_type_t *ascii_5_1 = anvil_type_decimal(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 5, 1);
    anvil_type_t *ascii_6_2 = anvil_type_decimal(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 6, 2);
    anvil_type_t *unsigned_4_0 = anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_PACKED, 4, 0);
    anvil_type_t *unsigned_3_0 = anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_PACKED, 3, 0);
    bool ok = g.mod && binary(&g, "dec_add", anvil_build_decimal_add, packed_7_2, ascii_5_1, unsigned_4_0) &&
              binary(&g, "dec_sub", anvil_build_decimal_sub, zoned_9_3, packed_7_2, ascii_5_1) &&
              binary(&g, "dec_mul", anvil_build_decimal_mul, packed_15_3, packed_7_2, ascii_5_1) &&
              binary(&g, "dec_div", anvil_build_decimal_div, packed_9_4, packed_7_2, packed_5_3);
    if (ok) {
        anvil_type_t *params[] = { g.bytes, g.bytes };
        anvil_func_t *func = function(&g, "dec_move", g.i32, params, 2);
        anvil_value_t *result =
            func ? anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), unsigned_3_0, anvil_func_get_param(func, 1), ascii_6_2, "overflow")
                 : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        func = ok ? function(&g, "dec_compare", g.i32, params, 2) : NULL;
        result = func ? anvil_build_decimal_compare(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), ascii_5_1, "order")
                      : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        func = ok ? function(&g, "dec_to_int", g.i64, params, 1) : NULL;
        result = func ? anvil_build_decimal_to_int(g.ctx, anvil_func_get_param(func, 0), packed_18_2, "digits") : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        anvil_type_t *from_params[] = { g.bytes, g.i64 };
        func = ok ? function(&g, "dec_from_int", g.i32, from_params, 2) : NULL;
        result = func ? anvil_build_decimal_from_int(g.ctx, anvil_func_get_param(func, 0), packed_15_3, anvil_func_get_param(func, 1), "overflow")
                      : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
    }
    ok = ok && constant(&g, "dec_packed", anvil_type_decimal_packed(g.ctx, 5, 2), "-123.45") &&
         constant(&g, "dec_zoned", anvil_type_decimal_zoned(g.ctx, 4, 1), "12.5") &&
         constant(&g, "dec_ascii", anvil_type_decimal(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 4, 1), "-12.5") &&
         constant(&g, "dec_unsigned", anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_PACKED, 4, 0), "42");
    if (!ok)
        return fail("building the functions", g.ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(g.mod, &assembly, &length) != ANVIL_OK || !assembly)
        return fail("code generation", g.ctx);
    FILE *out = fopen(argv[2], "w");
    if (!out || fwrite(assembly, 1, length, out) != length || fclose(out) != 0)
        return fail("writing the assembly", NULL);
    free(assembly);
    anvil_module_destroy(g.mod);
    anvil_ctx_destroy(g.ctx);
    return 0;
}
