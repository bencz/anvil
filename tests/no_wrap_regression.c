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
 * gep (gep out, s), j, the invariant one before the loop, in a preheader
 * made for it when the loop has none; with out[j][t] = 1 as well, both
 * steps swap.  The order stays for a constant s (a displacement of the
 * access), out[j] read again in the loop, out[j] stepped by s after the
 * loop, and an inner address of two indexes (gep [4 x i32] out, j, 1). */
enum { SWAP_INVARIANT, SWAP_NO_PREHEADER, SWAP_TWO_STEPS, SWAP_CONSTANT, SWAP_SECOND_READER, SWAP_READ_AFTER, SWAP_TWO_INDEXES };

/* Whether `address` became gep (gep out, step), j with its invariant part
 * outside `body` and the loop's `header` (in `before` unless NULL). */
static bool swapped(const anvil_value_t *address, const anvil_value_t *out, const anvil_value_t *step, const anvil_value_t *j,
                    const anvil_block_t *header, const anvil_block_t *body, const anvil_block_t *before)
{
    const anvil_instr_t *gep = address->data.instr;
    const anvil_value_t *base = gep->operands[0];
    if (gep->parent != body || gep->operands[1] != j || base->kind != ANVIL_VAL_INSTR || base->data.instr->op != ANVIL_OP_GEP)
        return false;
    const anvil_instr_t *invariant = base->data.instr;
    return invariant->operands[0] == out && invariant->operands[1] == step && invariant->parent != body && invariant->parent != header &&
           (!before || invariant->parent == before);
}

static bool test_licm_swaps_invariant_step(int mode, size_t allowance)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx), *row_type = anvil_type_array(ctx, i32, 4);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, mode == SWAP_TWO_INDEXES ? row_type : i32), i64, i64, i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "swap", anvil_type_void(ctx), params, 4);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *out = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 2);
    anvil_value_t *s = mode == SWAP_CONSTANT ? anvil_const_i64(ctx, 3) : anvil_func_get_param(fn, 1);
    anvil_value_t *t = anvil_func_get_param(fn, 3), *second = NULL;
    anvil_set_insert_point(ctx, entry);
    if (mode == SWAP_NO_PREHEADER)
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, n, anvil_const_i64(ctx, 0), "any"), header, exit);
    else
        anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j");
    anvil_value_t *row = NULL;
    if (mode == SWAP_READ_AFTER)
        row = anvil_build_gep(ctx, i32, out, &j, 1, "row");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *cell[] = {j, anvil_const_i64(ctx, 1)};
    if (mode == SWAP_TWO_INDEXES)
        row = anvil_build_gep(ctx, row_type, out, cell, 2, "row");
    else if (!row)
        row = anvil_build_gep(ctx, i32, out, &j, 1, "row");
    anvil_value_t *address = anvil_build_gep(ctx, i32, row, &s, 1, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    if (mode == SWAP_SECOND_READER)
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), row);
    if (mode == SWAP_TWO_STEPS) {
        second = anvil_build_gep(ctx, i32, row, &t, 1, "second");
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), second);
    }
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_set_insert_point(ctx, exit);
    if (mode == SWAP_READ_AFTER)
        anvil_build_store(ctx, anvil_const_i32(ctx, 1), anvil_build_gep(ctx, i32, row, &s, 1, "after"));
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
    else if (mode == SWAP_INVARIANT || mode == SWAP_NO_PREHEADER)
        CHECK(status == ANVIL_PASS_RUN_CHANGED && swapped(address, out, s, j, header, body, mode == SWAP_INVARIANT ? entry : NULL),
              "an invariant step of a loop address moves before the loop, the loop's step last");
    else if (mode == SWAP_TWO_STEPS)
        CHECK(status == ANVIL_PASS_RUN_CHANGED && swapped(address, out, s, j, header, body, entry) && swapped(second, out, t, j, header, body, entry),
              "two invariant steps of one loop address both move before the loop");
    else {
        static const char *const reasons[] = {
            [SWAP_CONSTANT] = "a constant step stays the access's displacement",
            [SWAP_SECOND_READER] = "an inner address read again keeps the order",
            [SWAP_READ_AFTER] = "an inner address read after the loop keeps the order",
            [SWAP_TWO_INDEXES] = "an inner address of two indexes keeps the order",
        };
        CHECK(gep->operands[0] == row && gep->operands[1] == s, reasons[mode]);
    }
    CHECK(valid(fn), "the swap keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return completed;
}

