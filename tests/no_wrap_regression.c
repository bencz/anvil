/* The no-wrap flag on integer add/sub/mul: API and verifier, preservation
 * and intersection, the extension distribution it enables, and the loop
 * address split and swap that expose base[i] streams; on sdiv/udiv (exact): a
 * shift and a multiply by the divisor's odd part's inverse. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_debug.h"
#include "anvil/anvil_opt.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

static anvil_func_t *new_func(anvil_ctx_t *ctx, anvil_module_t **mod, const char *name, anvil_type_t *ret, anvil_type_t **params,
                              size_t count)
{
    *mod = anvil_module_create(ctx, name);
    anvil_type_t *type = anvil_type_func(ctx, ret, params, count, false);
    return *mod && type ? anvil_func_create(*mod, name, type, ANVIL_LINK_EXTERNAL) : NULL;
}

static bool valid(anvil_func_t *func)
{
    char error[256] = {0};
    bool ok = anvil_func_verify(func, error, sizeof(error));
    if (!ok)
        fprintf(stderr, "verifier: %s\n", error);
    return ok;
}

static void test_api_verifier_and_dump(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {i32, i32, f64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "api", i32, params, 3);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1), *x = anvil_func_get_param(fn, 2);
    anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum");
    anvil_value_t *both = anvil_build_and(ctx, sum, b, "both");
    anvil_value_t *real = anvil_build_fadd(ctx, x, x, "real");
    anvil_build_ret(ctx, both);
    (void)real;

    CHECK(!anvil_is_no_wrap(sum) && anvil_set_no_wrap(sum, true) && anvil_is_no_wrap(sum), "an integer add takes the no-wrap flag");
    CHECK(!anvil_set_no_wrap(both, true) && !anvil_set_no_wrap(real, true) && !anvil_set_no_wrap(a, true),
          "and, floating add and parameters refuse the no-wrap flag");
    CHECK(valid(fn), "a flagged add verifies");

    char *text = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&text, &length);
    anvil_dump_module(out, mod);
    fclose(out);
    CHECK(text && strstr(text, "add nowrap"), "the dump shows the flag");
    free(text);

    anvil_instr_t copy = {0};
    CHECK(anvil_instr_copy_attributes(&copy, sum->data.instr) && copy.no_wrap, "copying attributes keeps the flag");

    both->data.instr->no_wrap = true;
    CHECK(!valid(fn), "the verifier rejects the flag on an and");
    both->data.instr->no_wrap = false;
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_cse_intersects(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "cse", i32, params, 2);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1);
    anvil_value_t *first = anvil_build_add(ctx, a, b, "first");
    anvil_value_t *second = anvil_build_add(ctx, a, b, "second");
    anvil_set_no_wrap(first, true);
    anvil_build_ret(ctx, anvil_build_xor(ctx, first, second, "mix"));
    CHECK(anvil_pass_cse(fn) == ANVIL_PASS_RUN_CHANGED && !anvil_is_no_wrap(first) && valid(fn),
          "CSE keeps a no-wrap guarantee only when both merged operations carry it");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* ret sext(a op b) (op flagged as given) + optionally another reader. */
