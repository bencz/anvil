/* Function and global names may hold UTF-8 characters of U+0080 and above
 * (a front end's extended identifiers), well formed only.  GNU syntax
 * printers write such a name, its prefix ('_' on Darwin and Win32) and the
 * local labels derived from it in double quotes, wherever it stands (ELF,
 * Mach-O, COFF, the PowerPC printer's instruction operands also in
 * parentheses, which LLVM's PowerPC assembler needs); HLASM, whose source
 * holds no such characters, renames the symbol (systemz_symbol_name) and
 * gives it no ALIAS.  The public MIR printers (anvil_*_emit_mir) spell a
 * function's text so too. */
#include "anvil/anvil.h"
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_m68k_mir.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_x86_64_mir.h"
#include "anvil/anvil_x86_mir.h"
#include "../src/backend/common/obj_format.h"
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

/* "f" U+00E9, "s" U+00E7, U+00E1 "gua", U+00E9 "xt" (an undefined function), U+1F600 alone. */
#define NAME_FUNCTION "f\xC3\xA9"
#define NAME_INTERNAL "s\xC3\xA7"
#define NAME_GLOBAL "\xC3\xA1gua"
#define NAME_EXTERNAL "\xC3\xA9xt"
#define NAME_ASTRAL "\xF0\x9F\x98\x80"

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *name;
    bool hlasm;
    const char *prefix;
    bool parenthesized;
    bool numbered_labels; /* SystemZ: block labels carry the block's number, not its name */
} target_t;

/* Whether every byte of U+0080 and above in `text` stands between double
 * quotes, and none outside a name (a string's bytes are escapes). */
static bool extended_bytes_quoted(const char *text)
{
    bool quoted = false;
    for (const unsigned char *c = (const unsigned char *)text; *c; c++) {
        if (quoted && *c == '\\' && c[1]) {
            c++;
            continue;
        }
        if (*c == '"')
            quoted = !quoted;
        else if (*c == '\n')
            quoted = false;
        else if (*c >= 0x80 && !quoted)
            return false;
    }
    return true;
}

static bool any_extended_byte(const char *text)
{
    for (const unsigned char *c = (const unsigned char *)text; *c; c++) {
        if (*c >= 0x80)
            return true;
    }
    return false;
}

static void test_invalid_names(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "invalid");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, NULL, 0, false);
    /* Truncated, a stray continuation, overlong, a surrogate, past U+10FFFF, a byte no UTF-8 holds. */
    static const char *const invalid[] = {"a\xC3", "\xA9x", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xFF", "\xC3\xA9-x"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        char message[128];
        snprintf(message, sizeof(message), "ill-formed UTF-8 name %zu is refused", i);
        CHECK(!anvil_func_create(module, invalid[i], type, ANVIL_LINK_EXTERNAL) && !anvil_func_declare(module, invalid[i], type) &&
                  !anvil_module_add_global(module, invalid[i], i32, ANVIL_LINK_EXTERNAL) && anvil_ctx_get_last_error(ctx) == ANVIL_ERR_INVALID_ARG,
              message);
    }
    CHECK(anvil_module_add_global(module, NAME_ASTRAL, i32, ANVIL_LINK_EXTERNAL) != NULL, "a name of one character of four bytes is a symbol");
    CHECK(anvil_func_declare(module, "a\xC2\x80\xDF\xBF\xEF\xBF\xBF\xF4\x8F\xBF\xBF", type) != NULL, "the limits of each UTF-8 length are symbols");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* `fé` loads `água`, calls the internal `sç` and the undefined `éxt`; a block of `sç` is named in UTF-8 too. */
