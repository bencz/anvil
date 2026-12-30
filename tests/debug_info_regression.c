/* Debug information entries: the debug type API, the declarations of
 * variables, and the compile unit, functions, variables and types every
 * GNU-syntax target prints for them (doc/API.md, "Debug types and
 * variables"; doc/BACKENDS.md, "Debug Information"). */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_x86_64_mir.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"
#include "../src/backend/common/dwarf_abbrev.h"

static int failures;

#define CHECK(condition, ...)                                                                                                                        \
    do {                                                                                                                                             \
        if (!(condition)) {                                                                                                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                                                     \
            fprintf(stderr, __VA_ARGS__);                                                                                                            \
            fprintf(stderr, "\n");                                                                                                                   \
            failures++;                                                                                                                              \
        }                                                                                                                                            \
    } while (0)

enum { COUNTER_LINE = 1, ADD_LINE = 2, SUM_LINE = 3, RETURN_LINE = 4, TWICE_LINE = 5 };

/* The abbreviation codes the entries take (dwarf_abbrev.h: a code plus its
 * variant times ABBREV_COUNT): a local and a parameter, with and without a
 * location, a bit-field member, a function with children, a global declared
 * without a source file, a function type without parameters and an empty
 * unit (childless), and a function without a source line or variables. */
enum {
    LOCAL_LOCATED = ABBREV_VARIABLE,
    LOCAL_UNLOCATED = ABBREV_VARIABLE_NO_LOCATION,
    PARAMETER_LOCATED = ABBREV_PARAMETER,
    PARAMETER_UNLOCATED = ABBREV_PARAMETER_NO_LOCATION,
    FUNCTION = ABBREV_FUNCTION,
    BITFIELD = ABBREV_BITFIELD,
    GLOBAL_UNDECLARED = ABBREV_GLOBAL + VARIANT_UNDECLARED * ABBREV_COUNT,
    SUBROUTINE_CHILDLESS = ABBREV_SUBROUTINE + VARIANT_CHILDLESS * ABBREV_COUNT,
    SUBROUTINE_VOID_CHILDLESS = ABBREV_SUBROUTINE_VOID + VARIANT_CHILDLESS * ABBREV_COUNT,
    STRUCT_CHILDLESS = ABBREV_STRUCT + VARIANT_CHILDLESS * ABBREV_COUNT,
    UNION_ANONYMOUS_CHILDLESS = ABBREV_UNION_ANONYMOUS + VARIANT_CHILDLESS * ABBREV_COUNT,
    ENUM_CHILDLESS = ABBREV_ENUM + VARIANT_CHILDLESS * ABBREV_COUNT,
    UNIT_CHILDLESS = ABBREV_UNIT + VARIANT_CHILDLESS * ABBREV_COUNT,
    UNIT_NO_LANGUAGE_CHILDLESS = ABBREV_UNIT_NO_LANGUAGE + VARIANT_CHILDLESS * ABBREV_COUNT,
    FUNCTION_VOID_UNDECLARED_CHILDLESS = ABBREV_FUNCTION_VOID + (VARIANT_UNDECLARED | VARIANT_CHILDLESS) * ABBREV_COUNT,
};

