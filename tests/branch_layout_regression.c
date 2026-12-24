/* Branch weights and hints through the API and the passes, the static
 * branch probabilities and block frequencies, block placement after
 * allocation (a branch's likely successor follows it, rarely run blocks
 * go last) on every target, and the loop alignment each CPU model asks
 * for. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_debug.h"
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

static const anvil_arch_t all_arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86,   ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                          ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH};
/* The targets printing a line table (SystemZ's HLASM prints none, R142). */
static const anvil_arch_t line_arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE};

/* f(x): entry: br_cond (x == 0) zero, other; both return. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *module;
    anvil_func_t *func;
    anvil_block_t *zero, *other;
    anvil_instr_t *branch;
} diamond_t;

static void diamond_create(diamond_t *d, anvil_arch_t arch)
{
    d->ctx = anvil_ctx_create_for_target(arch, NULL);
    d->module = anvil_module_create(d->ctx, "weights");
    anvil_type_t *i32 = anvil_type_i32(d->ctx);
    anvil_type_t *params[] = {i32};
    d->func = anvil_func_create(d->module, "f", anvil_type_func(d->ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    d->zero = anvil_block_create(d->func, "zero");
    d->other = anvil_block_create(d->func, "other");
    anvil_set_insert_point(d->ctx, d->func->entry);
    anvil_value_t *test = anvil_build_cmp_eq(d->ctx, anvil_func_get_param(d->func, 0), anvil_const_i32(d->ctx, 0), "test");
    anvil_build_br_cond(d->ctx, test, d->zero, d->other);
    d->branch = d->func->entry->last;
    anvil_set_insert_point(d->ctx, d->zero);
    anvil_build_ret(d->ctx, anvil_const_i32(d->ctx, 1));
    anvil_set_insert_point(d->ctx, d->other);
    anvil_build_ret(d->ctx, anvil_const_i32(d->ctx, 2));
}

static void diamond_destroy(diamond_t *d)
{
    anvil_module_destroy(d->module);
    anvil_ctx_destroy(d->ctx);
}

static void test_weight_api(void)
{
    diamond_t d;
    diamond_create(&d, ANVIL_ARCH_X86_64);
    uint32_t weights[2] = {3, 5}, read[3] = {0};
    CHECK(anvil_block_set_branch_weights(d.func->entry, weights, 2) == ANVIL_OK, "weights: a branch takes two");
    CHECK(anvil_block_get_branch_weights(d.func->entry, read, 3) == 2 && read[0] == 3 && read[1] == 5, "weights: read back");
    CHECK(anvil_block_set_branch_weights(d.func->entry, weights, 3) == ANVIL_ERR_INVALID_ARG, "weights: a wrong count is refused");
    uint32_t zeros[2] = {0, 0};
    CHECK(anvil_block_set_branch_weights(d.func->entry, zeros, 2) == ANVIL_ERR_INVALID_ARG, "weights: all zero is refused");
    CHECK(anvil_block_set_branch_weights(d.zero, weights, 1) == ANVIL_ERR_INVALID_ARG, "weights: a return takes none");
    CHECK(anvil_block_get_branch_weights(d.func->entry, read, 2) == 2 && read[0] == 3, "weights: a refused set keeps the old ones");
    CHECK(anvil_block_set_branch_hint(d.func->entry, 1, ANVIL_BRANCH_LIKELY) == ANVIL_OK, "hint: likely false");
    CHECK(anvil_block_get_branch_weights(d.func->entry, read, 2) == 2 && read[0] == 1 && read[1] == ANVIL_BRANCH_HINT_WEIGHT, "hint: as weights");
    CHECK(anvil_block_set_branch_hint(d.func->entry, 2, ANVIL_BRANCH_LIKELY) == ANVIL_ERR_INVALID_ARG, "hint: no third successor");
    CHECK(anvil_block_set_branch_hint(d.func->entry, 0, ANVIL_BRANCH_UNLIKELY) == ANVIL_OK && anvil_block_get_branch_weights(d.func->entry, read, 2) == 2 &&
              read[0] == 1 && read[1] == ANVIL_BRANCH_HINT_WEIGHT,
          "hint: unlikely true, every other successor likely");
    anvil_test_fail_alloc_after(d.ctx, 0);
    CHECK(anvil_block_set_branch_hint(d.func->entry, 0, ANVIL_BRANCH_LIKELY) == ANVIL_ERR_NOMEM, "hint: allocation failure is reported");
    anvil_test_disable_alloc_fail(d.ctx);
    anvil_ctx_clear_error(d.ctx);
    CHECK(anvil_block_get_branch_weights(d.func->entry, read, 2) == 2 && read[0] == 1, "hint: allocation failure keeps the old weights");

    anvil_test_fail_alloc_after(d.ctx, 0);
    CHECK(anvil_block_set_branch_weights(d.func->entry, weights, 2) == ANVIL_ERR_NOMEM, "weights: allocation failure is reported");
    anvil_test_disable_alloc_fail(d.ctx);
    anvil_ctx_clear_error(d.ctx);
    CHECK(anvil_block_get_branch_weights(d.func->entry, read, 2) == 2 && read[0] == 1, "weights: allocation failure keeps the old ones");

    CHECK(!anvil_func_is_cold(d.func) && !anvil_func_is_noreturn(d.func), "function: neither cold nor noreturn by default");
    anvil_func_set_cold(d.func, true);
    anvil_func_set_noreturn(d.func, true);
    CHECK(anvil_func_is_cold(d.func) && anvil_func_is_noreturn(d.func), "function: cold and noreturn");
    CHECK(anvil_func_get_effects(d.func) & ANVIL_EFFECT_MAY_NOT_RETURN, "function: a noreturn function may not return");
    diamond_destroy(&d);

    /* A switch's weights: the default first; adding a case drops them. */
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "switch");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "s", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *a = anvil_block_create(func, "a"), *b = anvil_block_create(func, "b");
    anvil_set_insert_point(ctx, func->entry);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), b);
    anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 4), a);
    uint32_t pair[2] = {1, 9};
    CHECK(anvil_block_set_branch_weights(func->entry, pair, 2) == ANVIL_OK, "switch: default and one case");
    anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 5), a);
    CHECK(anvil_block_get_branch_weights(func->entry, read, 3) == 0, "switch: a new case drops the weights");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* simplify-cfg turns br_cond (t xor true) into br_cond t with the targets
 * swapped: the weights swap with them. */
static void test_weights_follow_swap(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "swap");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "g", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *yes = anvil_block_create(func, "yes"), *no = anvil_block_create(func, "no");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *test = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 10), "test");
    anvil_value_t *inverse = anvil_build_xor(ctx, test, anvil_const_i1(ctx, true), "inverse");
    anvil_build_br_cond(ctx, inverse, yes, no);
    uint32_t weights[2] = {7, 70};
    anvil_block_set_branch_weights(func->entry, weights, 2);
    /* Calls on both sides: no select replaces the branch. */
    anvil_func_t *effect = anvil_func_declare(module, "effect", anvil_type_func(ctx, i32, params, 1, false));
    anvil_block_t *sides[2] = {yes, no};
    for (int side = 0; side < 2; side++) {
        anvil_set_insert_point(ctx, sides[side]);
        anvil_value_t *args[] = {anvil_const_i32(ctx, side)}, *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(effect), args, 1, "effect", &result);
        anvil_build_ret(ctx, result);
    }
    anvil_pass_simplify_cfg(func);
    anvil_instr_t *branch = func->entry->last;
    uint32_t read[2] = {0};
    bool swapped = branch && branch->op == ANVIL_OP_BR_COND && branch->true_block == no;
    CHECK(swapped, "swap: simplify-cfg drops the negation");
    if (!swapped)
        anvil_dump_func(stderr, func);
    CHECK(!swapped || (anvil_block_get_branch_weights(func->entry, read, 2) == 2 && read[0] == 70 && read[1] == 7), "swap: the weights follow the targets");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A cold callee's inlined blocks are cold. */
