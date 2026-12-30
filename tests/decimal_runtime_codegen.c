/* Generates functions that perform decimal operations (anvil_build_decimal_*)
 * on operands of every encoding, the shapes of decimal_shapes.h, and decimal
 * constants, for one target, at -O0 or at the optimization level named
 * (-O2: the integer expansion of small packed operations);
 * tests/decimal_runtime_shim.c, compiled by the platform C compiler, calls
 * them and checks the bytes, linked with runtime/anvil_decimal.c. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include "decimal_shapes.h"

#include "target_name.h"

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

static anvil_type_t *shape_type(gen_t *g, shape_operand_t operand)
{
    return operand.is_signed ? anvil_type_decimal_packed(g->ctx, operand.precision, operand.scale)
                             : anvil_type_decimal_unsigned(g->ctx, ANVIL_DECIMAL_PACKED, operand.precision, operand.scale);
}

/* int32_t dec_shape(int32_t index, void *d, const void *a, const void *b): decimal_shapes[index]'s operation. */
static bool shapes(gen_t *g)
{
    anvil_type_t *params[] = { g->i32, g->bytes, g->bytes, g->bytes };
    anvil_func_t *func = function(g, "dec_shape", g->i32, params, 4);
    if (!func)
        return false;
    anvil_value_t *index = anvil_func_get_param(func, 0), *d = anvil_func_get_param(func, 1);
    anvil_value_t *a = anvil_func_get_param(func, 2), *b = anvil_func_get_param(func, 3);
    for (size_t i = 0; i < DECIMAL_SHAPES; i++) {
        const decimal_shape_t *shape = &decimal_shapes[i];
        anvil_block_t *operation = anvil_block_create(func, "operation"), *next = anvil_block_create(func, "next");
        anvil_value_t *chosen = anvil_build_cmp_eq(g->ctx, index, anvil_const_i32(g->ctx, (int32_t)i), "chosen");
        if (!operation || !next || !chosen || !anvil_build_br_cond(g->ctx, chosen, operation, next))
            return false;
        anvil_set_insert_point(g->ctx, operation);
        anvil_value_t *result = NULL;
        switch (shape->operation) {
        case SHAPE_ADD:
        case SHAPE_SUB:
            result = (shape->operation == SHAPE_ADD ? anvil_build_decimal_add : anvil_build_decimal_sub)(
                g->ctx, d, shape_type(g, shape->d), a, shape_type(g, shape->a), b, shape_type(g, shape->b), "overflow");
            break;
        case SHAPE_COMPARE:
            result = anvil_build_decimal_compare(g->ctx, a, shape_type(g, shape->a), b, shape_type(g, shape->b), "order");
            break;
        default:
            result = anvil_build_decimal_move(g->ctx, d, shape_type(g, shape->d), a, shape_type(g, shape->a), "overflow");
            break;
        }
        if (!result || !anvil_build_ret(g->ctx, result))
            return false;
        anvil_set_insert_point(g->ctx, next);
    }
    return anvil_build_ret(g->ctx, anvil_const_i32(g->ctx, 0));
}

static bool constant(gen_t *g, const char *name, anvil_type_t *type, const char *literal)
{
    anvil_value_t *global = anvil_module_add_global(g->mod, name, type, ANVIL_LINK_EXTERNAL);
    anvil_value_t *value = anvil_const_decimal(g->ctx, type, literal);
    return global && value && anvil_global_set_initializer(global, value);
}