/* One type of each kind. */
static anvil_debug_type_t *build_types(anvil_module_t *mod, anvil_debug_type_t **integer, anvil_debug_type_t **point)
{
    *integer = anvil_debug_type_base(mod, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
    anvil_debug_type_t *amount = anvil_debug_type_base(mod, "amount", 3, ANVIL_DEBUG_ENCODING_PACKED_DECIMAL);
    CHECK(anvil_debug_type_set_decimal(amount, 5, 2, ANVIL_DEBUG_SIGN_TRAILING_SEPARATE) == ANVIL_OK, "a packed decimal takes digits and scale");
    anvil_debug_type_t *display = anvil_debug_type_base(mod, "display", 4, ANVIL_DEBUG_ENCODING_NUMERIC_STRING);
    CHECK(anvil_debug_type_set_decimal(display, 4, -1, ANVIL_DEBUG_SIGN_NONE) == ANVIL_OK, "a numeric string takes digits and scale");
    const anvil_debug_decimal_sign_t signs[] = {ANVIL_DEBUG_SIGN_LEADING_OVERPUNCH, ANVIL_DEBUG_SIGN_TRAILING_OVERPUNCH, ANVIL_DEBUG_SIGN_LEADING_SEPARATE,
                                                ANVIL_DEBUG_SIGN_TRAILING_SEPARATE};
    const char *signed_names[] = {"leading", "trailing", "leading_separate", "trailing_separate"};
    for (size_t i = 0; i < sizeof(signs) / sizeof(signs[0]); i++) {
        anvil_debug_type_t *string = anvil_debug_type_base(mod, signed_names[i], 4, ANVIL_DEBUG_ENCODING_NUMERIC_STRING);
        bool separate = signs[i] == ANVIL_DEBUG_SIGN_LEADING_SEPARATE || signs[i] == ANVIL_DEBUG_SIGN_TRAILING_SEPARATE;
        CHECK(anvil_debug_type_set_decimal(string, separate ? 3 : 4, 0, signs[i]) == ANVIL_OK, "a numeric string signed %s", signed_names[i]);
    }
    CHECK(anvil_debug_type_base(mod, "plain", 3, ANVIL_DEBUG_ENCODING_PACKED_DECIMAL) != NULL, "a packed decimal of its size's digits");
    CHECK(anvil_debug_type_base(mod, "complex", 16, ANVIL_DEBUG_ENCODING_COMPLEX_FLOAT) != NULL, "complex");
    *point = anvil_debug_type_struct(mod, "point", 8, false);
    CHECK(anvil_debug_type_add_member(*point, "x", *integer, 0, 0, 0) == ANVIL_OK && anvil_debug_type_add_member(*point, "y", *integer, 4, 0, 0) == ANVIL_OK,
          "point's members");
    anvil_debug_type_t *flags = anvil_debug_type_struct(mod, NULL, 4, false);
    CHECK(anvil_debug_type_add_member(flags, "low", *integer, 0, 3, 2) == ANVIL_OK && anvil_debug_type_add_member(flags, NULL, *integer, 0, 4, 5) == ANVIL_OK &&
              anvil_debug_type_add_member(flags, NULL, *point, 0, 0, 0) == ANVIL_OK,
          "a bit-field, unnamed padding and an anonymous member");
    anvil_debug_type_t *later = anvil_debug_type_struct(mod, "later", 0, false);
    CHECK(anvil_debug_type_set_size(later, 4) == ANVIL_OK && anvil_debug_type_add_member(later, "value", *integer, 0, 0, 0) == ANVIL_OK,
          "a structure declared first is completed");
    anvil_debug_type_t *opaque = anvil_debug_type_struct(mod, "opaque", 0, true);
    CHECK(anvil_debug_type_pointer(mod, opaque) != NULL && anvil_debug_type_pointer(mod, NULL) != NULL, "pointers");
    CHECK(anvil_debug_type_array(mod, *integer, 4) != NULL && anvil_debug_type_array(mod, *integer, 0) != NULL, "arrays");
    CHECK(anvil_debug_type_typedef(mod, "point_t", *point) != NULL, "a typedef");
    CHECK(anvil_debug_type_qualified(mod, *integer, ANVIL_DEBUG_QUALIFIER_CONST) != NULL &&
              anvil_debug_type_qualified(mod, *integer, ANVIL_DEBUG_QUALIFIER_VOLATILE) != NULL,
          "qualifiers");
    anvil_debug_type_t *color = anvil_debug_type_enum(mod, "color", 4, true);
    CHECK(anvil_debug_type_add_enumerator(color, "RED", -1) == ANVIL_OK && anvil_debug_type_add_enumerator(color, "GREEN", 5) == ANVIL_OK, "enumerators");
    anvil_debug_type_t *mask = anvil_debug_type_enum(mod, "mask", 2, false);
    CHECK(anvil_debug_type_add_enumerator(mask, "ALL", -1) == ANVIL_OK, "an unsigned enumerator");
    anvil_debug_type_t *pointer = anvil_debug_type_pointer(mod, *point);
    CHECK(anvil_debug_type_function(mod, *integer, NULL, 0, false, false) != NULL, "a function type without a prototype");
    /* Entries that could have children and have none. */
    anvil_debug_type_t *padding = anvil_debug_type_struct(mod, "padding", 4, false);
    CHECK(anvil_debug_type_add_member(padding, NULL, *integer, 0, 8, 0) == ANVIL_OK, "a record of padding only");
    CHECK(anvil_debug_type_struct(mod, NULL, 4, true) != NULL && anvil_debug_type_enum(mod, "none", 4, true) != NULL &&
              anvil_debug_type_function(mod, NULL, NULL, 0, false, true) != NULL && anvil_debug_type_function(mod, *integer, NULL, 0, true, true) != NULL,
          "an anonymous union, an enumeration and a function type without members");
    anvil_debug_type_t *params[] = {*integer, pointer};
    return anvil_debug_type_function(mod, *integer, params, 2, true, true);
}

/* twice(v) { return v + v; }, internal, after add; then idle(), with no
 * source location and no variables. */
static void build_more_functions(anvil_module_t *mod, unsigned file, anvil_debug_type_t *integer)
{
    anvil_ctx_t *ctx = mod->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *twice = anvil_func_create(mod, "twice", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_INTERNAL);
    if (file) {
        anvil_debug_type_t *type = anvil_debug_type_function(mod, integer, &integer, 1, false, true);
        CHECK(anvil_func_set_debug_loc(twice, file, TWICE_LINE, 1) == ANVIL_OK && anvil_func_set_debug_type(twice, type) == ANVIL_OK, "twice's type");
    }
    anvil_set_insert_point(ctx, anvil_func_get_entry(twice));
    if (file)
        anvil_set_debug_loc(ctx, file, TWICE_LINE, 3);
    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "v.addr");
    if (file)
        CHECK(anvil_debug_declare_variable(slot, "v", integer, file, TWICE_LINE, 1) == ANVIL_OK, "twice's parameter");
    anvil_build_store(ctx, anvil_func_get_param(twice, 0), slot);
    anvil_value_t *v = anvil_build_load(ctx, i32, slot, "v");
    anvil_build_ret(ctx, anvil_build_add(ctx, v, v, "d"));
    anvil_clear_debug_loc(ctx);

    anvil_func_t *idle = anvil_func_create(mod, "idle", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(idle));
    anvil_build_ret_void(ctx);
}

/* add(a, p) { int sum = a + p->x; return sum; } in "add.c", with the
 * globals counter, hidden (internal) and external (declared), then the
 * functions of build_more_functions; without `debug` the same code and no
 * debug information. */
static anvil_module_t *build_module(anvil_ctx_t *ctx, bool debug)
{
    anvil_module_t *mod = anvil_module_create(ctx, "entries");
    unsigned file = debug ? anvil_module_add_debug_file(mod, "add.c", "/src") : 0;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *ptr = anvil_type_ptr(ctx, i32);
    anvil_debug_type_t *integer = NULL, *point = NULL, *function = NULL;
    if (debug) {
        CHECK(anvil_module_set_debug_language(mod, ANVIL_DEBUG_LANG_C99) == ANVIL_OK && anvil_module_set_debug_producer(mod, "probe 1.0") == ANVIL_OK,
              "language and producer");
        function = build_types(mod, &integer, &point);
    }
    anvil_value_t *counter = anvil_module_add_global(mod, "counter", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *hidden = anvil_module_add_global(mod, "hidden", i32, ANVIL_LINK_INTERNAL);
    anvil_value_t *external = anvil_module_declare_global(mod, "external", i32, ANVIL_LINK_EXTERNAL);
    if (debug)
        CHECK(anvil_debug_declare_global(counter, "counter", integer, file, COUNTER_LINE) == ANVIL_OK &&
                  anvil_debug_declare_global(hidden, "hidden", integer, 0, 0) == ANVIL_OK &&
                  anvil_debug_declare_global(external, "external", integer, file, COUNTER_LINE) == ANVIL_OK,
              "globals declared");

    anvil_type_t *params[] = {i32, ptr};
    anvil_func_t *func = anvil_func_create(mod, "add", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    if (debug)
        CHECK(anvil_func_set_debug_loc(func, file, ADD_LINE, 1) == ANVIL_OK && anvil_func_set_debug_type(func, function) == ANVIL_OK, "the function's type");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    if (debug)
        anvil_set_debug_loc(ctx, file, ADD_LINE, 5);
    anvil_value_t *a_slot = anvil_build_alloca(ctx, i32, "a.addr");
    anvil_value_t *p_slot = anvil_build_alloca(ctx, ptr, "p.addr");
    anvil_value_t *sum = anvil_build_alloca(ctx, i32, "sum");
    if (debug) {
        anvil_debug_type_t *pointer = anvil_debug_type_pointer(mod, point);
        /* Declared out of order: the parameters print in their order. */
        CHECK(anvil_debug_declare_variable(sum, "sum", integer, file, SUM_LINE, 0) == ANVIL_OK &&
                  anvil_debug_declare_variable(p_slot, "p", pointer, file, ADD_LINE, 2) == ANVIL_OK &&
                  anvil_debug_declare_variable(a_slot, "a", integer, file, ADD_LINE, 1) == ANVIL_OK,
              "variables declared");
    }
    anvil_build_store(ctx, anvil_func_get_param(func, 0), a_slot);
    anvil_build_store(ctx, anvil_func_get_param(func, 1), p_slot);
    if (debug)
        anvil_set_debug_loc(ctx, file, SUM_LINE, 9);
    anvil_value_t *x = anvil_build_load(ctx, i32, anvil_build_load(ctx, ptr, p_slot, "p"), "x");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, a_slot, "a"), x, "s"), sum);
    anvil_build_store(ctx, anvil_build_load(ctx, i32, sum, "s2"), counter);
    if (debug)
        anvil_set_debug_loc(ctx, file, RETURN_LINE, 5);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, sum, "r"));
    anvil_clear_debug_loc(ctx);
    build_more_functions(mod, file, integer);
    return mod;
}

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *info_section;     /* NULL: no debug information (HLASM) */
    unsigned version;
    const char *abbrev_offset;    /* the unit header's offset of its abbreviations */
    unsigned frame_ops[2];        /* DW_OP_breg of the frame registers the locals may be at */
    bool set_lengths;             /* code lengths through `.set` (Mach-O) */
    const char *triple;           /* the target's assembler (tests/run_dwarf_verify.sh) */
} entry_target_t;