static void test_inline_rare(bool noreturn)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "inline");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
    anvil_func_t *callee = anvil_func_create(module, "rare", type, ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, callee->entry);
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(callee, 0), anvil_const_i32(ctx, 3), "sum"));
    if (noreturn)
        anvil_func_set_noreturn(callee, true);
    else
        anvil_func_set_cold(callee, true);
    anvil_func_t *caller = anvil_func_create(module, "caller", type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, caller->entry);
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0)};
    anvil_value_t *result = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "call", &result);
    anvil_build_ret(ctx, anvil_build_mul(ctx, result, anvil_const_i32(ctx, 5), "after"));
    anvil_pass_inline(caller);
    bool calls = false, body = false, after = false;
    for (anvil_block_t *block = caller->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            calls |= instr->op == ANVIL_OP_CALL;
            body |= instr->op == ANVIL_OP_ADD && block->cold;
            after |= instr->op == ANVIL_OP_RET && block->cold && block->first != block->last;
        }
    }
    CHECK(!calls && body, noreturn ? "inline: a noreturn callee's body is cold where it lands" : "inline: a cold callee's body is cold where it lands");
    CHECK(after, noreturn ? "inline: what follows a noreturn call stays cold" : "inline: what follows a cold call stays cold");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* entry -> header; header: br_cond (i < n) body, exit; body -> header. */
static void test_loop_profile(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *more = anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 0), "more");
    anvil_build_br_cond(ctx, more, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, i);

    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    anvil_branch_profile_t profile;
    bool built = anvil_opt_cfg_build(func, &cfg) && anvil_loop_analysis_build(&cfg, &loops) && anvil_branch_profile_build(&cfg, &loops, &profile);
    CHECK(built, "profile: built");
    if (built) {
        size_t h = anvil_opt_cfg_index(&cfg, header), b = anvil_opt_cfg_index(&cfg, body), x = anvil_opt_cfg_index(&cfg, exit);
        uint32_t stay = anvil_branch_profile_successor(&cfg, &profile, h, 0);
        CHECK(stay > ANVIL_PROB_ONE / 32 * 30 && stay < ANVIL_PROB_ONE / 32 * 32, "profile: the loop stays 124 times in 128");
        /* The header runs 1 / (1 - 124/128) = 32 times per entry. */
        uint64_t frequency[8] = {0};
        CHECK(cfg.count <= 8 && anvil_branch_profile_frequencies(&cfg, &loops, &profile, frequency), "profile: frequencies");
        uint64_t entry = frequency[cfg.entry];
        CHECK(entry == ANVIL_FREQ_ENTRY, "profile: the entry runs once");
        CHECK(frequency[h] > 31 * entry && frequency[h] < 33 * entry, "profile: the header runs 32 times");
        CHECK(frequency[b] > 30 * entry && frequency[b] < 32 * entry, "profile: the body runs 31 times");
        CHECK(frequency[x] > entry / 2 && frequency[x] < 2 * entry, "profile: the exit runs once");
        anvil_branch_profile_destroy(&profile);
        anvil_loop_analysis_destroy(&loops);
    }
    if (built || cfg.count)
        anvil_opt_cfg_destroy(&cfg);

    /* Every allocation failing in turn: an error, never a crash. */
    for (size_t allowance = 0; allowance < 32; allowance++) {
        if (!anvil_opt_cfg_build(func, &cfg))
            break;
        bool ok = anvil_loop_analysis_build(&cfg, &loops);
        if (ok) {
            anvil_test_fail_alloc_after(ctx, allowance);
            bool profiled = anvil_branch_profile_build(&cfg, &loops, &profile);
            CHECK(profiled || !profile.source, "profile: a failed build leaves nothing");
            uint64_t frequency[8];
            if (profiled && cfg.count <= 8)
                anvil_branch_profile_frequencies(&cfg, &loops, &profile, frequency);
            anvil_test_disable_alloc_fail(ctx);
            anvil_ctx_clear_error(ctx);
            if (profiled)
                anvil_branch_profile_destroy(&profile);
            anvil_loop_analysis_destroy(&loops);
        }
        anvil_opt_cfg_destroy(&cfg);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < n; i++) for (j = 0; j < n; j++) {}: the inner header runs
 * about 31 * 32 times per entry, the outer one 32. */
static void test_nested_frequencies(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "nest");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "nest", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *outer = anvil_block_create(func, "outer"), *inner = anvil_block_create(func, "inner"), *body = anvil_block_create(func, "body");
    anvil_block_t *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *n = anvil_func_get_param(func, 0), *one = anvil_const_i32(ctx, 1), *zero = anvil_const_i32(ctx, 0);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, outer);
    anvil_set_insert_point(ctx, outer);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "outer.more"), inner, exit);
    anvil_set_insert_point(ctx, inner);
    anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "inner.more"), body, latch);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *j1 = anvil_build_add(ctx, j, one, "j1");
    anvil_build_br(ctx, inner);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *i1 = anvil_build_add(ctx, i, one, "i1");
    anvil_build_br(ctx, outer);
    anvil_phi_add_incoming(i, zero, func->entry);
    anvil_phi_add_incoming(i, i1, latch);
    anvil_phi_add_incoming(j, zero, outer);
    anvil_phi_add_incoming(j, j1, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, i);
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    anvil_branch_profile_t profile;
    uint64_t frequency[8] = {0};
    bool built = anvil_opt_cfg_build(func, &cfg) && anvil_loop_analysis_build(&cfg, &loops) && anvil_branch_profile_build(&cfg, &loops, &profile);
    CHECK(built && cfg.count <= 8 && anvil_branch_profile_frequencies(&cfg, &loops, &profile, frequency), "nest: frequencies");
    if (built) {
        uint64_t entry = frequency[cfg.entry];
        uint64_t outer_runs = frequency[anvil_opt_cfg_index(&cfg, outer)], inner_runs = frequency[anvil_opt_cfg_index(&cfg, inner)];
        CHECK(outer_runs > 31 * entry && outer_runs < 33 * entry, "nest: the outer header runs 32 times");
        CHECK(inner_runs > 950 * entry && inner_runs < 1030 * entry, "nest: the inner header runs 31 * 32 times");
        CHECK(frequency[anvil_opt_cfg_index(&cfg, exit)] < 2 * entry, "nest: the exit runs once");
        anvil_branch_profile_destroy(&profile);
        anvil_loop_analysis_destroy(&loops);
    }
    if (built || cfg.count)
        anvil_opt_cfg_destroy(&cfg);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* switch x [0..5], default code: the switch becomes a range test and a
 * lookup; the test goes in range as often as the cases together ran. */
