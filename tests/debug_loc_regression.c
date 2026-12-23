/* Source locations in the IR: the module's debug file table, the builder's
 * location, the verifier's check, the IR dump, and the locations the
 * optimizer leaves at every level (doc/IR.md, "Source locations"); the line
 * table every GNU-syntax target prints from them (doc/BACKENDS.md, "Debug
 * information"). */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_arm64_mir.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_ppc_mir.h>
#include <anvil/anvil_x86_64_mir.h>
#include <anvil/anvil_x86_mir.h>
#include <limits.h>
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
       SUM_RETURN_LINE = 15, BITS_LINE = 20, BITS_INIT_LINE = 21, BITS_TEST_LINE = 22, BITS_COUNT_LINE = 23, BITS_CLEAR_LINE = 24, BITS_RETURN_LINE = 25,
       EARLY_LINE = 30, EARLY_TEST_LINE = 31, EARLY_RETURN_LINE = 32, EARLY_CALL_LINE = 33, EARLY_END_LINE = 34, SCALE_DECLARATION_LINE = 2,
       DECLARATION_COLUMN = 1 };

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

/* bits (main.c, lines 20 to 25): for (count = 0; x != 0; x &= x - 1)
 * count++, each operation on its own line, so that the test of x can reuse
 * the flags of the and that clears a bit, with instructions that print
 * nothing between them. */
static void build_bits(anvil_ctx_t *ctx, anvil_module_t *mod, unsigned file)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_func_t *bits = anvil_func_create(mod, "bits", anvil_type_func(ctx, i32, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_debug_loc(bits, file, BITS_LINE, DECLARATION_COLUMN);
    anvil_block_t *test = anvil_block_create(bits, "test");
    anvil_block_t *body = anvil_block_create(bits, "body");
    anvil_block_t *done = anvil_block_create(bits, "done");
    anvil_set_insert_point(ctx, anvil_func_get_entry(bits));
    anvil_set_debug_loc(ctx, file, BITS_INIT_LINE, 5);
    anvil_value_t *count = anvil_build_alloca(ctx, i32, "count");
    anvil_value_t *x = anvil_build_alloca(ctx, i64, "x");
    anvil_build_store(ctx, anvil_func_get_param(bits, 0), x);
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), count);
    anvil_build_br(ctx, test);
    anvil_set_insert_point(ctx, test);
    anvil_set_debug_loc(ctx, file, BITS_TEST_LINE, 12);
    anvil_value_t *value = anvil_build_load(ctx, i64, x, "value");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, value, anvil_const_i64(ctx, 0), "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_set_debug_loc(ctx, file, BITS_COUNT_LINE, 9);
    anvil_value_t *counted = anvil_build_load(ctx, i32, count, "counted");
    anvil_build_store(ctx, anvil_build_add(ctx, counted, anvil_const_i32(ctx, 1), "plus"), count);
    anvil_set_debug_loc(ctx, file, BITS_CLEAR_LINE, 9);
    anvil_value_t *old = anvil_build_load(ctx, i64, x, "old");
    anvil_value_t *less = anvil_build_sub(ctx, old, anvil_const_i64(ctx, 1), "less");
    anvil_build_store(ctx, anvil_build_and(ctx, old, less, "cleared"), x);
    anvil_build_br(ctx, test);
    anvil_set_insert_point(ctx, done);
    anvil_set_debug_loc(ctx, file, BITS_RETURN_LINE, 5);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, count, "result"));
}

/* early (main.c, lines 30 to 34): if (x == 0) return; report(x);
 * report(x); return; the return path needs no frame, so the frame is set up
 * past the test (where the first call is no sibling call). */
