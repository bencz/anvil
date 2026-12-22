/* uint32_t kstates(const uint8_t *s, size_t n): return in_space(s, n, 0);  with three states,
 * static functions of (p, n, h) calling each other in return position:
 *     in_space:  n == 0: h;      digit: in_number(h * 31 + (c - '0'));  letter: in_word(h * 31 + c);  else in_space(h + 1)
 *     in_word:   n == 0: h ^ 1;  letter or digit: in_word((h ^ c) * 3);  else in_space(h * 7 + 1)
 *     in_number: n == 0: h ^ 2;  digit: in_number(h * 10 + (c - '0'));  letter: in_word(h * 31 + c);  else in_space(h * 5 + 3)
 * where c = *p and each call passes p + 1, n - 1.  A tokenizer as a state machine: sibling calls between the states,
 * a loop for each state's calls to itself. */
#include "../kit.h"

enum { SPACE, WORD, NUMBER, STATES };

typedef struct {
    bench_t *b;
    anvil_func_t *states[STATES];
    anvil_func_t *fn;
    anvil_value_t *next, *rest, *c;
} state_t;

/* Ends the current block with `return to(p + 1, n - 1, h)`. */
static bool pass_on(state_t *s, int to, anvil_value_t *h)
{
    anvil_value_t *args[] = { s->next, s->rest, h };
    anvil_value_t *result = bench_call(s->b, s->states[to], args, 3);
    return result && anvil_build_ret(s->b->ctx, result);
}

/* A branch to a new block named `name` when `holds`; insertion continues
 * in the block where it does not. */
static anvil_block_t *when(state_t *s, anvil_value_t *holds, const char *name)
{
    anvil_block_t *yes = anvil_block_create(s->fn, name), *no = anvil_block_create(s->fn, "otherwise");
    anvil_build_br_cond(s->b->ctx, holds, yes, no);
    anvil_set_insert_point(s->b->ctx, no);
    return yes;
}

/* The start of state `state`: the end of the input returns h ^ `end`; then
 * c, p + 1 and n - 1.  Returns h. */
static anvil_value_t *open_state(state_t *s, int state, uint32_t end)
{
    bench_t *b = s->b;
    anvil_ctx_t *ctx = b->ctx;
    s->fn = s->states[state];
    anvil_set_insert_point(ctx, anvil_func_get_entry(s->fn));
    anvil_value_t *p = bench_param(s->fn, 0), *n = bench_param(s->fn, 1), *h = bench_param(s->fn, 2);
    anvil_block_t *done = when(s, anvil_build_cmp_eq(ctx, n, bench_index_const(b, b->uindex, 0), "empty"), "done");
    s->c = anvil_build_zext(ctx, anvil_build_load(ctx, b->u8, p, "byte"), b->u32, "c");
    s->next = bench_elem(b, b->u8, p, bench_index_const(b, b->index, 1));
    s->rest = anvil_build_sub(ctx, n, bench_index_const(b, b->uindex, 1), "rest");
    anvil_block_t *body = anvil_get_insert_block(ctx);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, anvil_build_xor(ctx, h, anvil_const_u32(ctx, end), "last"));
    anvil_set_insert_point(ctx, body);
    return h;
}

static anvil_value_t *is_digit(state_t *s)
{
    anvil_ctx_t *ctx = s->b->ctx;
    return anvil_build_cmp_ult(ctx, anvil_build_sub(ctx, s->c, anvil_const_u32(ctx, '0'), "digit"), anvil_const_u32(ctx, 10), "is_digit");
}

static anvil_value_t *is_letter(state_t *s)
{
    anvil_ctx_t *ctx = s->b->ctx;
    anvil_value_t *folded = anvil_build_or(ctx, s->c, anvil_const_u32(ctx, 32), "folded");
    return anvil_build_cmp_ult(ctx, anvil_build_sub(ctx, folded, anvil_const_u32(ctx, 'a'), "letter"), anvil_const_u32(ctx, 26), "is_letter");
}

/* h * factor + add */
static anvil_value_t *mix(state_t *s, anvil_value_t *h, uint32_t factor, anvil_value_t *add)
{
    anvil_ctx_t *ctx = s->b->ctx;
    return anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, factor), "scaled"), add, "mixed");
}

static anvil_value_t *digit_value(state_t *s)
{
    return anvil_build_sub(s->b->ctx, s->c, anvil_const_u32(s->b->ctx, '0'), "value");
}

bool bench_build_states(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->u8), b->uindex, b->u32 };
    anvil_type_t *type = anvil_type_func(ctx, b->u32, params, 3, false);
    static const char *const names[STATES] = { "in_space", "in_word", "in_number" };
    state_t s = { .b = b };
    for (int i = 0; i < STATES; i++)
        if (!type || !(s.states[i] = anvil_func_create(b->mod, names[i], type, ANVIL_LINK_INTERNAL)))
            return false;

    anvil_value_t *h = open_state(&s, SPACE, 0);
    anvil_block_t *digit = when(&s, is_digit(&s), "digit"), *letter = when(&s, is_letter(&s), "letter");
    bool ok = pass_on(&s, SPACE, anvil_build_add(ctx, h, anvil_const_u32(ctx, 1), "spaces"));
    anvil_set_insert_point(ctx, digit);
    ok &= pass_on(&s, NUMBER, mix(&s, h, 31, digit_value(&s)));
    anvil_set_insert_point(ctx, letter);
    ok &= pass_on(&s, WORD, mix(&s, h, 31, s.c));

    h = open_state(&s, WORD, 1);
    anvil_block_t *more = when(&s, anvil_build_or(ctx, is_letter(&s), is_digit(&s), "inside"), "more");
    ok &= pass_on(&s, SPACE, mix(&s, h, 7, anvil_const_u32(ctx, 1)));
    anvil_set_insert_point(ctx, more);
    ok &= pass_on(&s, WORD, anvil_build_mul(ctx, anvil_build_xor(ctx, h, s.c, "with"), anvil_const_u32(ctx, 3), "word"));

    h = open_state(&s, NUMBER, 2);
    digit = when(&s, is_digit(&s), "digit");
    letter = when(&s, is_letter(&s), "letter");
    ok &= pass_on(&s, SPACE, mix(&s, h, 5, anvil_const_u32(ctx, 3)));
    anvil_set_insert_point(ctx, digit);
    ok &= pass_on(&s, NUMBER, mix(&s, h, 10, digit_value(&s)));
    anvil_set_insert_point(ctx, letter);
    ok &= pass_on(&s, WORD, mix(&s, h, 31, s.c));

    anvil_type_t *entry_params[] = { params[0], b->uindex };
    anvil_func_t *fn = bench_func(b, "kstates", b->u32, entry_params, 2);
    if (!fn || !ok)
        return false;
    s.next = bench_param(fn, 0);
    s.rest = bench_param(fn, 1);
    return pass_on(&s, SPACE, anvil_const_u32(ctx, 0));
}