static void test_switch_table_weights(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "table");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *merge = anvil_block_create(func, "merge"), *fallback = anvil_block_create(func, "fallback"), *cases[6];
    for (int c = 0; c < 6; c++)
        cases[c] = anvil_block_create(func, "case");
    anvil_set_insert_point(ctx, func->entry);
    anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(func, 0), fallback);
    for (int c = 0; c < 6; c++)
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, c), cases[c]);
    uint32_t weights[7] = {5, 10, 10, 10, 10, 10, 10};
    CHECK(anvil_block_set_branch_weights(func->entry, weights, 7) == ANVIL_OK, "table: weights set");
    for (int c = 0; c < 6; c++) {
        anvil_set_insert_point(ctx, cases[c]);
        anvil_build_br(ctx, merge);
    }
    anvil_set_insert_point(ctx, fallback);
    anvil_value_t *code = anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 3), "code");
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, merge);
    anvil_value_t *value = anvil_build_phi(ctx, i32, "value");
    for (int c = 0; c < 6; c++)
        anvil_phi_add_incoming(value, anvil_const_i32(ctx, 10 * c + 7), cases[c]);
    anvil_phi_add_incoming(value, code, fallback);
    anvil_build_ret(ctx, value);
    CHECK(anvil_pass_switch_table(func) == ANVIL_PASS_RUN_CHANGED, "table: the switch becomes a lookup");
    uint32_t pair[2] = {0, 0};
    CHECK(func->entry->last->op == ANVIL_OP_BR_COND && anvil_block_get_branch_weights(func->entry, pair, 2) == 2 && pair[0] == 60 && pair[1] == 5,
          "table: the range test weighs the cases against the default");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The IR dump shows weights and the function marks. */
static void test_dump_marks(void)
{
    diamond_t d;
    diamond_create(&d, ANVIL_ARCH_X86_64);
    uint32_t weights[2] = {3, 9};
    anvil_block_set_branch_weights(d.func->entry, weights, 2);
    anvil_func_set_cold(d.func, true);
    anvil_func_set_noreturn(d.func, true);
    char *text = NULL;
    size_t size = 0;
    FILE *out = open_memstream(&text, &size);
    anvil_dump_func(out, d.func);
    fclose(out);
    CHECK(text && strstr(text, "; weights 3, 9"), "dump: the weights follow the branch");
    CHECK(text && strstr(text, ") cold noreturn {"), "dump: the function marks follow its parameters");
    free(text);
    diamond_destroy(&d);
}

/* entry: br_cond p, a, other; a: call; br m; m (cold, only a leads to it):
 * call; ret.  simplify-cfg merges m into a, which takes its coldness. */
static void test_merge_keeps_cold(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "merge");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *effect = anvil_func_declare(module, "effect", anvil_type_func(ctx, i32, params, 1, false));
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *a = anvil_block_create(func, "a"), *m = anvil_block_create(func, "m"), *other = anvil_block_create(func, "other");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 5), "small"), a, other);
    anvil_value_t *args[] = {anvil_func_get_param(func, 0)}, *first = NULL, *second = NULL;
    anvil_set_insert_point(ctx, a);
    anvil_build_call_checked(ctx, anvil_func_get_value(effect), args, 1, "first", &first);
    anvil_build_br(ctx, m);
    anvil_set_insert_point(ctx, m);
    anvil_block_set_cold(m, true);
    anvil_build_call_checked(ctx, anvil_func_get_value(effect), args, 1, "second", &second);
    anvil_build_ret(ctx, second);
    anvil_set_insert_point(ctx, other);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_pass_simplify_cfg(func);
    bool merged = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        size_t calls = 0;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            calls += instr->op == ANVIL_OP_CALL;
        merged |= calls == 2 && block->cold;
    }
    CHECK(merged, "merge: the merged block keeps the coldness of either");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* COMPARE_FLAG: (zext (fcmp predicate y, 1.5)) != 0; COMPARE_POINTER_FLAG:
 * (zext (p == q)) == 0. */
typedef enum { COMPARE_SELF, COMPARE_POINTERS, COMPARE_NEGATIVE, COMPARE_FLAG, COMPARE_POINTER_FLAG } compare_shape_t;

/* g(p, q, x, y): br_cond (the compare) yes, no, then the probability of
 * its true side: fcmp `predicate` y, y (a NaN test), p == q, or x < 0. */
static uint32_t compare_probability(compare_shape_t shape, anvil_fcmp_pred_t predicate)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "compare");
    anvil_type_t *i32 = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = {pointer, pointer, i32, anvil_type_f64(ctx)};
    anvil_func_t *func = anvil_func_create(module, "g", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *yes = anvil_block_create(func, "yes"), *no = anvil_block_create(func, "no");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *y = anvil_func_get_param(func, 3);
    anvil_value_t *test = NULL;
    if (shape == COMPARE_SELF)
        test = anvil_build_fcmp(ctx, predicate, y, y, "test");
    else if (shape == COMPARE_POINTERS)
        test = anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "test");
    else if (shape == COMPARE_NEGATIVE)
        test = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 2), anvil_const_i32(ctx, 0), "test");
    else if (shape == COMPARE_FLAG)
        test = anvil_build_cmp_ne(ctx, anvil_build_zext(ctx, anvil_build_fcmp(ctx, predicate, y, anvil_const_f64(ctx, 1.5), "high"), i32, "flag"),
                                  anvil_const_i32(ctx, 0), "test");
    else
        test = anvil_build_cmp_eq(ctx, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "same"), i32, "flag"),
                                  anvil_const_i32(ctx, 0), "test");
    anvil_build_br_cond(ctx, test, yes, no);
    anvil_set_insert_point(ctx, yes);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, no);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    anvil_branch_profile_t profile;
    uint32_t probability = 0;
    if (anvil_opt_cfg_build(func, &cfg)) {
        if (anvil_loop_analysis_build(&cfg, &loops)) {
            if (anvil_branch_profile_build(&cfg, &loops, &profile)) {
                probability = anvil_branch_profile_successor(&cfg, &profile, cfg.entry, 0);
                anvil_branch_profile_destroy(&profile);
            }
            anvil_loop_analysis_destroy(&loops);
        }
        anvil_opt_cfg_destroy(&cfg);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return probability;
}

/* Equality with a constant or of pointers is unlikely, a negative value
 * too, a path to a noreturn call cold, a value unequal to itself (NaN)
 * rare. */