static const entry_target_t entry_targets[] = {
    {ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x76, 0x76}, false, "x86_64-linux-gnu"},
    {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, "\t.section __DWARF,__debug_info,regular,debug\n", 4, "\t.long 0\n", {0x76, 0x76}, true, "x86_64-apple-macos"},
    {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "\t.section .debug_info,\"dr\"\n", 4, "\t.secrel32 .Lanvil_debug_abbrev0\n", {0x76, 0x76}, false, "x86_64-windows-gnu"},
    {ANVIL_ARCH_X86, ANVIL_ABI_SYSV, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x74, 0x75}, false, "i386-linux-gnu"},
    {ANVIL_ARCH_X86, ANVIL_ABI_DARWIN, "\t.section __DWARF,__debug_info,regular,debug\n", 4, "\t.long 0\n", {0x74, 0x75}, true, "i386-apple-macos"},
    {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, "\t.section .debug_info,\"dr\"\n", 4, "\t.secrel32 .Lanvil_debug_abbrev0\n", {0x74, 0x75}, false, "i386-windows-gnu"},
    {ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x8d, 0x8d}, false, "aarch64-linux-gnu"},
    {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "\t.section __DWARF,__debug_info,regular,debug\n", 4, "\t.long 0\n", {0x8d, 0x8d}, true, "arm64-apple-macos"},
    {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x71, 0x8f}, false, "powerpc-linux-gnu"},
    {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x71, 0x8f}, false, "powerpc64-linux-gnu"},
    {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x71, 0x8f}, false, "powerpc64le-linux-gnu"},
    {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x7f, 0x7b}, false, "s390x-linux-gnu"},
    {ANVIL_ARCH_M68K, ANVIL_ABI_SYSV, "\t.section .debug_info,\"\",@progbits\n", 5, "\t.long .Lanvil_debug_abbrev0\n", {0x7e, 0x7e}, false, "m68k-linux-gnu"},
    {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, NULL, 0, NULL, {0, 0}, false, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, NULL, 0, NULL, {0, 0}, false, NULL},
};

static char *generate(const entry_target_t *target, anvil_opt_level_t level, bool debug)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    char *output = NULL;
    size_t length = 0;
    if (anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK) {
        anvil_module_t *mod = build_module(ctx, debug);
        anvil_ctx_set_opt_level(ctx, level);
        if (anvil_module_optimize(mod) != ANVIL_OK || anvil_module_codegen(mod, &output, &length) != ANVIL_OK)
            output = NULL;
        CHECK(mod->debug_unit == NULL, "code generation leaves no unit behind");
    }
    anvil_ctx_destroy(ctx);
    return output;
}

/* The lines after the entry naming `name`: its abbreviation code (the line
 * before the name) and the next `count` lines. */
static bool entry_lines(const char *text, const char *name, unsigned *code, char lines[][64], size_t count)
{
    char needle[96];
    snprintf(needle, sizeof(needle), "\t.asciz \"%s\"\n", name);
    const char *at = strstr(text, needle);
    if (!at)
        return false;
    const char *line = at;
    while (line > text && line[-1] != '\n')
        line--;
    const char *previous = line - 1;
    while (previous > text && previous[-1] != '\n')
        previous--;
    if (sscanf(previous, "\t.uleb128 %u", code) != 1)
        return false;
    const char *next = at + strlen(needle);
    for (size_t i = 0; i < count; i++) {
        const char *end = strchr(next, '\n');
        size_t length = end ? (size_t)(end - next) : strlen(next);
        if (length >= 64)
            return false;
        memcpy(lines[i], next, length);
        lines[i][length] = '\0';
        next = end ? end + 1 : next + length;
    }
    return true;
}

/* A local's or parameter's entry: its code, and with a location its first
 * operation (after the declaration's file, line and type and the
 * expression's length) and its offset (the SLEB128 bytes after it). */
static bool variable_entry(const char *text, const char *name, unsigned *code, unsigned *operation, long long *offset)
{
    char lines[16][64];
    *operation = 0;
    *offset = 0;
    if (!entry_lines(text, name, code, lines, 16))
        return false;
    if (*code == LOCAL_UNLOCATED || *code == PARAMETER_UNLOCATED)
        return true;
    if (sscanf(lines[4], "\t.byte %u", operation) != 1)
        return false;
    unsigned shift = 0;
    for (size_t i = 5; i < 16; i++) {
        unsigned byte;
        if (sscanf(lines[i], "\t.byte %u", &byte) != 1)
            return false;
        *offset |= (long long)(byte & 0x7f) << shift;
        shift += 7;
        if (!(byte & 0x80)) {
            if (shift < 64 && (byte & 0x40))
                *offset -= 1LL << shift;
            return true;
        }
    }
    return false;
}