static void build_early(anvil_ctx_t *ctx, anvil_module_t *mod, unsigned file)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, anvil_type_void(ctx), &i32, 1, false);
    anvil_func_t *report = anvil_func_declare(mod, "report", type);
    anvil_func_t *early = anvil_func_create(mod, "early", type, ANVIL_LINK_EXTERNAL);
    anvil_func_set_debug_loc(early, file, EARLY_LINE, DECLARATION_COLUMN);
    anvil_block_t *leave = anvil_block_create(early, "leave");
    anvil_block_t *call = anvil_block_create(early, "call");
    anvil_set_insert_point(ctx, anvil_func_get_entry(early));
    anvil_set_debug_loc(ctx, file, EARLY_TEST_LINE, 9);
    anvil_value_t *x = anvil_func_get_param(early, 0);
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 0), "zero"), leave, call);
    anvil_set_insert_point(ctx, leave);
    anvil_set_debug_loc(ctx, file, EARLY_RETURN_LINE, 9);
    anvil_build_ret_void(ctx);
    anvil_set_insert_point(ctx, call);
    anvil_set_debug_loc(ctx, file, EARLY_CALL_LINE, 5);
    anvil_build_call_checked(ctx, anvil_func_get_value(report), &x, 1, NULL, NULL);
    anvil_build_call_checked(ctx, anvil_func_get_value(report), &x, 1, NULL, NULL);
    anvil_set_debug_loc(ctx, file, EARLY_END_LINE, 1);
    anvil_build_ret_void(ctx);
}

/* scale (lib.h): t = x * 8 at line 3, return t + 1 at line 4.  sum
 * (main.c): a counted loop over allocas that adds scale(i), lines 10 to
 * 15.  bits (main.c): lines 20 to 25.  early (main.c): lines 30 to 34. */
static anvil_module_t *build_program(anvil_ctx_t *ctx, bool located)
{
    anvil_module_t *mod = anvil_module_create(ctx, "program");
    unsigned main_file = located ? anvil_module_add_debug_file(mod, "main.c", "/src") : 0;
    unsigned header_file = located ? anvil_module_add_debug_file(mod, "lib.h", "/src") : 0;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, &i32, 1, false);

    anvil_func_t *scale = anvil_func_create(mod, "scale", type, ANVIL_LINK_INTERNAL);
    anvil_func_set_debug_loc(scale, header_file, SCALE_DECLARATION_LINE, DECLARATION_COLUMN);
    anvil_set_insert_point(ctx, anvil_func_get_entry(scale));
    anvil_set_debug_loc(ctx, header_file, SCALE_LINE, 5);
    anvil_value_t *scaled = anvil_build_mul(ctx, anvil_func_get_param(scale, 0), anvil_const_i32(ctx, 8), "scaled");
    anvil_set_debug_loc(ctx, header_file, SCALE_RETURN_LINE, 5);
    anvil_build_ret(ctx, anvil_build_add(ctx, scaled, anvil_const_i32(ctx, 1), "plus"));

    anvil_func_t *sum = anvil_func_create(mod, "sum", type, ANVIL_LINK_EXTERNAL);
    anvil_func_set_debug_loc(sum, main_file, SUM_LINE, DECLARATION_COLUMN);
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
    build_bits(ctx, mod, main_file);
    build_early(ctx, mod, main_file);
    anvil_clear_debug_loc(ctx);
    return mod;
}