static void test_static_heuristics(void)
{
    uint32_t unequal = compare_probability(COMPARE_SELF, ANVIL_FCMP_UNE);
    CHECK(unequal && unequal < ANVIL_PROB_ONE / 1000, "heuristics: y != y (NaN) is rare");
    CHECK(compare_probability(COMPARE_SELF, ANVIL_FCMP_OEQ) > ANVIL_PROB_ONE - ANVIL_PROB_ONE / 1000, "heuristics: y == y (not NaN) is likely");
    CHECK(compare_probability(COMPARE_SELF, ANVIL_FCMP_UNO) < ANVIL_PROB_ONE / 1000, "heuristics: unordered is rare");
    CHECK(compare_probability(COMPARE_SELF, ANVIL_FCMP_UEQ) > ANVIL_PROB_ONE - ANVIL_PROB_ONE / 1000, "heuristics: y == y (unordered or equal) is likely");
    CHECK(compare_probability(COMPARE_SELF, ANVIL_FCMP_ONE) < ANVIL_PROB_ONE / 1000, "heuristics: y != y (ordered and unequal) is rare");
    uint32_t pointers = compare_probability(COMPARE_POINTERS, ANVIL_FCMP_OEQ);
    CHECK(pointers > ANVIL_PROB_ONE / 32 * 11 && pointers < ANVIL_PROB_ONE / 32 * 13, "heuristics: equal pointers 12 in 32");
    uint32_t negative = compare_probability(COMPARE_NEGATIVE, ANVIL_FCMP_OEQ);
    CHECK(negative > ANVIL_PROB_ONE / 32 * 11 && negative < ANVIL_PROB_ONE / 32 * 13, "heuristics: a negative value 12 in 32");
    CHECK(compare_probability(COMPARE_FLAG, ANVIL_FCMP_OGT) == ANVIL_PROB_ONE / 2, "heuristics: a widened boolean no heuristic decides goes either way");
    uint32_t differ = compare_probability(COMPARE_POINTER_FLAG, ANVIL_FCMP_OEQ);
    CHECK(differ > ANVIL_PROB_ONE / 32 * 19 && differ < ANVIL_PROB_ONE / 32 * 21, "heuristics: a widened boolean tested for zero is its compare negated");
    diamond_t d;
    diamond_create(&d, ANVIL_ARCH_X86_64);
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    anvil_branch_profile_t profile;
    bool built = anvil_opt_cfg_build(d.func, &cfg) && anvil_loop_analysis_build(&cfg, &loops) && anvil_branch_profile_build(&cfg, &loops, &profile);
    CHECK(built, "heuristics: built");
    if (built) {
        uint32_t equal = anvil_branch_profile_successor(&cfg, &profile, cfg.entry, 0);
        CHECK(equal > ANVIL_PROB_ONE / 32 * 11 && equal < ANVIL_PROB_ONE / 32 * 13, "heuristics: equality with a constant 12 in 32");
        anvil_branch_profile_destroy(&profile);
        anvil_loop_analysis_destroy(&loops);
        anvil_opt_cfg_destroy(&cfg);
    }
    diamond_destroy(&d);
    /* The zero path calls a noreturn function. */
    diamond_create(&d, ANVIL_ARCH_X86_64);
    anvil_func_t *fail = anvil_func_declare(d.module, "fail", anvil_type_func(d.ctx, anvil_type_void(d.ctx), NULL, 0, false));
    anvil_func_set_noreturn(fail, true);
    anvil_instr_t *ret = d.zero->last;
    anvil_set_insert_point(d.ctx, d.zero);
    anvil_value_t *result = NULL;
    anvil_build_call_checked(d.ctx, anvil_func_get_value(fail), NULL, 0, NULL, &result);
    anvil_instr_t *call = d.zero->last;
    /* The call before the return. */
    call->prev->next = NULL;
    d.zero->last = call->prev;
    call->prev = NULL;
    call->next = ret;
    ret->prev = call;
    d.zero->first = call;
    anvil_func_invalidate_cfg(d.func);
    built = anvil_opt_cfg_build(d.func, &cfg) && anvil_loop_analysis_build(&cfg, &loops) && anvil_branch_profile_build(&cfg, &loops, &profile);
    CHECK(built, "heuristics: built again");
    if (built) {
        uint32_t to_fail = anvil_branch_profile_successor(&cfg, &profile, cfg.entry, 0);
        CHECK(to_fail < ANVIL_PROB_ONE / 1000, "heuristics: the path to a noreturn call is cold");
        bool cold[8] = {false};
        if (cfg.count <= 8)
            anvil_branch_cold_blocks(&cfg, cold);
        CHECK(cfg.count <= 8 && cold[anvil_opt_cfg_index(&cfg, d.zero)], "heuristics: the block calling it is cold");
        anvil_branch_profile_destroy(&profile);
        anvil_loop_analysis_destroy(&loops);
        anvil_opt_cfg_destroy(&cfg);
    }
    diamond_destroy(&d);
}

/* The block number the MachineIR dump gives the block named `name` (the
 * printers print blocks in that order); -1 when absent. */
static int dumped_block(const char *dump, const char *name)
{
    char needle[64];
    snprintf(needle, sizeof(needle), " %s:\n", name);
    const char *at = dump ? strstr(dump, needle) : NULL;
    while (at && at > dump && at[-1] != '\n')
        at--;
    int block = -1;
    return at && sscanf(at, "b%d", &block) == 1 ? block : -1;
}

/* f(x): entry: br_cond (x == 0) [weights 1:1000] zero, other; both return.
 * The likely successor follows the branch, the unlikely one comes after
 * it, on every target. */
static void test_placement(anvil_arch_t arch)
{
    diamond_t d;
    diamond_create(&d, arch);
    uint32_t weights[2] = {1, 1000};
    anvil_block_set_branch_weights(d.func->entry, weights, 2);
    char *text = NULL;
    size_t text_size = 0;
    FILE *dump = open_memstream(&text, &text_size);
    anvil_ctx_set_mir_dump(d.ctx, dump);
    char *assembly = NULL;
    size_t length = 0;
    char message[128];
    snprintf(message, sizeof(message), "arch %d: placement lowers", (int)arch);
    CHECK(anvil_module_codegen(d.module, &assembly, &length) == ANVIL_OK && assembly, message);
    fclose(dump);
    int zero = dumped_block(text, "zero"), other = dumped_block(text, "other");
    snprintf(message, sizeof(message), "arch %d: the likely block comes before the unlikely one", (int)arch);
    CHECK(zero > 0 && other > 0 && other < zero, message);
    if (!(zero > 0 && other > 0 && other < zero))
        fprintf(stderr, "%s\n", text ? text : "");
    free(text);
    free(assembly);
    diamond_destroy(&d);
}

/* MachineIR: entry: br_cond [p = 1/64] rare, common; rare -> join;
 * common -> join; join: ret.  Placement: entry, common, join, then rare. */
/* The rows of f's line table, in printed order: a block moved by
 * placement takes its own rows along, and the block printed after the
 * entry starts with its own (diamond f with locations: the test at line
 * 10, the unlikely return at 20, the likely one at 30). */
enum { LINE_DECLARED = 9, LINE_TEST = 10, LINE_RARE = 20, LINE_COMMON = 30 };

