/* The object a pointer is based on through PHIs and selects
 * (anvil_memory_object): row pointers that step through two global arrays
 * in an outer loop stay in their arrays, so their accesses do not alias,
 * calls that touch only their arguments leave the other array alone, and
 * the loop vectorizer needs no run-time overlap test between them; a
 * merge of two objects, a parameter or a cycle without one stays unknown.
 * Also what anvil_memory_instr_touches answers for each kind of access. */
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

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
    anvil_value_t *rows[2];  /* the row pointers: into A, into B or the parameter */
    anvil_value_t *mixed;    /* a PHI of A and B */
    anvil_value_t *chosen;   /* a select of two addresses into A */
    anvil_value_t *constant; /* a PHI into a read-only global */
    anvil_value_t *cycle;    /* a PHI of itself and a parameter */
    anvil_value_t *addresses[2];
    const anvil_instr_t *call; /* touch(a) in the outer loop's latch, when asked */
} rows_t;

/* for (r = 0; r < 4; r++, a += 16, b += 16)
 *     for (j = 0; j < n; j++) a[j] = b[j] + 1;
 * with a = A and b = B (two global arrays), or b the parameter `p`. */
static void build_rows(anvil_arch_t arch, anvil_cpu_model_t cpu, bool parameter, bool call, rows_t *out)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "rows");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pi32 = anvil_type_ptr(ctx, i32);
    anvil_type_t *array = anvil_type_array(ctx, i32, 64);
    anvil_value_t *first = anvil_module_add_global(module, "A", array, ANVIL_LINK_INTERNAL);
    anvil_value_t *second = anvil_module_add_global(module, "B", array, ANVIL_LINK_INTERNAL);
    anvil_value_t *table = anvil_module_add_global(module, "T", array, ANVIL_LINK_INTERNAL);
    anvil_global_set_constant(table, true);
    anvil_type_t *params[] = { pi32, i32, anvil_type_i1(ctx) };
    anvil_func_t *func = anvil_func_create(module, "rows", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_vectorization(func, true);
    anvil_value_t *p = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1), *c = anvil_func_get_param(func, 2);
    anvil_block_t *entry = anvil_func_get_entry(func), *outer = anvil_block_create(func, "outer"), *start = anvil_block_create(func, "start");
    anvil_block_t *inner = anvil_block_create(func, "inner"), *body = anvil_block_create(func, "body"), *latch = anvil_block_create(func, "latch");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_value_t *zero = anvil_const_i32(ctx, 0), *step = anvil_const_i32(ctx, 16), *two = anvil_const_i32(ctx, 2), *four = anvil_const_i32(ctx, 4);

    anvil_set_insert_point(ctx, entry);
    anvil_value_t *decay[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 0) };
    anvil_value_t *a0 = anvil_build_gep(ctx, array, first, decay, 2, "a0");
    anvil_value_t *b0 = parameter ? p : anvil_build_gep(ctx, array, second, decay, 2, "b0");
    anvil_value_t *t0 = anvil_build_gep(ctx, array, table, decay, 2, "t0");
    anvil_value_t *choice = anvil_build_select(ctx, c, anvil_build_gep(ctx, i32, a0, &two, 1, "a2"), anvil_build_gep(ctx, i32, a0, &four, 1, "a4"), "chosen");
    anvil_build_br(ctx, outer);

    anvil_set_insert_point(ctx, outer);
    anvil_value_t *row = anvil_build_phi(ctx, i32, "r");
    anvil_value_t *a = anvil_build_phi(ctx, pi32, "a");
    anvil_value_t *b = anvil_build_phi(ctx, pi32, "b");
    anvil_value_t *mixed = anvil_build_phi(ctx, pi32, "mixed");
    anvil_value_t *constant = anvil_build_phi(ctx, pi32, "constant");
    anvil_value_t *cycle = anvil_build_phi(ctx, pi32, "cycle");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, row, four, "rows.more"), start, exit);

    anvil_set_insert_point(ctx, start);
    anvil_build_br(ctx, inner);
    anvil_set_insert_point(ctx, inner);
    anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, latch);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *to = anvil_build_gep(ctx, i32, a, &j, 1, "to");
    anvil_value_t *from = anvil_build_gep(ctx, i32, b, &j, 1, "from");
    anvil_value_t *value = anvil_build_add(ctx, anvil_build_load(ctx, i32, from, "value"), anvil_const_i32(ctx, 1), "plus");
    anvil_build_store(ctx, value, to);
    anvil_value_t *j1 = anvil_build_add(ctx, j, anvil_const_i32(ctx, 1), "j1");
    anvil_set_no_wrap(j1, true);
    anvil_build_br(ctx, inner);
    anvil_phi_add_incoming(j, zero, start);
    anvil_phi_add_incoming(j, j1, body);

    anvil_set_insert_point(ctx, latch);
    anvil_value_t *a1 = anvil_build_gep(ctx, i32, a, &step, 1, "a1");
    anvil_value_t *b1 = anvil_build_gep(ctx, i32, b, &step, 1, "b1");
    anvil_value_t *row1 = anvil_build_add(ctx, row, anvil_const_i32(ctx, 1), "r1");
    anvil_value_t *t1 = anvil_build_gep(ctx, i32, constant, &step, 1, "t1");
    const anvil_instr_t *touch = NULL;
    if (call) {
        /* A callee that touches only memory based on its arguments. */
        anvil_func_t *callee = anvil_func_declare(module, "touch", anvil_type_func(ctx, anvil_type_void(ctx), &pi32, 1, false));
        anvil_func_set_effects(callee, ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY);
        anvil_func_set_argument_memory_only(callee, true);
        anvil_value_t *unused = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), &a, 1, "touch", &unused);
        touch = latch->last;
    }
    anvil_build_br(ctx, outer);
    anvil_phi_add_incoming(row, zero, entry);
    anvil_phi_add_incoming(row, row1, latch);
    anvil_phi_add_incoming(a, a0, entry);
    anvil_phi_add_incoming(a, a1, latch);
    anvil_phi_add_incoming(b, b0, entry);
    anvil_phi_add_incoming(b, b1, latch);
    anvil_phi_add_incoming(mixed, a0, entry);
    anvil_phi_add_incoming(mixed, b1, latch);
    anvil_phi_add_incoming(constant, t0, entry);
    anvil_phi_add_incoming(constant, t1, latch);
    anvil_phi_add_incoming(cycle, p, entry);
    anvil_phi_add_incoming(cycle, cycle, latch);

    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    *out = (rows_t){ ctx, module, func, { a, b }, mixed, choice, constant, cycle, { to, from }, touch };
}