static bool line_of_file(anvil_debug_loc_t loc)
{
    if (loc.file == HEADER_FILE)
        return loc.line == SCALE_LINE || loc.line == SCALE_RETURN_LINE;
    return loc.file == MAIN_FILE &&
           ((loc.line >= SUM_INIT_LINE && loc.line <= SUM_RETURN_LINE) || (loc.line >= BITS_INIT_LINE && loc.line <= BITS_RETURN_LINE) ||
            (loc.line >= EARLY_TEST_LINE && loc.line <= EARLY_END_LINE));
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

static char *generate(anvil_arch_t arch, anvil_abi_t abi, anvil_opt_level_t level, bool located)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    char *output = NULL;
    size_t length = 0;
    if (anvil_ctx_set_abi(ctx, abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_module_t *mod = build_program(ctx, located);
    anvil_ctx_set_opt_level(ctx, level);
    if (anvil_module_optimize(mod) != ANVIL_OK || anvil_module_codegen(mod, &output, &length) != ANVIL_OK)
        output = NULL;
    anvil_ctx_destroy(ctx);
    return output;
}

static bool line_directive(const char *line)
{
    return strncmp(line, "\t.file ", strlen("\t.file ")) == 0 || strncmp(line, "\t.loc ", strlen("\t.loc ")) == 0;
}

/* `text` without the line table's directives. */
static char *strip_lines(const char *text)
{
    char *stripped = malloc(strlen(text) + 1), *to = stripped;
    for (const char *line = text; stripped && *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) + 1 : strlen(line);
        if (!line_directive(line)) {
            memcpy(to, line, length);
            to += length;
        }
        line += length;
    }
    if (stripped)
        *to = '\0';
    return stripped;
}

/* Where a target's line table numbers the module's first file (0: DWARF 5,
 * with the unit's primary file 0; 1: DWARF 4), or NO_LINES. */
enum { NO_LINES = UINT_MAX };

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    unsigned first_file;
} line_target_t;

static const line_target_t line_targets[] = {
    {ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, 0},   {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, 1}, {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, 1},
    {ANVIL_ARCH_X86, ANVIL_ABI_SYSV, 0},      {ANVIL_ARCH_X86, ANVIL_ABI_DARWIN, 1},    {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, 1},
    {ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV, 0},    {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, 1},  {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, 0},
    {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, 0}, {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, 0}, {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, NO_LINES},
    {ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, NO_LINES}, {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, NO_LINES}, {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, NO_LINES},
};

/* A single function's text (the backend's codegen_func) carries no file
 * table, so it prints no rows either: it assembles on its own. */
static void test_single_function(const line_target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    CHECK(anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK, "arch %d abi %d", (int)target->arch, (int)target->abi);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_backend_t *backend = ctx->backend;
    CHECK(backend && backend->ops->codegen_func, "arch %d has a backend", (int)target->arch);
    for (anvil_func_t *func = mod->funcs; backend && backend->ops->codegen_func && func; func = func->next) {
        if (func->is_declaration)
            continue;
        char *text = NULL;
        size_t length = 0;
        CHECK(backend->ops->codegen_func(backend, func, &text, &length) == ANVIL_OK && text, "arch %d abi %d prints %s", (int)target->arch, (int)target->abi,
              func->name);
        CHECK(text && !strstr(text, "\t.loc ") && !strstr(text, "\t.file "), "arch %d abi %d: %s alone prints no line table", (int)target->arch,
              (int)target->abi, func->name);
        free(text);
    }
    anvil_ctx_destroy(ctx);
}

/* Locations describe the code and change none of it: the text with them is
 * the text without them plus the line table's directives. */
static void test_neutral(const line_target_t *target, anvil_opt_level_t level)
{
    char *plain = generate(target->arch, target->abi, level, false), *located = generate(target->arch, target->abi, level, true);
    char *stripped = located ? strip_lines(located) : NULL;
    CHECK(plain && stripped && strcmp(plain, stripped) == 0, "arch %d abi %d level %d: the code is the same with and without locations", (int)target->arch,
          (int)target->abi, (int)level);
    free(plain);
    free(located);
    free(stripped);
}

static bool declaration_line(unsigned file, unsigned line)
{
    if (file == HEADER_FILE)
        return line == SCALE_DECLARATION_LINE;
    return file == MAIN_FILE && (line == SUM_LINE || line == BITS_LINE || line == EARLY_LINE);
}

static size_t count(const char *text, const char *pattern)
{
    size_t found = 0;
    for (const char *at = strstr(text, pattern); at; at = strstr(at + 1, pattern))
        found++;
    return found;
}

/* The file table names both files, each `.loc` one of the program's lines
 * (or line 0, no line), the return keeps its line and column, and each
 * function's prologue ends once, in early (whose frame is set up past its
 * test) on the test's row. */
