/* anvil_opt_redirect_edge: every edge of a terminator to one block leads to
 * another instead (BR's target, both of BR_COND's, SWITCH's default and
 * cases), and nothing else changes: a BR's unused false_block, a return,
 * and no instruction at all. */
#include <anvil/anvil_internal.h>
#include "../src/opt/opt_utils.h"

#include <stdio.h>

int main(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "redirect") : NULL;
    if (!module) {
        anvil_ctx_destroy(ctx);
        return 1;
    }
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *from = anvil_block_create(func, "from"), *to = anvil_block_create(func, "to"), *other = anvil_block_create(func, "other");
    anvil_block_t *jump = anvil_block_create(func, "jump"), *choice = anvil_block_create(func, "choice"), *done = anvil_block_create(func, "done");
    anvil_value_t *x = anvil_func_get_param(func, 0);

    anvil_set_insert_point(ctx, entry);
    anvil_instr_t *table = anvil_build_switch(ctx, x, from);
    bool ok = table && anvil_switch_add_case(table, anvil_const_i32(ctx, 1), from) && anvil_switch_add_case(table, anvil_const_i32(ctx, 2), other);
    anvil_set_insert_point(ctx, jump);
    ok &= anvil_build_br(ctx, from);
    anvil_instr_t *br = jump->last;
    anvil_set_insert_point(ctx, choice);
    ok &= anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, anvil_const_i32(ctx, 0), "c"), from, from);
    anvil_instr_t *cond = choice->last;
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, x);
    anvil_instr_t *ret = done->last;
    ok = ok && br && cond && ret;
    if (ok) {
        /* A BR's false_block is not an edge: a stale value there stays. */
        br->false_block = from;
        ret->true_block = from;
        anvil_opt_redirect_edge(table, from, to);
        anvil_opt_redirect_edge(br, from, to);
        anvil_opt_redirect_edge(cond, from, to);
        anvil_opt_redirect_edge(ret, from, to);
        anvil_opt_redirect_edge(NULL, from, to);
    }
    ok = ok && table->true_block == to && table->switch_blocks[0] == to && table->switch_blocks[1] == other;
    ok = ok && br->true_block == to && br->false_block == from;
    ok = ok && cond->true_block == to && cond->false_block == to;
    ok = ok && ret->true_block == from;
    ok = ok && anvil_opt_branches_to(jump, to) && !anvil_opt_branches_to(jump, from) && !anvil_opt_branches_to(choice, from);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    if (!ok) {
        fprintf(stderr, "edge redirect regression: failed\n");
        return 1;
    }
    printf("edge redirect regression: passed\n");
    return 0;
}