static void test_placement_lines(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "lines");
    unsigned file = anvil_module_add_debug_file(module, "t.c", "/src");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_debug_loc(func, file, LINE_DECLARED, 1);
    anvil_block_t *zero = anvil_block_create(func, "zero"), *other = anvil_block_create(func, "other");
    anvil_set_insert_point(ctx, func->entry);
    anvil_set_debug_loc(ctx, file, LINE_TEST, 3);
    anvil_value_t *test = anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "test");
    anvil_build_br_cond(ctx, test, zero, other);
    uint32_t weights[2] = {1, 1000};
    anvil_block_set_branch_weights(func->entry, weights, 2);
    anvil_set_insert_point(ctx, zero);
    anvil_set_debug_loc(ctx, file, LINE_RARE, 5);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, other);
    anvil_set_debug_loc(ctx, file, LINE_COMMON, 5);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
    char *assembly = NULL;
    size_t length = 0;
    char message[128];
    snprintf(message, sizeof(message), "arch %d: located placement lowers", (int)arch);
    CHECK(file != 0 && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
    /* The rows of the function's own lines, repeats and line 0 left out. */
    unsigned rows[8], count = 0;
    bool valid = true;
    for (const char *at = assembly ? strstr(assembly, "\t.loc ") : NULL; at; at = strstr(at + 1, "\t.loc ")) {
        unsigned number = 0, line = 0, column = 0;
        valid &= sscanf(at, "\t.loc %u %u %u", &number, &line, &column) == 3;
        if (line == 0 || line == LINE_DECLARED || (count && rows[count - 1] == line))
            continue;
        if (count < sizeof(rows) / sizeof(rows[0]))
            rows[count] = line;
        count++;
    }
    snprintf(message, sizeof(message), "arch %d: the rows run test, likely, unlikely", (int)arch);
    bool ordered = valid && count == 3 && rows[0] == LINE_TEST && rows[1] == LINE_COMMON && rows[2] == LINE_RARE;
    CHECK(ordered, message);
    if (!ordered)
        fprintf(stderr, "%s\n", assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_mir_placement(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("place");
    anvil_mir_block_t rare = anvil_mir_add_block(mir, "rare"), common = anvil_mir_add_block(mir, "common"), join = anvil_mir_add_block(mir, "join");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(mir, cond, rare, common);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 64);
    anvil_mir_set_current_block(mir, rare);
    anvil_mir_add_branch(mir, join);
    anvil_mir_set_current_block(mir, common);
    anvil_mir_add_branch(mir, join);
    anvil_mir_set_current_block(mir, join);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_branch_probability(mir, 1) == ANVIL_PROB_ONE / 64, "mir: the probability reads back");
    CHECK(anvil_mir_branch_probability(mir, 0) == 0, "mir: only a conditional branch has one");
    CHECK(anvil_mir_place_blocks(mir), "mir: placed");
    const char *order[4] = {0};
    for (size_t b = 0; b < anvil_mir_num_blocks(mir) && b < 4; b++) {
        anvil_mir_block_info_t info;
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)b, &info))
            order[b] = info.name;
    }
    CHECK(order[1] && strcmp(order[1], "common") == 0 && order[2] && strcmp(order[2], "join") == 0 && order[3] && strcmp(order[3], "rare") == 0,
          "mir: the likely path falls through, the rare block goes last");
    size_t branch = SIZE_MAX;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(mir, i, &info) && info.op == ANVIL_MIR_OP_BR_COND)
            branch = i;
    }
    CHECK(branch != SIZE_MAX && anvil_mir_branch_probability(mir, branch) == ANVIL_PROB_ONE / 64, "mir: the branch keeps its probability");
    anvil_mir_func_destroy(mir);
}

/* MachineIR numbered entry, exit, latch, test, move: entry -> test or exit;
 * test -> move (3 in 4) or latch; move -> latch; latch -> test (31 in 32)
 * or exit.
 * The conditional latch's back edge does not put it above the header: the
 * loop is test, move, latch, with the latch branching back at the bottom. */
static void test_mir_loop_top(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("top");
    anvil_mir_block_t exit = anvil_mir_add_block(mir, "exit"), latch = anvil_mir_add_block(mir, "latch");
    anvil_mir_block_t test = anvil_mir_add_block(mir, "test"), move = anvil_mir_add_block(mir, "move");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(mir, cond, test, exit);
    anvil_mir_set_current_block(mir, exit);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, latch);
    anvil_mir_add_cond_branch(mir, cond, test, exit);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 32 * 31);
    anvil_mir_set_current_block(mir, test);
    anvil_mir_add_cond_branch(mir, cond, move, latch);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 4 * 3);
    anvil_mir_set_current_block(mir, move);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 0);
    anvil_mir_add_branch(mir, latch);
    CHECK(anvil_mir_place_blocks(mir), "loop top: placed");
    int at[5] = {-1, -1, -1, -1, -1};
    const char *names[5] = {"entry", "exit", "latch", "test", "move"};
    for (size_t b = 0; b < anvil_mir_num_blocks(mir); b++) {
        anvil_mir_block_info_t info;
        for (int n = 1; n < 5; n++)
            if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)b, &info) && info.name && strcmp(info.name, names[n]) == 0)
                at[n] = (int)b;
    }
    CHECK(at[3] > 0 && at[4] == at[3] + 1 && at[2] == at[4] + 1, "loop top: the header tops the loop, the conditional latch ends it");
    anvil_mir_func_destroy(mir);
}

/* The loop of test_mir_loop_top, numbered entry, exit, latch, test, move. */
static anvil_mir_func_t *build_loop_top(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("top");
    if (!mir)
        return NULL;
    anvil_mir_block_t exit = anvil_mir_add_block(mir, "exit"), latch = anvil_mir_add_block(mir, "latch");
    anvil_mir_block_t test = anvil_mir_add_block(mir, "test"), move = anvil_mir_add_block(mir, "move");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    bool built = anvil_mir_set_current_block(mir, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1) &&
                 anvil_mir_add_cond_branch(mir, cond, test, exit) && anvil_mir_set_current_block(mir, exit) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(mir, latch) &&
                 anvil_mir_add_cond_branch(mir, cond, test, exit) &&
                 anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 32 * 31) &&
                 anvil_mir_set_current_block(mir, test) && anvil_mir_add_cond_branch(mir, cond, move, latch) &&
                 anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 4 * 3) &&
                 anvil_mir_set_current_block(mir, move) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 0) && anvil_mir_add_branch(mir, latch);
    if (!built) {
        anvil_mir_func_destroy(mir);
        return NULL;
    }
    return mir;
}

/* The blocks' names in their order, joined by spaces, into `out`. */
static void block_order(const anvil_mir_func_t *mir, char *out, size_t size)
{
    size_t used = 0;
    out[0] = '\0';
    for (size_t b = 0; b < anvil_mir_num_blocks(mir); b++) {
        anvil_mir_block_info_t info;
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)b, &info) && used < size)
            used += (size_t)snprintf(out + used, size - used, "%s ", info.name ? info.name : "?");
    }
}

/* Placement failed at each of its allocations in turn (the function's
 * countdown: the loops, the frequencies, the layout weights, the chains and
 * the renumbering) leaves the function as it was, verifiable; once every
 * allocation succeeds the order is the one placement gives. */
