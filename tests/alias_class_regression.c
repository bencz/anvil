/* Alias classes (anvil_alias_class_create, anvil_memory_access_t's
 * alias_class): the tree and its containment, the alias answers for
 * classes of one tree, of two trees and without one, a proven overlap that
 * the classes do not override, and the passes that use them on every
 * target: LICM hoists `s->n` out of `f[i] = s->scale * i` when the float
 * store's class keeps it apart, load elimination keeps an int across a
 * float store, LICM never sinks an int store past a float store (memory
 * may change class between two stores), and a load LICM places where the
 * loop's would not run carries no class.  Allocation failures of the class
 * API. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(bool condition, const char *message, anvil_arch_t arch)
{
    if (!condition) {
        fprintf(stderr, "FAIL (arch %d): %s\n", (int)arch, message);
        failures++;
    }
}

static void test_tree(void)
{
    anvil_arch_t arch = ANVIL_ARCH_X86_64;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL), *other = anvil_ctx_create_for_target(arch, NULL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "root");
    anvil_alias_class_t *number = anvil_alias_class_create(ctx, root, "number");
    anvil_alias_class_t *integer = anvil_alias_class_create(ctx, number, "integer");
    anvil_alias_class_t *real = anvil_alias_class_create(ctx, number, "real");
    anvil_alias_class_t *pointer = anvil_alias_class_create(ctx, root, "pointer");
    anvil_alias_class_t *foreign = anvil_alias_class_create(ctx, NULL, "foreign");
    check(root && number && integer && real && pointer && foreign, "the classes are made", arch);
    check(anvil_alias_class_contains(root, integer) && anvil_alias_class_contains(number, real) && anvil_alias_class_contains(real, real),
          "a class contains its descendants and itself", arch);
    check(!anvil_alias_class_contains(integer, number) && !anvil_alias_class_contains(integer, real) && !anvil_alias_class_contains(foreign, integer),
          "and nothing else", arch);
    check(anvil_alias_class_create(other, root, "stray") == NULL, "a parent of another context is refused", arch);
    check(anvil_alias_class_name(real) && anvil_alias_class_name(real)[0] == 'r', "a class keeps its name", arch);

    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_module_t *module = anvil_module_create(ctx, "tree");
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i32) };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
    check(anvil_memory_alias_class(a, 4, integer, b, 4, real) == ANVIL_ALIAS_NO, "siblings never overlap", arch);
    check(anvil_memory_alias_class(a, 4, number, b, 4, real) == ANVIL_ALIAS_MAY, "a class and one it contains may", arch);
    check(anvil_memory_alias_class(a, 4, integer, b, 4, foreign) == ANVIL_ALIAS_MAY, "classes of two trees may", arch);
    check(anvil_memory_alias_class(a, 4, integer, b, 4, NULL) == ANVIL_ALIAS_MAY, "an access without a class may touch any", arch);
    check(anvil_memory_alias_class(a, 4, integer, a, 4, real) == ANVIL_ALIAS_MUST, "one address is one address whatever the classes", arch);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *halves = anvil_build_bitcast(ctx, a, anvil_type_ptr(ctx, anvil_type_i16(ctx)), "halves");
    anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
    anvil_value_t *high = anvil_build_gep(ctx, anvil_type_i16(ctx), halves, one, 1, "high");
    check(anvil_memory_alias_class(a, 4, integer, high, 2, real) == ANVIL_ALIAS_MAY, "a proven overlap stays whatever the classes", arch);
    anvil_build_mem_fill(ctx, high, anvil_const_u8(ctx, 0), anvil_const_i64(ctx, 2), NULL);
    anvil_instr_t *fill = anvil_func_get_entry(func)->last;
    anvil_build_ret_void(ctx);
    char error[256] = { 0 };
    anvil_instr_t *cast = halves->data.instr;
    cast->memory_access.alias_class = integer;
    check(!anvil_func_verify(func, error, sizeof(error)), "only a load or a store carries a class", arch);
    cast->memory_access.alias_class = NULL;
    fill->memory_access.alias_class = integer;
    check(!anvil_func_verify(func, error, sizeof(error)), "a block memory operation carries no class", arch);
    fill->memory_access.alias_class = NULL;
    check(anvil_func_verify(func, error, sizeof(error)), "the function verifies without it", arch);

    for (size_t allowance = 0; allowance < 4; allowance++) {
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_alias_class_t *made = anvil_alias_class_create(ctx, root, "late");
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        if (made) {
            check(anvil_alias_class_contains(root, made), "a class made after failures is whole", arch);
            break;
        }
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    anvil_ctx_destroy(other);
}

/* struct S { int n; float scale; };
 * void f(struct S *s, float *out) { for (i = 0; i < s->n; i++) out[i] = s->scale * i; }
 * with the classes a C front end gives them (`tagged`) or none. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
    anvil_block_t *header, *body;
} scaled_t;

static void build_scaled(anvil_arch_t arch, bool tagged, scaled_t *out)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_alias_class_t *int_class = tagged ? anvil_alias_class_create(ctx, root, "int") : NULL;
    anvil_alias_class_t *float_class = tagged ? anvil_alias_class_create(ctx, root, "float") : NULL;
    anvil_module_t *module = anvil_module_create(ctx, "scaled");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *fields[] = { i32, f32 };
    anvil_type_t *record = anvil_type_struct(ctx, "S", fields, 2);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, record), anvil_type_ptr(ctx, f32) };
    anvil_func_t *func = anvil_func_create(module, "scaled", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_vectorization(func, true);
    anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *s = anvil_func_get_param(func, 0), *f = anvil_func_get_param(func, 1);
    anvil_memory_access_t int_access = { .alias_class = int_class }, float_access = { .alias_class = float_class };

    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *n = anvil_build_load_ex(ctx, i32, anvil_build_struct_gep(ctx, record, s, 0, "n_at"), &int_access, "n");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *scale = anvil_build_load_ex(ctx, f32, anvil_build_struct_gep(ctx, record, s, 1, "scale_at"), &float_access, "scale");
    anvil_value_t *product = anvil_build_fmul(ctx, scale, anvil_build_sitofp(ctx, i, f32, "fi"), "product");
    anvil_value_t *index = anvil_build_sext(ctx, i, anvil_type_i64(ctx), "index");
    anvil_build_store_ex(ctx, product, anvil_build_gep(ctx, f32, f, &index, 1, "out_at"), &float_access);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_set_no_wrap(next, true);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    *out = (scaled_t){ ctx, module, func, header, body };
}

enum { READ_ADDRESS_LIMIT = 16 };

/* The addresses loops still load from: in the blocks of a loop (any block
 * from which its header is reached again), each address counted once, so
 * that a body copied by unrolling counts as the original. */