int main(int argc, char **argv)
{
    if (argc != 3 && !(argc == 4 && strcmp(argv[3], "-O2") == 0))
        return fail("usage: decimal_runtime_codegen <target> <out.s> [-O2]", NULL);
    static const struct {
        const char *name;
        anvil_arch_t arch;
        anvil_abi_t abi;
        const char *cpu;
    } targets[] = {
        { "x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, NULL },         { "i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, NULL },
        { "aarch64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, NULL },         { "ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, NULL },
        { "ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, NULL },           { "ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, NULL },
        { "win64", ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, NULL },            { "ppc64-power8", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "power8" },
        { "ppc64le-power8", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "power8" }, { "ppc64-power9", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "power9" },
        { "ppc64le-power9", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "power9" },
        { "m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, NULL },
    };
    /* A name, or one followed by '-' and a CPU model (m68k-5206). */
    size_t chosen = sizeof targets / sizeof targets[0];
    const char *cpu_name = NULL;
    for (size_t i = 0; i < sizeof targets / sizeof targets[0]; i++) {
        const char *named;
        if (target_name_matches(argv[1], targets[i].name, &named)) {
            chosen = i;
            cpu_name = named ? named : targets[i].cpu;
        }
    }
    if (chosen == sizeof targets / sizeof targets[0])
        return fail("unknown target", NULL);
    gen_t g = { anvil_ctx_create_for_target(targets[chosen].arch, NULL), NULL, NULL, NULL, NULL };
    if (!g.ctx || (targets[chosen].abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(g.ctx, targets[chosen].abi) != ANVIL_OK))
        return fail("no context", g.ctx);
    anvil_cpu_model_t cpu;
    if (cpu_name && (!anvil_cpu_model_lookup(targets[chosen].arch, cpu_name, &cpu) || anvil_ctx_set_cpu(g.ctx, cpu) != ANVIL_OK))
        return fail("no such CPU", g.ctx);
    if (argc == 4 && anvil_ctx_set_opt_level(g.ctx, ANVIL_OPT_STANDARD) != ANVIL_OK)
        return fail("no optimization level", g.ctx);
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
    anvil_type_t *packed_25_20 = anvil_type_decimal_packed(g.ctx, 25, 20);
    anvil_type_t *packed_3_0 = anvil_type_decimal_packed(g.ctx, 3, 0);
    anvil_type_t *packed_5_0 = anvil_type_decimal_packed(g.ctx, 5, 0);
    anvil_type_t *zoned_6_1 = anvil_type_decimal_zoned(g.ctx, 6, 1);
    anvil_type_t *unsigned_ascii_4_0 = anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 4, 0);
    anvil_type_t *unsigned_zoned_4_0 = anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_ZONED, 4, 0);
    bool ok = g.mod && binary(&g, "dec_add", anvil_build_decimal_add, packed_7_2, ascii_5_1, unsigned_4_0) &&
              binary(&g, "dec_sub", anvil_build_decimal_sub, zoned_9_3, packed_7_2, ascii_5_1) &&
              binary(&g, "dec_mul", anvil_build_decimal_mul, packed_15_3, packed_7_2, ascii_5_1) &&
              binary(&g, "dec_div", anvil_build_decimal_div, packed_9_4, packed_7_2, packed_5_3) &&
              binary(&g, "dec_add_packed", anvil_build_decimal_add, packed_9_4, packed_7_2, packed_5_3) &&
              binary(&g, "dec_sub_packed", anvil_build_decimal_sub, unsigned_3_0, packed_7_2, packed_5_3) &&
              binary(&g, "dec_add_wide", anvil_build_decimal_add, packed_18_2, packed_18_2, packed_7_2) &&
              binary(&g, "dec_add_shift_left", anvil_build_decimal_add, packed_25_20, packed_3_0, packed_3_0) &&
              binary(&g, "dec_add_shift_right", anvil_build_decimal_add, packed_5_0, packed_25_20, packed_25_20) &&
              binary(&g, "dec_add_truncate", anvil_build_decimal_add, packed_3_0, packed_7_2, packed_5_3);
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
        func = ok ? function(&g, "dec_compare_packed", g.i32, params, 2) : NULL;
        result = func ? anvil_build_decimal_compare(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), packed_5_3, "order")
                      : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        func = ok ? function(&g, "dec_move_zoned", g.i32, params, 2) : NULL;
        result = func ? anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), zoned_9_3, anvil_func_get_param(func, 1), packed_7_2, "overflow")
                      : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        static const struct {
            const char *name;
            int dst;
            int src;
        } moves[] = { { "dec_move_from_zoned", 0, 1 },     { "dec_move_to_ascii", 2, 3 },    { "dec_move_to_zoned_unsigned", 4, 3 },
                      { "dec_move_to_ascii_signed", 5, 3 }, { "dec_move_packed_up", 6, 3 },   { "dec_move_packed_down", 7, 3 },
                      { "dec_move_packed_unsigned", 8, 3 },  { "dec_move_packed_wide", 9, 3 } };
        anvil_type_t *move_types[] = { packed_7_2,
                                       zoned_6_1,
                                       unsigned_ascii_4_0,
                                       packed_7_2,
                                       unsigned_zoned_4_0,
                                       ascii_5_1,
                                       anvil_type_decimal_packed(g.ctx, 9, 4),
                                       anvil_type_decimal_packed(g.ctx, 4, 1),
                                       anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_PACKED, 5, 2),
                                       anvil_type_decimal_packed(g.ctx, 25, 20) };
        for (size_t m = 0; ok && m < sizeof moves / sizeof moves[0]; m++) {
            func = function(&g, moves[m].name, g.i32, params, 2);
            result = func ? anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), move_types[moves[m].dst], anvil_func_get_param(func, 1),
                                                     move_types[moves[m].src], "overflow")
                          : NULL;
            ok = result && anvil_build_ret(g.ctx, result);
        }
        func = ok ? function(&g, "dec_to_int", g.i64, params, 1) : NULL;
        result = func ? anvil_build_decimal_to_int(g.ctx, anvil_func_get_param(func, 0), packed_18_2, "digits") : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
        anvil_type_t *from_params[] = { g.bytes, g.i64 };
        func = ok ? function(&g, "dec_from_int", g.i32, from_params, 2) : NULL;
        result = func ? anvil_build_decimal_from_int(g.ctx, anvil_func_get_param(func, 0), packed_15_3, anvil_func_get_param(func, 1), "overflow")
                      : NULL;
        ok = result && anvil_build_ret(g.ctx, result);
    }
    ok = ok && shapes(&g) && constant(&g, "dec_packed", anvil_type_decimal_packed(g.ctx, 5, 2), "-123.45") &&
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
