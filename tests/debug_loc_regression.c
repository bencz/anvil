/* Source locations in the IR: the module's debug file table, the builder's
 * location, the verifier's check, the IR dump, and the locations the
 * optimizer leaves at every level (doc/IR.md, "Source locations"). */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

enum { MAIN_FILE = 1, HEADER_FILE = 2 };
enum { SCALE_LINE = 3, SCALE_RETURN_LINE = 4, SUM_LINE = 10, SUM_INIT_LINE = 11, SUM_TEST_LINE = 12, SUM_BODY_LINE = 13, SUM_STEP_LINE = 14,
       SUM_RETURN_LINE = 15 };

static void test_file_table(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "files");
    CHECK(anvil_module_add_debug_file(mod, "main.c", "/src") == 1, "first file is 1");
    CHECK(anvil_module_add_debug_file(mod, "lib.h", NULL) == 2, "second file is 2");
    CHECK(anvil_module_add_debug_file(mod, "main.c", "/src") == 1, "the same file keeps its number");
    CHECK(anvil_module_add_debug_file(mod, "main.c", "/other") == 3, "another directory is another file");
    CHECK(anvil_module_add_debug_file(mod, "lib.h", "") == 2, "an empty directory is none");
    CHECK(anvil_module_add_debug_file(mod, "", NULL) == 0 && anvil_module_add_debug_file(mod, NULL, NULL) == 0, "a file needs a name");
    CHECK(anvil_module_debug_file_count(mod) == 3, "three files");
    const char *name = NULL, *directory = NULL;
    CHECK(anvil_module_debug_file(mod, 1, &name, &directory) && strcmp(name, "main.c") == 0 && strcmp(directory, "/src") == 0, "file 1");
    CHECK(anvil_module_debug_file(mod, 2, &name, &directory) && strcmp(name, "lib.h") == 0 && directory == NULL, "file 2");
    CHECK(!anvil_module_debug_file(mod, 0, &name, &directory) && !anvil_module_debug_file(mod, 4, &name, &directory), "unknown numbers");

    /* A failed addition adds nothing, so no location can name it: the table
     * full (4 entries), its growth fails, then the copy of the name. */
    CHECK(anvil_module_add_debug_file(mod, "fourth.c", NULL) == 4, "fourth file is 4");
    anvil_test_fail_alloc_after(ctx, 0);
    unsigned failed = anvil_module_add_debug_file(mod, "grown.c", NULL);
    anvil_test_fail_alloc_after(ctx, 1);
    unsigned failed_copy = anvil_module_add_debug_file(mod, "copied.c", "/dir");
    anvil_test_disable_alloc_fail(ctx);
    CHECK(failed == 0 && failed_copy == 0, "a failed addition gives 0 (%u, %u)", failed, failed_copy);
    CHECK(anvil_module_debug_file_count(mod) == 4, "only what was added counts");
    CHECK(!anvil_module_debug_file(mod, 5, &name, &directory), "no fifth file");
    CHECK(anvil_module_add_debug_file(mod, "copied.c", "/dir") == 5, "the next addition is 5");
    anvil_ctx_destroy(ctx);
}

/* scale (lib.h): t = x * 8 at line 3, return t + 1 at line 4.  sum
 * (main.c): a counted loop over allocas that adds scale(i), lines 10 to
 * 15. */
