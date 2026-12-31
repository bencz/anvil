/*
 * Regression tests for the S/370 printer's Assembler XF facts (doc/MAINFRAME.md,
 * "Assembler XF"): symbols of at most 8 characters with '_' written '@' and
 * no ALIAS, numbered local labels with their text as a remark, no AMODE or
 * RMODE, signed word literals, LRER for a rounding to short, SI operands
 * without an index, and the address constants a call loads on the 31-bit
 * forms.  tests/run_tk5.py assembles the output with Assembler XF itself.
 */

#include <anvil/anvil.h>

#include "../src/backend/systemz/systemz_internal.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

static char *codegen(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    char *text = NULL;
    size_t length = 0;
    if (anvil_module_codegen(mod, &text, &length) != ANVIL_OK) {
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        return NULL;
    }
    return text;
}

/* A line of `text` starting with `start` and holding `holding` (NULL: any). */
static bool has_line(const char *text, const char *start, const char *holding)
{
    size_t length = strlen(start);
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t size = end ? (size_t)(end - line) : strlen(line);
        if (size >= length && strncmp(line, start, length) == 0) {
            if (!holding)
                return true;
            for (size_t at = 0; at + strlen(holding) <= size; at++)
                if (strncmp(line + at, holding, strlen(holding)) == 0)
                    return true;
        }
        line = end ? end + 1 : NULL;
    }
    return false;
}

static anvil_func_t *unary_function(anvil_ctx_t *ctx, anvil_module_t *mod, const char *name, anvil_type_t *result, anvil_type_t *param,
                                    anvil_linkage_t linkage)
{
    anvil_type_t *params[] = {param};
    anvil_func_t *func = anvil_func_create(mod, name, anvil_type_func(ctx, result, params, 1, false), linkage);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    return func;
}

static void test_names_and_statements(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S370, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "xf_names");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_func_t *helper = unary_function(ctx, mod, "helper", u32, u32, ANVIL_LINK_INTERNAL);
    anvil_value_t *x = anvil_func_get_param(helper, 0);
    anvil_block_t *big = anvil_block_create(helper, "big");
    anvil_block_t *small = anvil_block_create(helper, "small");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, x, anvil_const_u32(ctx, 0x80000001u), "below"), small, big);
    anvil_set_insert_point(ctx, big);
    anvil_build_ret(ctx, anvil_const_u32(ctx, 1));
    anvil_set_insert_point(ctx, small);
    anvil_build_ret(ctx, x);
    anvil_func_t *declared = anvil_func_declare(mod, "a_routine_with_a_long_name", anvil_type_func(ctx, u32, (anvil_type_t *[]){u32}, 1, false));
    /* A source name whose remark would pass column 71 is cut there. */
    anvil_func_t *longest = anvil_func_declare(mod, "a_source_name_much_longer_than_the_remarks_field_of_a_statement_holds",
                                               anvil_type_func(ctx, u32, (anvil_type_t *[]){u32}, 1, false));
    anvil_func_t *caller = unary_function(ctx, mod, "cal_ler", u32, u32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0)};
    anvil_value_t *first = NULL, *second = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(helper), args, 1, "h", &first), "the internal call should build");
    args[0] = first;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(declared), args, 1, "e", &second), "the external call should build");
    args[0] = second;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(longest), args, 1, "l", &second), "the call of the longest name should build");
    anvil_build_ret(ctx, second);
    anvil_func_t *narrow = unary_function(ctx, mod, "narrow", f32, f64, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_build_fptrunc(ctx, anvil_func_get_param(narrow, 0), f32, "n"));
    anvil_func_t *truncate = unary_function(ctx, mod, "truncate", i32, f64, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_build_fptosi(ctx, anvil_func_get_param(truncate, 0), i32, "t"));
    char *text = codegen(ctx, mod);
    CHECK(text != NULL, "the module should print");
    CHECK(text && has_line(text, "XF@NAMES CSECT", NULL), "the module's section is named in 8 characters, '_' written '@'");
    CHECK(text && !strstr(text, " AMODE ") && !strstr(text, " RMODE ") && !strstr(text, " ALIAS "), "Assembler XF has no AMODE, RMODE or ALIAS");
    CHECK(text && has_line(text, "         ENTRY CAL@LER", NULL), "a name of at most 8 characters keeps GCCMVS's spelling");
    CHECK(text && has_line(text, "         EXTRN A@R", " a_routine_with_a_long_name"), "a renamed external carries its source name as a remark");
    CHECK(text && has_line(text, "         EXTRN A@S", " a_source_name_much_longer_than_the_remark") &&
              !has_line(text, "         EXTRN A@S", " a_source_name_much_longer_than_the_remarks"),
          "a remark ends at column 71");
    CHECK(text && has_line(text, "         L     R15,=A(HELPER)", NULL), "an internal function is addressed by an A-type constant");
    CHECK(text && has_line(text, "         L     R15,=V(A@R", NULL), "an external function by a V-type constant");
    CHECK(text && has_line(text, "#", " HELPER#B1"), "a local label is numbered, its HLASM text a remark");
    CHECK(text && strstr(text, "=F'-2147483647'") && !strstr(text, "=F'2147483649'"), "a word literal is printed in its signed range");
    CHECK(text && has_line(text, "         LRER  F", NULL) && !strstr(text, "LEDR"), "a rounding to short is LRER");
    CHECK(text && has_line(text, "         TM    ", "(R") && !has_line(text, "         TM    ", "(,R"), "an SI operand has no index field");
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        size_t size = end ? (size_t)(end - line) : strlen(line);
        if (size > 71 && line[0] != '*') {
            CHECK(false, "no statement passes column 71");
            break;
        }
        if (line[0] != ' ' && line[0] != '*') {
            size_t label = strcspn(line, " \n");
            CHECK(label <= 8, "no label has more than 8 characters");
        }
    }
    if (failures && text)
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A module of two external functions named `first` and `second`; its code,
 * or NULL with the context's error. */