static void test_facts(anvil_arch_t arch)
{
    rows_t built;
    build_rows(arch, 0, false, true, &built);
    const anvil_value_t *first = anvil_memory_object(built.rows[0]), *second = anvil_memory_object(built.rows[1]);
    check(first && first->kind == ANVIL_VAL_GLOBAL && second && second->kind == ANVIL_VAL_GLOBAL && first != second,
          "each row pointer stays in its global", arch);
    check(anvil_memory_object(built.chosen) == first, "a select of two addresses into one object", arch);
    check(anvil_memory_object(built.mixed) == NULL, "a PHI of two objects has none", arch);
    check(anvil_memory_object(built.cycle) == NULL, "a parameter through a cycle has none", arch);
    check(anvil_memory_distinct_objects(built.rows[0], built.rows[1]) && !anvil_memory_distinct_objects(built.rows[0], built.chosen) &&
              !anvil_memory_distinct_objects(built.rows[0], built.mixed),
          "distinct objects", arch);
    check(anvil_memory_alias(built.addresses[0], 4, built.addresses[1], 4) == ANVIL_ALIAS_NO, "the rows' accesses do not alias", arch);
    check(anvil_memory_alias(built.addresses[0], 4, built.mixed, 4) == ANVIL_ALIAS_MAY, "a merged pointer may", arch);
    check(anvil_memory_read_only(built.constant) && !anvil_memory_read_only(built.rows[0]), "a PHI into a read-only global reads it", arch);

    const anvil_instr_t *call = built.call;
    check(call && call->op == ANVIL_OP_CALL && !anvil_memory_call_touches(call, built.addresses[1], true) &&
              anvil_memory_call_touches(call, built.addresses[0], true),
          "the call given A's row leaves B's alone", arch);

    char error[256] = { 0 };
    bool valid = anvil_func_verify(built.func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "%s\n", error);
    check(valid, "the function is valid", arch);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
}