static anvil_module_t *build_program(anvil_ctx_t *ctx, bool located)
{
    anvil_module_t *mod = anvil_module_create(ctx, "program");
    unsigned main_file = located ? anvil_module_add_debug_file(mod, "main.c", "/src") : 0;
    unsigned header_file = located ? anvil_module_add_debug_file(mod, "lib.h", "/src") : 0;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, &i32, 1, false);

    anvil_func_t *scale = anvil_func_create(mod, "scale", type, ANVIL_LINK_INTERNAL);
    anvil_func_set_debug_loc(scale, header_file, 2, 1);
    anvil_set_insert_point(ctx, anvil_func_get_entry(scale));
    anvil_set_debug_loc(ctx, header_file, SCALE_LINE, 5);
    anvil_value_t *scaled = anvil_build_mul(ctx, anvil_func_get_param(scale, 0), anvil_const_i32(ctx, 8), "scaled");
    anvil_set_debug_loc(ctx, header_file, SCALE_RETURN_LINE, 5);
    anvil_build_ret(ctx, anvil_build_add(ctx, scaled, anvil_const_i32(ctx, 1), "plus"));

    anvil_func_t *sum = anvil_func_create(mod, "sum", type, ANVIL_LINK_EXTERNAL);
    anvil_func_set_debug_loc(sum, main_file, SUM_LINE, 1);
    anvil_block_t *test = anvil_block_create(sum, "test");
    anvil_block_t *body = anvil_block_create(sum, "body");
    anvil_block_t *done = anvil_block_create(sum, "done");
    anvil_set_insert_point(ctx, anvil_func_get_entry(sum));
    anvil_set_debug_loc(ctx, main_file, SUM_INIT_LINE, 3);
    anvil_value_t *acc = anvil_build_alloca(ctx, i32, "acc");
    anvil_value_t *index = anvil_build_alloca(ctx, i32, "i");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), acc);
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), index);
    anvil_build_br(ctx, test);
    anvil_set_insert_point(ctx, test);
    anvil_set_debug_loc(ctx, main_file, SUM_TEST_LINE, 9);
    anvil_value_t *current = anvil_build_load(ctx, i32, index, "current");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, current, anvil_func_get_param(sum, 0), "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_set_debug_loc(ctx, main_file, SUM_BODY_LINE, 7);
    anvil_value_t *argument = anvil_build_load(ctx, i32, index, "argument");
    anvil_value_t *part = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(scale), &argument, 1, "part", &part);
    anvil_value_t *total = anvil_build_load(ctx, i32, acc, "total");
    anvil_build_store(ctx, anvil_build_add(ctx, total, part, "grown"), acc);
    anvil_set_debug_loc(ctx, main_file, SUM_STEP_LINE, 15);
    anvil_value_t *step = anvil_build_load(ctx, i32, index, "step");
    anvil_build_store(ctx, anvil_build_add(ctx, step, anvil_const_i32(ctx, 1), "next"), index);
    anvil_build_br(ctx, test);
    anvil_set_insert_point(ctx, done);
    anvil_set_debug_loc(ctx, main_file, SUM_RETURN_LINE, 5);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, acc, "result"));
    anvil_clear_debug_loc(ctx);
    return mod;
}

static bool line_of_file(anvil_debug_loc_t loc)
{
    if (loc.file == HEADER_FILE)
        return loc.line == SCALE_LINE || loc.line == SCALE_RETURN_LINE;
    return loc.file == MAIN_FILE && loc.line >= SUM_INIT_LINE && loc.line <= SUM_RETURN_LINE;
}

