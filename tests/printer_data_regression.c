/* String literals a function uses are emitted by one shared routine
 * (backend/common/gnu_data.c) on every GNU-assembler target: quotes,
 * backslashes, control characters and bytes above 0x7e are escaped so the
 * assembler reads back the same bytes (the printers' own copies emitted
 * unprintable bytes raw).  A string of u8 bytes (anvil_const_string_of, a
 * language whose character type is unsigned) is emitted the same way, in
 * code and in a global's initializer, on every target, HLASM included.
 * Floating-point numbers have the bytes of the target's format and byte
 * order (anvil_ctx_encode_float, and a global's initializer under HFP). */
#include "anvil/anvil.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"
#include "../src/backend/common/asm_addend.h"

static int failures;
#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

static bool hlasm_target(anvil_arch_t arch)
{
    return arch == ANVIL_ARCH_S370 || arch == ANVIL_ARCH_S370_XA || arch == ANVIL_ARCH_S390 || arch == ANVIL_ARCH_ZARCH;
}

static void test_target(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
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
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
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

/* anvil_const_zero: a zero array as a member of a struct initializer, a
 * zero struct as a whole initializer (zero-filled storage: .bss on ELF), and
 * the scalar zeros, on every target. */
static void test_zero_constants(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "zeros");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *bytes = anvil_type_array(ctx, anvil_type_i8(ctx), 100);
    anvil_type_t *fields[] = {i32, bytes};
    anvil_type_t *record = anvil_type_struct(ctx, "record", fields, 2);
    anvil_value_t *members[] = {anvil_const_i32(ctx, 7), anvil_const_zero(ctx, bytes)};
    anvil_value_t *mixed = anvil_module_add_global(module, "mixed", record, ANVIL_LINK_EXTERNAL);
    anvil_value_t *zeroed = anvil_module_add_global(module, "zeroed", record, ANVIL_LINK_EXTERNAL);
    char message[160];
    snprintf(message, sizeof(message), "%s: zero constants initialize globals", name);
    CHECK(mixed && zeroed && anvil_global_set_initializer(mixed, anvil_const_struct(ctx, record, members, 2)) &&
              anvil_global_set_initializer(zeroed, anvil_const_zero(ctx, record)),
          message);
    anvil_value_t *scalars[] = {anvil_const_zero(ctx, i32), anvil_const_zero(ctx, anvil_type_f64(ctx)), anvil_const_zero(ctx, anvil_type_ptr(ctx, i32))};
    snprintf(message, sizeof(message), "%s: the scalar zeros are 0, 0.0 and null; void has none", name);
    CHECK(scalars[0] && scalars[1] && scalars[2] && anvil_value_get_type(scalars[0]) == i32 && !anvil_const_zero(ctx, anvil_type_void(ctx)), message);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool hlasm = hlasm_target(arch);
    snprintf(message, sizeof(message), "%s: a zero member is emitted as zero bytes", name);
    CHECK(built && strstr(assembly, hlasm ? "DC    100X'00'" : "\t.zero 100\n"), message);
    if (!hlasm) {
        const char *zeroed_label = built ? strstr(assembly, "zeroed:") : NULL;
        const char *bss = built ? strstr(assembly, ".bss") : NULL;
        snprintf(message, sizeof(message), "%s: a wholly zero global is zero-filled storage (.bss)", name);
        CHECK(zeroed_label && bss && bss < zeroed_label, message);
    }
    if (!built)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Every printer spells an addend through anvil_asm_addend: none, positive,
 * negative and the most negative one. */
static void test_addend_text(void)
{
    char text[ANVIL_ASM_ADDEND_SIZE];
    CHECK(!strcmp(anvil_asm_addend(text, 0), ""), "no addend is spelled as nothing");
    CHECK(!strcmp(anvil_asm_addend(text, 8), "+8"), "a positive addend is spelled with its sign");
    CHECK(!strcmp(anvil_asm_addend(text, -4), "-4"), "a negative addend is spelled with its sign");
    CHECK(!strcmp(anvil_asm_addend(text, INT64_MIN), "-9223372036854775808"), "the most negative addend is spelled whole");
}

/* A global holding the address one i32 before another: its relocation
 * carries a negative addend (test_code_addends checks the code). */
static void test_negative_addend(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "addends");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_value_t *table = anvil_module_add_global(module, "table", i32, ANVIL_LINK_INTERNAL);
    anvil_value_t *index[] = {anvil_const_i32(ctx, -1)};
    anvil_value_t *before = table ? anvil_const_gep(anvil_const_symbol_addr(table), i32, index, 1) : NULL;
    anvil_value_t *holder = before ? anvil_module_add_global(module, "holder", anvil_value_get_type(before), ANVIL_LINK_EXTERNAL) : NULL;
    char message[160];
    snprintf(message, sizeof(message), "%s: an address before a global initializes a global", name);
    CHECK(holder && anvil_global_set_initializer(table, anvil_const_i32(ctx, 7)) && anvil_global_set_initializer(holder, before), message);
    char *assembly = NULL;
    size_t length = 0;
    bool built = holder && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *data = hlasm_target(arch) ? "(TABLE-4)\n" : " table-4\n";
    snprintf(message, sizeof(message), "%s: the relocation keeps its negative addend", name);
    CHECK(built && strstr(assembly, data), message);
    if (built && !strstr(assembly, data))
        fprintf(stderr, "%s\n", assembly);
    if (!built)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The address one i32 before an internal global as a relocatable constant
 * in code: returned ("address") and read ("value", through a GEP).  Each
 * target's symbol operand spells the negative addend, in position-dependent
 * and position-independent code, and on SystemZ with the relative-long
 * loads of z10. */
static void test_code_addends(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        const char *cpu;
        anvil_reloc_model_t reloc;
        const char *name;
        const char *lines[2][2];
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "x86-64", {{"\tleaq", "table-4(%rip)"}, {"\tmovl", "table-4(%rip)"}}},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "x86-64 PIC", {{"\tleaq", "table-4(%rip)"}, {"\tmovl", "table-4(%rip)"}}},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, NULL, ANVIL_RELOC_STATIC, "x86-64 Darwin", {{"\tleaq", "_table-4(%rip)"}, {"\tmovl", "_table-4(%rip)"}}},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, NULL, ANVIL_RELOC_STATIC, "x86-64 Win64", {{"\tleaq", "table-4(%rip)"}, {"\tmovl", "table-4(%rip)"}}},
        {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "i386", {{"\tmovl", "$table-4,"}, {"\tmovl", " table-4,"}}},
        {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "i386 PIC", {{"\tleal", "table@GOTOFF-4("}, {NULL, NULL}}},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "ARM64", {{"\tadd", ":lo12:table-4"}, {"\tldr", ":lo12:table-4]"}}},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "ARM64 PIC", {{"\tadd", ":lo12:table-4"}, {"\tldr", ":lo12:table-4]"}}},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, NULL, ANVIL_RELOC_STATIC, "ARM64 Darwin", {{"\tadd", "_table-4@PAGEOFF"}, {"\tldr", "_table-4@PAGEOFF]"}}},
        {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "ppc32", {{"\taddi", "table-4@l"}, {"\tlwz", "table-4@l("}}},
        {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "ppc32 PIC", {{"\taddi ", "(table-4-.L"}, {"\tlwz", ", -4(%r"}}},
        {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "ppc64", {{"\taddi", "table-4@toc@l"}, {"\tlwa", "table-4@toc@l("}}},
        {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "ppc64le", {{"\taddi", "table-4@toc@l"}, {"\tlwa", "table-4@toc@l("}}},
        {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "ppc64 PIC", {{"\taddi", "table-4@toc@l"}, {"\tlwa", "table-4@toc@l("}}},
        {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_PIC, "ppc64le PIC", {{"\taddi", "table-4@toc@l"}, {"\tlwa", "table-4@toc@l("}}},
        {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "S/370", {{"         L     ", "=A(TABLE-4)"}, {NULL, NULL}}},
        {ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "S/370-XA", {{"         L     ", "=A(TABLE-4)"}, {NULL, NULL}}},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "S/390", {{"         L     ", "=A(TABLE-4)"}, {NULL, NULL}}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, NULL, ANVIL_RELOC_STATIC, "z/Architecture", {{"         LARL  ", ",TABLE-4"}, {NULL, NULL}}},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, "z10", ANVIL_RELOC_STATIC, "z/Architecture z10", {{"         LARL  ", ",TABLE-4"}, {"         LRL   ", ",TABLE-4"}}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_cpu_model_t cpu;
        char message[160];
        snprintf(message, sizeof(message), "%s: the target takes the CPU model, ABI and relocation model", cases[c].name);
        CHECK(ctx && (!cases[c].cpu || (anvil_cpu_model_lookup(cases[c].arch, cases[c].cpu, &cpu) && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK)) &&
                  (cases[c].abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(ctx, cases[c].abi) == ANVIL_OK) &&
                  anvil_ctx_set_reloc_model(ctx, cases[c].reloc) == ANVIL_OK,
              message);
        if (!ctx)
            continue;
        anvil_module_t *module = anvil_module_create(ctx, "addends");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *array = anvil_type_array(ctx, i32, 4);
        anvil_value_t *table = anvil_module_add_global(module, "table", array, ANVIL_LINK_INTERNAL);
        anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, -1)};
        anvil_value_t *before = table ? anvil_const_gep(anvil_const_symbol_addr(table), array, index, 2) : NULL;
        anvil_func_t *address = anvil_func_create(module, "address", anvil_type_func(ctx, anvil_type_ptr(ctx, i32), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_func_t *value = anvil_func_create(module, "value", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        bool made = before && address && value && anvil_global_set_initializer(table, anvil_const_zero(ctx, array));
        if (made) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(address));
            made = anvil_build_ret(ctx, before);
            anvil_set_insert_point(ctx, anvil_func_get_entry(value));
            anvil_value_t *element = anvil_build_gep(ctx, array, table, index, 2, "element");
            anvil_value_t *loaded = element ? anvil_build_load(ctx, i32, element, "loaded") : NULL;
            made = made && loaded && anvil_build_ret(ctx, loaded);
        }
        char *assembly = NULL;
        size_t length = 0;
        bool built = made && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool spelled = built;
        for (size_t l = 0; l < 2; l++)
            if (cases[c].lines[l][0])
                spelled = spelled && has_line(assembly, cases[c].lines[l][0], cases[c].lines[l][1]);
        snprintf(message, sizeof(message), "%s: the code spells the negative addend after the symbol", cases[c].name);
        CHECK(spelled, message);
        if (built && !spelled)
            fprintf(stderr, "%s\n", assembly);
        if (!built)
            fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A function `name` branching from its entry to blocks `first` and `second`. */
static bool branch_function(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, const char *first, const char *second)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return false;
    anvil_block_t *one = anvil_block_create(func, first), *two = anvil_block_create(func, second);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "positive"), one, two);
    anvil_set_insert_point(ctx, one);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, two);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
    return true;
}

