/* Decimal types and operations (doc/IR.md, "Decimal types" and "Decimal
 * arithmetic"): signed and unsigned types are distinct; a constant's bytes
 * follow its encoding on every target (GNU data and HLASM); the builder
 * refuses operands past the digits an operation takes; the operations call
 * the run-time routines, and on the SystemZ family and on POWER8 and later
 * are the decimal instructions where they take the operands, the routine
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
            { ANVIL_ARCH_S390, "S/390" },    { ANVIL_ARCH_ZARCH, "z/Architecture" }, { ANVIL_ARCH_M68K, "m68k" } };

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
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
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

static gen_t generator_abi(anvil_arch_t arch, anvil_abi_t abi)
{
    gen_t g = { anvil_ctx_create_for_target(arch, NULL), NULL, NULL, NULL, NULL, 0 };
    CHECK(abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(g.ctx, abi) == ANVIL_OK, "the context takes the ABI");
    g.module = anvil_module_create(g.ctx, "decimal");
    g.bytes = anvil_type_ptr(g.ctx, anvil_type_i8(g.ctx));
    g.i32 = anvil_type_i32(g.ctx);
    g.i64 = anvil_type_i64(g.ctx);
    return g;
}

static gen_t generator(anvil_arch_t arch)
{
    return generator_abi(arch, ANVIL_ABI_DEFAULT);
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

/* A target without decimal instructions calls the routines (PowerPC's default 64-bit big-endian CPU has no BCD
 * instructions; ppc64le's is a POWER8, test_power). */
static void test_calls(anvil_arch_t arch, const char *name)
{
    gen_t g = generator(arch);
    anvil_type_t *packed = anvil_type_decimal_packed(g.ctx, 7, 2);
    binary(&g, anvil_build_decimal_add, packed, packed, packed);
    char *assembly = codegen(g.module);
    char message[160];
    snprintf(message, sizeof message, "%s: a decimal sum calls __anvil_decimal_add", name);
    CHECK(assembly && strstr(assembly, "__anvil_decimal_add") && !strstr(assembly, "bcdadd"), message);
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

/* POWER's BCD instructions by the CPU model's features (and 64-bit registers: `isa` 0 for a 32-bit target): none
 * before POWER8; bcdadd. and bcdsub. (sums, differences, comparisons of packed operands) on POWER8; and the zoned and
 * integer conversions on POWER9 (both need the direct moves).  A move between packed operands needs none (every 64-bit CPU); products and
 * quotients call the routines on every one. */
static void test_power(anvil_arch_t arch, const char *name, const char *cpu_name, int isa)
{
    gen_t g = generator(arch);
    char message[200];
    snprintf(message, sizeof message, "%s %s: a CPU model", name, cpu_name);
    CHECK(anvil_ctx_set_cpu_by_name(g.ctx, cpu_name) == ANVIL_OK, message);
    anvil_type_t *packed_7_2 = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *packed_5_3 = anvil_type_decimal_packed(g.ctx, 5, 3);
    anvil_type_t *ascii = anvil_type_decimal(g.ctx, ANVIL_DECIMAL_ZONED_ASCII, 6, 1);
    binary(&g, anvil_build_decimal_add, packed_7_2, packed_7_2, packed_5_3);
    binary(&g, anvil_build_decimal_sub, packed_5_3, packed_7_2, packed_7_2);
    binary(&g, anvil_build_decimal_add, ascii, packed_7_2, ascii);
    binary(&g, anvil_build_decimal_mul, packed_7_2, packed_7_2, packed_5_3);
    anvil_type_t *params[] = { g.bytes, g.bytes };
    anvil_func_t *func = function(&g, g.i64, params, 1);
    anvil_build_ret(g.ctx, anvil_build_decimal_to_int(g.ctx, anvil_func_get_param(func, 0), packed_7_2, "i"));
    func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), packed_5_3, anvil_func_get_param(func, 1), packed_7_2, "m"));
    char *assembly = codegen(g.module);
    bool p8 = isa >= 8, p9 = isa >= 9;
    bool word64 = arch != ANVIL_ARCH_PPC32;
    snprintf(message, sizeof message, "%s %s: a move between packed decimals %s", name, cpu_name, word64 ? "in registers" : "calls the routine");
    CHECK(assembly && (strstr(assembly, "bl __anvil_decimal_move") == NULL) == word64, message);
    snprintf(message, sizeof message, "%s %s: the frame slot is read and written without ldbrx/stdbrx (not every CPU has them)", name, cpu_name);
    CHECK(assembly && strstr(assembly, "ldbrx") == NULL && strstr(assembly, "stdbrx") == NULL, message);
    snprintf(message, sizeof message, "%s %s: packed sums and differences %s", name, cpu_name, p8 ? "in bcdadd. and bcdsub." : "call the routines");
    CHECK(assembly && (strstr(assembly, "bcdadd. %v0, %v0, %v1, 0") != NULL) == p8 && (strstr(assembly, "bcdsub.") != NULL) == p8, message);
    snprintf(message, sizeof message, "%s %s: zoned operands and integers %s", name, cpu_name, p9 ? "in bcdcfz., bcdctz. and bcdctsq." : "call the routines");
    CHECK(assembly && (strstr(assembly, "bcdcfz. %v0, %v0, 0") != NULL) == p9 && (strstr(assembly, "bcdctz. %v0, %v0, 0") != NULL) == p9 &&
              (strstr(assembly, "bcdctsq.") != NULL) == p9 && (strstr(assembly, "bl __anvil_decimal_to_int") == NULL) == p9,
          message);
    snprintf(message, sizeof message, "%s %s: a product calls the routine (POWER has no decimal multiply)", name, cpu_name);
    CHECK(assembly && strstr(assembly, "bl __anvil_decimal_mul"), message);
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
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
    /* Assembler XF (S/370) has no ALIAS: a routine's renamed external
     * stands alone ('$' and a hash). */
    const char *routine_add = arch == ANVIL_ARCH_S370 ? "         EXTRN $" : "ALIAS C'__anvil_decimal_add'";
    const char *routine_from_int = arch == ANVIL_ARCH_S370 ? "         EXTRN $" : "ALIAS C'__anvil_decimal_from_int'";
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
                                       "AP    0(16,R14),16(16,R14)", "SRP   0(16,R14),62,0", "CLC   0(11,R14),32(R14)", "TM    11(R14),240",
                                       "NI    0(R" };
    snprintf(message, sizeof message, "%s: a decimal sum in ZAP, PACK, SRP, AP and a checked MVC", name);
    CHECK(has_all(assembly, add, sizeof add / sizeof add[0]), message);
    static const char *const sub[] = { "SP    0(16,R14),16(16,R14)", "OI    31(R14),15", "UNPK  0(6,", "ZAP   32(4,R14),32(4,R14)" };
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
    CHECK(assembly && strstr(assembly, routine_add), message);
    snprintf(message, sizeof message, "%s: an 8-digit decimal to an integer by %s", name, z ? "CVBG" : "CVB");
    CHECK(assembly && strstr(assembly, z ? "CVBG  R0,0(,R14)" : "CVB   R0,8(,R14)") != NULL, message);
    snprintf(message, sizeof message, "%s: from an integer by %s", name, z ? "CVDG" : "the routine (a register pair)");
    CHECK(assembly && (z ? strstr(assembly, "CVDG  R") != NULL : strstr(assembly, routine_from_int) != NULL), message);
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