static size_t count_op(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

/* The vector loop between the rows of A and B tests no overlap; between
 * A's row and a parameter it does. */
static void test_vectorized(anvil_arch_t arch, anvil_cpu_model_t cpu, bool parameter)
{
    rows_t built;
    build_rows(arch, cpu, parameter, false, &built);
    size_t before = count_op(built.func, ANVIL_OP_CMP_UGE);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(built.func);
    char error[256] = { 0 };
    check(status == ANVIL_PASS_RUN_CHANGED, "the inner loop is vectorized", arch);
    check(anvil_func_verify(built.func, error, sizeof(error)), "the vectorized function is valid", arch);
    size_t tests = count_op(built.func, ANVIL_OP_CMP_UGE) - before;
    check(parameter ? tests > 0 : tests == 0, parameter ? "a parameter's stream is tested" : "the rows need no overlap test", arch);
    char *output = NULL;
    size_t length = 0;
    check(anvil_module_codegen(built.module, &output, &length) == ANVIL_OK && output && length, "the result prints", arch);
    free(output);
    anvil_module_destroy(built.module);
    anvil_ctx_destroy(built.ctx);
}

/* anvil_memory_instr_touches on each kind of instruction, asked about G[0]
 * or G[1] (G a global i32[4]) and the read-only R: a store writes what it
 * covers and reads nothing; a load reads, and its class keeps it from a
 * location a store of a disjoint class wrote; a volatile load touches any
 * memory where VOLATILE asks; a call by its effects, every location for
 * one with an escaping effect asked about; a fill writes its range;
 * nothing writes R; an addition touches nothing. */
static void test_instr_touches(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "touches");
    anvil_type_t *i32 = anvil_type_i32(ctx), *words = anvil_type_ptr(ctx, i32), *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_type_t *array = anvil_type_array(ctx, i32, 4);
    anvil_value_t *g = anvil_module_add_global(module, "G", array, ANVIL_LINK_INTERNAL);
    anvil_value_t *r = anvil_module_add_global(module, "R", array, ANVIL_LINK_INTERNAL);
    anvil_value_t *zeros[4];
    for (size_t index = 0; index < 4; index++)
        zeros[index] = anvil_const_i32(ctx, 0);
    anvil_global_set_initializer(r, anvil_const_array(ctx, i32, zeros, 4));
    anvil_global_set_constant(r, true);
    anvil_func_t *reader = anvil_func_declare(module, "reader", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *trapper = anvil_func_declare(module, "trapper", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_set_effects(reader, ANVIL_EFFECT_READ_MEMORY);
    anvil_func_set_effects(trapper, ANVIL_EFFECT_MAY_TRAP);
    anvil_type_t *params[] = { words, words };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "root");
    anvil_alias_class_t *one = anvil_alias_class_create(ctx, root, "one"), *other = anvil_alias_class_create(ctx, root, "other");
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *decay[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 0) };
    anvil_value_t *base = anvil_build_gep(ctx, array, g, decay, 2, "g0"), *read_only = anvil_build_gep(ctx, array, r, decay, 2, "r0");
    anvil_value_t *at[2];
    for (int index = 0; index < 2; index++) {
        anvil_value_t *offset = anvil_const_i32(ctx, index);
        at[index] = anvil_build_gep(ctx, i32, base, &offset, 1, "at");
    }
    anvil_memory_access_t classed = { 0, false, one }, loaded = { 0, false, other }, kept = { 0, true, NULL };
    anvil_build_store_ex(ctx, anvil_const_i32(ctx, 1), at[0], &classed);
    const anvil_instr_t *store = entry->last;
    anvil_value_t *first = anvil_build_load(ctx, i32, at[1], "first");
    anvil_value_t *through = anvil_build_load_ex(ctx, i32, anvil_func_get_param(func, 0), &loaded, "through");
    anvil_value_t *watched = anvil_build_load_ex(ctx, i32, anvil_func_get_param(func, 1), &kept, "watched");
    anvil_build_call_checked(ctx, anvil_func_get_value(reader), NULL, 0, "read", &(anvil_value_t *){ NULL });
    const anvil_instr_t *read_call = entry->last;
    anvil_build_call_checked(ctx, anvil_func_get_value(trapper), NULL, 0, "trap", &(anvil_value_t *){ NULL });
    const anvil_instr_t *trap_call = entry->last;
    anvil_build_mem_fill(ctx, anvil_build_bitcast(ctx, base, bytes, "g.bytes"), anvil_const_u8(ctx, 0), anvil_const_i64(ctx, 8), NULL);
    const anvil_instr_t *fill = entry->last;
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_add(ctx, first, through, "partial"), watched, "sum");
    anvil_build_ret(ctx, sum);
    const anvil_instr_t *load = first->data.instr, *classed_load = through->data.instr, *volatile_load = watched->data.instr;
    const unsigned reads = ANVIL_MEMORY_READS, writes = ANVIL_MEMORY_WRITES;

    check(anvil_memory_instr_touches(store, at[0], 4, NULL, writes, 0), "a store writes the cell it covers", arch);
    check(!anvil_memory_instr_touches(store, at[1], 4, NULL, writes, 0), "a store does not write the next cell", arch);
    check(!anvil_memory_instr_touches(store, at[0], 4, NULL, reads, 0), "a store reads nothing", arch);
    check(anvil_memory_instr_touches(load, at[1], 4, NULL, reads, 0), "a load reads its cell", arch);
    check(!anvil_memory_instr_touches(load, at[0], 4, NULL, reads, 0), "a load does not read another cell", arch);
    check(!anvil_memory_instr_touches(load, at[1], 4, NULL, writes, 0), "a load writes nothing", arch);
    check(anvil_memory_instr_touches(classed_load, at[0], 4, NULL, reads, 0), "a load through a parameter may read any cell", arch);
    check(!anvil_memory_instr_touches(classed_load, at[0], 4, one, reads, 0), "a load does not read what a store of a disjoint class wrote", arch);
    check(anvil_memory_instr_touches(classed_load, at[0], 4, root, reads, 0), "a load reads what a store of an enclosing class wrote", arch);
    check(!anvil_memory_instr_touches(volatile_load, at[0], 4, NULL, writes, 0), "a volatile load writes nothing a plain question sees", arch);
    check(anvil_memory_instr_touches(volatile_load, at[0], 4, NULL, writes | ANVIL_MEMORY_VOLATILE, 0), "a volatile load touches any memory", arch);
    check(anvil_memory_instr_touches(read_call, at[0], 4, NULL, reads, 0), "a call that reads memory reads the cell", arch);
    check(!anvil_memory_instr_touches(read_call, at[0], 4, NULL, writes, ANVIL_EFFECT_MAY_TRAP), "a call that only reads writes nothing", arch);
    check(!anvil_memory_instr_touches(trap_call, at[0], 4, NULL, reads | writes, 0), "a call that may trap touches no memory", arch);
    check(anvil_memory_instr_touches(trap_call, at[0], 4, NULL, reads, ANVIL_EFFECT_MAY_TRAP), "a trap asked about touches every location", arch);
    check(anvil_memory_instr_touches(fill, at[1], 4, NULL, writes, 0), "a fill writes its range", arch);
    check(!anvil_memory_instr_touches(fill, at[1], 4, NULL, reads, 0), "a fill reads nothing", arch);
    check(!anvil_memory_instr_touches(fill, read_only, 4, NULL, writes, 0), "nothing writes a read-only global", arch);
    check(!anvil_memory_instr_touches(sum->data.instr, at[0], 4, NULL, reads | writes, ANVIL_EFFECT_ALL), "an addition touches nothing", arch);
    char error[256] = { 0 };
    check(anvil_func_verify(func, error, sizeof(error)), "the probe function verifies", arch);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* anvil_memory_hidden_with: a stack array whose address only reaches
 * accesses, a compare and a fill is hidden with no option; a select of its
 * address needs ANVIL_MEMORY_HIDDEN_MERGES, a block copy out of it
 * ANVIL_MEMORY_HIDDEN_BLOCKS; passed to a call it is never hidden. */