/* The memory operand the printer spells for a frame slot at `offset` from
 * the frame register `operation` names (DW_OP_breg). */
static bool slot_operand(unsigned operation, long long offset, char *operand, size_t capacity)
{
    switch (operation) {
    case 0x76:
        return snprintf(operand, capacity, "%lld(%%rbp)", offset) > 0;
    case 0x74:
        return snprintf(operand, capacity, "%lld(%%esp)", offset) > 0;
    case 0x75:
        return snprintf(operand, capacity, "%lld(%%ebp)", offset) > 0;
    case 0x8d:
        return snprintf(operand, capacity, "[x29, #%lld]", offset) > 0;
    case 0x71:
        return snprintf(operand, capacity, "%lld(%%r1)", offset) > 0;
    case 0x8f:
        return snprintf(operand, capacity, "%lld(%%r31)", offset) > 0;
    case 0x7f:
        return snprintf(operand, capacity, "%lld(%%r15)", offset) > 0;
    case 0x7b:
        return snprintf(operand, capacity, "%lld(%%r11)", offset) > 0;
    case 0x7e:
        return snprintf(operand, capacity, "%lld(%%fp)", offset) > 0;
    default:
        return false;
    }
}

static void test_entries(const entry_target_t *target, anvil_opt_level_t level)
{
    char *text = generate(target, level, true);
    CHECK(text != NULL, "arch %d abi %d level %d generates code", (int)target->arch, (int)target->abi, (int)level);
    if (!text)
        return;
    if (!target->info_section) {
        CHECK(!strstr(text, "debug_info") && !strstr(text, "anvil_debug_"), "arch %d prints no debug information", (int)target->arch);
        free(text);
        return;
    }
    char header[128];
    snprintf(header, sizeof(header), "anvil_debug_info_unit0:\n\t.short %u\n", target->version);
    CHECK(strstr(text, target->info_section) && strstr(text, header) && strstr(text, target->abbrev_offset), "arch %d abi %d: the unit's header",
          (int)target->arch, (int)target->abi);
    CHECK(strstr(text, "\t.asciz \"probe 1.0\"\n\t.short 12\n\t.asciz \"add.c\"\n\t.asciz \"/src\"\n"), "arch %d abi %d: producer, C99, name and directory",
          (int)target->arch, (int)target->abi);
    CHECK(strstr(text, "anvil_debug_function0:\n") && strstr(text, "anvil_debug_function_end0:\n") &&
              strstr(text, "anvil_debug_function_end0-") && strstr(text, "\t.asciz \"add\"\n"),
          "arch %d abi %d: the function's range and entry", (int)target->arch, (int)target->abi);
    CHECK(strstr(text, "\t.asciz \"point\"\n") && strstr(text, "\t.asciz \"point_t\"\n") && strstr(text, "\t.asciz \"later\"\n") &&
              strstr(text, "\t.asciz \"RED\"\n\t.sleb128 -1\n") && strstr(text, "\t.asciz \"amount\"\n\t.byte 10\n\t.uleb128 3\n\t.uleb128 5\n\t.sleb128 -2\n\t.byte 5\n") &&
              strstr(text, "\t.asciz \"display\"\n\t.byte 11\n\t.uleb128 4\n\t.uleb128 4\n\t.sleb128 1\n\t.byte 1\n") &&
              strstr(text, "\t.asciz \"plain\"\n\t.byte 10\n\t.uleb128 3\n\t.uleb128 5\n\t.sleb128 0\n\t.byte 5\n") &&
              strstr(text, "\t.asciz \"leading\"\n\t.byte 11\n\t.uleb128 4\n\t.uleb128 4\n\t.sleb128 0\n\t.byte 2\n") &&
              strstr(text, "\t.asciz \"trailing\"\n\t.byte 11\n\t.uleb128 4\n\t.uleb128 4\n\t.sleb128 0\n\t.byte 3\n") &&
              strstr(text, "\t.asciz \"leading_separate\"\n\t.byte 11\n\t.uleb128 4\n\t.uleb128 3\n\t.sleb128 0\n\t.byte 4\n") &&
              strstr(text, "\t.asciz \"trailing_separate\"\n\t.byte 11\n\t.uleb128 4\n\t.uleb128 3\n\t.sleb128 0\n\t.byte 5\n") &&
              strstr(text, "\t.asciz \"ALL\"\n\t.uleb128 65535\n"),
          "arch %d abi %d: the types", (int)target->arch, (int)target->abi);
    char unprototyped[64];
    snprintf(unprototyped, sizeof(unprototyped), "\t.uleb128 %d\n\t.byte 0\n", SUBROUTINE_CHILDLESS);
    CHECK(strstr(text, unprototyped), "arch %d abi %d: a function type without parameters or a prototype", (int)target->arch, (int)target->abi);
    char childless[4][96];
    snprintf(childless[0], sizeof(childless[0]), "\t.uleb128 %d\n\t.asciz \"padding\"\n\t.uleb128 4\n", STRUCT_CHILDLESS);
    snprintf(childless[1], sizeof(childless[1]), "\t.uleb128 %d\n\t.uleb128 4\n", UNION_ANONYMOUS_CHILDLESS);
    snprintf(childless[2], sizeof(childless[2]), "\t.uleb128 %d\n\t.asciz \"none\"\n\t.uleb128 4\n", ENUM_CHILDLESS);
    snprintf(childless[3], sizeof(childless[3]), "\t.uleb128 %d\n\t.byte 1\n", SUBROUTINE_VOID_CHILDLESS);
    for (size_t i = 0; i < sizeof(childless) / sizeof(childless[0]); i++)
        CHECK(strstr(text, childless[i]), "arch %d abi %d: entry %zu without children", (int)target->arch, (int)target->abi, i);
    unsigned function_code = 0;
    char function_lines[1][64];
    CHECK(entry_lines(text, "add", &function_code, function_lines, 1) && function_code == FUNCTION, "arch %d abi %d: a function with variables (code %u)",
          (int)target->arch, (int)target->abi, function_code);
    CHECK(!target->set_lengths == !strstr(text, "\t.set ") &&
              (!target->set_lengths || strstr(text, "anvil_debug_function_length0, Lanvil_debug_function_end0-Lanvil_debug_function0\n")),
          "arch %d abi %d: a code length as a label difference or an assembly-time symbol", (int)target->arch, (int)target->abi);
    unsigned member_code = 0;
    char member[3][64];
    CHECK(entry_lines(text, "low", &member_code, member, 3) && member_code == BITFIELD && strcmp(member[1], "\t.uleb128 3") == 0 &&
              strcmp(member[2], "\t.uleb128 2") == 0 && !strstr(text, "\t.uleb128 4\n\t.uleb128 5\n"),
          "arch %d abi %d: a bit-field at its bit, unnamed padding left out", (int)target->arch, (int)target->abi);

    unsigned code = 0;
    char lines[6][64];
    CHECK(entry_lines(text, "counter", &code, lines, 6) && strcmp(lines[3], "\t.byte 1") == 0 && strcmp(lines[5], "\t.byte 3") == 0,
          "arch %d abi %d: an external global at its address", (int)target->arch, (int)target->abi);
    CHECK(entry_lines(text, "hidden", &code, lines, 2) && code == GLOBAL_UNDECLARED && strcmp(lines[1], "\t.byte 0") == 0,
          "arch %d abi %d: an internal global without a source file", (int)target->arch, (int)target->abi);
    CHECK(!strstr(text, "\t.asciz \"external\"\n"), "arch %d abi %d: a declared global is described where it is defined", (int)target->arch,
          (int)target->abi);

    unsigned operation = 0;
    bool frame = level == ANVIL_OPT_NONE;
    const char *names[] = {"a", "p", "sum"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        bool parameter = i < 2;
        long long offset = 0;
        bool found = variable_entry(text, names[i], &code, &operation, &offset);
        char operand[64] = "";
        if (frame)
            CHECK(found && code == (parameter ? PARAMETER_LOCATED : LOCAL_LOCATED) &&
                      (operation == target->frame_ops[0] || operation == target->frame_ops[1]) &&
                      slot_operand(operation, offset, operand, sizeof(operand)) && strstr(text, operand),
                  "arch %d abi %d: %s at its frame slot, as the code addresses it (code %u, operation 0x%x, %s)", (int)target->arch, (int)target->abi,
                  names[i], code, operation, operand);
        else
            CHECK(found && code == (parameter ? PARAMETER_UNLOCATED : LOCAL_UNLOCATED), "arch %d abi %d level %d: %s promoted, no location (code %u)",
                  (int)target->arch, (int)target->abi, (int)level, names[i], code);
    }
    const char *a = strstr(text, "\t.asciz \"a\"\n"), *p = strstr(text, "\t.asciz \"p\"\n"), *sum = strstr(text, "\t.asciz \"sum\"\n");
    CHECK(a && p && sum && a < p && p < sum, "arch %d abi %d: parameters in their order, then the locals", (int)target->arch, (int)target->abi);

    char *again = generate(target, level, true);
    CHECK(again && strcmp(again, text) == 0, "arch %d abi %d level %d: the same text every time", (int)target->arch, (int)target->abi, (int)level);
    free(again);

    char *plain = generate(target, level, false), *stripped = asm_strip_debug(text);
    CHECK(plain && stripped && strcmp(plain, stripped) == 0, "arch %d abi %d level %d: the code is the same with and without debug information",
          (int)target->arch, (int)target->abi, (int)level);
    free(plain);
    free(stripped);
    free(text);
}

