/* Narrow integers keep undefined high bits in registers: operations that
 * read them (signed division, compares, int->FP) must extend first on
 * targets without 8/16-bit forms, and int->FP everywhere. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/host.h"

static int failures;

static void expect(const char *text, const char *needle, const char *target)
{
    if (!text || !strstr(text, needle)) {
        fprintf(stderr, "[FAIL] %s: expected '%s'\n%s\n", target, needle, text ? text : "(no output)");
        failures++;
    }
}

/* 8-to-16-bit sign extensions of a register and of a loaded byte: the
 * extending moves write 32 or 64 bits, never a 16-bit register. */
static void test_sign_extend_to_16(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        const char *cross;
    } cases[] = {
        { ANVIL_ARCH_X86_64, "x86-64", "x86_64-linux-gnu" },
        { ANVIL_ARCH_X86, "i386", "i386-linux-gnu" },
    };
    static const anvil_opt_level_t levels[] = { ANVIL_OPT_NONE, ANVIL_OPT_STANDARD };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = anvil_ctx_create();
            if (!ctx || anvil_ctx_set_target(ctx, cases[c].arch) != ANVIL_OK) {
                fprintf(stderr, "[FAIL] %s target unavailable\n", cases[c].name);
                failures++;
                anvil_ctx_destroy(ctx);
                continue;
            }
            anvil_ctx_set_opt_level(ctx, levels[l]);
            anvil_module_t *mod = anvil_module_create(ctx, "extend16");
            anvil_type_t *i8 = anvil_type_i8(ctx), *i16 = anvil_type_i16(ctx), *u32 = anvil_type_u32(ctx);
            anvil_type_t *byte_pointer = anvil_type_ptr(ctx, i8);
            anvil_type_t *value_params[] = { u32 }, *pointer_params[] = { byte_pointer };

            anvil_func_t *from_value = anvil_func_create(mod, "from_value", anvil_type_func(ctx, u32, value_params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(from_value));
            anvil_value_t *sum = anvil_build_add(ctx, anvil_func_get_param(from_value, 0), anvil_const_u32(ctx, 5), "sum");
            anvil_value_t *wide = anvil_build_sext(ctx, anvil_build_trunc(ctx, sum, i8, "byte"), i16, "wide");
            anvil_build_ret(ctx, anvil_build_shl(ctx, anvil_build_zext(ctx, wide, u32, "back"), anvil_const_u32(ctx, 30), "top"));

            anvil_func_t *from_memory = anvil_func_create(mod, "from_memory", anvil_type_func(ctx, u32, pointer_params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(from_memory));
            anvil_value_t *loaded = anvil_build_load(ctx, i8, anvil_func_get_param(from_memory, 0), "loaded");
            anvil_value_t *extended = anvil_build_sext(ctx, loaded, i16, "extended");
            anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_zext(ctx, extended, u32, "back"), anvil_const_u32(ctx, 1), "next"));

            char *text = NULL;
            size_t len = 0;
            if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK || !text) {
                fprintf(stderr, "[FAIL] %s: 16-bit sign extension codegen failed\n", cases[c].name);
                failures++;
            } else if (anvil_test_host.cross_assemble(text, cases[c].cross) > 0) {
                fprintf(stderr, "[FAIL] %s: 16-bit sign extension does not assemble\n%s\n", cases[c].name, text);
                failures++;
            }
            if (text) {
                expect(text, "\tmovsbl (", cases[c].name);
                if (levels[l] == ANVIL_OPT_NONE)
                    expect(text, "\tmovsbl %", cases[c].name);
                if (strstr(text, "movsbw")) {
                    fprintf(stderr, "[FAIL] %s: 16-bit sign extension into a 16-bit register\n%s\n", cases[c].name, text);
                    failures++;
                }
            }
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* A boolean extended to a byte: its register already holds the zero
 * extension, and the sign extension negates it, on every target. */