static void test_mir_placement_failures(void)
{
    enum { MAX_SUCCESSES = 200 };
    char before[128], reference[128], order[128];
    anvil_mir_func_t *mir = build_loop_top();
    bool ok = mir != NULL;
    if (mir)
        block_order(mir, before, sizeof(before));
    ok = ok && anvil_mir_place_blocks(mir);
    if (mir)
        block_order(mir, reference, sizeof(reference));
    anvil_mir_func_destroy(mir);
    bool finished = false;
    size_t failed = 0;
    for (size_t successes = 0; ok && !finished && successes < MAX_SUCCESSES; successes++) {
        mir = build_loop_top();
        anvil_mir_test_fail_alloc_after(mir, successes);
        finished = mir && anvil_mir_place_blocks(mir);
        if (mir)
            block_order(mir, order, sizeof(order));
        ok = mir && strcmp(order, finished ? reference : before) == 0 && anvil_mir_verify(mir, NULL, 0);
        failed += !finished;
        anvil_mir_func_destroy(mir);
    }
    CHECK(ok && finished && failed > 0, "placement failed at each allocation leaves the order as it was, then places");
}

/* MachineIR: entry -> x (3 in 5) or h; x -> rare (1 in 64, cold) or e;
 * rare -> h; h, e return.  h runs often though a cold block leads to it: it
 * never joins that block's chain, so it stays among the blocks run often. */
static void test_mir_rare_chains(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("chains");
    anvil_mir_block_t x = anvil_mir_add_block(mir, "x"), rare = anvil_mir_add_block(mir, "rare"), h = anvil_mir_add_block(mir, "h");
    anvil_mir_block_t e = anvil_mir_add_block(mir, "e");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(mir, cond, x, h);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 5 * 3);
    anvil_mir_set_current_block(mir, x);
    anvil_mir_add_cond_branch(mir, cond, rare, e);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 64);
    anvil_mir_set_current_block(mir, rare);
    anvil_mir_set_block_cold(mir, rare, true);
    anvil_mir_add_branch(mir, h);
    anvil_mir_set_current_block(mir, h);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, e);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_place_blocks(mir), "chains: placed");
    int at_rare = -1, at_h = -1;
    for (size_t b = 0; b < anvil_mir_num_blocks(mir); b++) {
        anvil_mir_block_info_t info;
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)b, &info) && info.name) {
            if (strcmp(info.name, "rare") == 0)
                at_rare = (int)b;
            if (strcmp(info.name, "h") == 0)
                at_h = (int)b;
        }
    }
    CHECK(at_h > 0 && at_rare == (int)anvil_mir_num_blocks(mir) - 1, "chains: the cold block goes last, the block it leads to stays before it");
    anvil_mir_func_destroy(mir);
}

/* MachineIR: entry -> f or b, as often; f only jumps to c (the printers
 * branch past it); b -> c; c returns.  The edge to f arrives at c, which
 * has two entries, b one: b follows the entry and falls into c. */
static void test_mir_triangle(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("triangle");
    anvil_mir_block_t f = anvil_mir_add_block(mir, "f"), b = anvil_mir_add_block(mir, "b"), c = anvil_mir_add_block(mir, "c");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(mir, cond, f, b);
    /* b is the likely arm (an even branch would keep the order). */
    anvil_mir_note_branch_probability(mir, ANVIL_PROB_ONE / 4);
    anvil_mir_set_current_block(mir, f);
    anvil_mir_add_branch(mir, c);
    anvil_mir_set_current_block(mir, b);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 2);
    anvil_mir_add_branch(mir, c);
    anvil_mir_set_current_block(mir, c);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_place_blocks(mir), "triangle: placed");
    const char *order[4] = {0};
    for (size_t at = 0; at < anvil_mir_num_blocks(mir) && at < 4; at++) {
        anvil_mir_block_info_t info;
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)at, &info))
            order[at] = info.name;
    }
    CHECK(order[1] && strcmp(order[1], "b") == 0 && order[2] && strcmp(order[2], "c") == 0, "triangle: the middle block falls into the join");
    anvil_mir_func_destroy(mir);
}

/* The position of the block named `name` in `mir` (-1: none). */
static int mir_position(const anvil_mir_func_t *mir, const char *name);

/* A loop whose body branches as a lowered pair of selects does, with no
 * probabilities (threshold's): w to s1 or s2, s1 to s4 or s6, s2 to s6 or
 * s4, s4 to s6, s6 to the latch.  Nothing is known, so nothing moves (s2
 * went after the return, and the common path jumped out and back). */
static void test_mir_even_branches(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("even");
    static const char *names[] = {"head", "w", "s1", "s2", "s4", "s6", "latch", "exit"};
    enum { HEAD = 1, W, S1, S2, S4, S6, LATCH, EXIT, BLOCKS };
    anvil_mir_block_t block[BLOCKS] = {0};
    for (size_t at = HEAD; at < BLOCKS; at++)
        block[at] = anvil_mir_add_block(mir, names[at - HEAD]);
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_branch(mir, block[HEAD]);
    static const struct {
        int from, taken, other;
    } splits[] = {{HEAD, W, EXIT}, {W, S1, S2}, {S1, S4, S6}, {S2, S6, S4}, {LATCH, HEAD, EXIT}};
    for (size_t at = 0; at < sizeof(splits) / sizeof(splits[0]); at++) {
        anvil_mir_set_current_block(mir, block[splits[at].from]);
        anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, (int64_t)at);
        anvil_mir_add_cond_branch(mir, cond, block[splits[at].taken], block[splits[at].other]);
    }
    anvil_mir_set_current_block(mir, block[S4]);
    anvil_mir_add_branch(mir, block[S6]);
    anvil_mir_set_current_block(mir, block[S6]);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 9);
    anvil_mir_add_branch(mir, block[LATCH]);
    anvil_mir_set_current_block(mir, block[EXIT]);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_place_blocks(mir), "even branches: placed");
    bool kept = true;
    for (size_t at = HEAD; at < BLOCKS; at++)
        kept &= mir_position(mir, names[at - HEAD]) == (int)at;
    CHECK(kept, "even branches: the blocks keep their order");
    anvil_mir_func_destroy(mir);
}

static int mir_position(const anvil_mir_func_t *mir, const char *name)
{
    for (size_t b = 0; b < anvil_mir_num_blocks(mir); b++) {
        anvil_mir_block_info_t info;
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)b, &info) && info.name && strcmp(info.name, name) == 0)
            return (int)b;
    }
    return -1;
}

/* entry -> h; h: a or b as often; a -> j; b -> j; j: back to h (31 in 32)
 * or out.  One arm falls into j, the other joins no chain; the loop's exit
 * still follows the latch. */
static void test_mir_loop_orphan(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("orphan");
    anvil_mir_block_t out = anvil_mir_add_block(mir, "out"), b = anvil_mir_add_block(mir, "b"), h = anvil_mir_add_block(mir, "h");
    anvil_mir_block_t j = anvil_mir_add_block(mir, "j"), a = anvil_mir_add_block(mir, "a");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_branch(mir, h);
    anvil_mir_set_current_block(mir, out);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, b);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 2);
    anvil_mir_add_branch(mir, j);
    anvil_mir_set_current_block(mir, h);
    anvil_mir_add_cond_branch(mir, cond, a, b);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 4 * 3);
    anvil_mir_set_current_block(mir, j);
    anvil_mir_add_cond_branch(mir, cond, h, out);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 32 * 31);
    anvil_mir_set_current_block(mir, a);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 3);
    anvil_mir_add_branch(mir, j);
    CHECK(anvil_mir_place_blocks(mir), "orphan: placed");
    int at_h = mir_position(mir, "h"), at_j = mir_position(mir, "j"), at_out = mir_position(mir, "out");
    CHECK(at_h == 1 && at_j > at_h && at_out == at_j + 1, "orphan: the header tops the loop, the exit follows its latch");
    anvil_mir_func_destroy(mir);
}