static void distribution_case(anvil_op_t op, bool flagged, bool second_reader, bool signed_type, bool expect)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *narrow = signed_type ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
    anvil_type_t *wide = signed_type ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
    anvil_type_t *params[] = {narrow, narrow};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "distribute", wide, params, 2);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *a = anvil_func_get_param(fn, 0), *b = anvil_func_get_param(fn, 1);
    anvil_value_t *inner = op == ANVIL_OP_ADD ? anvil_build_add(ctx, a, b, "inner")
                         : op == ANVIL_OP_SUB ? anvil_build_sub(ctx, a, b, "inner")
                                              : anvil_build_mul(ctx, a, anvil_const_i32(ctx, 3), "inner");
    if (op == ANVIL_OP_MUL && !signed_type)
        inner->data.instr->operands[1] = anvil_const_u32(ctx, 3);
    anvil_set_no_wrap(inner, flagged);
    /* The extension: sign for a signed type, zero for an unsigned one. */
    anvil_value_t *extended = signed_type ? anvil_build_sext(ctx, inner, wide, "ext") : anvil_build_zext(ctx, inner, wide, "ext");
    anvil_value_t *result = extended;
    if (second_reader)
        result = anvil_build_add(ctx, extended, signed_type ? anvil_build_sext(ctx, anvil_build_xor(ctx, inner, a, "other"), wide, "o")
                                                           : anvil_build_zext(ctx, anvil_build_xor(ctx, inner, a, "other"), wide, "o"),
                                 "both");
    anvil_build_ret(ctx, result);

    anvil_pass_strength_reduce(fn);
    anvil_instr_t *rewritten = extended->data.instr;
    bool distributed = rewritten->op == op && rewritten->no_wrap && rewritten->num_operands == 2 &&
                       rewritten->operands[0]->kind == ANVIL_VAL_INSTR &&
                       rewritten->operands[0]->data.instr->op == (signed_type ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT) &&
                       rewritten->operands[0]->data.instr->operands[0] == a;
    if (op == ANVIL_OP_MUL)
        distributed = distributed && rewritten->operands[1]->kind == ANVIL_VAL_CONST_INT && rewritten->operands[1]->data.i == 3 &&
                      anvil_types_equal(rewritten->operands[1]->type, wide);
    char message[160];
    snprintf(message, sizeof(message), "extension over %s %s%s%s %s distribute", op == ANVIL_OP_ADD ? "add" : op == ANVIL_OP_SUB ? "sub" : "mul",
             flagged ? "no-wrap" : "wrapping", second_reader ? " (second reader)" : "", signed_type ? "" : " unsigned",
             expect ? "must" : "must not");
    CHECK(distributed == expect && valid(fn), message);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* for (j = 0; j < n; j++) out[k + j] = 0 with k invariant: the address
 * splits into an invariant base and j. */