static void test_lines(const line_target_t *target, anvil_opt_level_t level)
{
    char *text = generate(target->arch, target->abi, level, true);
    CHECK(text != NULL, "arch %d abi %d level %d generates code", (int)target->arch, (int)target->abi, (int)level);
    if (!text)
        return;
    if (target->first_file == NO_LINES) {
        CHECK(!strstr(text, ".loc") && !strstr(text, ".file"), "arch %d prints no line table", (int)target->arch);
        free(text);
        return;
    }
    unsigned main_number = target->first_file, header_number = target->first_file + 1;
    /* DWARF 5 takes the directory apart, DWARF 4 one path. */
    const char *spelling = target->first_file == 0 ? "\t.file %u \"/src\" \"%s\"\n" : "\t.file %u \"/src/%s\"\n";
    char expected[96];
    snprintf(expected, sizeof(expected), spelling, main_number, "main.c");
    CHECK(strstr(text, expected) != NULL, "arch %d abi %d names main.c as file %u", (int)target->arch, (int)target->abi, main_number);
    snprintf(expected, sizeof(expected), spelling, header_number, "lib.h");
    CHECK(strstr(text, expected) != NULL, "arch %d abi %d names lib.h as file %u", (int)target->arch, (int)target->abi, header_number);
    snprintf(expected, sizeof(expected), "\t.loc %u %d 5\n", main_number, SUM_RETURN_LINE);
    CHECK(strstr(text, expected) != NULL, "arch %d abi %d level %d: the return's row", (int)target->arch, (int)target->abi, (int)level);
    static const char marker[] = " prologue_end";
    size_t locs = 0, prologue_ends = 0, functions = 0;
    bool valid = true, seen[2][EARLY_LINE + 1] = {{false}};
    for (const char *at = strstr(text, "\t.loc "); at; at = strstr(at + 1, "\t.loc ")) {
        unsigned file = 0, line = 0, column = 0;
        valid &= sscanf(at, "\t.loc %u %u %u", &file, &line, &column) == 3;
        anvil_debug_loc_t loc = {file - target->first_file + 1, line, column};
        bool declaration = declaration_line(loc.file, line) && column == DECLARATION_COLUMN;
        valid &= (file == main_number || file == header_number) && (declaration || line_of_file(loc) || (line == 0 && column == 0));
        bool marks = strncmp(strchr(at, '\n') - strlen(marker), marker, strlen(marker)) == 0;
        valid &= !(declaration && marks);
        prologue_ends += marks;
        if (declaration && !seen[loc.file - 1][line]) {
            seen[loc.file - 1][line] = true;
            functions++;
        }
        locs++;
    }
    CHECK(valid && locs > 0, "arch %d abi %d level %d: every row is one of the program's lines", (int)target->arch, (int)target->abi, (int)level);
    CHECK(prologue_ends == functions, "arch %d abi %d level %d: each of %zu functions ends its prologue once (%zu)", (int)target->arch, (int)target->abi,
          (int)level, functions, prologue_ends);
    snprintf(expected, sizeof(expected), "\t.loc %u %d 9 prologue_end\n", main_number, EARLY_TEST_LINE);
    CHECK(strstr(text, expected) != NULL, "arch %d abi %d level %d: early's prologue ends at its test", (int)target->arch, (int)target->abi, (int)level);
    snprintf(expected, sizeof(expected), "\t.loc %u %d %d\n", main_number, EARLY_LINE, DECLARATION_COLUMN);
    /* x86-64 sets the frame up past the entry from O2 on, outside Win64 (whose unwind data describes the entry's). */
    if (target->arch == ANVIL_ARCH_X86_64 && target->abi != ANVIL_ABI_WIN64 && level >= ANVIL_OPT_STANDARD)
        CHECK(count(text, expected) == 2, "arch %d abi %d level %d: early's frame setup takes its entry row", (int)target->arch, (int)target->abi, (int)level);
    free(text);
}

/* The file table's spelling: a primary file without a directory, a name
 * that needs escapes, an absolute name; a function without locations starts
 * at line 0 instead of the previous function's last row. */
