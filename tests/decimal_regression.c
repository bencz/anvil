/* Decimal types and operations (doc/IR.md, "Decimal types" and "Decimal
 * arithmetic"): signed and unsigned types are distinct; a constant's bytes
 * follow its encoding on every target (GNU data and HLASM); the builder
 * refuses operands past the digits an operation takes; the operations call
 * the run-time routines on every target, and on the SystemZ family are the
 * decimal instructions where they take the operands, the routine
 * otherwise.  tests/run_decimal_runtime.sh runs the operations. */
#include "anvil/anvil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

static const struct {
    anvil_arch_t arch;
    const char *name;
} all[] = { { ANVIL_ARCH_X86_64, "x86-64" }, { ANVIL_ARCH_X86, "i386" },   { ANVIL_ARCH_ARM64, "ARM64" },   { ANVIL_ARCH_PPC32, "ppc32" },
            { ANVIL_ARCH_PPC64, "ppc64" },   { ANVIL_ARCH_PPC64LE, "ppc64le" }, { ANVIL_ARCH_S370, "S/370" }, { ANVIL_ARCH_S370_XA, "S/370-XA" },
            { ANVIL_ARCH_S390, "S/390" },    { ANVIL_ARCH_ZARCH, "z/Architecture" } };

static bool mainframe(anvil_arch_t arch)
{
    return arch == ANVIL_ARCH_S370 || arch == ANVIL_ARCH_S370_XA || arch == ANVIL_ARCH_S390 || arch == ANVIL_ARCH_ZARCH;
}

static char *codegen(anvil_module_t *module)
{
    char *assembly = NULL;
    size_t length = 0;
    return anvil_module_codegen(module, &assembly, &length) == ANVIL_OK ? assembly : NULL;
}

/* The constants' bytes: GNU data as .byte lines, HLASM as DC X. */
static void test_constants(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch);
    anvil_module_t *module = anvil_module_create(ctx, "constants");
    anvil_type_t *packed = anvil_type_decimal_packed(ctx, 4, 1);
    anvil_type_t *unsigned_packed = anvil_type_decimal_unsigned(ctx, ANVIL_DECIMAL_PACKED, 4, 1);
    anvil_type_t *ascii = anvil_type_decimal(ctx, ANVIL_DECIMAL_ZONED_ASCII, 3, 0);
    char message[160];
    snprintf(message, sizeof message, "%s: signed and unsigned decimals are distinct types", name);
    CHECK(packed != unsigned_packed && anvil_type_decimal_is_signed(packed) && !anvil_type_decimal_is_signed(unsigned_packed), message);
    snprintf(message, sizeof message, "%s: an unsigned decimal has no negative constant", name);
    CHECK(anvil_const_decimal(ctx, unsigned_packed, "-1.5") == NULL, message);
    anvil_value_t *g1 = anvil_module_add_global(module, "minus", packed, ANVIL_LINK_EXTERNAL);
    anvil_value_t *g2 = anvil_module_add_global(module, "magnitude", unsigned_packed, ANVIL_LINK_EXTERNAL);
    anvil_value_t *g3 = anvil_module_add_global(module, "text", ascii, ANVIL_LINK_EXTERNAL);
    anvil_value_t *g4 = anvil_module_add_global(module, "zero", packed, ANVIL_LINK_EXTERNAL);
    CHECK(anvil_global_set_initializer(g1, anvil_const_decimal(ctx, packed, "-12.3")) &&
              anvil_global_set_initializer(g2, anvil_const_decimal(ctx, unsigned_packed, "12.3")) &&
              anvil_global_set_initializer(g3, anvil_const_decimal(ctx, ascii, "-7")) && anvil_global_set_initializer(g4, anvil_const_zero(ctx, packed)),
          "decimal globals take constants");
    char *assembly = codegen(module);
    snprintf(message, sizeof message, "%s: decimal constants have their encoding's bytes", name);
    if (mainframe(arch))
        CHECK(assembly && strstr(assembly, "DC    X'00123D'") && strstr(assembly, "DC    X'00123F'") && strstr(assembly, "DC    X'303077'") &&
                  strstr(assembly, "DC    X'00000C'"),
              message);
    else
        CHECK(assembly && strstr(assembly, ".byte 0x0\n\t.byte 0x12\n\t.byte 0x3d") && strstr(assembly, ".byte 0x0\n\t.byte 0x12\n\t.byte 0x3f") &&
                  strstr(assembly, ".byte 0x30\n\t.byte 0x30\n\t.byte 0x77") && strstr(assembly, ".byte 0x0\n\t.byte 0x0\n\t.byte 0xc"),
              message);
    if (!assembly || !(strstr(assembly, "0x3d") || strstr(assembly, "X'00123D'")))
        fprintf(stderr, "%s\n", assembly ? assembly : "(no code)");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