/* The entry tests two constants and returns early (early) or goes on to
 * the frame block; past it, body branches to hot (likely) or rare.  After
 * anvil_mir_split_early_return the blocks before the frame block keep
 * their places, the frame block comes next. */
static void test_mir_frame_prefix(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("prefix");
    anvil_mir_block_t rare = anvil_mir_add_block(mir, "rare"), early = anvil_mir_add_block(mir, "early");
    anvil_mir_block_t hot = anvil_mir_add_block(mir, "hot"), body = anvil_mir_add_block(mir, "body");
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8), y = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t equal = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, x, 1);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, y, 0);
    anvil_mir_vreg_t uses[] = {x, y};
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_EQ, equal, uses, 2);
    anvil_mir_add_cond_branch(mir, equal, early, body);
    anvil_mir_set_current_block(mir, rare);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, early);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, hot);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, body);
    anvil_mir_add_cond_branch(mir, equal, rare, hot);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 64);
    CHECK(anvil_mir_split_early_return(mir) && anvil_mir_frame_block(mir) > 0, "prefix: the entry splits");
    size_t fixed = anvil_mir_frame_block(mir);
    const char *before[8] = {0};
    anvil_mir_block_info_t info;
    for (size_t at = 0; at <= fixed && at < 8; at++)
        if (anvil_mir_get_block_info(mir, (anvil_mir_block_t)at, &info))
            before[at] = info.name;
    CHECK(anvil_mir_place_blocks(mir), "prefix: placed");
    bool kept = fixed < 8 && anvil_mir_frame_block(mir) == fixed;
    for (size_t at = 0; kept && at <= fixed; at++)
        kept = anvil_mir_get_block_info(mir, (anvil_mir_block_t)at, &info) && info.name == before[at];
    CHECK(kept, "prefix: the blocks up to the frame block keep their places");
    CHECK(mir_position(mir, "rare") == (int)anvil_mir_num_blocks(mir) - 1, "prefix: the unlikely block goes last");
    anvil_mir_func_destroy(mir);
}

/* entry: to c (likely) or b; b falls into c (no branch at its end); c
 * returns.  The order stays: b must stay just before c. */
static void test_mir_fall_through(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("falls");
    anvil_mir_block_t b = anvil_mir_add_block(mir, "b"), c = anvil_mir_add_block(mir, "c"), d = anvil_mir_add_block(mir, "d");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(mir, cond, d, b);
    anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, ANVIL_PROB_ONE / 64 * 63);
    anvil_mir_set_current_block(mir, b);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 2);
    anvil_mir_set_current_block(mir, c);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(mir, d);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_place_blocks(mir), "falls: placed");
    CHECK(mir_position(mir, "b") == 1 && mir_position(mir, "c") == 2 && mir_position(mir, "d") == 3, "falls: a block falling into the next keeps the order");
    anvil_mir_func_destroy(mir);
}

/* The probabilities the MachineIR dump gives function `name`'s conditional
 * branches, in order, into `out` (up to `max`); their count. */
static size_t dumped_probabilities(const char *dump, const char *name, double *out, size_t max)
{
    char header[64];
    snprintf(header, sizeof(header), "mir %s\n", name);
    const char *at = dump ? strstr(dump, header) : NULL;
    if (!at)
        return 0;
    const char *end = strstr(at + 1, "\nmir ");
    size_t count = 0;
    for (const char *p = strstr(at, " probability "); p && (!end || p < end) && count < max; p = strstr(p + 1, " probability "))
        out[count++] = strtod(p + strlen(" probability "), NULL);
    return count;
}

static bool near(double value, double expected)
{
    return value > expected - 0.0005 && value < expected + 0.0005;
}

/* Lowered probabilities: a switch tree of four cases (default 4, each case
 * 1: below or above the middle half and half, then in a row 1/4 and 1/3,
 * a value between the runs passing both tests); a chain of three cases of a
 * 64-bit selector (default 3, each case 1: 1/6, 1/5, 1/4; word pairs on
 * 32-bit targets); a 64-bit compare weighted 1 to 3 (each word test of a
 * pair carries a probability). */
static void test_lowered_probabilities(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "lowered");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params32[] = {i32}, *params64[] = {i64, i64};
    anvil_func_t *tree = anvil_func_create(module, "tree", anvil_type_func(ctx, i32, params32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *chain = anvil_func_create(module, "chain", anvil_type_func(ctx, i32, params64, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *pair = anvil_func_create(module, "pair", anvil_type_func(ctx, i32, params64, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *funcs[] = {tree, chain};
    size_t counts[] = {4, 3};
    for (size_t f = 0; f < 2; f++) {
        anvil_block_t *fallback = anvil_block_create(funcs[f], "fallback"), *cases[4];
        anvil_set_insert_point(ctx, funcs[f]->entry);
        anvil_instr_t *dispatch = anvil_build_switch(ctx, anvil_func_get_param(funcs[f], 0), fallback);
        uint32_t weights[5] = {counts[f], 1, 1, 1, 1};
        for (size_t c = 0; c < counts[f]; c++) {
            cases[c] = anvil_block_create(funcs[f], "case");
            anvil_switch_add_case(dispatch, f ? anvil_const_i64(ctx, (int64_t)(10 * c + 10)) : anvil_const_i32(ctx, (int32_t)(10 * c + 10)), cases[c]);
        }
        anvil_block_set_branch_weights(funcs[f]->entry, weights, counts[f] + 1);
        for (size_t c = 0; c < counts[f]; c++) {
            anvil_set_insert_point(ctx, cases[c]);
            anvil_build_ret(ctx, anvil_const_i32(ctx, (int32_t)c + 7));
        }
        anvil_set_insert_point(ctx, fallback);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    }
    anvil_block_t *yes = anvil_block_create(pair, "yes"), *no = anvil_block_create(pair, "no");
    anvil_set_insert_point(ctx, pair->entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, anvil_func_get_param(pair, 0), anvil_func_get_param(pair, 1), "less"), yes, no);
    uint32_t pair_weights[2] = {1, 3};
    anvil_block_set_branch_weights(pair->entry, pair_weights, 2);
    anvil_set_insert_point(ctx, yes);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, no);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 2));

    char *text = NULL;
    size_t text_size = 0;
    FILE *dump = open_memstream(&text, &text_size);
    anvil_ctx_set_mir_dump(ctx, dump);
    char *assembly = NULL;
    size_t length = 0;
    char message[128];
    snprintf(message, sizeof(message), "arch %d: lowered", (int)arch);
    CHECK(anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
    fclose(dump);

    double p[8];
    size_t n = dumped_probabilities(text, "tree", p, 8);
    size_t quarters = 0, thirds = 0, halves = 0;
    for (size_t i = 0; i < n; i++) {
        quarters += near(p[i], 0.25);
        thirds += near(p[i], 1.0 / 3);
        halves += near(p[i], 0.5);
    }
    snprintf(message, sizeof(message), "arch %d: the switch tree's tests", (int)arch);
    CHECK(n == 5 && quarters == 2 && thirds == 2 && halves == 1, message);
    n = dumped_probabilities(text, "chain", p, 8);
    double expected[] = {1.0 / 6, 1.0 / 5, 1.0 / 4};
    size_t matched = 0;
    for (size_t i = 0; i < n; i++)
        matched += matched < 3 && near(p[i], expected[matched]);
    snprintf(message, sizeof(message), "arch %d: the switch chain's tests", (int)arch);
    CHECK(matched == 3, message);
    n = dumped_probabilities(text, "pair", p, 8);
    size_t branches = 0;
    const char *at = text ? strstr(text, "mir pair\n") : NULL;
    const char *end = at ? strstr(at + 1, "\nmir ") : NULL;
    for (const char *q = at ? strstr(at, "BR_COND") : NULL; q && (!end || q < end); q = strstr(q + 1, "BR_COND"))
        branches++;
    snprintf(message, sizeof(message), "arch %d: every test of the 64-bit compare", (int)arch);
    CHECK(n >= 1 && n == branches && (n > 1 || near(p[0], 0.25) || near(p[0], 0.75)), message);
    free(text);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < n; i++) s += i: whether its loop header is aligned, and
 * how, on `arch` with `cpu`. */
static bool loop_directive(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *directive)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu != ANVIL_CPU_GENERIC)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "align");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *s = anvil_build_phi(ctx, i32, "s");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"), *total = anvil_build_add(ctx, s, i, "total");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(s, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(s, total, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, s);
    char *assembly = NULL;
    size_t length = 0;
    bool found = false;
    if (anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly) {
        const char *start = strstr(assembly, "sum:");
        found = start && strstr(start, directive);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return found;
}