static void test_api(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "api"), *other = anvil_module_create(ctx, "other");
    unsigned file = anvil_module_add_debug_file(mod, "api.c", NULL);
    anvil_debug_type_t *integer = anvil_debug_type_base(mod, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
    anvil_debug_type_t *foreign = anvil_debug_type_base(other, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
    CHECK(integer && foreign, "base types");
    CHECK(!anvil_debug_type_base(mod, NULL, 4, ANVIL_DEBUG_ENCODING_SIGNED) && !anvil_debug_type_base(mod, "zero", 0, ANVIL_DEBUG_ENCODING_SIGNED) &&
              !anvil_debug_type_base(NULL, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED) &&
              !anvil_debug_type_base(mod, "bad", 4, (anvil_debug_encoding_t)(ANVIL_DEBUG_ENCODING_NUMERIC_STRING + 1)),
          "a base type needs a name, a size and a known encoding");
    CHECK(anvil_debug_type_set_decimal(integer, 5, 0, ANVIL_DEBUG_SIGN_TRAILING_OVERPUNCH) == ANVIL_ERR_INVALID_ARG, "digits only for a decimal encoding");
    CHECK(anvil_ctx_get_last_error(ctx) == ANVIL_ERR_INVALID_ARG && strstr(anvil_ctx_get_error(ctx), "anvil_debug_type_set_decimal"),
          "a refused argument is the context's error");
    CHECK(!anvil_debug_type_enum(mod, "wide", 16, true), "an enumeration of at most 8 bytes");
    CHECK(!anvil_debug_type_pointer(mod, foreign) && !anvil_debug_type_array(mod, foreign, 2) && !anvil_debug_type_array(mod, NULL, 2) &&
              !anvil_debug_type_typedef(mod, "t", foreign) && !anvil_debug_type_typedef(mod, NULL, integer) &&
              !anvil_debug_type_qualified(mod, foreign, ANVIL_DEBUG_QUALIFIER_CONST),
          "a type refers to types of its module");
    anvil_debug_type_t *packed = anvil_debug_type_base(mod, "packed", 3, ANVIL_DEBUG_ENCODING_PACKED_DECIMAL);
    anvil_debug_type_t *string = anvil_debug_type_base(mod, "string", 4, ANVIL_DEBUG_ENCODING_NUMERIC_STRING);
    CHECK(anvil_debug_type_set_decimal(packed, 5, 0, ANVIL_DEBUG_SIGN_LEADING_SEPARATE) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_set_decimal(packed, 5, 0, ANVIL_DEBUG_SIGN_TRAILING_OVERPUNCH) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_set_decimal(packed, 5, 0, ANVIL_DEBUG_SIGN_NONE) == ANVIL_OK,
          "a packed decimal's sign is its last half byte or none");
    CHECK(anvil_debug_type_set_decimal(string, 4, 0, ANVIL_DEBUG_SIGN_TRAILING_SEPARATE) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_set_decimal(string, 3, 0, ANVIL_DEBUG_SIGN_LEADING_SEPARATE) == ANVIL_OK &&
              anvil_debug_type_set_decimal(string, 4, 0, ANVIL_DEBUG_SIGN_LEADING_OVERPUNCH) == ANVIL_OK &&
              anvil_debug_type_set_decimal(string, 4, 0, (anvil_debug_decimal_sign_t)(ANVIL_DEBUG_SIGN_TRAILING_SEPARATE + 1)) == ANVIL_ERR_INVALID_ARG,
          "a separate sign takes a character of the digits'; a known sign");
    CHECK(anvil_debug_type_set_decimal(string, 4, 0, (anvil_debug_decimal_sign_t)false) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_set_decimal(string, 4, 0, (anvil_debug_decimal_sign_t)true) == ANVIL_ERR_INVALID_ARG,
          "a bool is no sign position");
    anvil_debug_type_t *params[] = {integer, foreign};
    CHECK(!anvil_debug_type_function(mod, integer, params, 2, false, true) && !anvil_debug_type_function(mod, foreign, NULL, 0, false, true) &&
              !anvil_debug_type_function(mod, integer, NULL, 1, false, true),
          "a function type's result and parameters are the module's");
    CHECK(!anvil_debug_type_function(mod, integer, NULL, 0, true, false), "a variadic function type is prototyped");
    anvil_debug_type_t *record = anvil_debug_type_struct(mod, "record", 8, false);
    CHECK(anvil_debug_type_add_member(record, "x", foreign, 0, 0, 0) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_add_member(integer, "x", integer, 0, 0, 0) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_type_add_member(record, "x", integer, 0, 0, 3) == ANVIL_ERR_INVALID_ARG,
          "members of an aggregate, of the module's types, a bit offset only for a bit-field");
    CHECK(anvil_debug_type_set_size(integer, 8) == ANVIL_ERR_INVALID_ARG && anvil_debug_type_set_size(NULL, 8) == ANVIL_ERR_INVALID_ARG,
          "only an aggregate takes a size later");
    CHECK(anvil_debug_type_add_enumerator(record, "A", 1) == ANVIL_ERR_INVALID_ARG, "enumerators only for an enumeration");
    CHECK(anvil_module_set_debug_language(mod, (anvil_debug_language_t)99) == ANVIL_ERR_INVALID_ARG, "a known language");

    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(mod, "f", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    CHECK(anvil_func_set_debug_type(func, integer) == ANVIL_ERR_INVALID_ARG, "a function's type is a function type");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *slot = anvil_build_alloca(ctx, i32, "slot");
    anvil_value_t *global = anvil_module_add_global(mod, "g", i32, ANVIL_LINK_EXTERNAL);
    CHECK(anvil_debug_declare_variable(slot, "v", integer, file, 1, 2) == ANVIL_ERR_INVALID_ARG, "a parameter the function has");
    CHECK(anvil_debug_declare_variable(slot, "v", integer, file + 1, 1, 0) == ANVIL_ERR_INVALID_ARG, "a file the module has");
    CHECK(anvil_debug_declare_variable(slot, "", integer, file, 1, 0) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_declare_variable(slot, "v", foreign, file, 1, 0) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_declare_variable(global, "v", integer, file, 1, 0) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_declare_variable(anvil_func_get_param(func, 0), "v", integer, file, 1, 0) == ANVIL_ERR_INVALID_ARG,
          "a named variable of the module's type in an alloca");
    CHECK(anvil_debug_declare_global(slot, "g", integer, file, 1) == ANVIL_ERR_INVALID_ARG &&
              anvil_debug_declare_global(global, "g", foreign, file, 1) == ANVIL_ERR_INVALID_ARG,
          "a global in a global of the module");
    CHECK(anvil_debug_declare_variable(slot, "v", integer, file, 1, 1) == ANVIL_OK && anvil_debug_declare_global(global, "g", integer, 0, 9) == ANVIL_OK,
          "declarations");

    /* A failed allocation adds nothing. */
    size_t types = mod->num_debug_types;
    for (size_t allowance = 0; allowance < 2; allowance++) {
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_debug_type_t *failed = anvil_debug_type_struct(mod, "failed", 4, false);
        anvil_error_t declared = anvil_debug_declare_variable(slot, "w", integer, file, 1, 0);
        anvil_test_disable_alloc_fail(ctx);
        CHECK(!failed && declared == ANVIL_ERR_NOMEM && mod->num_debug_types == types, "after %zu allocations nothing is added", allowance);
    }
    anvil_test_fail_alloc_after(ctx, 0);
    CHECK(anvil_debug_type_add_member(record, "x", integer, 0, 0, 0) == ANVIL_ERR_NOMEM && record->num_members == 0, "a member that cannot be added");
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_destroy(ctx);
}

/* Lowering records the IR value each frame slot holds. */
static void test_slot_sources(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_module(ctx, true);
    anvil_func_t *func = mod->funcs;
    while (func && strcmp(func->name, "add") != 0)
        func = func->next;
    anvil_mir_func_t *mir = func ? anvil_x86_64_lower_func_to_mir(func) : NULL;
    CHECK(mir != NULL, "add lowers");
    if (mir) {
        size_t sourced = 0;
        for (size_t slot = 0; slot < anvil_mir_num_frame_slots(mir); slot++) {
            anvil_mir_frame_slot_info_t info;
            sourced += anvil_mir_get_frame_slot_info(mir, (int)slot, &info) && info.source;
        }
        CHECK(sourced == 3, "the three allocas' slots name them (%zu)", sourced);
        CHECK(!anvil_mir_set_frame_slot_source(mir, -1, NULL) && !anvil_mir_set_frame_slot_source(mir, (int)anvil_mir_num_frame_slots(mir), NULL),
              "a slot the function has");
        anvil_mir_func_destroy(mir);
    }
    anvil_ctx_destroy(ctx);
}

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    bool dynamic;            /* a dynamic allocation beside the object */
    unsigned operation;      /* DW_OP_breg of the register the realigned slots are based on */
    const char *operand;     /* the memory operand the printer spells, from the offset */
} realigned_target_t;

/* The frame realigns (anvil_mir_frame_realignment) and bases its slots on
 * the realigned stack pointer, or beside a dynamic allocation on the
 * register that keeps it: i386 ESP or ESI, m68k a5, Linux s390x R15 or R11. */
static const realigned_target_t realigned_targets[] = {
    {ANVIL_ARCH_X86, ANVIL_ABI_SYSV, false, 0x74, "%lld(%%esp)"},  {ANVIL_ARCH_X86, ANVIL_ABI_SYSV, true, 0x76, "%lld(%%esi)"},
    {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, false, 0x74, "%lld(%%esp)"}, {ANVIL_ARCH_M68K, ANVIL_ABI_SYSV, false, 0x7d, "%lld(%%a5)"},
    {ANVIL_ARCH_M68K, ANVIL_ABI_SYSV, true, 0x7d, "%lld(%%a5)"},   {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, false, 0x7f, "%lld(%%r15)"},
    {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, true, 0x7b, "%lld(%%r11)"},
};

/* int far(int a) { _Alignas(64) int big = a; return big; }, with `dynamic`
 * an area of `a` ints allocated beside it, unoptimized: big's location
 * names the register and offset the code addresses it at. */
static void test_realigned_location(const realigned_target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    char *text = NULL;
    size_t length = 0;
    if (anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK) {
        anvil_module_t *mod = anvil_module_create(ctx, "realigned");
        unsigned file = anvil_module_add_debug_file(mod, "far.c", "/src");
        anvil_debug_type_t *integer = anvil_debug_type_base(mod, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *func = anvil_func_create(mod, "far", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
        CHECK(anvil_func_set_debug_loc(func, file, ADD_LINE, 1) == ANVIL_OK, "far's location");
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_set_debug_loc(ctx, file, ADD_LINE, 5);
        anvil_value_t *big = anvil_build_alloca_aligned(ctx, i32, 64, "big");
        CHECK(anvil_debug_declare_variable(big, "big", integer, file, ADD_LINE, 0) == ANVIL_OK, "big declared");
        anvil_build_store(ctx, anvil_func_get_param(func, 0), big);
        if (target->dynamic)
            anvil_build_store(ctx, anvil_func_get_param(func, 0), anvil_build_alloca_dyn(ctx, i32, anvil_func_get_param(func, 0), "area"));
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, big, "value"));
        anvil_clear_debug_loc(ctx);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_NONE);
        if (anvil_module_codegen(mod, &text, &length) != ANVIL_OK)
            text = NULL;
    }
    unsigned code = 0, operation = 0;
    long long offset = 0;
    char operand[64] = "";
    bool found = text && variable_entry(text, "big", &code, &operation, &offset);
    CHECK(found && code == LOCAL_LOCATED && operation == target->operation && snprintf(operand, sizeof(operand), target->operand, offset) > 0 &&
              strstr(text, operand),
          "arch %d abi %d%s: a realigned slot at its register and offset (operation 0x%x, %s)", (int)target->arch, (int)target->abi,
          target->dynamic ? " dynamic" : "", operation, operand);
    free(text);
    anvil_ctx_destroy(ctx);
}

