/* Conditional branches to a block farther than they reach: the targets with
 * fixed-width instructions print the opposite test over an unconditional
 * branch (ARM64 tbz/tbnz reach 32 KiB, b.cond and cbz/cbnz 1 MiB; PowerPC
 * bc 32 KiB), and leave the branches that reach as they are; the
 * relaxation (anvil_branch_reach) is also checked on its own. */
#include "asm_text.h"
#include "anvil/anvil.h"
#include "anvil/anvil_opt.h"
#include "../src/backend/common/branch_reach.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

/* About 40 KiB of calls between the tests and the block they leave to. */
enum { CALLS = 5000 };

/* name(x): x < 0, x == 7 and x == 0 each branch to `out` (a call), past
 * `calls` calls when none holds; with `back`, the calls repeat while more()
 * returns nonzero (a loop branching back over them). */
static char *far_function(anvil_arch_t arch, bool back, int calls, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx)
        return NULL;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "reach");
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *one[] = {i32};
    anvil_func_t *callee = anvil_func_declare(module, "work", anvil_type_func(ctx, void_type, one, 1, false));
    anvil_func_t *more = anvil_func_declare(module, "more", anvil_type_func(ctx, i32, NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, void_type, one, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *seven = anvil_block_create(func, "seven"), *zero = anvil_block_create(func, "zero");
    anvil_block_t *body = anvil_block_create(func, "body"), *out = anvil_block_create(func, "out");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "negative"), out, seven);
    anvil_set_insert_point(ctx, seven);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 7), "seven"), out, zero);
    anvil_set_insert_point(ctx, zero);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 0), "zero"), out, body);
    anvil_set_insert_point(ctx, body);
    for (int k = 0; k < calls; k++) {
        anvil_value_t *args[] = {anvil_const_i32(ctx, k)};
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "", NULL);
    }
    if (back) {
        anvil_value_t *again = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(more), NULL, 0, "again", &again);
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, again, anvil_const_i32(ctx, 0), "repeat"), body, out);
    } else {
        anvil_build_br(ctx, out);
    }
    anvil_set_insert_point(ctx, out);
    anvil_value_t *last[] = {anvil_const_i32(ctx, -1)};
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), last, 1, "", NULL);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static void test_far_branches(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        /* conditional branches printed over a b: forward (the sign test
         * alone on ARM64, the others reach 1 MiB), and with the loop
         * branching back */
        size_t forward, with_back;
        const char *opposite; /* the forward sign test's replacement */
    } cases[] = {
        {ANVIL_ARCH_ARM64, "ARM64", 1, 1, "\ttbz w0, #31, "},
        {ANVIL_ARCH_PPC32, "PPC32", 3, 4, "\tbge "},
        {ANVIL_ARCH_PPC64, "PPC64", 3, 4, "\tbge "},
        {ANVIL_ARCH_PPC64LE, "PPC64LE", 3, 4, "\tbge "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int back = 0; back < 2; back++) {
            char *assembly = far_function(cases[c].arch, back, CALLS, "f");
            size_t expected = back ? cases[c].with_back : cases[c].forward;
            bool valid = assembly && count_occurrences(assembly, "_reach_") == 2 * expected && strstr(assembly, cases[c].opposite);
            char message[160];
            snprintf(message, sizeof(message), "%s: %zu conditional branches beyond their reach print over a b%s", cases[c].name, expected,
                     back ? " (one branching back)" : "");
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%.4000s\n", assembly);
            free(assembly);
        }
    }
}

/* A name longer than any fixed buffer: each replacement's label is the
 * whole name and its own index. */