static void test_builder(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_func_t *scale = mod->funcs;
    while (strcmp(scale->name, "scale") != 0)
        scale = scale->next;
    anvil_debug_loc_t loc = anvil_get_debug_loc(ctx);
    CHECK(loc.file == 0 && loc.line == 0 && loc.column == 0, "cleared location");
    anvil_set_debug_loc(ctx, 0, 7, 7);
    loc = anvil_get_debug_loc(ctx);
    CHECK(loc.file == 0 && loc.line == 0 && loc.column == 0, "file 0 is no location");
    anvil_instr_t *mul = scale->entry->first;
    loc = anvil_instr_get_debug_loc(mul);
    CHECK(mul->op == ANVIL_OP_MUL && loc.file == HEADER_FILE && loc.line == SCALE_LINE && loc.column == 5, "the multiply's location");
    loc = anvil_value_get_debug_loc(mul->result);
    CHECK(loc.line == SCALE_LINE, "a value's location is its instruction's");
    loc = anvil_value_get_debug_loc(anvil_func_get_param(scale, 0));
    CHECK(loc.file == 0, "a parameter has no location");
    loc = anvil_func_get_debug_loc(scale);
    CHECK(loc.file == HEADER_FILE && loc.line == 2 && loc.column == 1, "the function's location");
    CHECK(anvil_func_set_debug_loc(scale, 9, 1, 1) == ANVIL_ERR_INVALID_ARG, "a function's file must be in its module");
    loc = anvil_func_get_debug_loc(scale);
    CHECK(loc.file == HEADER_FILE && loc.line == 2, "a refused location changes nothing");

    char *text = anvil_module_to_string(mod);
    CHECK(text && strstr(text, "; debug file 1: \"main.c\" in \"/src\""), "the dump lists the files");
    CHECK(text && strstr(text, "@scale(i32 %arg0) !loc(2:2:1) {") != NULL, "the dump shows the function's location:\n%s", text ? text : "");
    CHECK(text && strstr(text, "mul i32 %arg0, 8 !loc(2:3:5)"), "the dump shows an instruction's location");
    free(text);

    char error[256];
    CHECK(anvil_module_verify(mod, error, sizeof(error)), "located program verifies: %s", error);
    mul->loc.file = 3;
    CHECK(!anvil_module_verify(mod, error, sizeof(error)) && strstr(error, "debug file 3"), "a location in an unknown file fails: %s", error);
    mul->loc = (anvil_debug_loc_t){0, 4, 0};
    CHECK(!anvil_module_verify(mod, error, sizeof(error)) && strstr(error, "no debug file"), "no file with a line fails: %s", error);
    mul->loc = (anvil_debug_loc_t){HEADER_FILE, SCALE_LINE, 5};
    scale->debug_loc.file = 9;
    CHECK(!anvil_module_verify(mod, error, sizeof(error)) && strstr(error, "debug file 9"), "a function in an unknown file fails: %s", error);
    scale->debug_loc.file = HEADER_FILE;
    CHECK(anvil_func_set_debug_loc(scale, 0, 5, 5) == ANVIL_OK, "file 0 clears a function's location");
    loc = anvil_func_get_debug_loc(scale);
    CHECK(loc.file == 0 && loc.line == 0 && loc.column == 0, "the function has no location");
    anvil_ctx_destroy(ctx);
}

/* Counts instructions and checks every location names one of the lines the
 * program was built with; `sum_ret` takes the location of sum's return. */
static bool check_locations(anvil_module_t *mod, size_t *located, size_t *header_in_sum, bool *shift_at_scale_line, anvil_debug_loc_t *sum_ret)
{
    *located = 0;
    *header_in_sum = 0;
    *shift_at_scale_line = false;
    bool valid = true;
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
                if (!anvil_debug_loc_known(instr->loc))
                    continue;
                (*located)++;
                if (!line_of_file(instr->loc))
                    valid = false;
                if (strcmp(func->name, "sum") == 0 && instr->loc.file == HEADER_FILE)
                    (*header_in_sum)++;
                if ((instr->op == ANVIL_OP_SHL || instr->op == ANVIL_OP_MUL) && instr->loc.file == HEADER_FILE && instr->loc.line == SCALE_LINE)
                    *shift_at_scale_line = true;
                if (strcmp(func->name, "sum") == 0 && instr->op == ANVIL_OP_RET)
                    *sum_ret = instr->loc;
            }
        }
    }
    return valid;
}

static void test_optimizer(anvil_arch_t arch, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_set_debug_loc(ctx, MAIN_FILE, 99, 1);
    anvil_ctx_set_opt_level(ctx, level);
    CHECK(anvil_module_optimize(mod) == ANVIL_OK, "optimizes at level %d", (int)level);
    anvil_debug_loc_t builder = anvil_get_debug_loc(ctx);
    CHECK(builder.line == 99, "the builder's location comes back after optimization");
    size_t located = 0, header_in_sum = 0;
    bool shift = false;
    anvil_debug_loc_t ret = {0, 0, 0};
    CHECK(check_locations(mod, &located, &header_in_sum, &shift, &ret), "level %d keeps only the program's lines (never the builder's)", (int)level);
    CHECK(ret.file == MAIN_FILE && ret.line == SUM_RETURN_LINE, "level %d: sum's return keeps line %d (%u:%u)", (int)level, SUM_RETURN_LINE, ret.file,
          ret.line);
    CHECK(located > 0, "level %d keeps locations", (int)level);
    if (level >= ANVIL_OPT_STANDARD)
        CHECK(header_in_sum > 0, "level %d: the inlined body keeps the callee's lines", (int)level);
    CHECK(shift, "level %d: the multiply, or the shift replacing it, keeps its line", (int)level);
    char error[256];
    CHECK(anvil_module_verify(mod, error, sizeof(error)), "level %d verifies: %s", (int)level, error);

    char *output = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(mod, &output, &length) == ANVIL_OK, "level %d generates code: %s", (int)level, anvil_ctx_get_error(ctx));
    free(output);
    builder = anvil_get_debug_loc(ctx);
    CHECK(builder.line == 99, "the builder's location comes back after code generation");
    CHECK(check_locations(mod, &located, &header_in_sum, &shift, &ret), "level %d: code generation's preparation keeps only the program's lines", (int)level);
    anvil_ctx_destroy(ctx);
}