/* CP's result -1, 0 or 1: loaded on condition from the z13 (load on condition 2), through branches before it. */
static void test_systemz_compare(anvil_arch_t arch, anvil_abi_t abi, const char *name, const char *cpu_name)
{
    gen_t g = generator_abi(arch, abi);
    bool z13 = cpu_name != NULL;
    char message[200];
    /* S/370 and S/370-XA run no z/Architecture model. */
    if (z13 && anvil_ctx_set_cpu_by_name(g.ctx, cpu_name) != ANVIL_OK) {
        anvil_module_destroy(g.module);
        anvil_ctx_destroy(g.ctx);
        return;
    }
    anvil_type_t *packed_7_2 = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *packed_9_0 = anvil_type_decimal_packed(g.ctx, 9, 0);
    anvil_type_t *params[] = { g.bytes, g.bytes };
    anvil_func_t *func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_compare(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), packed_9_0, "c"));
    char *assembly = codegen(g.module);
    /* Linux s390x prints the GNU syntax: lower case, %r registers, labels ending in a colon. */
    bool gnu = abi == ANVIL_ABI_SYSV;
    const char *compare = gnu ? "cp\t0(16,%r14),16(16,%r14)" : "CP    0(16,R14),16(16,R14)";
    const char *low = gnu ? "locghi\t%r0,-1,4" : arch == ANVIL_ARCH_ZARCH ? "LOCGHI R0,-1,4" : "LOCHI R0,-1,4";
    const char *high = gnu ? "locghi\t%r0,1,2" : arch == ANVIL_ARCH_ZARCH ? "LOCGHI R0,1,2" : "LOCHI R0,1,2";
    bool loaded = assembly && strstr(assembly, low) && strstr(assembly, high);
    bool any_loaded = assembly && (strstr(assembly, low) || strstr(assembly, high));
    bool branches = assembly && strstr(assembly, gnu ? "_L0:" : "_L0\n") && strstr(assembly, gnu ? "_H0:" : "_H0\n");
    snprintf(message, sizeof message, "%s %s: a comparison's result %s", name, z13 ? cpu_name : "default CPU",
             z13 ? "loaded on condition" : "through branches");
    CHECK(assembly && strstr(assembly, compare) && (z13 ? loaded && !branches : branches && !any_loaded), message);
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