/* for (i = 0; i < n; i++) for (j = 0; j < n; j++) out[j][i] = 0: in the
 * inner loop i is invariant, so the steps swap there into gep (gep out, i),
 * j, the base in the inner loop's preheader, which the outer loop keeps
 * (i varies in it). */
static void test_licm_swaps_in_inner_loop(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i64};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "nested", anvil_type_void(ctx), params, 2);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *outer = anvil_block_create(fn, "outer"), *start = anvil_block_create(fn, "start"), *inner = anvil_block_create(fn, "inner");
    anvil_block_t *body = anvil_block_create(fn, "body"), *latch = anvil_block_create(fn, "latch"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *out = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 1), *one = anvil_const_i64(ctx, 1), *zero = anvil_const_i64(ctx, 0);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, outer);
    anvil_set_insert_point(ctx, outer);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more.i"), start, exit);
    anvil_set_insert_point(ctx, start);
    anvil_build_br(ctx, inner);
    anvil_set_insert_point(ctx, inner);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more.j"), body, latch);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *row = anvil_build_gep(ctx, i32, out, &j, 1, "row");
    anvil_value_t *address = anvil_build_gep(ctx, i32, row, &i, 1, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    anvil_value_t *j_next = anvil_build_add(ctx, j, one, "j.next");
    anvil_build_br(ctx, inner);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *i_next = anvil_build_add(ctx, i, one, "i.next");
    anvil_build_br(ctx, outer);
    anvil_phi_add_incoming(i, zero, entry);
    anvil_phi_add_incoming(i, i_next, latch);
    anvil_phi_add_incoming(j, zero, start);
    anvil_phi_add_incoming(j, j_next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    anvil_pass_result_t status = anvil_pass_licm(fn);
    anvil_instr_t *gep = address->data.instr;
    anvil_value_t *base = gep->operands[0];
    CHECK(status == ANVIL_PASS_RUN_CHANGED && gep->parent == body && gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR &&
              base->data.instr->op == ANVIL_OP_GEP && base->data.instr->parent == start && base->data.instr->operands[0] == out &&
              base->data.instr->operands[1] == i,
          "an outer index steps the inner loop's base in its preheader, the inner index last");
    CHECK(valid(fn), "the inner swap keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* for (j = 0; j < n; j++) p[k + j] = 0 with a 32-bit sum: it splits where
 * pointers have 32 bits (the GEP's extension of a pointer-wide index is
 * the identity), and where they have 64 only without wrap (extending each
 * side then extends the sum). */
static void test_licm_split_index_width(anvil_arch_t arch, bool no_wrap, bool splits)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32, i32};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "width", anvil_type_void(ctx), params, 3);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *p = anvil_func_get_param(fn, 0), *k = anvil_func_get_param(fn, 1), *n = anvil_func_get_param(fn, 2);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *sum = anvil_build_add(ctx, k, j, "sum");
    CHECK(!no_wrap || anvil_set_no_wrap(sum, true), "a sum takes the no-wrap flag");
    anvil_value_t *address = anvil_build_gep(ctx, i32, p, &sum, 1, "address");
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), address);
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    anvil_pass_licm(fn);
    anvil_instr_t *gep = address->data.instr;
    anvil_value_t *base = gep->operands[0];
    bool split = gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR && base->data.instr->op == ANVIL_OP_GEP && base->data.instr->operands[1] == k;
    char message[128];
    snprintf(message, sizeof(message), "arch %d: a 32-bit sum %s %s", (int)arch, no_wrap ? "without wrap" : "that may wrap", splits ? "splits" : "stays");
    CHECK(split == splits && (splits || gep->operands[1] == sum), message);
    CHECK(valid(fn), "the split of a 32-bit index keeps valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* Many accesses in one loop, each a step (gep (gep p, j), k_m) or a sum
 * (gep p, j + k_m) by its own invariant: every one moves its invariant
 * part before the loop, each decision reading the sweep's def-use
 * snapshot as it stood before the earlier rewrites of the sweep. */
static void test_licm_many_invariant_parts(bool sums)
{
    enum { ACCESSES = 512 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[ACCESSES + 2];
    params[0] = anvil_type_ptr(ctx, i32);
    for (size_t m = 1; m < ACCESSES + 2; m++)
        params[m] = i64;
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "many", anvil_type_void(ctx), params, ACCESSES + 2);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *p = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 1);
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *addresses[ACCESSES];
    for (size_t m = 0; m < ACCESSES; m++) {
        anvil_value_t *k = anvil_func_get_param(fn, m + 2);
        if (sums) {
            anvil_value_t *sum = anvil_build_add(ctx, j, k, "sum");
            addresses[m] = anvil_build_gep(ctx, i32, p, &sum, 1, "address");
        } else {
            anvil_value_t *row = anvil_build_gep(ctx, i32, p, &j, 1, "row");
            addresses[m] = anvil_build_gep(ctx, i32, row, &k, 1, "address");
        }
        anvil_build_store(ctx, anvil_const_i32(ctx, (int32_t)m), addresses[m]);
    }
    anvil_value_t *next = anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(j, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    bool ok = anvil_pass_licm(fn) == ANVIL_PASS_RUN_CHANGED;
    for (size_t m = 0; m < ACCESSES && ok; m++) {
        const anvil_instr_t *gep = addresses[m]->data.instr;
        const anvil_value_t *base = gep->operands[0];
        ok = gep->operands[1] == j && base->kind == ANVIL_VAL_INSTR && base->data.instr->parent == entry &&
             base->data.instr->operands[1] == anvil_func_get_param(fn, m + 2);
    }
    CHECK(ok, sums ? "every sum of a large loop splits" : "every step of a large loop swaps");
    CHECK(valid(fn), "many splits and swaps keep valid IR");
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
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

/* t = trunc w (exact), c = t < n: the compare reads w (and n extended)
 * when every reader of t is one so folded (TRUNC_COMPARED; with sext t
 * back to w's type, TRUNC_EXTENDED_BACK, whose readers then read w), so t
 * dies; with another reader (t + 1, TRUNC_READ_ELSEWHERE) or a second
 * compare that cannot widen (t < trunc u of a u64 u, TRUNC_UNWIDENED_PARTNER:
 * the wide types differ) the compare keeps t, which leaves one value live
 * instead of w and t both (a copy each, after a widened loop whose narrow
 * counter goes on into an outer loop).  t of a u64 x keeps the signed
 * order narrow (TRUNC_UNSIGNED_SOURCE: no signed order of u64 values);
 * t < sext(trunc(trunc x)) (TRUNC_REWRITTEN_PARTNER, both truncations
 * exact) compares w with the extended other side, whose extension back
 * then reads the i32 view of x: the compare is folded as planned, before
 * that rewrite.  Where w is wider than the target's word (a register
 * pair), every compare stays narrow.  Allocation failure leaves valid IR. */
typedef enum {
    TRUNC_COMPARED,
    TRUNC_EXTENDED_BACK,
    TRUNC_READ_ELSEWHERE,
    TRUNC_UNWIDENED_PARTNER,
    TRUNC_UNSIGNED_SOURCE,
    TRUNC_REWRITTEN_PARTNER,
    TRUNC_SHAPES
} trunc_shape_t;

static bool exact_truncation_case(anvil_arch_t arch, trunc_shape_t shape, size_t allowance)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {i64, i32, anvil_type_u64(ctx)};
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = new_func(ctx, &mod, "views", i64, params, 3);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *w = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 1), *x = anvil_func_get_param(fn, 2);
    anvil_value_t *source = shape == TRUNC_UNSIGNED_SOURCE ? x : w;
    anvil_value_t *t = anvil_build_trunc(ctx, source, i32, "t");
    anvil_set_no_wrap(t, true);
    anvil_value_t *other = n, *view = NULL;
    if (shape == TRUNC_REWRITTEN_PARTNER) {
        view = anvil_build_trunc(ctx, x, i32, "view");
        anvil_set_no_wrap(view, true);
        anvil_value_t *half = anvil_build_trunc(ctx, view, anvil_type_i16(ctx), "half");
        anvil_set_no_wrap(half, true);
        other = anvil_build_sext(ctx, half, i32, "other");
    }
    anvil_value_t *c = anvil_build_cmp_lt(ctx, t, other, "c");
    anvil_value_t *chosen = shape == TRUNC_READ_ELSEWHERE ? anvil_build_sext(ctx, anvil_build_add(ctx, t, anvil_const_i32(ctx, 1), "other"), i64, "o")
                          : shape == TRUNC_EXTENDED_BACK  ? anvil_build_sext(ctx, t, i64, "back")
                                                          : anvil_build_sext(ctx, n, i64, "limit");
    anvil_value_t *r = anvil_build_select(ctx, c, chosen, anvil_const_i64(ctx, 0), "r");
    anvil_value_t *result = r;
    if (shape == TRUNC_UNWIDENED_PARTNER) {
        anvil_value_t *u = anvil_build_trunc(ctx, x, i32, "u");
        anvil_set_no_wrap(u, true);
        result = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, t, u, "partner"), r, anvil_const_i64(ctx, 1), "both");
    }
    anvil_build_ret(ctx, result);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_strength_reduce(fn);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    bool completed = status != ANVIL_PASS_RUN_ERROR;
    const anvil_instr_t *compare = c->data.instr;
    static const char *const shapes[] = {"read only by a compare", "also extended back", "read elsewhere", "also compared unwidened",
                                         "of an unsigned value", "against a rewritten value"};
    char message[160];
    bool paired = anvil_ctx_get_arch_info(ctx)->word_size < (int)i64->size;
    bool narrow = paired || shape == TRUNC_READ_ELSEWHERE || shape == TRUNC_UNWIDENED_PARTNER || shape == TRUNC_UNSIGNED_SOURCE;
    snprintf(message, sizeof(message), "arch %d: an exact truncation %s compares %s (allowance %zu)", (int)arch, shapes[shape],
             narrow ? "narrow" : "wide", allowance);
    bool folded = compare->operands[0] == source && (shape != TRUNC_EXTENDED_BACK || r->data.instr->operands[1] == w) &&
                  (shape != TRUNC_REWRITTEN_PARTNER || compare->operands[1]->data.instr->operands[0] == view);
    CHECK(valid(fn) && (!completed || folded == !narrow), message);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return completed;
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
    static const anvil_arch_t truncation_targets[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64,
                                                      ANVIL_ARCH_PPC64LE, ANVIL_ARCH_PPC32, ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390};
    for (size_t target = 0; target < sizeof(truncation_targets) / sizeof(truncation_targets[0]); target++)
        for (trunc_shape_t shape = TRUNC_COMPARED; shape < TRUNC_SHAPES; shape++)
            exact_truncation_case(truncation_targets[target], shape, SIZE_MAX);
    for (trunc_shape_t shape = TRUNC_COMPARED; shape < TRUNC_SHAPES; shape++)
        for (size_t allowance = 0; !exact_truncation_case(ANVIL_ARCH_PPC64, shape, allowance); allowance++)
            ;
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
    test_licm_swaps_invariant_step(SWAP_NO_PREHEADER, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_TWO_STEPS, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_CONSTANT, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_SECOND_READER, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_READ_AFTER, SIZE_MAX);
    test_licm_swaps_invariant_step(SWAP_TWO_INDEXES, SIZE_MAX);
    test_licm_swaps_in_inner_loop();
    test_licm_split_index_width(ANVIL_ARCH_X86, false, true);
    test_licm_split_index_width(ANVIL_ARCH_PPC32, false, true);
    test_licm_split_index_width(ANVIL_ARCH_X86_64, false, false);
    test_licm_split_index_width(ANVIL_ARCH_X86_64, true, true);
    test_licm_many_invariant_parts(false);
    test_licm_many_invariant_parts(true);
    for (size_t allowance = 0; !test_licm_splits_shared_index(false, allowance); allowance++)
        ;
    for (size_t allowance = 0; !test_licm_swaps_invariant_step(SWAP_INVARIANT, allowance); allowance++)
        ;
    for (size_t allowance = 0; !test_licm_swaps_invariant_step(SWAP_NO_PREHEADER, allowance); allowance++)
        ;
    if (failures) {
        fprintf(stderr, "no_wrap_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("no_wrap_regression: all checks passed\n");
    return 0;
}