/* An allocation failing anywhere in code generation fails it, or it
 * completes with the entries; either way nothing is left behind. */
static void test_allocation_failure(const entry_target_t *target)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 20000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
        CHECK(anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK, "arch %d abi %d", (int)target->arch, (int)target->abi);
        anvil_module_t *mod = build_module(ctx, true);
        char *text = NULL;
        size_t length = 0;
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_module_codegen(mod, &text, &length) == ANVIL_OK;
        anvil_test_disable_alloc_fail(ctx);
        CHECK(!completed || (text && strstr(text, "anvil_debug_info0:")), "after %zu allocations the text carries the unit", allowance);
        CHECK(mod->debug_unit == NULL, "after %zu allocations no unit is left", allowance);
        free(text);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "arch %d abi %d: code generation completes once allocations succeed", (int)target->arch, (int)target->abi);
}

/* The unit's language: DWARF 5's code (ELF), and in a DWARF 4 unit (Mach-O,
 * COFF) the predecessor of one DWARF 5 added or none; none for a language
 * without a code. The codes are the DWARF standards' tables. */
static void test_languages(void)
{
    const struct {
        anvil_debug_language_t language;
        unsigned dwarf5;
        unsigned dwarf4; /* 0: no DW_AT_language */
    } cases[] = {
        {ANVIL_DEBUG_LANG_NONE, 0, 0},            {ANVIL_DEBUG_LANG_C89, 0x01, 0x01},       {ANVIL_DEBUG_LANG_C99, 0x0c, 0x0c},
        {ANVIL_DEBUG_LANG_C11, 0x1d, 0x0c},       {ANVIL_DEBUG_LANG_COBOL74, 0x05, 0x05},   {ANVIL_DEBUG_LANG_COBOL85, 0x06, 0x06},
        {ANVIL_DEBUG_LANG_OTHER, 0, 0},           {ANVIL_DEBUG_LANG_CPP, 0x04, 0x04},       {ANVIL_DEBUG_LANG_CPP03, 0x19, 0x04},
        {ANVIL_DEBUG_LANG_CPP11, 0x1a, 0x04},     {ANVIL_DEBUG_LANG_CPP14, 0x21, 0x04},     {ANVIL_DEBUG_LANG_OBJC, 0x10, 0x10},
        {ANVIL_DEBUG_LANG_OBJCPP, 0x11, 0x11},    {ANVIL_DEBUG_LANG_ADA83, 0x03, 0x03},     {ANVIL_DEBUG_LANG_ADA95, 0x0d, 0x0d},
        {ANVIL_DEBUG_LANG_FORTRAN77, 0x07, 0x07}, {ANVIL_DEBUG_LANG_FORTRAN90, 0x08, 0x08}, {ANVIL_DEBUG_LANG_FORTRAN95, 0x0e, 0x0e},
        {ANVIL_DEBUG_LANG_FORTRAN03, 0x22, 0x0e}, {ANVIL_DEBUG_LANG_FORTRAN08, 0x23, 0x0e}, {ANVIL_DEBUG_LANG_PASCAL83, 0x09, 0x09},
        {ANVIL_DEBUG_LANG_MODULA2, 0x0a, 0x0a},   {ANVIL_DEBUG_LANG_MODULA3, 0x17, 0},      {ANVIL_DEBUG_LANG_PLI, 0x0f, 0x0f},
        {ANVIL_DEBUG_LANG_JAVA, 0x0b, 0x0b},      {ANVIL_DEBUG_LANG_D, 0x13, 0x13},         {ANVIL_DEBUG_LANG_PYTHON, 0x14, 0x14},
        {ANVIL_DEBUG_LANG_GO, 0x16, 0},           {ANVIL_DEBUG_LANG_RUST, 0x1c, 0},         {ANVIL_DEBUG_LANG_SWIFT, 0x1e, 0},
        {ANVIL_DEBUG_LANG_OCAML, 0x1b, 0},        {ANVIL_DEBUG_LANG_HASKELL, 0x18, 0},      {ANVIL_DEBUG_LANG_JULIA, 0x1f, 0},
    };
    CHECK(sizeof(cases) / sizeof(cases[0]) == ANVIL_DEBUG_LANG_COUNT, "every language checked");
    const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DARWIN, ANVIL_ABI_WIN64};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t i = 0; i < sizeof(abis) / sizeof(abis[0]); i++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
            CHECK(anvil_ctx_set_abi(ctx, abis[i]) == ANVIL_OK, "abi %d", (int)abis[i]);
            anvil_module_t *mod = anvil_module_create(ctx, "language");
            CHECK(anvil_module_add_debug_file(mod, "unit.src", "/src") == 1, "abi %d: a unit", (int)abis[i]);
            CHECK(anvil_module_set_debug_language(mod, cases[c].language) == ANVIL_OK && anvil_module_set_debug_producer(mod, "front end") == ANVIL_OK,
                  "language %d", (int)cases[c].language);
            char *text = NULL;
            size_t length = 0;
            CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_OK && text, "language %d abi %d", (int)cases[c].language, (int)abis[i]);
            unsigned code = abis[i] == ANVIL_ABI_SYSV ? cases[c].dwarf5 : cases[c].dwarf4;
            char unit[160];
            /* An empty unit: its abbreviation without children. */
            if (code)
                snprintf(unit, sizeof(unit), "\t.uleb128 %d\n\t.asciz \"front end\"\n\t.short %u\n\t.asciz \"unit.src\"\n", UNIT_CHILDLESS, code);
            else
                snprintf(unit, sizeof(unit), "\t.uleb128 %d\n\t.asciz \"front end\"\n\t.asciz \"unit.src\"\n", UNIT_NO_LANGUAGE_CHILDLESS);
            CHECK(text && strstr(text, unit), "language %d abi %d: code 0x%x", (int)cases[c].language, (int)abis[i], code);
            free(text);
            anvil_ctx_destroy(ctx);
        }
    }
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "language");
    CHECK(anvil_module_set_debug_language(mod, ANVIL_DEBUG_LANG_COUNT) == ANVIL_ERR_INVALID_ARG, "a known language");
    anvil_ctx_destroy(ctx);
}