/* The zero of a record holding a decimal: the decimal's own zero (a sign), not zero bytes. */
static void test_record_zero(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "zero");
    anvil_type_t *fields[] = { anvil_type_decimal_packed(ctx, 3, 0), anvil_type_i32(ctx) };
    anvil_type_t *record = anvil_type_struct(ctx, "amount", fields, 2);
    anvil_value_t *global = anvil_module_add_global(module, "amount", record, ANVIL_LINK_EXTERNAL);
    char message[160];
    snprintf(message, sizeof message, "%s: a record's zero holds a decimal zero", name);
    CHECK(global && anvil_global_set_initializer(global, anvil_const_zero(ctx, record)), message);
    /* An array of unsigned decimals (each F-signed), a union whose first member is an ASCII zoned decimal, a record
     * nested in a record, an empty array. */
    anvil_type_t *magnitudes = anvil_type_array(ctx, anvil_type_decimal_unsigned(ctx, ANVIL_DECIMAL_PACKED, 2, 0), 3);
    anvil_type_t *members[] = { anvil_type_decimal(ctx, ANVIL_DECIMAL_ZONED_ASCII, 2, 0), anvil_type_i16(ctx) };
    anvil_type_t *either = anvil_type_named_struct(ctx, "either");
    CHECK(either && anvil_type_union_set_body(either, members, 2), "a union type");
    anvil_type_t *outer_fields[] = { record, anvil_type_array(ctx, fields[0], 0) };
    anvil_type_t *outer = anvil_type_struct(ctx, "outer", outer_fields, 2);
    anvil_type_t *shapes[] = { magnitudes, either, outer };
    static const char *const names[] = { "magnitudes", "either", "outer" };
    for (size_t i = 0; i < 3; i++) {
        anvil_value_t *g = anvil_module_add_global(module, names[i], shapes[i], ANVIL_LINK_EXTERNAL);
        CHECK(g && anvil_global_set_initializer(g, anvil_const_zero(ctx, shapes[i])), message);
    }
    char *assembly = codegen(module);
    CHECK(assembly && (mainframe(arch) ? strstr(assembly, "DC    X'000C'") != NULL : strstr(assembly, ".byte 0x0\n\t.byte 0xc") != NULL), message);
    snprintf(message, sizeof message, "%s: zeros of an array, a union and a nested record holding decimals", name);
    if (mainframe(arch))
        CHECK(assembly && strstr(assembly, "DC    X'000F'\n") && strstr(assembly, "DC    X'3030'"), message);
    else
        CHECK(assembly && strstr(assembly, ".byte 0x0\n\t.byte 0xf\n\t.byte 0x0\n\t.byte 0xf\n\t.byte 0x0\n\t.byte 0xf") &&
                  strstr(assembly, ".byte 0x30\n\t.byte 0x30"),
              message);
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Moves on S/390 (zoned in and out, PACK and UNPK), a quotient whose dividend shifts right, a zoned receiver past
 * UNPK's 16 bytes calling the routine; and a function past one base register's reach, whose branches go through R15
 * while the operation's result stays in R0. */