/* A function `name` returning the address of a string constant (a string
 * literal of its own in the assembly). */
static bool string_function(anvil_ctx_t *ctx, anvil_module_t *module, const char *name)
{
    anvil_type_t *pointer = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, pointer, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return false;
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    return anvil_build_ret(ctx, anvil_const_string(ctx, name));
}

/* Every label defined in `assembly` (a name and ':' at the start of a line)
 * is made of symbol characters and defined once; GNU as's numeric local
 * labels ("0:"), which may repeat, aside. */
static bool labels_distinct(const char *assembly)
{
    const char *labels[256];
    size_t lengths[256], count = 0;
    for (const char *line = assembly; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        size_t length = 0;
        while ((line[length] >= 'a' && line[length] <= 'z') || (line[length] >= 'A' && line[length] <= 'Z') ||
               (line[length] >= '0' && line[length] <= '9') || line[length] == '_' || line[length] == '.' || line[length] == '$')
            length++;
        size_t digits = 0;
        while (digits < length && line[digits] >= '0' && line[digits] <= '9')
            digits++;
        if (length == 0 || line[length] != ':' || digits == length)
            continue;
        for (size_t i = 0; i < count; i++)
            if (lengths[i] == length && strncmp(labels[i], line, length) == 0)
                return false;
        if (count == sizeof(labels) / sizeof(labels[0]))
            return false;
        labels[count] = line;
        lengths[count++] = length;
    }
    return count > 0;
}