static void test_long_function_name(void)
{
    char name[320];
    memset(name, 'n', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    char *assembly = far_function(ANVIL_ARCH_PPC64, false, CALLS, name);
    bool valid = assembly != NULL;
    size_t labels = 0;
    for (const char *at = assembly ? strstr(assembly, "_reach_") : NULL; at && valid; at = strstr(at + 1, "_reach_")) {
        valid = (size_t)(at - assembly) >= sizeof(name) - 1 && memcmp(at - (sizeof(name) - 1), name, sizeof(name) - 1) == 0;
        labels++;
    }
    /* Each label once in its branch and once defined: three distinct. */
    CHECK(valid && labels == 2 * 3, "PPC64: a long function name stays whole in every replacement's label");
    free(assembly);
}

static anvil_strbuf_t text_of(const char *const *lines, size_t count, anvil_branch_reach_t *reach, const size_t *label_line,
                              const anvil_mir_block_t *label_block, size_t labels, const size_t *site_line, const anvil_mir_block_t *site_target,
                              size_t sites)
{
    anvil_strbuf_t code;
    anvil_strbuf_init(&code);
    for (size_t line = 0; line < count; line++) {
        for (size_t l = 0; l < labels; l++)
            if (label_line[l] == line)
                anvil_branch_reach_add_label(reach, label_block[l], code.len);
        size_t at = code.len;
        anvil_strbuf_append(&code, lines[line]);
        for (size_t s = 0; s < sites; s++)
            if (site_line[s] == line)
                anvil_branch_reach_add_site(reach, &code, at, strlen("bne "), site_target[s], 64, "beq ", "b ", ".L", "t", s);
    }
    return code;
}

/* The relaxation itself, over printed text with 4-byte instructions and a
 * 64-byte reach: A reaches its label exactly (60 bytes away) until B,
 * between them, is replaced (its target is 124 bytes away); then A no
 * longer reaches and is replaced as well.  With B's target near, A stays,
 * unless an alignment between A and its label (counted at its largest
 * padding, 12 bytes for 16) puts it out of reach. */
static void test_relaxation(void)
{
    for (int shape = 0; shape < 3; shape++) {
        const char *lines[64];
        size_t count = 0;
        lines[count++] = "\tbne .Lnine\n";                                   /* A, 0 */
        for (int k = 0; k < 13; k++)
            lines[count++] = shape == 2 && k == 0 ? "\t.p2align 4\n" : "\tnop\n";
        lines[count++] = shape > 0 ? "\tbne .Lnine\n" : "\tbne .Leight\n"; /* B, 56 */
        size_t nine = count;
        lines[count++] = ".Lnine:\n";
        for (int k = 0; k < 30; k++)
            lines[count++] = "\tnop\n";
        size_t eight = count;
        lines[count++] = ".Leight:\n";
        size_t label_line[] = {nine, eight}, site_line[] = {0, 14};
        anvil_mir_block_t label_block[] = {9, 8}, site_target[] = {9, shape > 0 ? 9 : 8};
        anvil_branch_reach_t reach;
        anvil_branch_reach_init(&reach);
        anvil_strbuf_t code = text_of(lines, count, &reach, label_line, label_block, 2, site_line, site_target, 2);
        bool applied = anvil_branch_reach_apply(&reach, &code, 4);
        size_t expected = shape == 1 ? 0 : shape == 0 ? 2 : 1;
        bool valid = applied && !code.failed && count_occurrences(code.data, "\tbeq .Lt_reach_") == expected;
        if (shape == 0)
            valid = valid && strstr(code.data, "\tbeq .Lt_reach_0\n\tb .Lnine\n.Lt_reach_0:\n") && strstr(code.data, "\tbeq .Lt_reach_1\n\tb .Leight\n");
        if (shape == 2)
            valid = valid && strstr(code.data, "\tbeq .Lt_reach_0\n") && !strstr(code.data, "\tbeq .Lt_reach_1\n");
        static const char *const what[] = {"relaxation: a replaced branch pushes an earlier one out of reach",
                                           "relaxation: branches within reach stay", "relaxation: alignment counts at its largest padding"};
        CHECK(valid, what[shape]);
        if (!valid && code.data)
            fprintf(stderr, "%s\n", code.data);
        anvil_strbuf_destroy(&code);
        anvil_branch_reach_destroy(&reach);
    }
}

/* Counted records (instructions of several lengths), each branch reaching
 * 100 bytes: A, at byte 10, branches 98 bytes on, past B, at byte 101,
 * whose label is at byte 0 (past its reach).  B's far form, 6 bytes longer,
 * puts A's label 104 bytes away: both take their far forms, and the near
 * ones leave the text.  With A's label 92 bytes on (98 after B's growth) A
 * stays.  Mixing counted and measured records fails. */
static void test_counted_relaxation(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_branch_reach_t reach;
        anvil_branch_reach_init(&reach);
        anvil_strbuf_t code;
        anvil_strbuf_init(&code);
        size_t a_label = shape == 1 ? 92 : 98;
        anvil_branch_reach_add_counted_label(&reach, 2, code.len, 0);
        anvil_strbuf_append(&code, "L2:\n");
        size_t at = code.len;
        anvil_strbuf_append(&code, "  NEAR A\n");
        anvil_branch_reach_add_counted_site(&reach, &code, at, 10, 1, 100, "  FAR A\n", 6);
        at = code.len;
        anvil_strbuf_append(&code, "  NEAR B\n");
        anvil_branch_reach_add_counted_site(&reach, &code, at, 101, 2, 100, "  FAR B\n", 6);
        if (shape == 2)
            anvil_branch_reach_add_label(&reach, 3, code.len);
        anvil_branch_reach_add_counted_label(&reach, 1, code.len, 10 + a_label);
        anvil_strbuf_append(&code, "L1:\n");
        bool applied = anvil_branch_reach_apply(&reach, &code, 0);
        anvil_mir_block_t target = 0;
        bool valid;
        if (shape == 2) {
            valid = !applied;
        } else {
            bool a_far = shape == 0;
            valid = applied && !code.failed && strstr(code.data, "  FAR B\n") && !strstr(code.data, "NEAR B") &&
                    (strstr(code.data, a_far ? "  FAR A\n" : "  NEAR A\n") != NULL) && anvil_branch_reach_replaced(&reach, 1, &target) &&
                    target == 2 && anvil_branch_reach_replaced(&reach, 0, &target) == a_far;
        }
        static const char *const what[] = {"counted relaxation: a replaced branch pushes an earlier one out of reach",
                                           "counted relaxation: a branch within reach after the growth stays",
                                           "counted relaxation: counted and measured records do not mix"};
        CHECK(valid, what[shape]);
        if (!valid && code.data)
            fprintf(stderr, "%s\n", code.data);
        anvil_strbuf_destroy(&code);
        anvil_branch_reach_destroy(&reach);
    }
}

int main(void)
{
    test_relaxation();
    test_counted_relaxation();
    test_far_branches();
    test_long_function_name();
    if (failures) {
        fprintf(stderr, "branch_reach_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("branch_reach_regression: all checks passed\n");
    return 0;
}