static void test_systemz_shapes(void)
{
    gen_t g = generator(ANVIL_ARCH_S390);
    anvil_type_t *packed_7_2 = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *zoned_6_1 = anvil_type_decimal_zoned(g.ctx, 6, 1);
    anvil_type_t *zoned_17 = anvil_type_decimal_zoned(g.ctx, 17, 0);
    anvil_type_t *packed_9_4 = anvil_type_decimal_packed(g.ctx, 9, 4);
    anvil_type_t *packed_3_0 = anvil_type_decimal_packed(g.ctx, 3, 0);
    anvil_type_t *params[] = { g.bytes, g.bytes };
    anvil_func_t *func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), packed_7_2, anvil_func_get_param(func, 1), zoned_6_1, "m"));
    func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), zoned_6_1, anvil_func_get_param(func, 1), packed_7_2, "m"));
    func = function(&g, g.i32, params, 2);
    anvil_build_ret(g.ctx, anvil_build_decimal_move(g.ctx, anvil_func_get_param(func, 0), zoned_17, anvil_func_get_param(func, 1), packed_7_2, "m"));
    binary(&g, anvil_build_decimal_div, packed_3_0, packed_9_4, packed_3_0);
    char *assembly = codegen(g.module);
    static const char *const moves[] = { "PACK  0(16,R14),0(6,", "UNPK  0(6,", "SRP   0(16,R14),1,0", "SRP   0(16,R14),63,0" };
    CHECK(has_all(assembly, moves, sizeof moves / sizeof moves[0]), "S/390: moves between zoned and packed in PACK, SRP and UNPK");
    CHECK(assembly && strstr(assembly, "ALIAS C'__anvil_decimal_move'"), "S/390: a zoned receiver of 17 digits calls the routine");
    CHECK(assembly && strstr(assembly, "SRP   0(16,R14),60,0") && strstr(assembly, "DP    0(16,R14),16(2,R14)"),
          "S/390: a quotient whose dividend shifts right by 4 digits");
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
    /* S/370 has no relative branches: a function past one base register's reach branches through R15
     * (L R15,=A(label); BCR), so the operation's result is gathered in R0.  The function f0 is spelled
     * F0$BFA4K under Assembler XF (F0 is a register equate); Assembler XF numbers the label, its text beside it. */
    g = generator(ANVIL_ARCH_S370);
    anvil_type_t *packed = anvil_type_decimal_packed(g.ctx, 7, 2);
    anvil_type_t *table = anvil_type_array(g.ctx, g.i32, 4096);
    anvil_value_t *words = anvil_module_add_global(g.module, "words", table, ANVIL_LINK_EXTERNAL);
    params[0] = g.bytes;
    params[1] = g.bytes;
    func = function(&g, g.i32, params, 2);
    for (int i = 0; i < 2000; i++) {
        anvil_value_t *index[] = { anvil_const_i32(g.ctx, 0), anvil_const_i32(g.ctx, i) };
        anvil_build_store(g.ctx, anvil_const_i32(g.ctx, i), anvil_build_gep(g.ctx, table, words, index, 2, "w"));
    }
    anvil_build_ret(g.ctx, anvil_build_decimal_compare(g.ctx, anvil_func_get_param(func, 0), packed, anvil_func_get_param(func, 1), packed, "c"));
    assembly = codegen(g.module);
    CHECK(assembly && strstr(assembly, "L     R15,=A(#") && strstr(assembly, " F0$BFA4K#DEC0_L0\n") && strstr(assembly, "CP    0(16,R14),16(16,R14)") &&
              strstr(assembly, ",R0\n"),
          "S/370: a long function's decimal comparison branches through R15, its result in R0");
    if (failures)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(g.ctx));
    free(assembly);
    anvil_module_destroy(g.module);
    anvil_ctx_destroy(g.ctx);
}

int main(void)
{
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        test_constants(all[i].arch, all[i].name);
        test_record_zero(all[i].arch, all[i].name);
        if (mainframe(all[i].arch)) {
            test_systemz(all[i].arch, all[i].name);
            test_systemz_compare(all[i].arch, ANVIL_ABI_DEFAULT, all[i].name, NULL);
            test_systemz_compare(all[i].arch, ANVIL_ABI_DEFAULT, all[i].name, "z13");
        }
        else if (all[i].arch != ANVIL_ARCH_PPC64LE)
            test_calls(all[i].arch, all[i].name);
    }
    test_systemz_compare(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "Linux s390x", NULL);
    test_systemz_compare(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "Linux s390x", "z13");
    for (int big = 0; big < 2; big++) {
        anvil_arch_t arch = big ? ANVIL_ARCH_PPC64 : ANVIL_ARCH_PPC64LE;
        const char *name = big ? "ppc64" : "ppc64le";
        if (big)
            test_power(arch, name, "power7", 7);
        else
            /* A CPU without ldbrx (ANVIL_FEATURE_PPC_LDBRX), which ppc64le accepts. */
            test_power(arch, name, "power5", 5);
        test_power(arch, name, "power8", 8);
        test_power(arch, name, "power9", 9);
        /* The operands reach the vector registers by direct moves. */
        test_power(arch, name, "power9+nodirect-move", 7);
    }
    /* A 64-bit CPU running 32-bit code: the operations need 64-bit registers, so they call the routines. */
    test_power(ANVIL_ARCH_PPC32, "ppc32", "power9", 0);
    test_builder_limits();
    test_cvb();
    test_systemz_shapes();
    if (failures) {
        fprintf(stderr, "%d decimal regression check(s) failed\n", failures);
        return 1;
    }
    printf("decimal regression tests passed\n");
    return 0;
}