static size_t addresses_read_in_loops(anvil_func_t *func)
{
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    const anvil_value_t *addresses[READ_ADDRESS_LIMIT];
    size_t count = 0;
    if (!anvil_opt_cfg_build(func, &cfg))
        return SIZE_MAX;
    if (anvil_loop_analysis_build(&cfg, &loops)) {
        for (size_t block = 0; block < cfg.count; block++) {
            if (loops.innermost[block] == SIZE_MAX)
                continue;
            for (const anvil_instr_t *instr = cfg.blocks[block]->first; instr; instr = instr->next) {
                if (instr->op != ANVIL_OP_LOAD)
                    continue;
                size_t seen = 0;
                while (seen < count && addresses[seen] != instr->operands[0])
                    seen++;
                if (seen == count && count < READ_ADDRESS_LIMIT)
                    addresses[count++] = instr->operands[0];
            }
        }
        anvil_loop_analysis_destroy(&loops);
    }
    anvil_opt_cfg_destroy(&cfg);
    return count;
}

static size_t test_scaled(anvil_arch_t arch, bool tagged)
{
    scaled_t built;
    build_scaled(arch, tagged, &built);
    anvil_pass_manager_t *manager = anvil_pass_manager_create(built.ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    check(anvil_pass_manager_run_module(manager, built.module) != ANVIL_PASS_RUN_ERROR, "the pipeline runs", arch);
    anvil_pass_manager_destroy(manager);
    char error[256] = { 0 };
    check(anvil_module_verify(built.module, error, sizeof(error)), "the result is valid", arch);
    size_t loaded = addresses_read_in_loops(built.func);
    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(built.module, &output, &length) == ANVIL_OK && output && length, "the result prints", arch);
    free(output);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
    return loaded;
}

/* int g(int *p, float *q) { int a = *p; *q = 1.0f; return a + *p; }: the
 * classes leave one load. */