static void test_licm_splits_invariant_index(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i64, i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "split", anvil_type_void(ctx), params, 3);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *out = anvil_func_get_param(fn, 0), *k = anvil_func_get_param(fn, 1), *n = anvil_func_get_param(fn, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *index = anvil_build_add(ctx, k, j, "index");
    anvil_value_t *address = anvil_build_gep(ctx, i32, out, &index, 1, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    CHECK(anvil_pass_licm(fn) == ANVIL_PASS_RUN_CHANGED, "LICM splits an invariant part off a loop address");
    anvil_instr_t *gep = address->data.instr;
    anvil_value_t *base = gep->operands[0];
    CHECK(gep->parent == body && gep->num_operands == 2 && gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR &&
              base->data.instr->op == ANVIL_OP_GEP && base->data.instr->parent != body && base->data.instr->parent != header &&
              base->data.instr->operands[0] == out && base->data.instr->operands[1] == k,
          "the access indexes an invariant base, computed before the loop, by j alone");
    CHECK(valid(fn), "the split keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* table[k + j] = 0 over a global array (gep [64 x i32] @table, 0, k + j):
 * with k invariant the address splits into table + k and j, its last index;
 * with k a constant (a constant address), or with the sum read again in the
 * loop (the add stays there), it does not split. */
enum { SPLIT_INVARIANT, SPLIT_CONSTANT, SPLIT_SECOND_READER };

static void test_licm_splits_array_index(int mode)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx), *array = anvil_type_array(ctx, i32, 64);
    anvil_type_t *params[] = {i64, i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "split_array", i64, params, 2);
    anvil_value_t *table = anvil_module_add_global(mod, "table", array, ANVIL_LINK_INTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *k = mode == SPLIT_CONSTANT ? anvil_const_i64(ctx, 8) : anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j"), *last = anvil_build_phi(ctx, i64, "last");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *index = anvil_build_add(ctx, k, j, "index");
    anvil_value_t *indices[] = {anvil_const_i64(ctx, 0), index};
    anvil_value_t *address = anvil_build_gep(ctx, array, table, indices, 2, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_phi_add_incoming(last, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(last, mode == SPLIT_SECOND_READER ? index : j, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, last);

    anvil_pass_result_t status = anvil_pass_licm(fn);
    anvil_instr_t *gep = address->data.instr;
    anvil_value_t *base = gep->operands[0];
    if (mode == SPLIT_INVARIANT)
        CHECK(status == ANVIL_PASS_RUN_CHANGED && gep->parent == body && gep->num_operands == 2 && gep->operands[1] == j &&
                  anvil_types_equal(gep->aux_type, i32) && base->kind == ANVIL_VAL_INSTR && base->data.instr->op == ANVIL_OP_GEP &&
                  base->data.instr->parent != body && base->data.instr->num_operands == 3 && base->data.instr->operands[0] == table &&
                  base->data.instr->operands[2] == k,
              "an array element's address splits into table + k, computed before the loop, and j");
    else
        CHECK(gep->num_operands == 3 && gep->operands[0] == table && gep->operands[2] == index,
              mode == SPLIT_CONSTANT ? "a global plus a constant stays one address" : "a sum the loop reads again stays the index");
    CHECK(valid(fn), "the array split keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* for (j = 0; j < n; j++) { x = in[k + j]; out[k + j] = x; } in a loop the
 * entry reaches through a test (no preheader yet): the sum k + j feeds two
 * addresses, and both split into an invariant base and j, so that the sum
 * leaves the loop.  With the sum read by anything else (a value the loop
 * carries), neither splits. */
/* With `allowance` (SIZE_MAX: none) allocations before one fails: the IR
 * verifies whether LICM completes or not; true when it completed. */
static bool test_licm_splits_shared_index(bool other_reader, size_t allowance)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i32), i64, i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "shared", i64, params, 4);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *in = anvil_func_get_param(fn, 0), *out = anvil_func_get_param(fn, 1), *k = anvil_func_get_param(fn, 2);
    anvil_value_t *n = anvil_func_get_param(fn, 3);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, n, anvil_const_i64(ctx, 0), "some"), header, exit);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j"), *last = anvil_build_phi(ctx, i64, "last");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *index = anvil_build_add(ctx, k, j, "index");
    anvil_value_t *source = anvil_build_gep(ctx, i32, in, &index, 1, "source");
    anvil_value_t *target = anvil_build_gep(ctx, i32, out, &index, 1, "target");
    anvil_build_store(ctx, anvil_build_load(ctx, i32, source, "x"), target);
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_phi_add_incoming(last, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(last, other_reader ? index : j, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, anvil_build_phi(ctx, i64, "result"));
    anvil_value_t *result = exit->last->operands[0];
    anvil_phi_add_incoming(result, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(result, last, header);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_licm(fn);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    bool completed = status != ANVIL_PASS_RUN_ERROR;
    anvil_value_t *addresses[] = {source, target}, *bases[] = {in, out};
    for (size_t a = 0; a < 2 && completed; a++) {
        anvil_instr_t *gep = addresses[a]->data.instr;
        anvil_value_t *base = gep->operands[0];
        if (other_reader)
            CHECK(gep->operands[0] == bases[a] && gep->operands[1] == index, "a sum the loop reads again stays both addresses' index");
        else
            CHECK(status == ANVIL_PASS_RUN_CHANGED && gep->parent == body && gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR &&
                      base->data.instr->op == ANVIL_OP_GEP && base->data.instr->parent != body && base->data.instr->parent != header &&
                      base->data.instr->operands[0] == bases[a] && base->data.instr->operands[1] == k,
                  "each address of a shared sum indexes its invariant base, computed before the loop, by j alone");
    }
    CHECK(valid(fn), "the shared split keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return completed;
}

/* for (j = 0; j < n; j++) out[j][s] = 0, out[j] read for nothing else
 * (gep (gep out, j), s) with s invariant: the steps swap into
 * gep (gep out, s), j, the invariant one before the loop.  A constant s
 * (a displacement of the access) or out[j] read again keeps the order. */
enum { SWAP_INVARIANT, SWAP_CONSTANT, SWAP_SECOND_READER };

static bool test_licm_swaps_invariant_step(int mode, size_t allowance)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i64, i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "swap", anvil_type_void(ctx), params, 3);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *out = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 2);
    anvil_value_t *s = mode == SWAP_CONSTANT ? anvil_const_i64(ctx, 3) : anvil_func_get_param(fn, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *row = anvil_build_gep(ctx, i32, out, &j, 1, "row");
    anvil_value_t *address = anvil_build_gep(ctx, i32, row, &s, 1, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    if (mode == SWAP_SECOND_READER)
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), row);
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_licm(fn);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    bool completed = status != ANVIL_PASS_RUN_ERROR;
    anvil_instr_t *gep = address->data.instr;
    anvil_value_t *base = gep->operands[0];
    if (!completed)
        CHECK(gep->operands[0] == row || base->data.instr->operands[0] == out, "a failed swap leaves an address of out");
    else if (mode == SWAP_INVARIANT)
        CHECK(status == ANVIL_PASS_RUN_CHANGED && gep->parent == body && gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR &&
                  base->data.instr->op == ANVIL_OP_GEP && base->data.instr->parent == entry && base->data.instr->operands[0] == out &&
                  base->data.instr->operands[1] == s,
              "an invariant step of a loop address moves before the loop, the loop's step last");
    else
        CHECK(gep->operands[0] == row && gep->operands[1] == s,
              mode == SWAP_CONSTANT ? "a constant step stays the access's displacement" : "an inner address read again keeps the order");
    CHECK(valid(fn), "the swap keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return completed;
}

/* (p - q) / 12 known exact: sar 2, then multiply by 3's inverse (no
 * rounding fix, no high multiply); x / 8 exact: one arithmetic shift. */
static void test_exact_division(void)
{
    static const int64_t divisors[] = {12, 8};
    for (size_t d = 0; d < 2; d++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = {i64};
        anvil_module_t *mod = NULL;
        anvil_func_t *fn = new_func(ctx, &mod, "exact", i64, params, 1);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *q = anvil_build_sdiv(ctx, anvil_func_get_param(fn, 0), anvil_const_i64(ctx, divisors[d]), "q");
        anvil_build_ret(ctx, q);
        CHECK(anvil_set_no_wrap(q, true) && anvil_is_no_wrap(q), "an sdiv takes the exact (no-wrap) flag");
        CHECK(valid(fn), "an exact sdiv verifies");
        anvil_pass_strength_reduce(fn);
        size_t sar = 0, mul = 0, other = 0;
        int64_t factor = 0;
        for (anvil_instr_t *instr = anvil_func_get_entry(fn)->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_SAR)
                sar++;
            else if (instr->op == ANVIL_OP_MUL) {
                mul++;
                factor = instr->operands[1]->kind == ANVIL_VAL_CONST_INT ? instr->operands[1]->data.i : 0;
            } else if (instr->op != ANVIL_OP_RET)
                other++;
        }
        char message[128];
        snprintf(message, sizeof(message), "exact x / %lld: a shift%s only", (long long)divisors[d], d == 0 ? " and a multiply by 3^-1" : "");
        CHECK(valid(fn) && sar == 1 && other == 0 && (d == 0 ? mul == 1 && (uint64_t)factor * 3u == 1u : mul == 0), message);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

typedef enum { PEEL_SUB_ONE, PEEL_ADD_TWO, PEEL_EXACT_TRUNC } peel_shape_t;

/* load (gep i32 p, x - 1) / (gep i32 p, x + 2) with x a parameter of
 * `index` type, flagged as given; or gep i32 p, trunc nowrap w (w i64).
 * Exact constant terms move into a base of their own (gep (gep p, c), x);
 * an exact truncation the GEP would extend back indexes by its wide
 * source. */
static void gep_peel_case(anvil_arch_t arch, peel_shape_t shape, bool signed_index, bool flagged, bool expect)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *index = shape == PEEL_EXACT_TRUNC ? anvil_type_i64(ctx) : signed_index ? i32 : anvil_type_u32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), index};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "peel", i32, params, 2);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *base = anvil_func_get_param(fn, 0), *x = anvil_func_get_param(fn, 1), *term;
    if (shape == PEEL_EXACT_TRUNC)
        term = anvil_build_trunc(ctx, x, signed_index ? i32 : anvil_type_u32(ctx), "narrow");
    else if (shape == PEEL_SUB_ONE)
        term = anvil_build_sub(ctx, x, signed_index ? anvil_const_i32(ctx, 1) : anvil_const_u32(ctx, 1), "before");
    else
        term = anvil_build_add(ctx, x, signed_index ? anvil_const_i32(ctx, 2) : anvil_const_u32(ctx, 2), "after");
    anvil_set_no_wrap(term, flagged);
    anvil_value_t *address = anvil_build_gep(ctx, i32, base, &term, 1, "at");
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, address, "value"));

    anvil_pass_strength_reduce(fn);
    anvil_instr_t *gep = address->data.instr;
    bool peeled;
    if (shape == PEEL_EXACT_TRUNC) {
        peeled = gep->operands[1] == x;
    } else {
        anvil_value_t *inner = gep->operands[0], *offset = inner->kind == ANVIL_VAL_INSTR ? inner->data.instr->operands[1] : NULL;
        peeled = gep->operands[1] == x && inner->kind == ANVIL_VAL_INSTR && inner->data.instr->op == ANVIL_OP_GEP &&
                 inner->data.instr->operands[0] == base && offset->kind == ANVIL_VAL_CONST_INT && offset->data.i == (shape == PEEL_SUB_ONE ? -1 : 2);
    }
    char message[160];
    snprintf(message, sizeof(message), "arch %d: GEP index %s (%s, %s) %s peel", (int)arch,
             shape == PEEL_SUB_ONE ? "x - 1" : shape == PEEL_ADD_TWO ? "x + 2" : "trunc w", signed_index ? "signed" : "unsigned",
             flagged ? "no-wrap" : "wrapping", expect ? "must" : "must not");
    CHECK(peeled == expect && valid(fn), message);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* gep double p, x + 2^61 (i64 x): the constant's bytes overflow, so the
 * index stays computed at run time (wrapping) instead of becoming a
 * constant GEP no target can lower. */