/* entry -> h; latch (placed above h) -> h; h: latch or out.  The loop's
 * first block in the order, the latch, is the one aligned. */
static void test_rotated_alignment(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("rotated");
    anvil_mir_block_t latch = anvil_mir_add_block(mir, "latch"), h = anvil_mir_add_block(mir, "h"), out = anvil_mir_add_block(mir, "out");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_set_current_block(mir, 0);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_branch(mir, h);
    anvil_mir_set_current_block(mir, latch);
    anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 0);
    anvil_mir_add_branch(mir, h);
    anvil_mir_set_current_block(mir, h);
    anvil_mir_add_cond_branch(mir, cond, latch, out);
    anvil_mir_set_current_block(mir, out);
    anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    bool aligned[4] = {false};
    CHECK(anvil_mir_loop_header_blocks(mir, aligned) && aligned[latch] && !aligned[h] && !aligned[0] && !aligned[out],
          "rotated: the loop's first block, its latch, is aligned, its header not");
    anvil_mir_func_destroy(mir);
}

/* entry falls into h; h: h again with probability `back`, else out.  The
 * header is aligned when the loop runs it at least five times per fall-in
 * (31 in 32), not when it runs about twice (1 in 2): the padding would run
 * on half its passes. */
static void test_fall_in_alignment(void)
{
    static const struct {
        uint32_t back;
        bool aligned;
    } cases[] = {{ANVIL_PROB_ONE / 32 * 31, true}, {ANVIL_PROB_ONE / 2, false}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("fall");
        anvil_mir_block_t h = anvil_mir_add_block(mir, "h"), out = anvil_mir_add_block(mir, "out");
        anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
        bool built = anvil_mir_set_current_block(mir, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1) && anvil_mir_add_branch(mir, h) &&
                     anvil_mir_set_current_block(mir, h) && anvil_mir_add_cond_branch(mir, cond, h, out) &&
                     anvil_mir_set_branch_probability(mir, anvil_mir_num_instrs(mir) - 1, cases[c].back) && anvil_mir_set_current_block(mir, out) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        bool aligned[3] = {false};
        char message[96];
        snprintf(message, sizeof(message), "fall-in: a header fallen into is %s", cases[c].aligned ? "aligned when it loops" : "left when it barely loops");
        CHECK(built && anvil_mir_loop_header_blocks(mir, aligned) && aligned[h] == cases[c].aligned && !aligned[0] && !aligned[out], message);
        anvil_mir_func_destroy(mir);
    }
}

static void test_loop_alignment(void)
{
    CHECK(loop_directive(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "\t.p2align 4\n.L"), "align: x86-64 aligns loops to 16 bytes");
    CHECK(loop_directive(ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, "\t.p2align 4\n.L"), "align: i386 aligns loops to 16 bytes");
    CHECK(loop_directive(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "\t.p2align 4\n"), "align: ARM64 aligns loops to 16 bytes");
    CHECK(loop_directive(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_CORTEX_A53, "\t.p2align 4,,8\n"), "align: Cortex-A53 pads at most 8 bytes");
    CHECK(loop_directive(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V2, "\t.p2align 5,,16\n"), "align: Neoverse V2 aligns to 32");
    CHECK(loop_directive(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_AMPERE1, "\t.p2align 6\n"), "align: Ampere1 aligns to 64");
    CHECK(!loop_directive(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_APPLE_M1, "\t.p2align 4"), "align: Apple M1 aligns no loop");
    CHECK(!loop_directive(ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, "\t.p2align 4"), "align: the G3 aligns no loop");
    CHECK(loop_directive(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_E500MC, "\t.p2align 4\n"), "align: the e500mc aligns loops to 16 bytes");
    CHECK(loop_directive(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER9, "\t.p2align 4\n"), "align: POWER9 aligns 32-bit loops too");
    CHECK(loop_directive(ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, "\t.p2align 4\n"), "align: POWER4 aligns loops to 16 bytes");
    CHECK(loop_directive(ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, "\t.p2align 4\n"), "align: POWER8 aligns loops to 16 bytes");
    CHECK(!loop_directive(ANVIL_ARCH_ZARCH, ANVIL_CPU_GENERIC, "p2align"), "align: z/Architecture aligns no loop");
}

int main(void)
{
    test_weight_api();
    test_weights_follow_swap();
    test_inline_rare(false);
    test_inline_rare(true);
    test_nested_frequencies();
    test_switch_table_weights();
    test_dump_marks();
    test_merge_keeps_cold();
    test_loop_profile();
    test_static_heuristics();
    for (size_t a = 0; a < sizeof(all_arches) / sizeof(all_arches[0]); a++)
        test_placement(all_arches[a]);
    for (size_t a = 0; a < sizeof(line_arches) / sizeof(line_arches[0]); a++)
        test_placement_lines(line_arches[a]);
    test_mir_placement();
    test_mir_loop_top();
    test_mir_placement_failures();
    test_mir_rare_chains();
    test_mir_triangle();
    test_mir_even_branches();
    test_mir_loop_orphan();
    test_mir_frame_prefix();
    test_mir_fall_through();
    for (size_t a = 0; a < sizeof(all_arches) / sizeof(all_arches[0]); a++)
        test_lowered_probabilities(all_arches[a]);
    test_loop_alignment();
    test_rotated_alignment();
    test_fall_in_alignment();
    if (failures) {
        fprintf(stderr, "branch_layout_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("branch_layout_regression: all checks passed\n");
    return 0;
}