static void test_load_across_store(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_memory_access_t int_access = { .alias_class = anvil_alias_class_create(ctx, root, "int") };
    anvil_memory_access_t float_access = { .alias_class = anvil_alias_class_create(ctx, root, "float") };
    anvil_module_t *module = anvil_module_create(ctx, "across");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, f32) };
    anvil_func_t *func = anvil_func_create(module, "g", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1);
    anvil_value_t *first = anvil_build_load_ex(ctx, i32, p, &int_access, "first");
    anvil_build_store_ex(ctx, anvil_const_f32(ctx, 1.0f), q, &float_access);
    anvil_value_t *second = anvil_build_load_ex(ctx, i32, p, &int_access, "second");
    anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
    check(anvil_pass_load_elim(func) == ANVIL_PASS_RUN_CHANGED && second->data.instr->parent == NULL, "the int load passes the float store", arch);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "valid after load elimination", arch);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* void h(int *p, float *q, int n) { int i = 0; do { *p = i; *q = 1.0f; } while (++i < n); }:
 * with p == q the float is the last value, so *p's store stays in the loop
 * whatever the classes. */
static void test_store_order(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_memory_access_t int_access = { .alias_class = anvil_alias_class_create(ctx, root, "int") };
    anvil_memory_access_t float_access = { .alias_class = anvil_alias_class_create(ctx, root, "float") };
    anvil_module_t *module = anvil_module_create(ctx, "order");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f32 = anvil_type_f32(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, f32), i32 };
    anvil_func_t *func = anvil_func_create(module, "h", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, body);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_store_ex(ctx, i, p, &int_access);
    anvil_build_store_ex(ctx, anvil_const_f32(ctx, 1.0f), q, &float_access);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, n, "more"), body, exit);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    check(anvil_pass_licm(func) != ANVIL_PASS_RUN_ERROR, "LICM runs", arch);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "valid after LICM", arch);
    size_t stores = 0;
    for (const anvil_instr_t *instr = body->first; instr; instr = instr->next)
        stores += instr->op == ANVIL_OP_STORE;
    check(stores == 2, "two stores keep their order whatever their classes", arch);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* int g; int h(float *q, int n, bool c) { g = 1; *q = 2.0f; int sum = 0;
 * if (n > 100) side(); for (i = 0; i < n; i++) if (c) sum += g (int);
 * return sum + g (no class); }, the loop entered from two blocks so that LICM
 * makes its preheader:
 * with q == &g and c false the int load never runs and the last read sees
 * the float's bits.  LICM loads g before the loop; that load must not take
 * the loop's class, or load elimination forwards the int store across the
 * float one to the untagged read. */
static void test_speculative_load(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_memory_access_t int_access = { .alias_class = anvil_alias_class_create(ctx, root, "int") };
    anvil_memory_access_t float_access = { .alias_class = anvil_alias_class_create(ctx, root, "float") };
    anvil_module_t *module = anvil_module_create(ctx, "speculative");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f32 = anvil_type_f32(ctx);
    anvil_value_t *g = anvil_module_add_global(module, "g", i32, ANVIL_LINK_INTERNAL);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, f32), i32, anvil_type_i1(ctx) };
    anvil_func_t *func = anvil_func_create(module, "h", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
    anvil_block_t *taken = anvil_block_create(func, "taken"), *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
    anvil_block_t *side = anvil_block_create(func, "side");
    anvil_value_t *q = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1), *c = anvil_func_get_param(func, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_build_store_ex(ctx, anvil_const_i32(ctx, 1), g, &int_access);
    anvil_build_store_ex(ctx, anvil_const_f32(ctx, 2.0f), q, &float_access);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, n, anvil_const_i32(ctx, 100), "large"), header, side);
    anvil_set_insert_point(ctx, side);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *sum = anvil_build_phi(ctx, i32, "sum");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_br_cond(ctx, c, taken, latch);
    anvil_set_insert_point(ctx, taken);
    anvil_value_t *added = anvil_build_add(ctx, sum, anvil_build_load_ex(ctx, i32, g, &int_access, "x"), "added");
    anvil_build_br(ctx, latch);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *next_sum = anvil_build_phi(ctx, i32, "next_sum");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(next_sum, added, taken);
    anvil_phi_add_incoming(next_sum, sum, body);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), side);
    anvil_phi_add_incoming(i, next, latch);
    anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), side);
    anvil_phi_add_incoming(sum, next_sum, latch);
    anvil_set_insert_point(ctx, exit);
    anvil_value_t *last = anvil_build_load(ctx, i32, g, "y");
    anvil_build_ret(ctx, anvil_build_add(ctx, sum, last, "total"));
    check(anvil_pass_licm(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_load_elim(func) != ANVIL_PASS_RUN_ERROR, "LICM and load elimination run", arch);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "valid after both", arch);
    const anvil_instr_t *ret = exit->last;
    const anvil_value_t *total = ret && ret->op == ANVIL_OP_RET && ret->num_operands ? ret->operands[0] : NULL;
    const anvil_value_t *read = total && total->kind == ANVIL_VAL_INSTR ? total->data.instr->operands[1] : NULL;
    check(read && read->kind != ANVIL_VAL_CONST_INT, "the last read is not the int store's value", arch);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < n; i++) { [c[i] = k;] x = a[i]; d[i] = x + 1; }, a's
 * loads of one class and the stores of another (`tagged`): the vector loop
 * keeps each load before the later stores, so the classes order a and d
 * without a run-time overlap test; c's store comes before a's load, which
 * the vector code moves above stores of later iterations, so c and a keep
 * theirs.  The tests the vector loop makes, as unsigned compares, or
 * SIZE_MAX when it stays scalar. */