static char *two_functions(anvil_ctx_t *ctx, const char *first, const char *second)
{
    anvil_module_t *mod = anvil_module_create(ctx, "clash");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *one = unary_function(ctx, mod, first, i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(one, 0));
    anvil_func_t *two = unary_function(ctx, mod, second, i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(two, 0));
    char *text = NULL;
    size_t length = 0;
    if (anvil_module_codegen(mod, &text, &length) != ANVIL_OK)
        text = NULL;
    anvil_module_destroy(mod);
    return text;
}

/* A renamed symbol is marked by '$', which no plain name holds: HLASM
 * spells many_pairs MAN@SMUI and man_smui MAN_SMUI, Assembler XF MAN$SMUI
 * and MAN@SMUI.  Two hashes that meet in 8 characters (collide_2969 and
 * collide_7302, both COL$MG4D) are refused. */
static void test_collision(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S370, NULL);
    char *text = two_functions(ctx, "many_pairs", "man_smui");
    CHECK(text && has_line(text, "         ENTRY MAN$SMUI", " many_pairs") && has_line(text, "         ENTRY MAN@SMUI", " man_smui"),
          "a renamed symbol and a plain one that HLASM would spell alike in Assembler XF stay apart");
    free(text);
    text = two_functions(ctx, "collide_2969", "collide_7302");
    CHECK(!text, "two hashes that meet fail code generation");
    const char *error = anvil_ctx_get_error(ctx);
    CHECK(error && strstr(error, "'collide_2969'") && strstr(error, "'collide_7302'") && strstr(error, "COL$MG4D"), "the error names both symbols");
    free(text);
    anvil_ctx_destroy(ctx);
}

/* The names a call reaches with no declaration take part: a run-time
 * helper whose spelling meets a function's is refused like two functions
 * (a table naming collide_2969 against a function collide_7302), libgcc's
 * names and the decimal routines' pass, and a function named as one of
 * them is that name, not a second one. */
static void test_undeclared_names(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S370, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "helpers");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *one = unary_function(ctx, mod, "collide_7302", i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(one, 0));
    anvil_func_t *two = unary_function(ctx, mod, "__divdi3", i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(two, 0));
    anvil_func_t *three = unary_function(ctx, mod, "__anvil_decimal_add", i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(three, 0));
    anvil_runtime_helpers_t clashing = anvil_libgcc_helpers;
    clashing.mul32 = "collide_2969";
    CHECK(!systemz_xf_names_distinct(mod, &clashing), "a helper whose spelling meets a function's is refused");
    const char *error = anvil_ctx_get_error(ctx);
    CHECK(error && strstr(error, "'collide_2969'") && strstr(error, "'collide_7302'"), "the error names the helper and the function");
    CHECK(systemz_xf_names_distinct(mod, &anvil_libgcc_helpers), "libgcc's names and the decimal routines spell apart from the module's");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* The facts of every 31-bit form, under the arena as under the OS linkage:
 * a call to an internal function loads an A-type constant, one to an
 * external a V-type constant; the HFP truncation's sign test is D(B). */