static anvil_module_t *build_module(anvil_ctx_t *ctx, anvil_func_t **printed)
{
    anvil_module_t *module = anvil_module_create(ctx, "names");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *unary = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_value_t *global = anvil_module_add_global(module, NAME_GLOBAL, i32, ANVIL_LINK_EXTERNAL);
    anvil_func_t *internal = anvil_func_create(module, NAME_INTERNAL, unary, ANVIL_LINK_INTERNAL);
    anvil_func_t *external = anvil_func_declare(module, NAME_EXTERNAL, unary);
    anvil_func_t *function = anvil_func_create(module, NAME_FUNCTION, anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    *printed = internal;
    if (!global || !internal || !external || !function || !anvil_global_set_initializer(global, anvil_const_i32(ctx, 3)))
        return module;

    anvil_block_t *positive = anvil_block_create(internal, "posi\xC3\xA7\xC3\xA3o");
    anvil_block_t *other = anvil_block_create(internal, "other");
    anvil_set_insert_point(ctx, anvil_func_get_entry(internal));
    anvil_value_t *parameter = anvil_func_get_param(internal, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, parameter, anvil_const_i32(ctx, 0), "test"), positive, other);
    anvil_set_insert_point(ctx, positive);
    anvil_build_ret(ctx, anvil_build_add(ctx, parameter, anvil_const_i32(ctx, 1), "next"));
    anvil_set_insert_point(ctx, other);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));

    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *loaded = anvil_build_load(ctx, i32, global, "loaded");
    anvil_value_t *first = NULL;
    anvil_value_t *second = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(internal), &loaded, 1, "first", &first);
    anvil_build_call_checked(ctx, anvil_func_get_value(external), &first, 1, "second", &second);
    anvil_build_ret(ctx, second);
    return module;
}