static void test_boolean_to_byte(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        const char *cross;
    } cases[] = {
        { ANVIL_ARCH_X86_64, "x86-64", "x86_64-linux-gnu" },
        { ANVIL_ARCH_X86, "i386", "i386-linux-gnu" },
        { ANVIL_ARCH_ARM64, "ARM64", "aarch64-linux-gnu" },
        { ANVIL_ARCH_PPC32, "PPC32", "powerpc-linux-gnu" },
        { ANVIL_ARCH_PPC64, "PPC64", "powerpc64-linux-gnu" },
        { ANVIL_ARCH_PPC64LE, "PPC64LE", "powerpc64le-linux-gnu" },
        { ANVIL_ARCH_S370, "S/370", NULL },
        { ANVIL_ARCH_S370_XA, "S/370-XA", NULL },
        { ANVIL_ARCH_S390, "S/390", NULL },
        { ANVIL_ARCH_ZARCH, "z/Architecture", NULL },
    };
    static const anvil_opt_level_t levels[] = { ANVIL_OPT_NONE, ANVIL_OPT_STANDARD };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = anvil_ctx_create();
            if (!ctx || anvil_ctx_set_target(ctx, cases[c].arch) != ANVIL_OK) {
                fprintf(stderr, "[FAIL] %s target unavailable\n", cases[c].name);
                failures++;
                anvil_ctx_destroy(ctx);
                continue;
            }
            anvil_ctx_set_opt_level(ctx, levels[l]);
            anvil_module_t *mod = anvil_module_create(ctx, "bool8");
            anvil_type_t *i32 = anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx), *u8 = anvil_type_u8(ctx);
            anvil_type_t *params[] = { i32, i32 };

            anvil_func_t *zero = anvil_func_create(mod, "zero_extended", anvil_type_func(ctx, u8, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(zero));
            anvil_value_t *ne = anvil_build_cmp_ne(ctx, anvil_func_get_param(zero, 0), anvil_func_get_param(zero, 1), "ne");
            anvil_build_ret(ctx, anvil_build_zext(ctx, ne, u8, "byte"));

            anvil_func_t *sign = anvil_func_create(mod, "sign_extended", anvil_type_func(ctx, i8, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(sign));
            anvil_value_t *lt = anvil_build_cmp_lt(ctx, anvil_func_get_param(sign, 0), anvil_func_get_param(sign, 1), "lt");
            anvil_build_ret(ctx, anvil_build_sext(ctx, lt, i8, "mask"));

            char *text = NULL;
            size_t len = 0;
            if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK || !text) {
                fprintf(stderr, "[FAIL] %s: boolean to byte codegen failed: %s\n", cases[c].name, anvil_ctx_get_error(ctx));
                failures++;
            } else if (cases[c].cross && anvil_test_host.cross_assemble(text, cases[c].cross) > 0) {
                fprintf(stderr, "[FAIL] %s: boolean to byte does not assemble\n%s\n", cases[c].name, text);
                failures++;
            }
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
    }
}

int main(void)
{
    test_sign_extend_to_16();
    test_boolean_to_byte();
    static const struct {
        anvil_arch_t arch;
        const char *name;
        const char *cross;
        const char *sign_extend;
        const char *convert_extend;
    } cases[] = {
        { ANVIL_ARCH_X86_64, "x86-64", NULL, "idivb", "movsbl" },
        { ANVIL_ARCH_ARM64, "ARM64", "aarch64-linux-gnu", "sxtb", "sxtb" },
        { ANVIL_ARCH_PPC64, "PPC64", "powerpc64-linux-gnu", "extsb", "extsb" },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create();
        if (!ctx || anvil_ctx_set_target(ctx, cases[c].arch) != ANVIL_OK) {
            fprintf(stderr, "[FAIL] %s target unavailable\n", cases[c].name);
            failures++;
            anvil_ctx_destroy(ctx);
            continue;
        }
        anvil_module_t *mod = anvil_module_create(ctx, "narrow");
        anvil_type_t *i8 = anvil_type_i8(ctx);
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { i8, i8 };

        anvil_func_t *div = anvil_func_create(mod, "div8", anvil_type_func(ctx, i8, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(div));
        anvil_build_ret(ctx, anvil_build_sdiv(ctx, anvil_func_get_param(div, 0), anvil_func_get_param(div, 1), "q"));

        anvil_func_t *conv = anvil_func_create(mod, "conv8", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(conv));
        anvil_build_ret(ctx, anvil_build_sitofp(ctx, anvil_func_get_param(conv, 0), f64, "d"));

        char *text = NULL;
        size_t len = 0;
        if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK || !text) {
            fprintf(stderr, "[FAIL] %s: codegen failed\n", cases[c].name);
            failures++;
        } else {
            const char *conv_body = strstr(text, "conv8:");
            expect(text, cases[c].sign_extend, cases[c].name);
            expect(conv_body, cases[c].convert_extend, cases[c].name);
            if (cases[c].cross && anvil_test_host.cross_assemble(text, cases[c].cross) > 0) {
                fprintf(stderr, "[FAIL] %s: output does not assemble\n", cases[c].name);
                failures++;
            }
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
    if (failures) {
        fprintf(stderr, "%d narrow integer check(s) failed\n", failures);
        return 1;
    }
    printf("narrow integer regression checks passed (x86-64, i386, ARM64, PowerPC, SystemZ)\n");
    return 0;
}