static void test_forms(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        bool hfp_truncation;
    } forms[] = {
        {ANVIL_ARCH_S370, "S/370", true},
        {ANVIL_ARCH_S370_XA, "S/370-XA", true},
        {ANVIL_ARCH_S390, "S/390", false},
    };
    static const anvil_abi_t abis[] = {ANVIL_ABI_MVS, ANVIL_ABI_MVS_OS};
    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
        for (size_t a = 0; a < sizeof(abis) / sizeof(abis[0]); a++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(forms[f].arch, NULL);
            if (!ctx || anvil_ctx_set_abi(ctx, abis[a]) != ANVIL_OK) {
                fprintf(stderr, "[FAIL] %s: the context should take the linkage\n", forms[f].name);
                failures++;
                anvil_ctx_destroy(ctx);
                continue;
            }
            anvil_module_t *mod = anvil_module_create(ctx, "forms");
            anvil_type_t *i32 = anvil_type_i32(ctx);
            anvil_type_t *f64 = anvil_type_f64(ctx);
            anvil_func_t *helper = unary_function(ctx, mod, "helper", i32, i32, ANVIL_LINK_INTERNAL);
            anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(helper, 0), anvil_const_i32(ctx, 3), "h"));
            anvil_func_t *declared = anvil_func_declare(mod, "outside", anvil_type_func(ctx, i32, (anvil_type_t *[]){i32}, 1, false));
            anvil_func_t *caller = unary_function(ctx, mod, "caller", i32, f64, ANVIL_LINK_EXTERNAL);
            anvil_value_t *args[] = {anvil_build_fptosi(ctx, anvil_func_get_param(caller, 0), i32, "t")};
            anvil_value_t *first = NULL, *second = NULL;
            bool built = anvil_build_call_checked(ctx, anvil_func_get_value(helper), args, 1, "h", &first);
            args[0] = first;
            built = built && anvil_build_call_checked(ctx, anvil_func_get_value(declared), args, 1, "e", &second);
            anvil_build_ret(ctx, second);
            char *text = built ? codegen(ctx, mod) : NULL;
            char message[160];
            snprintf(message, sizeof(message), "%s, %s: an internal function is called through =A, an external through =V", forms[f].name,
                     abis[a] == ANVIL_ABI_MVS ? "arena" : "OS linkage");
            CHECK(text && has_line(text, "         L     R15,=A(HELPER)", NULL) && has_line(text, "         L     R15,=V(OUTSIDE)", NULL), message);
            if (forms[f].hfp_truncation) {
                snprintf(message, sizeof(message), "%s, %s: the sign test's SI operand has no index field", forms[f].name,
                         abis[a] == ANVIL_ABI_MVS ? "arena" : "OS linkage");
                CHECK(text && has_line(text, "         TM    ", "(R") && !has_line(text, "         TM    ", "(,R"), message);
            }
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* A module named as one of its functions: the control section and the
 * function's label cannot share the name (Assembler XF's IFO196, HLASM's
 * ASMA043E), so the section spells from the name as a renamed one, on
 * every HLASM form. */
static void test_section_apart_from_symbols(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *section;
    } forms[] = {
        {ANVIL_ARCH_S370, "SWE$"},
        {ANVIL_ARCH_S370_XA, "SWE@"},
        {ANVIL_ARCH_S390, "SWE@"},
        {ANVIL_ARCH_ZARCH, "SWE@"},
    };
    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(forms[f].arch, NULL);
        anvil_module_t *mod = anvil_module_create(ctx, "sweep");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *func = unary_function(ctx, mod, "sweep", i32, i32, ANVIL_LINK_EXTERNAL);
        anvil_build_ret(ctx, anvil_func_get_param(func, 0));
        char *text = codegen(ctx, mod);
        CHECK(text && has_line(text, forms[f].section, " CSECT") && has_line(text, "SWEEP    DS    0H", NULL),
              "a section named as its module's function spells apart from it");
        free(text);
        anvil_module_destroy(mod);
        mod = anvil_module_create(ctx, "other");
        func = unary_function(ctx, mod, "sweep", i32, i32, ANVIL_LINK_EXTERNAL);
        anvil_build_ret(ctx, anvil_func_get_param(func, 0));
        text = codegen(ctx, mod);
        CHECK(text && has_line(text, "OTHER    CSECT", NULL), "a section named apart from its symbols keeps its name");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* Lines of `text` starting with `start`. */
static int count_lines(const char *text, const char *start)
{
    int count = 0;
    for (const char *line = text; line && *line;) {
        if (strncmp(line, start, strlen(start)) == 0)
            count++;
        line = strchr(line, '\n');
        line = line ? line + 1 : NULL;
    }
    return count;
}

/* A string's storage takes a label no source name spells: a global named
 * like the first one stays apart from it. */
static void test_string_labels(void)
{
    static const anvil_arch_t forms[] = {ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH};
    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(forms[f], NULL);
        anvil_module_t *mod = anvil_module_create(ctx, "strings");
        anvil_value_t *seven = anvil_const_i32(ctx, 7);
        anvil_value_t *counter = anvil_module_add_global(mod, "avg00000", anvil_type_i32(ctx), ANVIL_LINK_EXTERNAL);
        anvil_value_t *string = anvil_const_string(ctx, "pooled");
        anvil_value_t *name = anvil_module_add_global(mod, "name", anvil_value_get_type(string), ANVIL_LINK_EXTERNAL);
        CHECK(counter && name && anvil_global_set_initializer(counter, seven) && anvil_global_set_initializer(name, string), "the globals build");
        char *text = codegen(ctx, mod);
        CHECK(text && count_lines(text, "AVG00000 ") == 1, "the global keeps its name alone");
        CHECK(text && has_line(text, "#000000  DC    X'706F6F6C656400'", NULL), "the string's storage is labelled apart");
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    test_names_and_statements();
    test_string_labels();
    test_section_apart_from_symbols();
    test_collision();
    test_undeclared_names();
    test_forms();
    if (failures) {
        fprintf(stderr, "systemz_xf_regression: %d failure(s)\n", failures);
        return 1;
    }
    puts("systemz_xf_regression: all checks passed");
    return 0;
}