static void test_file_spelling(anvil_abi_t abi, bool dwarf5)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    CHECK(anvil_ctx_set_abi(ctx, abi) == ANVIL_OK, "abi %d", (int)abi);
    anvil_module_t *mod = anvil_module_create(ctx, "spelling");
    unsigned primary = anvil_module_add_debug_file(mod, "main.c", NULL);
    unsigned odd = anvil_module_add_debug_file(mod, "we\"ird\\name.c", "/src");
    unsigned absolute = anvil_module_add_debug_file(mod, "/abs/x.h", "/src");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *type = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_func_t *spelled = anvil_func_create(mod, "spelled", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(spelled));
    anvil_set_debug_loc(ctx, odd, 7, 3);
    anvil_value_t *twice = anvil_build_add(ctx, anvil_func_get_param(spelled, 0), anvil_func_get_param(spelled, 0), "twice");
    anvil_set_debug_loc(ctx, absolute, 8, 3);
    anvil_build_ret(ctx, twice);
    anvil_clear_debug_loc(ctx);
    anvil_func_t *plain = anvil_func_create(mod, "plain", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(plain));
    anvil_build_ret(ctx, anvil_func_get_param(plain, 0));
    char *text = NULL;
    size_t length = 0;
    CHECK(primary == 1 && anvil_module_codegen(mod, &text, &length) == ANVIL_OK, "abi %d generates code", (int)abi);
    const char *expected[] = {"\t.file 0 \".\" \"main.c\"\n", "\t.file 1 \"/src\" \"we\\\"ird\\\\name.c\"\n", "\t.file 2 \"/src\" \"/abs/x.h\"\n",
                              "\t.loc 1 7 3\n", "\t.loc 2 8 3 prologue_end\n", "\t.loc 0 0 0\n"};
    const char *expected4[] = {"\t.file 1 \"main.c\"\n", "\t.file 2 \"/src/we\\\"ird\\\\name.c\"\n", "\t.file 3 \"/abs/x.h\"\n",
                               "\t.loc 2 7 3\n", "\t.loc 3 8 3 prologue_end\n", "\t.loc 1 0 0\n"};
    for (size_t index = 0; text && index < sizeof(expected) / sizeof(expected[0]); index++)
        CHECK(strstr(text, dwarf5 ? expected[index] : expected4[index]) != NULL, "abi %d prints %s", (int)abi, dwarf5 ? expected[index] : expected4[index]);
    free(text);
    anvil_ctx_destroy(ctx);
}

/* DWARF 4 joins a Windows directory to a name with its backslash, and adds
 * no separator after one that ends with it. */
static void test_windows_directory(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    CHECK(anvil_ctx_set_abi(ctx, ANVIL_ABI_WIN64) == ANVIL_OK, "win64 abi");
    anvil_module_t *mod = anvil_module_create(ctx, "windows");
    unsigned file = anvil_module_add_debug_file(mod, "main.c", "C:\\src");
    anvil_module_add_debug_file(mod, "lib.h", "C:\\inc\\");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(mod, "one", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_set_debug_loc(ctx, file, 3, 5);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_clear_debug_loc(ctx);
    char *text = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(mod, &text, &length) == ANVIL_OK, "win64 generates code");
    CHECK(text && strstr(text, "\t.file 1 \"C:\\\\src\\\\main.c\"\n"), "the directory's backslash joins the name");
    CHECK(text && strstr(text, "\t.file 2 \"C:\\\\inc\\\\lib.h\"\n"), "a directory ending with a backslash gets no second one");
    free(text);
    anvil_ctx_destroy(ctx);
}

static anvil_debug_loc_t at_line(unsigned line)
{
    return (anvil_debug_loc_t){MAIN_FILE, line, 1};
}

/* x = &slot (line 60); *x = 5 (61); call (62); return *x (63): the address
 * recomputed before each reader takes that reader's line, not the line of
 * the definition it copies. */