static char *generate(anvil_arch_t arch, bool located)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *mod = build_program(ctx, located);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    char *output = NULL;
    size_t length = 0;
    if (anvil_module_optimize(mod) != ANVIL_OK || anvil_module_codegen(mod, &output, &length) != ANVIL_OK)
        output = NULL;
    anvil_ctx_destroy(ctx);
    return output;
}

/* Locations describe the code and change none of it. */
static void test_neutral(anvil_arch_t arch)
{
    char *plain = generate(arch, false), *located = generate(arch, true);
    CHECK(plain && located && strcmp(plain, located) == 0, "arch %d: the code is the same with and without locations", (int)arch);
    free(plain);
    free(located);
}

static anvil_func_t *find_func(anvil_module_t *mod, const char *name)
{
    anvil_func_t *func = mod->funcs;
    while (func && strcmp(func->name, name) != 0)
        func = func->next;
    return func;
}

/* The inliner's branch into the copied body takes the call's line. */
static void test_inline_branch(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_func_t *sum = find_func(mod, "sum");
    CHECK(anvil_pass_inline(sum) == ANVIL_PASS_RUN_CHANGED, "scale is inlined");
    bool branch = false, multiply = false;
    for (anvil_block_t *block = sum->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            branch |= instr->op == ANVIL_OP_BR && instr->loc.file == MAIN_FILE && instr->loc.line == SUM_BODY_LINE && instr->true_block &&
                      instr->true_block->first && instr->true_block->first->loc.file == HEADER_FILE;
            multiply |= instr->op == ANVIL_OP_MUL && instr->loc.file == HEADER_FILE && instr->loc.line == SCALE_LINE;
        }
    }
    CHECK(branch, "the branch into the inlined body has the call's line");
    CHECK(multiply, "the inlined multiply keeps the callee's line");
    anvil_ctx_destroy(ctx);
}

/* f(n) = n == 0 ? 0 : f(n - 1), on line 20 to 22. */
static anvil_func_t *build_countdown(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(mod, "countdown", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *again = anvil_block_create(func, "again");
    anvil_block_t *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_set_debug_loc(ctx, MAIN_FILE, 20, 1);
    anvil_value_t *n = anvil_func_get_param(func, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 0), "zero"), done, again);
    anvil_set_insert_point(ctx, again);
    anvil_set_debug_loc(ctx, MAIN_FILE, 21, 1);
    anvil_value_t *less = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "less");
    anvil_value_t *result = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(func), &less, 1, "result", &result);
    anvil_build_ret(ctx, result);
    anvil_set_insert_point(ctx, done);
    anvil_set_debug_loc(ctx, MAIN_FILE, 22, 1);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    return func;
}

static bool any_line(const anvil_func_t *func, unsigned line)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->loc.line == line)
                return true;
    return false;
}

/* A pass a front end calls on its own takes no builder location, and leaves
 * the builder where it was. */