static void test_hidden_uses(anvil_arch_t arch)
{
    for (int shape = 0; shape < 4; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "hidden");
        anvil_type_t *i32 = anvil_type_i32(ctx), *words = anvil_type_ptr(ctx, i32), *bytes = anvil_type_ptr(ctx, anvil_type_i8(ctx));
        anvil_type_t *array = anvil_type_array(ctx, i32, 4);
        anvil_type_t *see_params[] = { bytes };
        anvil_func_t *see = anvil_func_declare(module, "see", anvil_type_func(ctx, anvil_type_void(ctx), see_params, 1, false));
        anvil_type_t *params[] = { words, i32 };
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *table = anvil_build_alloca(ctx, array, "t"), *first = anvil_build_bitcast(ctx, table, words, "first");
        anvil_value_t *raw = anvil_build_bitcast(ctx, table, bytes, "raw");
        anvil_build_mem_fill(ctx, raw, anvil_const_u8(ctx, 0), anvil_const_i64(ctx, 16), NULL);
        anvil_value_t *same = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, first, anvil_func_get_param(func, 0), "same"), i32, "same.word");
        anvil_value_t *address = first;
        if (shape == 1)
            address = anvil_build_select(ctx, anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 1), anvil_const_i32(ctx, 0), "zero"), first, first, "either");
        if (shape == 2)
            anvil_build_mem_copy(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(func, 0), bytes, "out"), raw, anvil_const_i64(ctx, 16), NULL);
        if (shape == 3)
            anvil_build_call_checked(ctx, anvil_func_get_value(see), &raw, 1, NULL, &(anvil_value_t *){ NULL });
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, address, "read"), same, "result"));
        bool plain = anvil_memory_hidden_with(table, 0), merges = anvil_memory_hidden_with(table, ANVIL_MEMORY_HIDDEN_MERGES);
        bool blocks = anvil_memory_hidden_with(table, ANVIL_MEMORY_HIDDEN_BLOCKS), all = anvil_memory_hidden(table);
        check(plain == (shape == 0) && merges == (shape <= 1) && blocks == (shape == 0 || shape == 2) && all == (shape <= 2),
              "an address is hidden through the uses asked for only", arch);
        char error[256] = { 0 };
        check(anvil_func_verify(func, error, sizeof(error)), "the hidden-use probe verifies", arch);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    static const anvil_arch_t archs[] = {
        ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
        ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    for (size_t index = 0; index < sizeof(archs) / sizeof(archs[0]); index++) {
        test_facts(archs[index]);
        test_instr_touches(archs[index]);
        test_hidden_uses(archs[index]);
    }
    test_instr_touches(ANVIL_ARCH_M68K);
    test_hidden_uses(ANVIL_ARCH_M68K);
    /* The targets with a vector unit the loop vectorizer uses.  PPC32's
     * AltiVec has no unaligned vector access without VSX (G4: width 0,
     * vector_width_regression), so no loop vectorizes there and its facts
     * are checked above; SystemZ's from the z13. */
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } vector_targets[] = {
        { ANVIL_ARCH_X86_64, 0 },
        { ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4 },
        { ANVIL_ARCH_ARM64, 0 },
        { ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8 },
        { ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13 },
    };
    for (size_t index = 0; index < sizeof(vector_targets) / sizeof(vector_targets[0]); index++) {
        test_vectorized(vector_targets[index].arch, vector_targets[index].cpu, false);
        test_vectorized(vector_targets[index].arch, vector_targets[index].cpu, true);
    }
    if (failures) {
        fprintf(stderr, "memory object regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("memory object regression tests passed\n");
    return 0;
}