static void test_frame_address_lines(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("frame_address_lines");
    int slot = anvil_mir_add_frame_slot(fn, 4, 4);
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t stored[] = {v, x}, loaded[] = {x}, returned[] = {y};
    anvil_mir_func_set_debug_loc(fn, at_line(60));
    bool ok = slot >= 0 && anvil_mir_add_frame_addr(fn, x, slot);
    anvil_mir_func_set_debug_loc(fn, at_line(61));
    ok = ok && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, v, 5) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2);
    anvil_mir_func_set_debug_loc(fn, at_line(62));
    ok = ok && anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) && anvil_mir_set_instr_clobbers(fn, 3, ANVIL_MIR_REG_GPR, 0x3);
    anvil_mir_func_set_debug_loc(fn, at_line(63));
    ok = ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, y, loaded, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, returned, 1);
    CHECK(ok && anvil_mir_materialize_frame_addresses(fn), "frame addresses are recomputed");
    size_t addresses = 0;
    bool lines = true;
    for (size_t i = 0; i + 1 < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(fn, i, &info) || info.op != ANVIL_MIR_OP_FRAME_ADDR)
            continue;
        addresses++;
        lines &= anvil_debug_loc_equal(anvil_mir_instr_debug_loc(fn, i), anvil_mir_instr_debug_loc(fn, i + 1));
    }
    CHECK(addresses == 2 && lines, "each recomputed address takes its reader's line (%zu addresses)", addresses);
    anvil_mir_func_destroy(fn);
}

/* acc = 0 (line 70); loop: acc += 18 (71) while acc < limit (72): the
 * constant hoisted before the loop runs on no line of its body. */
static void test_hoisted_constant_line(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("hoisted_constant_line");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t loop = anvil_mir_add_block(fn, "loop");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_vreg_t limit = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), acc = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t constant = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t sum[] = {acc, constant}, test[] = {acc, limit};
    anvil_mir_func_set_debug_loc(fn, at_line(70));
    bool ok = anvil_mir_set_live_in(fn, limit, true) && anvil_mir_set_fixed_reg(fn, limit, 0) && anvil_mir_set_current_block(fn, entry) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, acc, 0) &&
              anvil_mir_add_branch(fn, loop) && anvil_mir_set_current_block(fn, loop);
    anvil_mir_func_set_debug_loc(fn, at_line(71));
    ok = ok && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, constant, 18) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, acc, sum, 2);
    anvil_mir_func_set_debug_loc(fn, at_line(72));
    ok = ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, more, test, 2) && anvil_mir_add_cond_branch(fn, more, loop, exit) &&
         anvil_mir_set_current_block(fn, exit) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &acc, 1);
    CHECK(ok && anvil_mir_hoist_materialized_constants(fn), "the constant is hoisted");
    bool hoisted = false;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.def == constant)
            hoisted = info.block == entry && !anvil_debug_loc_known(anvil_mir_instr_debug_loc(fn, i));
    }
    CHECK(hoisted, "the hoisted constant has no location");
    anvil_mir_func_destroy(fn);
}

/* MachineIR built through the API naming a file its source's module does
 * not hold prints no row for it. */
static void test_unknown_machine_file(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_program(ctx, true);
    anvil_mir_func_t *fn = anvil_mir_func_create("unknown_file");
    anvil_mir_func_set_debug_source(fn, mod->funcs);
    anvil_mir_func_set_debug_loc(fn, (anvil_debug_loc_t){HEADER_FILE + 7, 5, 1});
    char *text = NULL;
    size_t length = 0;
    bool ok = anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_x86_64_regalloc_mir(fn) && anvil_x86_64_emit_mir(fn, &text, &length);
    CHECK(ok && text, "the function prints");
    char unexpected[32];
    snprintf(unexpected, sizeof(unexpected), "\t.loc %u 5 1", HEADER_FILE + 7 - 1);
    CHECK(text && !strstr(text, unexpected) && strstr(text, "\t.loc "), "a file the module does not hold prints no row");
    free(text);
    anvil_mir_func_destroy(fn);
    anvil_ctx_destroy(ctx);
}

