/* String literals a function uses are emitted by one shared routine
 * (backend/common/gnu_data.c) on every GNU-assembler target: quotes,
 * backslashes, control characters and bytes above 0x7e are escaped so the
 * assembler reads back the same bytes (the printers' own copies emitted
 * unprintable bytes raw).  A string of u8 bytes (anvil_const_string_of, a
 * language whose character type is unsigned) is emitted the same way, in
 * code and in a global's initializer, on every target, HLASM included. */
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

static void test_target(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch);
    anvil_module_t *module = anvil_module_create(ctx, "strings");
    anvil_type_t *ptr = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *func = anvil_func_create(module, "text", anvil_type_func(ctx, ptr, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_ret(ctx, anvil_const_string(ctx, "a\x01\x7f\x80\"\\\n"));
    char *assembly = NULL;
    size_t length = 0;
    char message[128];
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s: the literal's bytes are escaped (\\001 \\177 \\200, quote, backslash, newline)", name);
    CHECK(built && strstr(assembly, "\t.asciz \"a\\001\\177\\200\\\"\\\\\\n\"\n"), message);
    if (built && !strstr(assembly, "\t.asciz \"a\\001"))
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_unsigned_bytes(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch);
    anvil_module_t *module = anvil_module_create(ctx, "bytes");
    anvil_type_t *u8 = anvil_type_u8(ctx);
    anvil_type_t *ptr = anvil_type_ptr(ctx, u8);
    char message[128];
    snprintf(message, sizeof(message), "%s: a string's bytes are i8 or u8 only", name);
    CHECK(anvil_const_string_of(ctx, anvil_type_i16(ctx), "no") == NULL, message);
    anvil_value_t *text = anvil_const_string_of(ctx, u8, "abc");
    anvil_value_t *global = anvil_module_add_global(module, "pointer", ptr, ANVIL_LINK_EXTERNAL);
    snprintf(message, sizeof(message), "%s: a u8 string initializes a pointer to u8", name);
    CHECK(text && global && anvil_global_set_initializer(global, anvil_const_string_of(ctx, u8, "def")), message);
    anvil_func_t *func = anvil_func_create(module, "first", anvil_type_func(ctx, u8, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_ret(ctx, anvil_build_load(ctx, u8, text, "byte"));
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s: code and data reading u8 strings generate", name);
    CHECK(built, message);
    if (!built)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
    } all[] = {{ANVIL_ARCH_X86_64, "x86-64"}, {ANVIL_ARCH_X86, "i386"},      {ANVIL_ARCH_ARM64, "ARM64"},   {ANVIL_ARCH_PPC32, "ppc32"},
               {ANVIL_ARCH_PPC64, "ppc64"},   {ANVIL_ARCH_PPC64LE, "ppc64le"}, {ANVIL_ARCH_S370, "S/370"},   {ANVIL_ARCH_S390, "S/390"},
               {ANVIL_ARCH_ZARCH, "z/Architecture"}};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
        test_unsigned_bytes(all[i].arch, all[i].name);
    test_target(ANVIL_ARCH_X86_64, "x86-64");
    test_target(ANVIL_ARCH_X86, "i386");
    test_target(ANVIL_ARCH_ARM64, "ARM64");
    test_target(ANVIL_ARCH_PPC32, "ppc32");
    test_target(ANVIL_ARCH_PPC64LE, "ppc64le");
    if (failures) {
        fprintf(stderr, "%d printer data regression check(s) failed\n", failures);
        return 1;
    }
    printf("printer data regression tests passed\n");
    return 0;
}