typedef anvil_value_t *(*binary_build)(anvil_ctx_t *, anvil_value_t *, anvil_type_t *, anvil_value_t *, anvil_type_t *, anvil_value_t *,
                                       anvil_type_t *, const char *);

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_type_t *bytes;
    anvil_type_t *i32;
    anvil_type_t *i64;
    int functions;
} gen_t;

static anvil_func_t *function(gen_t *g, anvil_type_t *ret, anvil_type_t **params, size_t count)
{
    char name[32];
    snprintf(name, sizeof name, "f%d", g->functions++);
    anvil_func_t *func = anvil_func_create(g->module, name, anvil_type_func(g->ctx, ret, params, count, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(g->ctx, anvil_func_get_entry(func));
    return func;
}

static void binary(gen_t *g, binary_build build, anvil_type_t *d, anvil_type_t *a, anvil_type_t *b)
{
    anvil_type_t *params[] = { g->bytes, g->bytes, g->bytes };
    anvil_func_t *func = function(g, g->i32, params, 3);
    anvil_build_ret(g->ctx, build(g->ctx, anvil_func_get_param(func, 0), d, anvil_func_get_param(func, 1), a, anvil_func_get_param(func, 2), b, "r"));
}

static gen_t generator(anvil_arch_t arch)
{
    gen_t g = { anvil_ctx_create_for_target(arch), NULL, NULL, NULL, NULL, 0 };
    g.module = anvil_module_create(g.ctx, "decimal");
    g.bytes = anvil_type_ptr(g.ctx, anvil_type_i8(g.ctx));
    g.i32 = anvil_type_i32(g.ctx);
    g.i64 = anvil_type_i64(g.ctx);
    return g;
}

static void test_builder_limits(void)
{
    gen_t g = generator(ANVIL_ARCH_X86_64);
    anvil_type_t *params[] = { g.bytes, g.bytes };
    anvil_func_t *func = function(&g, g.i32, params, 2);
    anvil_value_t *p = anvil_func_get_param(func, 0);
    anvil_type_t *wide = anvil_type_decimal_packed(g.ctx, 32, 0);
    anvil_type_t *nineteen = anvil_type_decimal_packed(g.ctx, 19, 0);
    anvil_type_t *fine = anvil_type_decimal_packed(g.ctx, 31, 0);
    CHECK(anvil_build_decimal_move(g.ctx, p, fine, anvil_func_get_param(func, 1), wide, "m") == NULL, "an operand of 32 digits is refused");
    CHECK(anvil_build_decimal_to_int(g.ctx, p, nineteen, "i") == NULL, "a conversion to an integer takes 18 digits at most");
    CHECK(anvil_build_decimal_move(g.ctx, p, fine, anvil_const_i32(g.ctx, 1), fine, "m") == NULL, "an operand is a pointer");
    CHECK(anvil_build_decimal_from_int(g.ctx, p, fine, anvil_const_i32(g.ctx, 1), "m") == NULL, "a conversion takes an i64");
    anvil_value_t *moved = anvil_build_decimal_move(g.ctx, p, fine, anvil_func_get_param(func, 1), anvil_type_decimal_zoned(g.ctx, 5, 2), "m");
    CHECK(moved != NULL && anvil_build_ret(g.ctx, moved), "a move of 31 digits");
    char *assembly = codegen(g.module);
    CHECK(assembly && strstr(assembly, "__anvil_decimal_move"), "x86-64 calls the run-time routine");
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

/* Every target but the SystemZ family calls the routines. */
static void test_calls(anvil_arch_t arch, const char *name)
{
    gen_t g = generator(arch);
    anvil_type_t *packed = anvil_type_decimal_packed(g.ctx, 7, 2);
    binary(&g, anvil_build_decimal_add, packed, packed, packed);
    char *assembly = codegen(g.module);
    char message[160];
    snprintf(message, sizeof message, "%s: a decimal sum calls __anvil_decimal_add", name);
    CHECK(assembly && strstr(assembly, "__anvil_decimal_add"), message);
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

static bool has_all(const char *assembly, const char *const *lines, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (!assembly || !strstr(assembly, lines[i]))
            return false;
    return true;
}

/* The SystemZ family's decimal instructions, for the shapes they take; the routine for the others. */
static void test_systemz(anvil_arch_t arch, const char *name)
{
    gen_t g = generator(arch);
    bool z = arch == ANVIL_ARCH_ZARCH;
    anvil_type_t *packed_7_2 = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *packed_8_0 = anvil_type_decimal_packed(g.ctx, 8, 0);
    anvil_type_t *packed_5_3 = anvil_type_decimal_packed(g.ctx, 5, 3);
    anvil_type_t *zoned_6_1 = anvil_type_decimal_zoned(g.ctx, 6, 1);
    anvil_type_t *unsigned_4_0 = anvil_type_decimal_unsigned(g.ctx, ANVIL_DECIMAL_PACKED, 4, 0);
    anvil_type_t *packed_31 = anvil_type_decimal_packed(g.ctx, 31, 0);
    anvil_type_t *ascii = anvil_type_decimal(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 5, 0);
    binary(&g, anvil_build_decimal_add, packed_8_0, packed_7_2, zoned_6_1);
    binary(&g, anvil_build_decimal_sub, zoned_6_1, packed_7_2, unsigned_4_0);
    binary(&g, anvil_build_decimal_mul, unsigned_4_0, packed_7_2, packed_5_3);
    binary(&g, anvil_build_decimal_div, packed_7_2, packed_7_2, packed_5_3);
    binary(&g, anvil_build_decimal_add, packed_31, packed_31, packed_31);
    binary(&g, anvil_build_decimal_add, packed_7_2, ascii, packed_7_2);
    anvil_type_t *params[] = { g.bytes, g.bytes };
    anvil_func_t *func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_compare(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), zoned_6_1, "c"));
    func = function(&g, g.i64, params, 1);
    anvil_build_ret(g.ctx, anvil_build_decimal_to_int(g.ctx, anvil_func_get_param(func, 0), packed_8_0, "i"));
    anvil_type_t *from_params[] = { g.bytes, g.i64 };
    func = function(&g, g.i32, from_params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_from_int(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), "f"));
    char *assembly = codegen(g.module);
    char message[200];
    /* add: the zoned operand packed, both aligned to scale 2 (SRP 1), AP, then the sum truncated to scale 0
     * (SRP 62: right by 2) and stored into 5 bytes, the pad nibble of an even precision checked. */
    static const char *const add[] = { "ZAP   0(16,R14),0(4,", "PACK  16(16,R14),0(6,", "ZAP   16(16,R14),16(16,R14)", "SRP   16(16,R14),1,0",
                                       "AP    0(16,R14),16(16,R14)", "SRP   0(16,R14),62,0", "CLC   0(11,R14),32(R14)", "TM    11(R14),X'F0'",
                                       "NI    0(R" };
    snprintf(message, sizeof message, "%s: a decimal sum in ZAP, PACK, SRP, AP and a checked MVC", name);
    CHECK(has_all(assembly, add, sizeof add / sizeof add[0]), message);
    static const char *const sub[] = { "SP    0(16,R14),16(16,R14)", "OI    31(R14),X'0F'", "UNPK  0(6,", "ZAP   32(4,R14),32(4,R14)" };
    snprintf(message, sizeof message, "%s: a difference with an unsigned operand, into a zoned receiver", name);
    CHECK(has_all(assembly, sub, sizeof sub / sizeof sub[0]), message);
    static const char *const mul[] = { "MP    0(16,R14),16(3,R14)", "SRP   0(16,R14),59,0", "OI    2(R" };
    snprintf(message, sizeof message, "%s: a product in MP into an unsigned receiver", name);
    CHECK(has_all(assembly, mul, sizeof mul / sizeof mul[0]), message);
    static const char *const div[] = { "ZAP   16(3,R14),0(3,", "DP    0(16,R14),16(3,R14)", "SRP   0(16,R14),3,0" };
    snprintf(message, sizeof message, "%s: a quotient in DP, the divisor tested for zero first", name);
    CHECK(has_all(assembly, div, sizeof div / sizeof div[0]) && strstr(assembly, "_Z0\n") != NULL, message);
    snprintf(message, sizeof message, "%s: a comparison in CP", name);
    CHECK(assembly && strstr(assembly, "CP    0(16,R14),16(16,R14)"), message);
    snprintf(message, sizeof message, "%s: operands of 31 digits and ASCII zoned ones call the routines", name);
    CHECK(assembly && strstr(assembly, "ALIAS C'__anvil_decimal_add'"), message);
    snprintf(message, sizeof message, "%s: an 8-digit decimal to an integer by %s", name, z ? "CVBG" : "CVB");
    CHECK(assembly && strstr(assembly, z ? "CVBG  R0,0(,R14)" : "CVB   R0,8(,R14)") != NULL, message);
    snprintf(message, sizeof message, "%s: from an integer by %s", name, z ? "CVDG" : "the routine (a register pair)");
    CHECK(assembly && (z ? strstr(assembly, "CVDG  R") != NULL : strstr(assembly, "ALIAS C'__anvil_decimal_from_int'") != NULL), message);
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

/* A 9-digit decimal on a target of 32-bit registers: CVB, the high word of the i64 its sign. */
static void test_cvb(void)
{
    gen_t g = generator(ANVIL_ARCH_S390);
    anvil_type_t *params[] = { g.bytes };
    anvil_func_t *func = function(&g, g.i64, params, 1);
    anvil_build_ret(g.ctx, anvil_build_decimal_to_int(g.ctx, anvil_func_get_param(func, 0), anvil_type_decimal_zoned(g.ctx, 9, 2), "i"));
    char *assembly = codegen(g.module);
    CHECK(assembly && strstr(assembly, "PACK  0(16,R14),0(9,") && strstr(assembly, "CVB   R0,8(,R14)") && strstr(assembly, "SRA"),
          "S/390: a zoned decimal of 9 digits by PACK and CVB, its sign extended");
    CHECK(assembly && !strstr(assembly, "__anvil_decimal_to_int"), "S/390: no external reference to a routine the instructions replace at every call");
    if (!assembly || !strstr(assembly, "CVB   R0"))
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

int main(void)
{
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        test_constants(all[i].arch, all[i].name);
        if (mainframe(all[i].arch))
            test_systemz(all[i].arch, all[i].name);
        else
            test_calls(all[i].arch, all[i].name);
    }
    test_builder_limits();
    test_cvb();
    if (failures) {
        fprintf(stderr, "%d decimal regression check(s) failed\n", failures);
        return 1;
    }
    printf("decimal regression tests passed\n");
    return 0;
}