/* Lowering stamps each MachineIR instruction with its IR instruction's
 * location and hands the printers the IR function, only for a module with
 * debug files. */
static void test_machine_locations(bool located)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = build_program(ctx, located);
    anvil_func_t *sum = mod->funcs;
    while (strcmp(sum->name, "sum") != 0)
        sum = sum->next;
    anvil_mir_func_t *mir = anvil_x86_64_lower_func_to_mir(sum);
    CHECK(mir != NULL, "sum lowers");
    if (mir) {
        CHECK(anvil_mir_func_debug_source(mir) == NULL, "lowering gives no debug source: no file table goes with the function");
        bool valid = true, returned = false;
        size_t stamped = 0;
        for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
            anvil_debug_loc_t loc = anvil_mir_instr_debug_loc(mir, index);
            stamped += anvil_debug_loc_known(loc);
            valid &= !anvil_debug_loc_known(loc) || line_of_file(loc);
            anvil_mir_instr_info_t info;
            returned |= anvil_mir_get_instr_info(mir, index, &info) && info.op == ANVIL_MIR_OP_RET && loc.line == SUM_RETURN_LINE;
        }
        CHECK(valid && (located ? stamped > 0 && returned : stamped == 0), "MachineIR locations are sum's lines (%zu stamped)", stamped);
        anvil_mir_func_set_debug_loc(mir, (anvil_debug_loc_t){MAIN_FILE, 99, 1});
        CHECK(anvil_mir_instr_debug_loc(mir, anvil_mir_num_instrs(mir)).file == 0, "past the end, no location");
        anvil_mir_func_destroy(mir);
    }
    anvil_ctx_destroy(ctx);
}

static anvil_func_t *find_func(anvil_module_t *mod, const char *name)
{
    anvil_func_t *func = mod->funcs;
    while (func && strcmp(func->name, name) != 0)
        func = func->next;
    return func;
}

/* `sum` of a located program for `arch`, lowered, allocated and printed
 * through the MachineIR API, with its debug source when `source`. */
static char *print_through_machine_api(anvil_arch_t arch, bool source)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_func_t *sum = find_func(build_program(ctx, true), "sum");
    anvil_ppc_variant_t variant = arch == ANVIL_ARCH_PPC32 ? ANVIL_PPC_VARIANT_PPC32 : arch == ANVIL_ARCH_PPC64 ? ANVIL_PPC_VARIANT_PPC64 : ANVIL_PPC_VARIANT_PPC64LE;
    bool ppc = arch == ANVIL_ARCH_PPC32 || arch == ANVIL_ARCH_PPC64 || arch == ANVIL_ARCH_PPC64LE;
    anvil_mir_func_t *mir = arch == ANVIL_ARCH_X86_64 ? anvil_x86_64_lower_func_to_mir(sum)
                            : arch == ANVIL_ARCH_X86 ? anvil_x86_lower_func_to_mir(sum)
                            : arch == ANVIL_ARCH_ARM64 ? anvil_arm64_lower_func_to_mir(sum)
                                                       : anvil_ppc_lower_func_to_mir(sum, variant);
    char *text = NULL;
    size_t length = 0;
    if (mir && source)
        anvil_mir_func_set_debug_source(mir, sum);
    bool ok = mir && (arch == ANVIL_ARCH_X86_64 ? anvil_x86_64_regalloc_mir(mir) && anvil_x86_64_emit_mir(mir, &text, &length)
                      : arch == ANVIL_ARCH_X86 ? anvil_x86_regalloc_mir(mir) && anvil_x86_emit_mir(mir, &text, &length)
                      : arch == ANVIL_ARCH_ARM64 ? anvil_arm64_regalloc_mir(mir) && anvil_arm64_emit_mir(mir, &text, &length)
                      : ppc && anvil_ppc_regalloc_mir(mir, variant) && anvil_ppc_emit_mir(mir, variant, &text, &length));
    anvil_mir_func_destroy(mir);
    anvil_ctx_destroy(ctx);
    if (!ok) {
        free(text);
        return NULL;
    }
    return text;
}

