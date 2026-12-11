/* Cycles with more than one entry (irreducible control flow) generate code
 * on every target at every optimization level:
 * - two blocks that loop into each other, each entered from the entry block,
 *   with values carried through phis and a call inside the cycle;
 * - one shared block reached from two loops (a return-point stack, as a
 *   COBOL PERFORM of one paragraph from two loops compiles to), which goes
 *   back to the loop that came by a switch on the return point.
 * MachineIR once took a loop to be a range of blocks, which such cycles are
 * not: register allocation or emission failed. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void two_entries(anvil_ctx_t *ctx, anvil_module_t *m)
{
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *ps[] = {i64, i64};
    anvil_func_t *g = anvil_func_declare(m, "g", anvil_type_func(ctx, i64, ps, 1, false));
    anvil_func_t *f = anvil_func_create(m, "two_entries", anvil_type_func(ctx, i64, ps, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(f);
    anvil_block_t *a = anvil_block_create(f, "a"), *b = anvil_block_create(f, "b"), *exit = anvil_block_create(f, "exit");
    anvil_value_t *n = anvil_func_get_param(f, 0), *k = anvil_func_get_param(f, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, k, anvil_const_i64(ctx, 0), "c"), a, b);
    anvil_set_insert_point(ctx, a);
    anvil_value_t *ai = anvil_build_phi(ctx, i64, "ai"), *acc_a = anvil_build_phi(ctx, i64, "acca"), *r = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(g), &ai, 1, "r", &r);
    anvil_value_t *acc_a2 = anvil_build_add(ctx, acc_a, r, "acca2");
    anvil_value_t *ai2 = anvil_build_add(ctx, ai, anvil_const_i64(ctx, 1), "ai2");
    anvil_build_br(ctx, b);
    anvil_set_insert_point(ctx, b);
    anvil_value_t *bi = anvil_build_phi(ctx, i64, "bi"), *acc_b = anvil_build_phi(ctx, i64, "accb");
    anvil_value_t *bi2 = anvil_build_add(ctx, bi, anvil_const_i64(ctx, 2), "bi2");
    anvil_value_t *acc_b2 = anvil_build_mul(ctx, acc_b, anvil_const_i64(ctx, 3), "accb2");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, bi2, n, "more"), a, exit);
    anvil_phi_add_incoming(ai, k, entry);
    anvil_phi_add_incoming(ai, bi2, b);
    anvil_phi_add_incoming(acc_a, n, entry);
    anvil_phi_add_incoming(acc_a, acc_b2, b);
    anvil_phi_add_incoming(bi, n, entry);
    anvil_phi_add_incoming(bi, ai2, a);
    anvil_phi_add_incoming(acc_b, k, entry);
    anvil_phi_add_incoming(acc_b, acc_a2, a);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, anvil_build_add(ctx, acc_b2, bi2, "res"));
}

/* long shared(long n): two loops each "perform" the block `paragraph`, which
 * accumulates into a stack slot and returns by a switch on the return point
 * kept in memory. */
static void shared_paragraph(anvil_ctx_t *ctx, anvil_module_t *m)
{
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_func_t *f = anvil_func_create(m, "shared", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(f);
    anvil_block_t *loop1 = anvil_block_create(f, "loop1"), *back1 = anvil_block_create(f, "back1");
    anvil_block_t *loop2 = anvil_block_create(f, "loop2"), *back2 = anvil_block_create(f, "back2");
    anvil_block_t *paragraph = anvil_block_create(f, "paragraph"), *done = anvil_block_create(f, "done");
    anvil_value_t *n = anvil_func_get_param(f, 0);
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *total = anvil_build_alloca(ctx, i64, "total"), *ret = anvil_build_alloca(ctx, i64, "ret");
    anvil_value_t *i = anvil_build_alloca(ctx, i64, "i");
    anvil_build_store(ctx, anvil_const_i64(ctx, 0), total);
    anvil_build_store(ctx, anvil_const_i64(ctx, 0), i);
    anvil_build_br(ctx, loop1);

    anvil_block_t *loops[] = {loop1, loop2}, *backs[] = {back1, back2}, *nexts[] = {loop2, done};
    for (int l = 0; l < 2; l++) {
        anvil_set_insert_point(ctx, loops[l]);
        anvil_build_store(ctx, anvil_const_i64(ctx, l + 1), ret);
        anvil_build_br(ctx, paragraph);
        anvil_set_insert_point(ctx, backs[l]);
        anvil_value_t *next = anvil_build_add(ctx, anvil_build_load(ctx, i64, i, "iv"), anvil_const_i64(ctx, 1), "next");
        anvil_build_store(ctx, next, i);
        anvil_block_t *leave = anvil_block_create(f, l ? "leave2" : "leave1");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, next, n, "again"), loops[l], leave);
        anvil_set_insert_point(ctx, leave);
        anvil_build_store(ctx, anvil_const_i64(ctx, 0), i);
        anvil_build_br(ctx, nexts[l]);
    }

    anvil_set_insert_point(ctx, paragraph);
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i64, total, "t"),
                                         anvil_build_mul(ctx, anvil_build_load(ctx, i64, i, "iv"), anvil_build_load(ctx, i64, ret, "rv"), "w"), "sum");
    anvil_build_store(ctx, sum, total);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_build_load(ctx, i64, ret, "point"), back2);
    anvil_switch_add_case(dispatch, anvil_const_i64(ctx, 1), back1);

    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, anvil_build_load(ctx, i64, total, "result"));
}

static void run(anvil_arch_t arch, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *m = ctx ? anvil_module_create(ctx, "irreducible") : NULL;
    if (!m || anvil_ctx_set_opt_level(ctx, level) != ANVIL_OK) {
        fprintf(stderr, "[FAIL] arch %d: cannot create the module\n", arch);
        failures++;
        anvil_ctx_destroy(ctx);
        return;
    }
    two_entries(ctx, m);
    shared_paragraph(ctx, m);
    char error[256] = {0};
    char *out = NULL;
    size_t length = 0;
    if (!anvil_module_verify(m, error, sizeof(error)) || (level && anvil_module_optimize(m) != ANVIL_OK) ||
        anvil_module_codegen(m, &out, &length) != ANVIL_OK) {
        fprintf(stderr, "[FAIL] arch %d O%d: %s%s\n", arch, level, error, anvil_ctx_get_error(ctx));
        failures++;
    }
    free(out);
    anvil_module_destroy(m);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (int arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
        for (int level = ANVIL_OPT_NONE; level <= ANVIL_OPT_AGGRESSIVE; level++)
            run((anvil_arch_t)arch, (anvil_opt_level_t)level);
    if (failures)
        return 1;
    printf("irreducible_loop_regression: all checks passed\n");
    return 0;
}