static size_t count_block_labels(const char *text, const char *function, const char *block)
{
    size_t count = 0;
    for (const char *at = text; at && (at = find_block_label(at, function, block)) != NULL; at++)
        count++;
    return count;
}

/* Names: a function or global name must be an assembler symbol; block names
 * may hold any character, and their labels stay distinct within a function
 * ("a-b" and "a_b") and across functions (`g` block `read_done` and `g_read`
 * block `done`, which a label of function name, block name and index alone
 * would merge when the indexes agree), and so do the string literals of
 * functions `s.t` and `s_t`. */
static void test_labels(anvil_arch_t arch, anvil_abi_t abi, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, abi) != ANVIL_OK) {
        CHECK(false, name);
        anvil_ctx_destroy(ctx);
        return;
    }
    anvil_module_t *module = anvil_module_create(ctx, "labels");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, &i32, 1, false);
    char message[160];
    static const char *const invalid[] = {"bad-name", "$dollar", ".dot", "9digit", ""};
    bool refused = true;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        refused &= !anvil_func_create(module, invalid[i], type, ANVIL_LINK_EXTERNAL) && !anvil_func_declare(module, invalid[i], type) &&
                   !anvil_module_add_global(module, invalid[i], i32, ANVIL_LINK_EXTERNAL);
    snprintf(message, sizeof(message), "%s: a function or global name that is not an assembler symbol is refused", name);
    CHECK(refused, message);
    bool made = branch_function(ctx, module, "f", "a-b", "a_b") && branch_function(ctx, module, "g", "read_done", "x") &&
                branch_function(ctx, module, "g_read", "done", "x") && string_function(ctx, module, "s.t") && string_function(ctx, module, "s_t");
    char *assembly = NULL;
    size_t length = 0;
    bool built = made && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s: block labels are distinct symbols across the module", name);
    CHECK(built && labels_distinct(assembly) && count_block_labels(assembly, "f", "a_b") == 2 &&
              count_block_labels(assembly, "g", "read_done") == 1 && count_block_labels(assembly, "g_read", "done") == 1,
          message);
    if (!built)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The expected bytes of a number in the target's order: `ieee` (or `hfp` on a target of hexadecimal floating point)
 * as a big-endian image. */