static void test_gep_peel_overflow(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *f64 = anvil_type_f64(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, f64), i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "huge", f64, params, 2);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *x = anvil_func_get_param(fn, 1);
    anvil_value_t *far = anvil_build_add(ctx, x, anvil_const_i64(ctx, INT64_C(1) << 61), "far");
    anvil_value_t *address = anvil_build_gep(ctx, f64, anvil_func_get_param(fn, 0), &far, 1, "at");
    anvil_build_ret(ctx, anvil_build_load(ctx, f64, address, "value"));
    anvil_pass_strength_reduce(fn);
    CHECK(address->data.instr->operands[1] == far && valid(fn), "a GEP index constant whose bytes overflow stays in the index");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_gep_index_peel(void)
{
    test_gep_peel_overflow();
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_SUB_ONE, true, true, true);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_ADD_TWO, false, true, true);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_SUB_ONE, true, false, false);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_SUB_ONE, false, true, true);
    /* A pointer-wide index wraps as the address does. */
    gep_peel_case(ANVIL_ARCH_X86, PEEL_SUB_ONE, true, false, true);
    gep_peel_case(ANVIL_ARCH_PPC32, PEEL_ADD_TWO, false, false, true);
    gep_peel_case(ANVIL_ARCH_ARM64, PEEL_SUB_ONE, true, true, true);
    gep_peel_case(ANVIL_ARCH_PPC64, PEEL_SUB_ONE, true, true, true);
    gep_peel_case(ANVIL_ARCH_ZARCH, PEEL_ADD_TWO, true, true, true);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_EXACT_TRUNC, true, true, true);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_EXACT_TRUNC, false, true, true);
    gep_peel_case(ANVIL_ARCH_X86_64, PEEL_EXACT_TRUNC, true, false, false);
    /* Wider than a pointer: the GEP would not extend it back. */
    gep_peel_case(ANVIL_ARCH_X86, PEEL_EXACT_TRUNC, true, true, false);
}