static size_t vector_tests(anvil_arch_t arch, anvil_cpu_model_t cpu, bool tagged, bool store_first)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c");
    anvil_memory_access_t load_access = { .alias_class = tagged ? anvil_alias_class_create(ctx, root, "source") : NULL };
    anvil_memory_access_t store_access = { .alias_class = tagged ? anvil_alias_class_create(ctx, root, "result") : NULL };
    anvil_module_t *module = anvil_module_create(ctx, "streams");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = { pointer, pointer, pointer, i32, i32 };
    anvil_func_t *func = anvil_func_create(module, "v", anvil_type_func(ctx, anvil_type_void(ctx), params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func), *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 4), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    if (store_first)
        anvil_build_store_ex(ctx, anvil_func_get_param(func, 3), anvil_build_gep(ctx, i32, anvil_func_get_param(func, 1), &i, 1, "c.at"), &store_access);
    anvil_value_t *x = anvil_build_load_ex(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &i, 1, "a.at"), &load_access, "x");
    anvil_value_t *sum = anvil_build_add(ctx, x, anvil_const_i32(ctx, 1), "sum");
    anvil_build_store_ex(ctx, sum, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 2), &i, 1, "d.at"), &store_access);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    char error[256] = { 0 };
    check(status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, error, sizeof(error)), "valid after loop vectorization", arch);
    size_t tests = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            tests += instr->op == ANVIL_OP_CMP_UGE;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return status == ANVIL_PASS_RUN_CHANGED ? tests : SIZE_MAX;
}

static void test_vector_order(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    for (int store_first = 0; store_first < 2; store_first++) {
        size_t tagged = vector_tests(arch, cpu, true, store_first), untagged = vector_tests(arch, cpu, false, store_first);
        if (untagged == SIZE_MAX)
            continue;
        check(tagged != SIZE_MAX && tagged + 1 == untagged, "the classes order a load before later stores, one test fewer", arch);
    }
}

int main(void)
{
    static const anvil_arch_t archs[] = {
        ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    test_tree();
    for (size_t index = 0; index < sizeof(archs) / sizeof(archs[0]); index++) {
        /* `s->n`, read in the header, leaves the loop; `s->scale`, read
         * in the body only, waits for a rotated loop's guarded preheader. */
        size_t tagged = test_scaled(archs[index], true), untagged = test_scaled(archs[index], false);
        check(untagged == 2 && tagged < untagged, "the classes take the fields' loads out of the loop", archs[index]);
        test_load_across_store(archs[index]);
        test_store_order(archs[index]);
        test_speculative_load(archs[index]);
        test_vector_order(archs[index], 0);
    }
    test_vector_order(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4);
    test_vector_order(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8);
    test_vector_order(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8);
    if (failures) {
        fprintf(stderr, "alias class regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("alias class regression tests passed\n");
    return 0;
}