static void test_direct_pass(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "direct");
    anvil_module_add_debug_file(mod, "main.c", NULL);
    anvil_func_t *func = build_countdown(ctx, mod);
    anvil_func_t *other = anvil_func_create(mod, "other", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *cursor = anvil_func_get_entry(other);
    anvil_set_insert_point(ctx, cursor);
    anvil_set_debug_loc(ctx, MAIN_FILE, 99, 1);
    CHECK(anvil_pass_tail_recursion(func) == ANVIL_PASS_RUN_CHANGED, "the tail call becomes a loop");
    CHECK(!any_line(func, 99), "the loop's jump takes no builder location");
    CHECK(anvil_get_debug_loc(ctx).line == 99 && anvil_get_insert_block(ctx) == cursor, "the builder is where it was");
    anvil_build_ret_void(ctx);
    char error[256];
    CHECK(anvil_module_verify(mod, error, sizeof(error)), "the module verifies: %s", error);
    anvil_ctx_destroy(ctx);
}

static unsigned custom_runs, custom_saw_location;

static anvil_pass_result_t locating_pass(anvil_func_t *func)
{
    custom_runs++;
    custom_saw_location += anvil_debug_loc_known(anvil_get_debug_loc(func->owner_ctx));
    anvil_set_debug_loc(func->owner_ctx, MAIN_FILE, 98, 1);
    return ANVIL_PASS_RUN_UNCHANGED;
}

/* Each pass starts with no builder location: neither the front end's nor
 * one a custom pass left. */
static void test_custom_pass(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_func_t *func = build_countdown(ctx, mod);
    static const anvil_pass_info_t pass = {ANVIL_PASS_CUSTOM, "locating", "sets a builder location", locating_pass, ANVIL_OPT_BASIC};
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    CHECK(anvil_pass_manager_register(anvil_ctx_get_pass_manager(ctx), &pass) == ANVIL_OK, "registers");
    anvil_set_debug_loc(ctx, MAIN_FILE, 99, 1);
    custom_runs = custom_saw_location = 0;
    CHECK(anvil_module_optimize(mod) == ANVIL_OK, "optimizes");
    CHECK(custom_runs > 0 && custom_saw_location == 0, "the custom pass starts with no location (%u of %u runs)", custom_saw_location, custom_runs);
    CHECK(anvil_get_debug_loc(ctx).line == 99, "the front end's location comes back");
    CHECK(!any_line(func, 98) && !any_line(func, 99), "no pass takes a builder location");
    anvil_ctx_destroy(ctx);
}

/* Optimization failing at every allocation in turn leaves verifiable IR
 * whose locations all name the module's files. */
static void test_allocation_failure(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 4000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *mod = build_program(ctx, true);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_AGGRESSIVE);
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_module_optimize(mod) == ANVIL_OK;
        anvil_test_disable_alloc_fail(ctx);
        char error[256];
        size_t located = 0, header_in_sum = 0;
        bool shift = false;
        anvil_debug_loc_t ret = {0, 0, 0};
        CHECK(anvil_module_verify(mod, error, sizeof(error)), "after %zu allocations the IR verifies: %s", allowance, error);
        CHECK(check_locations(mod, &located, &header_in_sum, &shift, &ret), "after %zu allocations every location is the program's", allowance);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "optimization completes once allocations succeed");
}

/* Without debug files nothing carries a location. */
static void test_unlocated(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *mod = build_program(ctx, false);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_AGGRESSIVE);
    CHECK(anvil_module_optimize(mod) == ANVIL_OK, "optimizes");
    size_t located = 1, header_in_sum = 0;
    bool shift = false;
    anvil_debug_loc_t ret = {0, 0, 0};
    check_locations(mod, &located, &header_in_sum, &shift, &ret);
    CHECK(located == 0, "no location appears");
    char *text = anvil_module_to_string(mod);
    CHECK(text && !strstr(text, "!loc") && !strstr(text, "debug file"), "the dump shows none");
    free(text);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    test_file_table();
    test_builder();
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        for (int level = ANVIL_OPT_NONE; level <= ANVIL_OPT_AGGRESSIVE; level++)
            test_optimizer((anvil_arch_t)arch, (anvil_opt_level_t)level);
        test_neutral((anvil_arch_t)arch);
    }
    test_inline_branch();
    test_direct_pass();
    test_custom_pass();
    test_allocation_failure();
    test_unlocated();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("debug_loc_regression: all passed\n");
    return 0;
}