/* A DWARF 4 unit names C11 as C99 (DW_LANG_C11 is DWARF 5's); a unit
 * without functions has an empty range; a function without a source line
 * has no declaration. */
static void test_unit_forms(void)
{
    const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DARWIN};
    for (size_t i = 0; i < sizeof(abis) / sizeof(abis[0]); i++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_abi(ctx, abis[i]);
        anvil_module_t *mod = anvil_module_create(ctx, "forms");
        unsigned file = anvil_module_add_debug_file(mod, "forms.c", "/src");
        anvil_module_set_debug_language(mod, ANVIL_DEBUG_LANG_C11);
        anvil_debug_type_t *integer = anvil_debug_type_base(mod, "int", 4, ANVIL_DEBUG_ENCODING_SIGNED);
        anvil_value_t *global = anvil_module_add_global(mod, "only", anvil_type_i32(ctx), ANVIL_LINK_EXTERNAL);
        CHECK(file && anvil_debug_declare_global(global, "only", integer, file, 1) == ANVIL_OK, "a global");
        char *text = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_OK && text, "abi %d: a module without functions", (int)abis[i]);
        char unit[160];
        snprintf(unit, sizeof(unit), "\t.short %u\n\t.asciz \"forms.c\"\n", abis[i] == ANVIL_ABI_SYSV ? 0x1du : 0x0cu);
        CHECK(text && strstr(text, unit), "abi %d: the language its DWARF version has", (int)abis[i]);
        CHECK(text && strstr(text, "\t.quad 0\n\t.long 0\n"), "abi %d: an empty range", (int)abis[i]);
        free(text);

        anvil_func_t *bare = anvil_func_create(mod, "bare", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(bare));
        anvil_build_ret_void(ctx);
        text = NULL;
        unsigned code = 0;
        char lines[1][64];
        CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_OK && text && entry_lines(text, "bare", &code, lines, 1) &&
                  code == FUNCTION_VOID_UNDECLARED_CHILDLESS,
              "abi %d: a function without a line or variables has no declaration and no children (code %u)", (int)abis[i], code);
        free(text);
        anvil_ctx_destroy(ctx);
    }
}

