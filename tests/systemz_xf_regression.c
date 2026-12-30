/*
 * Regression tests for the S/370 printer's Assembler XF facts (doc/MAINFRAME.md,
 * "Assembler XF"): symbols of at most 8 characters with '_' written '@' and
 * no ALIAS, numbered local labels with their text as a remark, no AMODE or
 * RMODE, signed word literals, LRER for a rounding to short, SI operands
 * without an index, and the address constants a call loads on the 31-bit
 * forms.  tests/run_tk5.py assembles the output with Assembler XF itself.
 */

#include <anvil/anvil.h>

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
    anvil_func_t *caller = unary_function(ctx, mod, "cal_ler", u32, u32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0)};
    anvil_value_t *first = NULL, *second = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(helper), args, 1, "h", &first), "the internal call should build");
    args[0] = first;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(declared), args, 1, "e", &second), "the external call should build");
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

/* Two source names that Assembler XF spells alike are refused: HLASM spells
 * many_pairs MAN@SMUI and man_smui MAN_SMUI, Assembler XF both MAN@SMUI. */
static void test_collision(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S370, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "clash");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *one = unary_function(ctx, mod, "many_pairs", i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(one, 0));
    anvil_func_t *two = unary_function(ctx, mod, "man_smui", i32, i32, ANVIL_LINK_EXTERNAL);
    anvil_build_ret(ctx, anvil_func_get_param(two, 0));
    char *text = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_ERR_CODEGEN && !text, "a collision of spellings fails code generation");
    const char *error = anvil_ctx_get_error(ctx);
    CHECK(error && strstr(error, "'many_pairs'") && strstr(error, "'man_smui'") && strstr(error, "MAN@SMUI"), "the error names both symbols");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    test_names_and_statements();
    test_collision();
    if (failures) {
        fprintf(stderr, "systemz_xf_regression: %d failure(s)\n", failures);
        return 1;
    }
    puts("systemz_xf_regression: all checks passed");
    return 0;
}