static void check_encoded(anvil_ctx_t *ctx, const char *name, double value, size_t size, uint64_t image, const char *what)
{
    unsigned char got[8] = { 0 };
    unsigned char want[8] = { 0 };
    bool big = anvil_ctx_get_arch_info(ctx)->endian == ANVIL_ENDIAN_BIG;
    for (size_t i = 0; i < size; i++)
        want[i] = (unsigned char)(image >> (8 * (big ? size - 1 - i : i)));
    char message[160];
    snprintf(message, sizeof(message), "%s: %s", name, what);
    CHECK(anvil_ctx_encode_float(ctx, value, size, got) == ANVIL_OK && memcmp(got, want, size) == 0, message);
}

/* An f32 constant made from a source value is rounded once, to HFP short:
 * 0.4 is X'40666666', where through binary32 (0.4f, then HFP short) it was
 * X'40666667'; HFP short's range past binary32's (1e40, 1e-60) reaches data
 * and an instruction's literal alike. */
static void test_rounded_hfp_constants(anvil_ctx_t *ctx, const char *name)
{
    char message[160];
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "hfp_rounded");
    anvil_global_set_initializer(anvil_module_add_global(module, "once", f32, ANVIL_LINK_EXTERNAL), anvil_const_float_rounded(ctx, f32, 0.4));
    anvil_global_set_initializer(anvil_module_add_global(module, "twice", f32, ANVIL_LINK_EXTERNAL), anvil_const_f32(ctx, 0.4f));
    anvil_global_set_initializer(anvil_module_add_global(module, "wide", f32, ANVIL_LINK_EXTERNAL), anvil_const_float_rounded(ctx, f32, 1e40));
    anvil_global_set_initializer(anvil_module_add_global(module, "tiny", f32, ANVIL_LINK_EXTERNAL), anvil_const_float_rounded(ctx, f32, 1e-60));
    anvil_func_t *load = anvil_func_create(module, "load_wide", anvil_type_func(ctx, f32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(load));
    anvil_build_ret(ctx, anvil_const_float_rounded(ctx, f32, -3e50));
    char *assembly = NULL;
    size_t length = 0;
    bool printed = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s: a rounded f32 constant is rounded once to HFP short", name);
    CHECK(printed && strstr(assembly, "DC    XL4'40666666'") && strstr(assembly, "DC    XL4'40666667'"), message);
    snprintf(message, sizeof(message), "%s: HFP short's range past binary32's, in data and in code", name);
    CHECK(printed && strstr(assembly, "DC    XL4'621D632A'") && strstr(assembly, "DC    XL4'0F19B605'") && strstr(assembly, "=X'EACD44B1'"), message);
    if (!printed)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    else if (failures)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    snprintf(message, sizeof(message), "%s: the rounded values are HFP short's and long's", name);
    CHECK(anvil_ctx_round_float(ctx, 0.4, 4) == 6710886.0 / 16777216.0 && anvil_ctx_round_float(ctx, 1e300, 4) == 0x1.fffffep251 &&
              anvil_ctx_round_float(ctx, 1e-100, 4) == 0.0,
          message);
    /* HFP long holds every double of its range exactly; its largest magnitude has 56 significant bits, the nearest double
     * 2^252, which encodes back to it. */
    snprintf(message, sizeof(message), "%s: HFP long's rounded values: a double of its range, its largest magnitude", name);
    unsigned char largest[8];
    CHECK(anvil_ctx_round_float(ctx, 0.1, 8) == 0.1 && anvil_ctx_round_float(ctx, -0x1.fffffffffffffp251, 8) == -0x1.fffffffffffffp251 &&
              anvil_ctx_round_float(ctx, 1e300, 8) == 0x1p252 && anvil_ctx_round_float(ctx, -1e300 * 1e300, 8) == -0x1p252 &&
              anvil_ctx_encode_float(ctx, 0x1p252, 8, largest) == ANVIL_OK && memcmp(largest, "\x7F\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8) == 0,
          message);
}

static void test_encode_float(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    bool hfp = anvil_ctx_get_fp_format(ctx) == ANVIL_FP_HFP;
    unsigned char bytes[8];
    char message[160];
    if (!hfp) {
        check_encoded(ctx, name, 1.5, 8, UINT64_C(0x3FF8000000000000), "binary64 in the target's byte order");
        check_encoded(ctx, name, -0.1, 4, UINT64_C(0xBDCCCCCD), "binary32, rounded to it");
        snprintf(message, sizeof(message), "%s: IEEE has an infinity", name);
        CHECK(anvil_ctx_encode_float(ctx, 1e300 * 1e300, 8, bytes) == ANVIL_OK, message);
        /* A rounded constant is the binary32 one on an IEEE target: nothing changes. */
        snprintf(message, sizeof(message), "%s: a rounded f32 constant is binary32's, 1e40 its infinity", name);
        anvil_value_t *rounded = anvil_const_float_rounded(ctx, anvil_type_f32(ctx), 0.1);
        CHECK(rounded && anvil_const_float_value(rounded) == (double)0.1f && anvil_ctx_round_float(ctx, 0.1, 4) == (double)0.1f &&
                  anvil_ctx_round_float(ctx, 0.1, 8) == 0.1 && anvil_ctx_round_float(ctx, 1e40, 4) == 1e300 * 1e300 &&
                  !anvil_const_float_rounded(ctx, anvil_type_i32(ctx), 1.0),
              message);
        snprintf(message, sizeof(message), "%s: binary64 holds 1e300 and an infinity, binary32 not 1e40", name);
        CHECK(anvil_ctx_float_fits(ctx, 1e300, 8) && anvil_ctx_float_fits(ctx, 1e300 * 1e300, 4) && anvil_ctx_float_fits(ctx, 3e38, 4) &&
                  !anvil_ctx_float_fits(ctx, 1e40, 4) && !anvil_ctx_float_fits(ctx, -1e40, 4),
              message);
    } else {
        check_encoded(ctx, name, 1.0, 8, UINT64_C(0x4110000000000000), "HFP long 1");
        check_encoded(ctx, name, -1.5, 8, UINT64_C(0xC118000000000000), "HFP long -1.5");
        check_encoded(ctx, name, 0.1, 4, UINT64_C(0x4019999A), "HFP short 0.1, rounded to nearest once");
        /* 1/16 + 2^-56: a fraction of 2^52 + 1, exact in HFP long (adding 1/2 to it in a double rounded it to even). */
        check_encoded(ctx, name, 0.0625 + 0x1p-56, 8, UINT64_C(0x4010000000000001), "HFP long keeps an odd last bit");
        check_encoded(ctx, name, 0x1p-260, 8, UINT64_C(0x0010000000000000), "HFP long near the smallest exponent");
        check_encoded(ctx, name, 1e-100, 8, 0, "HFP long: a magnitude below the smallest is the true zero");
        check_encoded(ctx, name, -1e-100, 4, 0, "HFP short: a negative one too");
        /* What HFP cannot hold is the largest magnitude of its sign, as code generation makes it; the query tells a front
         * end which values those are, to diagnose them. */
        check_encoded(ctx, name, 1e300, 8, UINT64_C(0x7FFFFFFFFFFFFFFF), "HFP long: 1e300 is the largest magnitude");
        check_encoded(ctx, name, -1e300 * 1e300, 8, UINT64_C(0xFFFFFFFFFFFFFFFF), "HFP long: -infinity is the largest negative");
        check_encoded(ctx, name, 0.0 / 0.0, 4, UINT64_C(0x7FFFFFFF), "HFP short: a NaN is the largest positive");
        /* HFP short's rounding boundary at its largest magnitude: 0x1.ffffffp251 lies halfway past it and rounds out (ties
         * away from zero); HFP long holds it. */
        snprintf(message, sizeof(message), "%s: HFP short's largest magnitude fits, the halfway point above it does not", name);
        CHECK(anvil_ctx_float_fits(ctx, 0x1.fffffep251, 4) && !anvil_ctx_float_fits(ctx, 0x1.ffffffp251, 4) &&
                  anvil_ctx_float_fits(ctx, 0x1.ffffffp251, 8),
              message);
        snprintf(message, sizeof(message), "%s: HFP holds 7e75 and 1e-100 (its true zero), not 1e76, an infinity or a NaN", name);
        CHECK(anvil_ctx_float_fits(ctx, 7e75, 8) && anvil_ctx_float_fits(ctx, 7e75, 4) && anvil_ctx_float_fits(ctx, 1e-100, 8) &&
                  !anvil_ctx_float_fits(ctx, 1e76, 8) && !anvil_ctx_float_fits(ctx, -1e300, 4) && !anvil_ctx_float_fits(ctx, 1e300 * 1e300, 8) &&
                  !anvil_ctx_float_fits(ctx, 0.0 / 0.0, 8),
              message);
        anvil_module_t *module = anvil_module_create(ctx, "hfp");
        anvil_value_t *global = anvil_module_add_global(module, "number", anvil_type_f64(ctx), ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(global, anvil_const_f64(ctx, 0.0625 + 0x1p-56));
        anvil_value_t *tiny = anvil_module_add_global(module, "tiny", anvil_type_f64(ctx), ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(tiny, anvil_const_f64(ctx, 1e-100));
        anvil_func_t *load_tiny = anvil_func_create(module, "load_tiny", anvil_type_func(ctx, anvil_type_f64(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(load_tiny));
        anvil_build_ret(ctx, anvil_const_f64(ctx, 1e-100));
        char *assembly = NULL;
        size_t length = 0;
        snprintf(message, sizeof(message), "%s: an f64 global's HFP image is exact", name);
        CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "DC    XL8'4010000000000001'"),
              message);
        snprintf(message, sizeof(message), "%s: 1e-100 is HFP's true zero in data and in code, never the largest number", name);
        CHECK(assembly && strstr(assembly, "DC    XL8'0000000000000000'") && !strstr(assembly, "7FFFFFFFFFFFFFFF"), message);
        free(assembly);
        anvil_module_destroy(module);
        /* What HFP cannot hold is its largest magnitude of the sign, in data as in an instruction's literal (a module
         * holding one printed nothing, with no reason given). */
        module = anvil_module_create(ctx, "hfp_bounds");
        anvil_value_t *huge = anvil_module_add_global(module, "huge", anvil_type_f64(ctx), ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(huge, anvil_const_f64(ctx, 1e300));
        anvil_value_t *low = anvil_module_add_global(module, "low", anvil_type_f64(ctx), ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(low, anvil_const_f64(ctx, -1e300 * 1e300));
        anvil_value_t *nan = anvil_module_add_global(module, "nan", anvil_type_f32(ctx), ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(nan, anvil_const_f32(ctx, 0.0f / 0.0f));
        anvil_func_t *load_huge = anvil_func_create(module, "load_huge", anvil_type_func(ctx, anvil_type_f64(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(load_huge));
        anvil_build_ret(ctx, anvil_const_f64(ctx, 1e300));
        assembly = NULL;
        snprintf(message, sizeof(message), "%s: 1e300, -infinity and a NaN are HFP's largest magnitudes in data and in code", name);
        bool printed = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        CHECK(printed && strstr(assembly, "DC    XL8'7FFFFFFFFFFFFFFF'") && strstr(assembly, "DC    XL8'FFFFFFFFFFFFFFFF'") &&
                  strstr(assembly, "DC    XL4'7FFFFFFF'") && strstr(assembly, "=X'7FFFFFFFFFFFFFFF'"),
              message);
        if (!printed)
            fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        anvil_module_destroy(module);
        test_rounded_hfp_constants(ctx, name);
    }
    snprintf(message, sizeof(message), "%s: 4 or 8 bytes only", name);
    CHECK(anvil_ctx_encode_float(ctx, 1.0, 2, bytes) == ANVIL_ERR_INVALID_ARG && !anvil_ctx_float_fits(ctx, 1.0, 2), message);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
    } all[] = {{ANVIL_ARCH_X86_64, "x86-64"}, {ANVIL_ARCH_X86, "i386"},      {ANVIL_ARCH_ARM64, "ARM64"},   {ANVIL_ARCH_PPC32, "ppc32"},
               {ANVIL_ARCH_PPC64, "ppc64"},   {ANVIL_ARCH_PPC64LE, "ppc64le"}, {ANVIL_ARCH_S370, "S/370"},   {ANVIL_ARCH_S370_XA, "S/370-XA"}, {ANVIL_ARCH_S390, "S/390"},
               {ANVIL_ARCH_ZARCH, "z/Architecture"}, {ANVIL_ARCH_M68K, "m68k"}};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        test_unsigned_bytes(all[i].arch, all[i].name);
        test_zero_constants(all[i].arch, all[i].name);
        test_negative_addend(all[i].arch, all[i].name);
        test_encode_float(all[i].arch, all[i].name);
        if (!hlasm_target(all[i].arch))
            test_labels(all[i].arch, ANVIL_ABI_DEFAULT, all[i].name);
    }
    /* No context, or one with no target, has no format to hold a value. */
    anvil_ctx_t *bare = anvil_ctx_create();
    if (!bare || anvil_ctx_float_fits(NULL, 1.0, 8) || anvil_ctx_float_fits(bare, 1.0, 8)) {
        fprintf(stderr, "[FAIL] anvil_ctx_float_fits answers without a target\n");
        failures++;
    }
    anvil_ctx_destroy(bare);
    test_addend_text();
    test_code_addends();
    test_labels(ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "x86-64 Win64");
    test_labels(ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, "x86-64 Darwin");
    test_labels(ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "ARM64 Darwin");
    test_target(ANVIL_ARCH_X86_64, "x86-64");
    test_target(ANVIL_ARCH_X86, "i386");
    test_target(ANVIL_ARCH_ARM64, "ARM64");
    test_target(ANVIL_ARCH_PPC32, "ppc32");
    test_target(ANVIL_ARCH_PPC64LE, "ppc64le");
    test_target(ANVIL_ARCH_M68K, "m68k");
    if (failures) {
        fprintf(stderr, "%d printer data regression check(s) failed\n", failures);
        return 1;
    }
    printf("printer data regression tests passed\n");
    return 0;
}