/* Lowering gives no debug source, so a function printed through the
 * MachineIR API prints no rows on any target; a caller that sets the source
 * gets them. */
static void test_machine_api_rows(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE};
    for (size_t i = 0; i < sizeof(arches) / sizeof(arches[0]); i++) {
        char *plain = print_through_machine_api(arches[i], false), *sourced = print_through_machine_api(arches[i], true);
        CHECK(plain && !strstr(plain, "\t.loc "), "arch %d: the MachineIR API prints no rows by itself", (int)arches[i]);
        CHECK(sourced && strstr(sourced, "\t.loc "), "arch %d: a debug source set by the caller prints rows", (int)arches[i]);
        free(plain);
        free(sourced);
    }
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

/* for (i = 0; i < n; i += k * 3) on lines 40 to 42, entered from a test:
 * LICM hoists k * 3 into a preheader, whose branch takes the test's line,
 * and the hoisted multiply the branch's. */
static void test_preheader_branch(void)
{
    enum { TEST_LINE = 40, STEP_LINE = 41, LATCH_LINE = 42 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *mod = anvil_module_create(ctx, "preheader");
    unsigned file = anvil_module_add_debug_file(mod, "main.c", NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_func_t *func = anvil_func_create(mod, "stride", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_value_t *n = anvil_func_get_param(func, 0), *k = anvil_func_get_param(func, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_set_debug_loc(ctx, file, TEST_LINE, 5);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, n, anvil_const_i32(ctx, 0), "positive"), header, exit);
    anvil_set_insert_point(ctx, header);
    anvil_set_debug_loc(ctx, file, STEP_LINE, 9);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *step = anvil_build_mul(ctx, k, anvil_const_i32(ctx, 3), "step");
    anvil_value_t *next = anvil_build_add(ctx, i, step, "next");
    anvil_set_debug_loc(ctx, file, LATCH_LINE, 9);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, n, "more"), header, exit);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, header);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_clear_debug_loc(ctx);
    CHECK(anvil_pass_licm(func) == ANVIL_PASS_RUN_CHANGED, "LICM hoists the step");
    bool branch = false, hoisted = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        if (strcmp(block->name, "loop.preheader") != 0)
            continue;
        branch = block->last && block->last->op == ANVIL_OP_BR && block->last->loc.line == TEST_LINE;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            hoisted |= instr->op == ANVIL_OP_MUL && instr->loc.line == STEP_LINE;
    }
    CHECK(branch, "the preheader's branch takes the entry edge's line");
    CHECK(hoisted, "the hoisted multiply keeps its line");
    char error[256] = "";
    CHECK(anvil_func_verify(func, error, sizeof(error)), "the IR verifies: %s", error);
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
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++)
        for (int level = ANVIL_OPT_NONE; level <= ANVIL_OPT_AGGRESSIVE; level++)
            test_optimizer((anvil_arch_t)arch, (anvil_opt_level_t)level);
    for (size_t target = 0; target < sizeof(line_targets) / sizeof(line_targets[0]); target++) {
        for (int level = ANVIL_OPT_NONE; level <= ANVIL_OPT_AGGRESSIVE; level++) {
            test_neutral(&line_targets[target], (anvil_opt_level_t)level);
            test_lines(&line_targets[target], (anvil_opt_level_t)level);
        }
        test_single_function(&line_targets[target]);
    }
    test_machine_api_rows();
    test_file_spelling(ANVIL_ABI_SYSV, true);
    test_file_spelling(ANVIL_ABI_DARWIN, false);
    test_windows_directory();
    test_machine_locations(true);
    test_machine_locations(false);
    test_frame_address_lines();
    test_unknown_machine_file();
    test_hoisted_constant_line();
    test_inline_branch();
    test_preheader_branch();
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