/* Each GNU target's text unoptimized and optimized in `directory`, as
 * <triple>.<level>.s, for tests/run_dwarf_verify.sh. */
static int emit_texts(const char *directory)
{
    const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    const char *level_names[] = {"none", "standard"};
    for (size_t target = 0; target < sizeof(entry_targets) / sizeof(entry_targets[0]); target++) {
        if (!entry_targets[target].triple)
            continue;
        for (size_t level = 0; level < sizeof(levels) / sizeof(levels[0]); level++) {
            char *text = generate(&entry_targets[target], levels[level], true);
            char path[512];
            snprintf(path, sizeof(path), "%s/%s.%s.s", directory, entry_targets[target].triple, level_names[level]);
            FILE *file = text ? fopen(path, "w") : NULL;
            bool written = file && fputs(text, file) >= 0;
            if (file && fclose(file) != 0)
                written = false;
            free(text);
            if (!written) {
                fprintf(stderr, "debug_info_regression: cannot write %s\n", path);
                return 1;
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--emit") == 0)
        return emit_texts(argv[2]);
    test_api();
    test_slot_sources();
    for (size_t target = 0; target < sizeof(entry_targets) / sizeof(entry_targets[0]); target++) {
        test_entries(&entry_targets[target], ANVIL_OPT_NONE);
        test_entries(&entry_targets[target], ANVIL_OPT_STANDARD);
    }
    for (size_t target = 0; target < sizeof(entry_targets) / sizeof(entry_targets[0]); target++)
        if (entry_targets[target].info_section)
            test_allocation_failure(&entry_targets[target]);
    for (size_t target = 0; target < sizeof(realigned_targets) / sizeof(realigned_targets[0]); target++)
        test_realigned_location(&realigned_targets[target]);
    test_unit_forms();
    test_languages();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("debug_info_regression: all passed\n");
    return 0;
}