static anvil_ctx_t *target_ctx(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (ctx && target->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, target->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

/* `prefix` and `name` in double quotes, then `after`: "_fé":, ("fé")... */
static bool has_spelling(const char *text, const char *before, const char *prefix, const char *name, const char *after)
{
    char spelling[128];
    snprintf(spelling, sizeof(spelling), "%s\"%s%s\"%s", before, prefix, name, after);
    return strstr(text, spelling) != NULL;
}

/* A label definition line `".L...sç...":` (Mach-O: `"L...`). */
static bool local_label_quoted(const char *text)
{
    for (const char *line = strstr(text, "\n\""); line; line = strstr(line + 1, "\n\"")) {
        const char *end = strchr(line + 2, '"');
        const char *name = strstr(line, NAME_INTERNAL);
        bool local = line[2] == 'L' || (line[2] == '.' && line[3] == 'L');
        if (local && end && end[1] == ':' && name && name < end)
            return true;
    }
    return false;
}

static void check_gnu(const target_t *target, const char *text, const char *what)
{
    char message[192];
    snprintf(message, sizeof(message), "%s %s: every UTF-8 byte stands in a quoted name", target->name, what);
    CHECK(extended_bytes_quoted(text), message);
    snprintf(message, sizeof(message), "%s %s: the definitions are quoted names with their prefix", target->name, what);
    CHECK(has_spelling(text, "\n", target->prefix, NAME_FUNCTION, ":") && has_spelling(text, "\n", target->prefix, NAME_INTERNAL, ":"), message);
    const char *open = target->parenthesized ? "(" : "";
    const char *close = target->parenthesized ? ")" : "";
    char before[8];
    char after[8];
    snprintf(before, sizeof(before), " %s", open);
    snprintf(after, sizeof(after), "%s", close);
    snprintf(message, sizeof(message), "%s %s: a call names the quoted callee%s", target->name, what, target->parenthesized ? " in parentheses" : "");
    CHECK(has_spelling(text, before, target->prefix, NAME_INTERNAL, after) || has_spelling(text, "\t", target->prefix, NAME_INTERNAL, after), message);
    snprintf(message, sizeof(message), "%s %s: a local label derived from the name is quoted", target->name, what);
    CHECK(local_label_quoted(text), message);
    snprintf(message, sizeof(message), "%s %s: a block label's block name has its UTF-8 bytes made '_'", target->name, what);
    CHECK(target->numbered_labels || strstr(text, NAME_INTERNAL "_posi____o_") != NULL, message);
    if (!extended_bytes_quoted(text) || !has_spelling(text, "\n", target->prefix, NAME_FUNCTION, ":"))
        fprintf(stderr, "%s\n", text);
}

/* `function` printed alone by its target's public MIR printer (lowered and
 * allocated for the context's ABI). */
static bool print_mir(const target_t *target, anvil_func_t *function, char **text, size_t *length)
{
    anvil_abi_t abi = function->parent->ctx->abi;
    anvil_mir_func_t *mir = NULL;
    bool ok = false;
    switch (target->arch) {
    case ANVIL_ARCH_X86_64:
        mir = anvil_x86_64_lower_func_to_mir(function);
        ok = mir && anvil_x86_64_regalloc_mir_abi(mir, abi) && anvil_x86_64_emit_mir_abi(mir, abi, ANVIL_SYNTAX_GAS, text, length);
        break;
    case ANVIL_ARCH_X86:
        mir = anvil_x86_lower_func_to_mir(function);
        ok = mir && anvil_x86_regalloc_mir(mir) && anvil_x86_emit_mir_abi(mir, function, abi, ANVIL_SYNTAX_GAS, text, length);
        break;
    case ANVIL_ARCH_ARM64:
        mir = anvil_arm64_lower_func_to_mir(function);
        ok = mir && anvil_arm64_regalloc_mir(mir) && anvil_arm64_emit_mir_abi(mir, abi, text, length);
        break;
    case ANVIL_ARCH_PPC32:
    case ANVIL_ARCH_PPC64:
    case ANVIL_ARCH_PPC64LE: {
        anvil_ppc_variant_t variant = target->arch == ANVIL_ARCH_PPC32   ? ANVIL_PPC_VARIANT_PPC32
                                      : target->arch == ANVIL_ARCH_PPC64 ? ANVIL_PPC_VARIANT_PPC64
                                                                         : ANVIL_PPC_VARIANT_PPC64LE;
        mir = anvil_ppc_lower_func_to_mir(function, variant);
        ok = mir && anvil_ppc_regalloc_mir(mir, variant) && anvil_ppc_emit_mir(mir, variant, text, length);
        break;
    }
    case ANVIL_ARCH_M68K:
        mir = anvil_m68k_lower_func_to_mir(function);
        ok = mir && anvil_m68k_regalloc_mir(mir) && anvil_m68k_emit_mir(mir, function, text, length);
        break;
    default: {
        anvil_mainframe_variant_t variant = target->arch == ANVIL_ARCH_S370      ? ANVIL_MAINFRAME_VARIANT_S370
                                            : target->arch == ANVIL_ARCH_S370_XA ? ANVIL_MAINFRAME_VARIANT_S370_XA
                                            : target->arch == ANVIL_ARCH_S390    ? ANVIL_MAINFRAME_VARIANT_S390
                                            : target->hlasm                      ? ANVIL_MAINFRAME_VARIANT_ZARCH
                                                                                 : ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX;
        mir = anvil_mainframe_lower_func_to_mir(function, variant);
        ok = mir && anvil_mainframe_regalloc_mir(mir, variant) && anvil_mainframe_emit_mir(mir, variant, text, length);
        break;
    }
    }
    anvil_mir_func_destroy(mir);
    return ok;
}

static void test_target(const target_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target);
    char message[192];
    snprintf(message, sizeof(message), "%s: the target is available", target->name);
    CHECK(ctx != NULL, message);
    if (!ctx)
        return;
    anvil_func_t *function = NULL;
    anvil_module_t *module = build_module(ctx, &function);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s: a module of UTF-8 names compiles", target->name);
    CHECK(built, message);
    if (!built)
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
    if (built && target->hlasm) {
        snprintf(message, sizeof(message), "%s: HLASM renames the symbols, with no UTF-8 byte and no ALIAS", target->name);
        CHECK(!any_extended_byte(assembly) && !strstr(assembly, "ALIAS"), message);
    } else if (built) {
        check_gnu(target, assembly, "module");
        snprintf(message, sizeof(message), "%s: the length of a printed module is its text's", target->name);
        CHECK(length == strlen(assembly), message);
    }
    free(assembly);

    /* One function's text, as the backend prints it alone. */
    char *text = NULL;
    size_t text_length = 0;
    bool printed = function && ctx->backend->ops->codegen_func(ctx->backend, function, &text, &text_length) == ANVIL_OK && text;
    snprintf(message, sizeof(message), "%s: a function of a UTF-8 name prints alone", target->name);
    CHECK(printed, message);
    if (printed && target->hlasm) {
        snprintf(message, sizeof(message), "%s: HLASM's function text holds no UTF-8 byte", target->name);
        CHECK(!any_extended_byte(text), message);
    } else if (printed) {
        snprintf(message, sizeof(message), "%s function: every UTF-8 byte stands in a quoted name", target->name);
        CHECK(extended_bytes_quoted(text) && has_spelling(text, "\n", target->prefix, NAME_INTERNAL, ":") && text_length == strlen(text), message);
    }
    free(text);

    text = NULL;
    printed = function && print_mir(target, function, &text, &text_length) && text;
    snprintf(message, sizeof(message), "%s: the MIR printer prints a function of a UTF-8 name", target->name);
    CHECK(printed, message);
    if (printed && target->hlasm) {
        snprintf(message, sizeof(message), "%s: HLASM's MIR text holds no UTF-8 byte", target->name);
        CHECK(!any_extended_byte(text), message);
    } else if (printed) {
        snprintf(message, sizeof(message), "%s MIR printer: every UTF-8 byte stands in a quoted name", target->name);
        CHECK(extended_bytes_quoted(text) && has_spelling(text, "\n", target->prefix, NAME_INTERNAL, ":") && local_label_quoted(text) &&
                  text_length == strlen(text),
              message);
    }
    free(text);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The decorated names of i386 Win32 (COFF): `_name@bytes` for stdcall,
 * `@name@bytes` for fastcall, each quoted whole. */
static void test_win32_decorations(void)
{
    static const target_t win32 = {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, "i386 Win32", false, "_", false, false};
    static const struct {
        anvil_cc_t cc;
        const char *name;
        const char *spelling;
    } cases[] = {
        {ANVIL_CC_STDCALL, "stdcall", "\"_" NAME_FUNCTION "@4\""},
        {ANVIL_CC_FASTCALL, "fastcall", "\"@" NAME_FUNCTION "@4\""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        anvil_ctx_t *ctx = target_ctx(&win32);
        if (!ctx)
            return;
        anvil_module_t *module = anvil_module_create(ctx, "decorated");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *callee = anvil_func_create(module, NAME_FUNCTION, anvil_type_func_cc(ctx, i32, &i32, 1, false, cases[i].cc), ANVIL_LINK_EXTERNAL);
        anvil_func_t *caller = anvil_func_create(module, "caller", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        char *assembly = NULL;
        size_t length = 0;
        bool built = false;
        if (callee && caller) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
            anvil_build_ret(ctx, anvil_func_get_param(callee, 0));
            anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
            anvil_value_t *argument = anvil_const_i32(ctx, 7);
            anvil_value_t *result = NULL;
            anvil_build_call_checked(ctx, anvil_func_get_value(callee), &argument, 1, "result", &result);
            anvil_build_ret(ctx, result);
            built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        }
        char message[160];
        char definition[64];
        char call[64];
        snprintf(definition, sizeof(definition), "\n%s:", cases[i].spelling);
        snprintf(call, sizeof(call), "\tcall %s\n", cases[i].spelling);
        snprintf(message, sizeof(message), "i386 Win32 %s: the decorated name is quoted whole where it is defined and called", cases[i].name);
        CHECK(built && extended_bytes_quoted(assembly) && strstr(assembly, definition) && strstr(assembly, call), message);
        if (built && !strstr(assembly, call))
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A printer's text whose buffer ran out of memory is no text, and so is
 * one whose quoted copy cannot be allocated, through the context's
 * countdown (a module's text) or the MachineIR function's (a public MIR
 * printer's); a text of ASCII names is not copied. */
static void test_finish_failure(void)
{
    anvil_strbuf_t code;
    anvil_strbuf_init(&code);
    anvil_strbuf_append(&code, "\tcall f\xC3\xA9\n");
    code.failed = true;
    char *text = NULL;
    size_t length = 1;
    CHECK(anvil_obj_finish_text(NULL, NULL, &code, &anvil_obj_format_elf, false, &text, &length) == ANVIL_ERR_NOMEM && !text,
          "a failed printer buffer finishes as out of memory, with no text");

    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_mir_func_t *mir = anvil_mir_func_create("f");
    CHECK(ctx && mir, "a context and a MachineIR function");
    if (!ctx || !mir) {
        anvil_mir_func_destroy(mir);
        anvil_ctx_destroy(ctx);
        return;
    }
    for (int through_mir = 0; through_mir < 2; through_mir++) {
        anvil_strbuf_init(&code);
        anvil_strbuf_append(&code, "\tcall f\xC3\xA9\n");
        if (through_mir)
            anvil_mir_test_fail_alloc_after(mir, 0);
        else
            anvil_test_fail_alloc_after(ctx, 0);
        text = NULL;
        anvil_error_t status = anvil_obj_finish_text(through_mir ? NULL : ctx, through_mir ? mir : NULL, &code, &anvil_obj_format_elf, false, &text, &length);
        CHECK(status == ANVIL_ERR_NOMEM && !text, through_mir ? "a quoted copy the MachineIR function cannot allocate is no text"
                                                              : "a quoted copy the context cannot allocate is no text");
        free(text);

        char *ascii = malloc(sizeof("\tcall f\n"));
        if (ascii)
            memcpy(ascii, "\tcall f\n", sizeof("\tcall f\n"));
        CHECK(ascii && anvil_obj_quote_extended_names(through_mir ? NULL : ctx, through_mir ? mir : NULL, &anvil_obj_format_elf, false, &ascii, NULL) &&
                  strcmp(ascii, "\tcall f\n") == 0,
              "a text of ASCII names needs no allocation");
        free(ascii);
        anvil_mir_test_disable_alloc_fail(mir);
        anvil_test_disable_alloc_fail(ctx);
    }
    anvil_mir_func_destroy(mir);
    anvil_ctx_destroy(ctx);
}

/* An allocation failing anywhere in a module's code generation, the quoted
 * copy of its text among them (the last one), fails it with no text;
 * once every allocation succeeds the text is quoted. */
static void test_allocation_failure(const target_t *target)
{
    bool completed = false;
    size_t allowance = 0;
    for (; !completed && allowance < 100000; allowance++) {
        anvil_ctx_t *ctx = target_ctx(target);
        if (!ctx)
            return;
        anvil_func_t *function = NULL;
        anvil_module_t *module = build_module(ctx, &function);
        char *assembly = NULL;
        size_t length = 0;
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_error_t status = anvil_module_codegen(module, &assembly, &length);
        anvil_test_disable_alloc_fail(ctx);
        completed = status == ANVIL_OK;
        char message[160];
        snprintf(message, sizeof(message), "%s: after %zu allocations the module fails with no text, or is quoted", target->name, allowance);
        CHECK(completed ? assembly && extended_bytes_quoted(assembly) : !assembly, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    char message[160];
    snprintf(message, sizeof(message), "%s: code generation completes once allocations succeed", target->name);
    CHECK(completed && allowance > 1, message);
}

/* The spelling rule on text of every shape a printer writes. */
static void test_quoting(void)
{
    static const struct {
        const anvil_obj_format_t *format;
        bool parenthesize;
        const char *in;
        const char *out;
    } cases[] = {
        {&anvil_obj_format_elf, false, "\tmovl $\xC3\xA9+4, %eax\n", "\tmovl $\"\xC3\xA9\"+4, %eax\n"},
        {&anvil_obj_format_elf, false, "\tcall \xC3\xA9@PLT\n", "\tcall \"\xC3\xA9\"@PLT\n"},
        {&anvil_obj_format_elf, false, "\t.size f\xC3\xA9, .-f\xC3\xA9\n", "\t.size \"f\xC3\xA9\", .-\"f\xC3\xA9\"\n"},
        {&anvil_obj_format_elf, false, "\t.asciz \"\xC3\xA9 \\\" \xC3\xA9\"\n\t.long a\xC3\xA9$1\n", "\t.asciz \"\xC3\xA9 \\\" \xC3\xA9\"\n\t.long \"a\xC3\xA9$1\"\n"},
        {&anvil_obj_format_elf, false, "\tcall \"\xC3\xA9\"\n\tcall plain\n", "\tcall \"\xC3\xA9\"\n\tcall plain\n"},
        {&anvil_obj_format_elf, false, "\tldr x0, [x0, :lo12:\xC3\xA9]\n", "\tldr x0, [x0, :lo12:\"\xC3\xA9\"]\n"},
        {&anvil_obj_format_macho, false, "\tadrp x9, _\xC3\xA9@GOTPAGE\n", "\tadrp x9, \"_\xC3\xA9\"@GOTPAGE\n"},
        {&anvil_obj_format_coff, false, "\tcall _f\xC3\xA9@8\n", "\tcall \"_f\xC3\xA9@8\"\n"},
        {&anvil_obj_format_elf, true, "\t.globl f\xC3\xA9\nf\xC3\xA9:\n.L.3f\xC3\xA9_b_0:\n\tbl f\xC3\xA9\n\taddis 3, 2, \xC3\xA9+4@toc@ha\n",
         "\t.globl \"f\xC3\xA9\"\n\"f\xC3\xA9\":\n\".L.3f\xC3\xA9_b_0\":\n\tbl (\"f\xC3\xA9\")\n\taddis 3, 2, (\"\xC3\xA9\")+4@toc@ha\n"},
        {&anvil_obj_format_elf, false, "\tret\n", "\tret\n"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t length = strlen(cases[i].in);
        char *text = malloc(length + 1);
        if (text)
            memcpy(text, cases[i].in, length + 1);
        char message[96];
        snprintf(message, sizeof(message), "quoting case %zu", i);
        bool done = text && anvil_obj_quote_extended_names(NULL, NULL, cases[i].format, cases[i].parenthesize, &text, &length);
        CHECK(done && strcmp(text, cases[i].out) == 0 && length == strlen(cases[i].out), message);
        if (done && strcmp(text, cases[i].out) != 0)
            fprintf(stderr, "got:\n%s\nwant:\n%s\n", text, cases[i].out);
        free(text);
    }
}

int main(void)
{
    static const target_t targets[] = {
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, "x86-64", false, "", false, false},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, "x86-64 Darwin", false, "_", false, false},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "x86-64 Win64", false, "", false, false},
        {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386", false, "", false, false},
        {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, "i386 Win32", false, "_", false, false},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, "ARM64", false, "", false, false},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "ARM64 Darwin", false, "_", false, false},
        {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, "ppc32", false, "", true, false},
        {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, "ppc64", false, "", true, false},
        {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, "ppc64le", false, "", true, false},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, "s390x", false, "", false, true},
        {ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, "m68k", false, "", false, false},
        {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, "S/370", true, "", false, false},
        {ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, "S/370-XA", true, "", false, false},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, "S/390", true, "", false, false},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, "z/Architecture", true, "", false, false},
    };
    test_invalid_names();
    test_quoting();
    test_finish_failure();
    test_win32_decorations();
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        test_target(&targets[i]);
        if (!targets[i].hlasm)
            test_allocation_failure(&targets[i]);
    }
    if (failures) {
        fprintf(stderr, "%d symbol spelling regression check(s) failed\n", failures);
        return 1;
    }
    printf("symbol spelling regression tests passed\n");
    return 0;
}