int main(void)
{
    test_gep_index_peel();
    test_api_verifier_and_dump();
    test_exact_division();
    test_cse_intersects();
    distribution_case(ANVIL_OP_ADD, true, false, true, true);
    distribution_case(ANVIL_OP_SUB, true, false, true, true);
    distribution_case(ANVIL_OP_MUL, true, false, true, true);
    distribution_case(ANVIL_OP_ADD, true, false, false, true);
    distribution_case(ANVIL_OP_ADD, false, false, true, false);
    distribution_case(ANVIL_OP_ADD, true, true, true, false);
    test_licm_splits_invariant_index();
    test_licm_splits_array_index(SPLIT_INVARIANT);
    test_licm_splits_array_index(SPLIT_CONSTANT);
    test_licm_splits_array_index(SPLIT_SECOND_READER);
    test_licm_splits_shared_index(false, SIZE_MAX);
    test_licm_splits_shared_index(true, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_INVARIANT, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_CONSTANT, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_SECOND_READER, SIZE_MAX);
    for (size_t allowance = 0; !test_licm_splits_shared_index(false, allowance); allowance++)
        ;
    for (size_t allowance = 0; !test_licm_swaps_invariant_step(SWAP_INVARIANT, allowance); allowance++)
        ;
    if (failures) {
        fprintf(stderr, "no_wrap_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("no_wrap_regression: all checks passed\n");
    return 0;
}
