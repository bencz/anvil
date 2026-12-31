/* Loop idiom recognition (ANVIL_PASS_LOOP_IDIOM): the counted loops that
 * fill or copy memory one element per pass and become block memory
 * operations, those that stay loops (aliasing, volatility, trip counts,
 * wrapping indices, the function's opt-out), allocation failures, the
 * inliner's policy, and code generation on every target.  MCC's
 * loop_idioms_c99 runs the operations against clang. */
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition, ...)                                                                                                              \
    do {                                                                                                                                   \
        if (!(condition)) {                                                                                                                \
            fprintf(stderr, "loop_idiom_regression:%d: ", __LINE__);                                                                      \
            fprintf(stderr, __VA_ARGS__);                                                                                                  \
            fputc('\n', stderr);                                                                                                           \
            failures++;                                                                                                                    \
        }                                                                                                                                  \
    } while (0)

enum { PARAM_A, PARAM_B, PARAM_N, PARAM_U, PARAM_C, PARAM_P, PARAM_E, PARAM_COUNT };
enum { ARRAY_ELEMENTS = 16 };

/* A function (ptr<i32> a, ptr<i32> b, i32 n, u32 u, i8 c, ptr<i8> p,
 * ptr<i8> e) returning i32, two global arrays of i32, and the blocks of
 * the loop being built. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    anvil_func_t *func;
    anvil_type_t *i32, *u32, *i8, *words, *bytes, *array;
    anvil_value_t *first, *second;
    anvil_block_t *header, *body, *exit;
} fixture_t;

static fixture_t fixture(anvil_arch_t arch, const char *name)
{
    fixture_t f = {.ctx = anvil_ctx_create_for_target(arch, NULL)};
    f.mod = anvil_module_create(f.ctx, "idiom");
    f.i32 = anvil_type_i32(f.ctx);
    f.u32 = anvil_type_u32(f.ctx);
    f.i8 = anvil_type_i8(f.ctx);
    f.words = anvil_type_ptr(f.ctx, f.i32);
    f.bytes = anvil_type_ptr(f.ctx, f.i8);
    f.array = anvil_type_array(f.ctx, f.i32, ARRAY_ELEMENTS);
    f.first = anvil_module_add_global(f.mod, "first", f.array, ANVIL_LINK_EXTERNAL);
    f.second = anvil_module_add_global(f.mod, "second", f.array, ANVIL_LINK_EXTERNAL);
    anvil_type_t *params[] = {f.words, f.words, f.i32, f.u32, f.i8, f.bytes, f.bytes};
    f.func = anvil_func_create(f.mod, name, anvil_type_func(f.ctx, f.i32, params, PARAM_COUNT, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(f.ctx, anvil_func_get_entry(f.func));
    return f;
}

static void release(fixture_t *f)
{
    anvil_module_destroy(f->mod);
    anvil_ctx_destroy(f->ctx);
}

static anvil_value_t *param(fixture_t *f, size_t index)
{
    return anvil_func_get_param(f->func, index);
}

static anvil_value_t *index_constant(fixture_t *f, anvil_type_t *type, int64_t value)
{
    return type == f->u32 ? anvil_const_u32(f->ctx, (uint32_t)value) : anvil_const_i32(f->ctx, (int32_t)value);
}

/* The entry branches to the header, which starts with a PHI of `type`
 * from `start`; the builder stays at the header. */
static anvil_value_t *open_loop(fixture_t *f, anvil_type_t *type, anvil_value_t *start)
{
    anvil_block_t *entry = anvil_func_get_entry(f->func);
    f->header = anvil_block_create(f->func, "header");
    f->body = anvil_block_create(f->func, "body");
    f->exit = anvil_block_create(f->func, "exit");
    anvil_build_br(f->ctx, f->header);
    anvil_set_insert_point(f->ctx, f->header);
    anvil_value_t *phi = anvil_build_phi(f->ctx, type, "iv");
    anvil_phi_add_incoming(phi, start, entry);
    return phi;
}

/* The header goes on to the body while `stays`; the builder at the body. */
static void enter_body(fixture_t *f, anvil_value_t *stays)
{
    anvil_build_br_cond(f->ctx, stays, f->body, f->exit);
    anvil_set_insert_point(f->ctx, f->body);
}

/* The body steps `phi` to `next` and branches back; the exit returns `result`. */
static void close_loop(fixture_t *f, anvil_value_t *phi, anvil_value_t *next, anvil_value_t *result)
{
    anvil_phi_add_incoming(phi, next, f->body);
    anvil_build_br(f->ctx, f->header);
    anvil_set_insert_point(f->ctx, f->exit);
    anvil_build_ret(f->ctx, result ? result : anvil_const_i32(f->ctx, 0));
}

static anvil_value_t *element(fixture_t *f, anvil_type_t *type, anvil_value_t *base, anvil_value_t *index)
{
    return anvil_build_gep(f->ctx, type, base, &index, 1, "at");
}

static anvil_value_t *array_element(fixture_t *f, anvil_value_t *global, anvil_value_t *index)
{
    anvil_value_t *indices[] = {anvil_const_i32(f->ctx, 0), index};
    return anvil_build_gep(f->ctx, f->array, global, indices, 2, "at");
}

static anvil_value_t *step(fixture_t *f, anvil_value_t *phi, int64_t amount, bool no_wrap)
{
    anvil_value_t *next = amount > 0 ? anvil_build_add(f->ctx, phi, index_constant(f, phi->type, amount), "next")
                                     : anvil_build_sub(f->ctx, phi, index_constant(f, phi->type, -amount), "next");
    anvil_set_no_wrap(next, no_wrap);
    return next;
}

/* for (i = 0; i < n; i++) a[i] = value, i an i32 stepped without wrapping. */
static void fill_words(fixture_t *f, anvil_value_t *value, const anvil_memory_access_t *access)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, param(f, PARAM_N), "stays"));
    anvil_build_store_ex(f->ctx, value, element(f, f->i32, param(f, PARAM_A), i), access);
    close_loop(f, i, step(f, i, 1, true), i);
}

/* KEPT_WIDE: kept where pointers are wider than the index, which then
 * wraps apart from its addresses; a fill elsewhere.  FILL_WIDE: a fill
 * where pointers are 64-bit, kept where a step does not fit their width.
 * FILL_IEEE: a fill under an IEEE 754 format, kept under HFP; KEPT_IEEE the
 * reverse (HFP's constant -0.0 has no bit set, anvil_fp_format_bits). */
typedef enum { KEPT, KEPT_WIDE, FILL_WIDE, FILL_IEEE, KEPT_IEEE, FILL, COPY, MOVE, TWO_FILLS } outcome_t;

typedef struct {
    const char *name;
    void (*build)(fixture_t *f);
    outcome_t outcome;
} shape_t;

static void fill_zero(fixture_t *f)
{
    fill_words(f, anvil_const_i32(f->ctx, 0), NULL);
}

static void fill_all_ones(fixture_t *f)
{
    fill_words(f, anvil_const_i32(f->ctx, -1), NULL);
}

static void fill_seven(fixture_t *f)
{
    fill_words(f, anvil_const_i32(f->ctx, 7), NULL);
}

static void fill_volatile(fixture_t *f)
{
    anvil_memory_access_t access = {.is_volatile = true};
    fill_words(f, anvil_const_i32(f->ctx, 0), &access);
}

static void fill_disabled(fixture_t *f)
{
    anvil_func_set_loop_idioms(f->func, false);
    fill_words(f, anvil_const_i32(f->ctx, 0), NULL);
}

/* for (u32 i = 0; i u< u; i++) p[i] = c: the test keeps the index in order. */
static void fill_bytes_below(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->u32, anvil_const_u32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_ult(f->ctx, i, param(f, PARAM_U), "stays"));
    anvil_build_store(f->ctx, param(f, PARAM_C), element(f, f->i8, param(f, PARAM_P), i));
    close_loop(f, i, step(f, i, 1, false), NULL);
}

/* for (u32 i = 0; i != u; i++) p[i] = c: a wrapping index jumps back to p[0]
 * unless its step cannot wrap. */
static void fill_bytes_unequal(fixture_t *f, bool no_wrap)
{
    anvil_value_t *i = open_loop(f, f->u32, anvil_const_u32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_ne(f->ctx, i, param(f, PARAM_U), "stays"));
    anvil_build_store(f->ctx, param(f, PARAM_C), element(f, f->i8, param(f, PARAM_P), i));
    close_loop(f, i, step(f, i, 1, no_wrap), NULL);
}

static void fill_bytes_wrapping(fixture_t *f)
{
    fill_bytes_unequal(f, false);
}

static void fill_bytes_not_wrapping(fixture_t *f)
{
    fill_bytes_unequal(f, true);
}

/* for (i = n; i > 0; i--) a[i - 1] = 0, the branch leaving on true. */
static void fill_down(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->i32, param(f, PARAM_N));
    anvil_value_t *leaves = anvil_build_cmp_le(f->ctx, i, anvil_const_i32(f->ctx, 0), "leaves");
    anvil_build_br_cond(f->ctx, leaves, f->exit, f->body);
    anvil_set_insert_point(f->ctx, f->body);
    anvil_value_t *next = step(f, i, -1, true);
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), next));
    close_loop(f, i, next, i);
}

/* for (i = 0; i <= limit; i++) a[i] = 0: one pass more, unless the limit is the largest i32. */
static void fill_through(fixture_t *f, int32_t limit)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_le(f->ctx, i, anvil_const_i32(f->ctx, limit), "stays"));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), i));
    close_loop(f, i, step(f, i, 1, false), NULL);
}

static void fill_through_nine(fixture_t *f)
{
    fill_through(f, 9);
}

static void fill_through_max(fixture_t *f)
{
    fill_through(f, INT32_MAX);
}

/* for (q = a; q != b; q++) *q = 0, and the same with q u< b through ptrtoint. */
static void fill_pointer(fixture_t *f, bool below)
{
    anvil_type_t *address = anvil_ctx_get_arch_info(f->ctx)->ptr_size == 8 ? anvil_type_u64(f->ctx) : f->u32;
    anvil_value_t *end = below ? anvil_build_ptrtoint(f->ctx, param(f, PARAM_B), address, "end") : param(f, PARAM_B);
    anvil_value_t *q = open_loop(f, f->words, param(f, PARAM_A));
    anvil_value_t *stays = below ? anvil_build_cmp_ult(f->ctx, anvil_build_ptrtoint(f->ctx, q, address, "at"), end, "stays")
                                 : anvil_build_cmp_ne(f->ctx, q, end, "stays");
    enter_body(f, stays);
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), q);
    close_loop(f, q, element(f, f->i32, q, anvil_const_i32(f->ctx, 1)), NULL);
}

static void fill_pointer_unequal(fixture_t *f)
{
    fill_pointer(f, false);
}

static void fill_pointer_below(fixture_t *f)
{
    fill_pointer(f, true);
}

/* for (i = 0; i < 16; i++) *--q = 0 from q = a + 16: a pointer stepping
 * down, a constant trip count (which the pipeline folds into the
 * operation's address). */
static void fill_pointer_down(fixture_t *f)
{
    anvil_block_t *entry = anvil_func_get_entry(f->func);
    anvil_value_t *end = element(f, f->i32, param(f, PARAM_A), anvil_const_i32(f->ctx, ARRAY_ELEMENTS));
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    anvil_value_t *q = anvil_build_phi(f->ctx, f->words, "q");
    anvil_phi_add_incoming(q, end, entry);
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, anvil_const_i32(f->ctx, ARRAY_ELEMENTS), "stays"));
    anvil_value_t *below = element(f, f->i32, q, anvil_const_i32(f->ctx, -1));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), below);
    anvil_phi_add_incoming(q, below, f->body);
    close_loop(f, i, step(f, i, 1, true), NULL);
}

/* for (q = p, i = 0; q != e; q += 12 bytes, i++) a[i] = 0: the tested
 * pointer steps by no power of two (an exact division counts it). */
static void fill_counted_by_records(fixture_t *f)
{
    anvil_block_t *entry = anvil_func_get_entry(f->func);
    anvil_type_t *record = anvil_type_array(f->ctx, f->i32, 3);
    anvil_type_t *records = anvil_type_ptr(f->ctx, record);
    anvil_value_t *first = anvil_build_bitcast(f->ctx, param(f, PARAM_P), records, "first");
    anvil_value_t *end = anvil_build_bitcast(f->ctx, param(f, PARAM_E), records, "end");
    anvil_value_t *q = open_loop(f, records, first);
    anvil_value_t *i = anvil_build_phi(f->ctx, f->i32, "i");
    anvil_phi_add_incoming(i, anvil_const_i32(f->ctx, 0), entry);
    enter_body(f, anvil_build_cmp_ne(f->ctx, q, end, "stays"));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), i));
    anvil_phi_add_incoming(i, step(f, i, 1, true), f->body);
    close_loop(f, q, element(f, record, q, anvil_const_i32(f->ctx, 1)), NULL);
}

/* The same, the tested pointer stepping by the u32 index 0xffffffff:
 * 2^32 - 1 elements up for the analyses (one down at run time on a 32-bit
 * pointer, which therefore keeps the loop). */
static void fill_counted_by_far_steps(fixture_t *f)
{
    anvil_block_t *entry = anvil_func_get_entry(f->func);
    anvil_value_t *q = open_loop(f, f->words, param(f, PARAM_A));
    anvil_value_t *i = anvil_build_phi(f->ctx, f->i32, "i");
    anvil_phi_add_incoming(i, anvil_const_i32(f->ctx, 0), entry);
    enter_body(f, anvil_build_cmp_ne(f->ctx, q, param(f, PARAM_B), "stays"));
    anvil_build_store(f->ctx, param(f, PARAM_C), element(f, f->i8, param(f, PARAM_P), i));
    anvil_phi_add_incoming(i, step(f, i, 1, true), f->body);
    close_loop(f, q, element(f, f->i32, q, anvil_const_u32(f->ctx, UINT32_MAX)), NULL);
}

/* for (u32 i = 0; i u<= 9; i++) p[i] = c: the unsigned inclusive test. */
static void fill_bytes_through(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->u32, anvil_const_u32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_ule(f->ctx, i, anvil_const_u32(f->ctx, 9), "stays"));
    anvil_build_store(f->ctx, param(f, PARAM_C), element(f, f->i8, param(f, PARAM_P), i));
    close_loop(f, i, step(f, i, 1, false), NULL);
}

/* for (i = 0; n > i; i++) a[i] = 0: the variable on the right. */
static void fill_mirrored(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_gt(f->ctx, param(f, PARAM_N), i, "stays"));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

/* for (i = 0; i < n; i++) d[i] = value over doubles. */
static void fill_doubles(fixture_t *f, double value)
{
    anvil_type_t *f64 = anvil_type_f64(f->ctx);
    anvil_value_t *doubles = anvil_build_bitcast(f->ctx, param(f, PARAM_A), anvil_type_ptr(f->ctx, f64), "doubles");
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, param(f, PARAM_N), "stays"));
    anvil_build_store(f->ctx, anvil_const_f64(f->ctx, value), element(f, f64, doubles, i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

/* for (i = 0; i < n; i++) s[i] = 1e-50 over floats, the constant rounded
 * once to the target's single format: +0.0 in binary32, which a fill
 * stores, a nonzero HFP short value (X'173BDCF5'), which it does not. */
static void fill_tiny_singles(fixture_t *f)
{
    anvil_type_t *f32 = anvil_type_f32(f->ctx);
    anvil_value_t *singles = anvil_build_bitcast(f->ctx, param(f, PARAM_A), anvil_type_ptr(f->ctx, f32), "singles");
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, param(f, PARAM_N), "stays"));
    anvil_build_store(f->ctx, anvil_const_float_rounded(f->ctx, f32, 1e-50), element(f, f32, singles, i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

static void fill_positive_zero(fixture_t *f)
{
    fill_doubles(f, 0.0);
}

static void fill_negative_zero(fixture_t *f)
{
    fill_doubles(f, -0.0);
}

/* for (i = 0; i < n; i++) a[2 * i] = 0: every other element. */
static void fill_strided(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, param(f, PARAM_N), "stays"));
    anvil_value_t *twice = anvil_build_mul(f->ctx, i, anvil_const_i32(f->ctx, 2), "twice");
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), twice));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

/* for (i = 0; i < n; i++) to[i] = from[i] over two bases. */
static void copy_between(fixture_t *f, anvil_value_t *to, anvil_value_t *from, bool arrays)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, arrays ? anvil_const_i32(f->ctx, ARRAY_ELEMENTS) : param(f, PARAM_N), "stays"));
    anvil_value_t *source = arrays ? array_element(f, from, i) : element(f, f->i32, from, i);
    anvil_value_t *value = anvil_build_load(f->ctx, f->i32, source, "value");
    anvil_build_store(f->ctx, value, arrays ? array_element(f, to, i) : element(f, f->i32, to, i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

static void copy_globals(fixture_t *f)
{
    copy_between(f, f->first, f->second, true);
}

static void copy_parameters(fixture_t *f)
{
    copy_between(f, param(f, PARAM_A), param(f, PARAM_B), false);
}

/* a[i] = a[i + 1] (a move), a[i + 1] = a[i] (a repeated pattern). */
static void copy_within(fixture_t *f, bool from_above)
{
    anvil_value_t *above = element(f, f->i32, param(f, PARAM_A), anvil_const_i32(f->ctx, 1));
    copy_between(f, from_above ? param(f, PARAM_A) : above, from_above ? above : param(f, PARAM_A), false);
}

static void move_down(fixture_t *f)
{
    copy_within(f, true);
}

static void copy_pattern(fixture_t *f)
{
    copy_within(f, false);
}

/* a[i] = a[i]: each element onto itself, a move (a copy's source and
 * destination may not overlap at all, not even exactly). */
static void copy_self(fixture_t *f)
{
    copy_between(f, param(f, PARAM_A), param(f, PARAM_A), false);
}

/* for (i = n - 1; i >= 0; i--) a[i + 1] = a[i]: from below, going down. */
static void move_up(fixture_t *f)
{
    anvil_value_t *above = element(f, f->i32, param(f, PARAM_A), anvil_const_i32(f->ctx, 1));
    anvil_value_t *last = anvil_build_sub(f->ctx, param(f, PARAM_N), anvil_const_i32(f->ctx, 1), "last");
    anvil_value_t *i = open_loop(f, f->i32, last);
    enter_body(f, anvil_build_cmp_ge(f->ctx, i, anvil_const_i32(f->ctx, 0), "stays"));
    anvil_value_t *value = anvil_build_load(f->ctx, f->i32, element(f, f->i32, param(f, PARAM_A), i), "value");
    anvil_build_store(f->ctx, value, element(f, f->i32, above, i));
    close_loop(f, i, step(f, i, -1, true), NULL);
}

/* while (count--) *d++ = *s++ over two local arrays: d and s are pointer
 * variables, the count another one. */
static void copy_locals(fixture_t *f)
{
    anvil_value_t *to = anvil_build_alloca(f->ctx, f->array, "to");
    anvil_value_t *from = anvil_build_alloca(f->ctx, f->array, "from");
    anvil_value_t *d0 = anvil_build_bitcast(f->ctx, to, f->words, "d0");
    anvil_value_t *s0 = anvil_build_bitcast(f->ctx, from, f->words, "s0");
    anvil_block_t *entry = anvil_func_get_entry(f->func);
    anvil_value_t *count = open_loop(f, f->u32, param(f, PARAM_U));
    anvil_value_t *d = anvil_build_phi(f->ctx, f->words, "d");
    anvil_value_t *s = anvil_build_phi(f->ctx, f->words, "s");
    anvil_phi_add_incoming(d, d0, entry);
    anvil_phi_add_incoming(s, s0, entry);
    anvil_value_t *less = step(f, count, -1, false);
    enter_body(f, anvil_build_cmp_ne(f->ctx, count, anvil_const_u32(f->ctx, 0), "stays"));
    anvil_build_store(f->ctx, anvil_build_load(f->ctx, f->i32, s, "value"), d);
    anvil_value_t *one = anvil_const_i32(f->ctx, 1);
    anvil_phi_add_incoming(d, element(f, f->i32, d, one), f->body);
    anvil_phi_add_incoming(s, element(f, f->i32, s, one), f->body);
    anvil_phi_add_incoming(count, less, f->body);
    anvil_build_br(f->ctx, f->header);
    /* The exit returns one copied word. */
    anvil_set_insert_point(f->ctx, f->exit);
    anvil_build_ret(f->ctx, anvil_build_load(f->ctx, f->i32, element(f, f->i32, d0, anvil_const_i32(f->ctx, 3)), "result"));
}

/* Two fills of the two global arrays in one loop; then of a and b, which may overlap. */
static void two_stores(fixture_t *f, bool globals)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, anvil_const_i32(f->ctx, ARRAY_ELEMENTS), "stays"));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), globals ? array_element(f, f->first, i) : element(f, f->i32, param(f, PARAM_A), i));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, -1), globals ? array_element(f, f->second, i) : element(f, f->i32, param(f, PARAM_B), i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

static void two_globals(fixture_t *f)
{
    two_stores(f, true);
}

static void two_parameters(fixture_t *f)
{
    two_stores(f, false);
}

/* first[i] = second[i] and a[i] = second[i]: one load read twice. */
static void load_read_twice(fixture_t *f)
{
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, anvil_const_i32(f->ctx, ARRAY_ELEMENTS), "stays"));
    anvil_value_t *value = anvil_build_load(f->ctx, f->i32, array_element(f, f->second, i), "value");
    anvil_build_store(f->ctx, value, array_element(f, f->first, i));
    anvil_build_store(f->ctx, value, element(f, f->i32, param(f, PARAM_A), i));
    close_loop(f, i, step(f, i, 1, true), NULL);
}

/* A call in the body. */
static void with_call(fixture_t *f)
{
    anvil_func_t *callee = anvil_func_declare(f->mod, "observe", anvil_type_func(f->ctx, anvil_type_void(f->ctx), NULL, 0, false));
    anvil_value_t *i = open_loop(f, f->i32, anvil_const_i32(f->ctx, 0));
    enter_body(f, anvil_build_cmp_lt(f->ctx, i, param(f, PARAM_N), "stays"));
    anvil_build_store(f->ctx, anvil_const_i32(f->ctx, 0), element(f, f->i32, param(f, PARAM_A), i));
    anvil_value_t *unused = NULL;
    anvil_build_call_checked(f->ctx, anvil_func_get_value(callee), NULL, 0, NULL, &unused);
    close_loop(f, i, step(f, i, 1, true), NULL);
}

static const shape_t shapes[] = {
    {"fill_zero", fill_zero, FILL},
    {"fill_all_ones", fill_all_ones, FILL},
    {"fill_seven", fill_seven, KEPT},
    {"fill_volatile", fill_volatile, KEPT},
    {"fill_disabled", fill_disabled, KEPT},
    {"fill_bytes_below", fill_bytes_below, FILL},
    {"fill_bytes_wrapping", fill_bytes_wrapping, KEPT_WIDE},
    {"fill_bytes_not_wrapping", fill_bytes_not_wrapping, FILL},
    {"fill_down", fill_down, FILL},
    {"fill_through_nine", fill_through_nine, FILL},
    {"fill_through_max", fill_through_max, KEPT},
    {"fill_pointer_unequal", fill_pointer_unequal, FILL},
    {"fill_pointer_below", fill_pointer_below, FILL},
    {"fill_pointer_down", fill_pointer_down, FILL},
    {"fill_counted_by_records", fill_counted_by_records, FILL},
    {"fill_bytes_through", fill_bytes_through, FILL},
    {"fill_counted_by_far_steps", fill_counted_by_far_steps, FILL_WIDE},
    {"fill_mirrored", fill_mirrored, FILL},
    {"fill_positive_zero", fill_positive_zero, FILL},
    {"fill_negative_zero", fill_negative_zero, KEPT_IEEE},
    {"fill_tiny_singles", fill_tiny_singles, FILL_IEEE},
    {"fill_strided", fill_strided, KEPT},
    {"copy_globals", copy_globals, COPY},
    {"copy_parameters", copy_parameters, KEPT},
    {"move_down", move_down, MOVE},
    {"copy_pattern", copy_pattern, KEPT},
    {"copy_self", copy_self, MOVE},
    {"move_up", move_up, MOVE},
    {"copy_locals", copy_locals, COPY},
    {"two_globals", two_globals, TWO_FILLS},
    {"two_parameters", two_parameters, KEPT},
    {"load_read_twice", load_read_twice, KEPT},
    {"with_call", with_call, KEPT},
};

static size_t count_ops(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

static const anvil_instr_t *find_op(const anvil_func_t *func, anvil_op_t op)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op == op)
                return instr;
    return NULL;
}

static bool verified(const anvil_module_t *mod)
{
    char error[256] = "";
    bool valid = anvil_module_verify(mod, error, sizeof error);
    if (!valid)
        fprintf(stderr, "loop_idiom_regression: verifier: %s\n", error);
    return valid;
}

/* The pass alone on each shape: the operations it makes, the loop it
 * removes, the variable's final value leaving the header. */
static void shapes_on(anvil_arch_t arch)
{
    for (size_t index = 0; index < sizeof shapes / sizeof shapes[0]; index++) {
        const shape_t *shape = &shapes[index];
        fixture_t f = fixture(arch, shape->name);
        shape->build(&f);
        CHECK(verified(f.mod), "%s builds (arch %d)", shape->name, arch);
        enum { PHI_LIMIT = 8 };
        const anvil_value_t *starts[PHI_LIMIT];
        size_t phis = 0;
        for (const anvil_instr_t *phi = f.header->first; phi && phi->op == ANVIL_OP_PHI && phis < PHI_LIMIT; phi = phi->next)
            starts[phis++] = phi->operands[0];
        size_t stores = count_ops(f.func, ANVIL_OP_STORE);
        anvil_pass_result_t result = anvil_pass_loop_idiom(f.func);
        CHECK(verified(f.mod), "%s verifies after the pass (arch %d)", shape->name, arch);
        size_t fills = count_ops(f.func, ANVIL_OP_MEM_FILL), copies = count_ops(f.func, ANVIL_OP_MEM_COPY);
        size_t moves = count_ops(f.func, ANVIL_OP_MEM_MOVE);
        outcome_t outcome = shape->outcome;
        if (outcome == KEPT_WIDE)
            outcome = anvil_ctx_get_arch_info(f.ctx)->ptr_size > 4 ? KEPT : FILL;
        if (outcome == FILL_WIDE)
            outcome = anvil_ctx_get_arch_info(f.ctx)->ptr_size > 4 ? FILL : KEPT;
        if (outcome == FILL_IEEE)
            outcome = anvil_ctx_get_fp_format(f.ctx) == ANVIL_FP_HFP ? KEPT : FILL;
        if (outcome == KEPT_IEEE)
            outcome = anvil_ctx_get_fp_format(f.ctx) == ANVIL_FP_HFP ? FILL : KEPT;
        switch (outcome) {
        case KEPT:
        case KEPT_WIDE:
        case FILL_WIDE:
        case FILL_IEEE:
        case KEPT_IEEE:
            CHECK(result == ANVIL_PASS_RUN_UNCHANGED && fills + copies + moves == 0 && count_ops(f.func, ANVIL_OP_STORE) == stores,
                  "%s stays a loop (arch %d)", shape->name, arch);
            break;
        case FILL:
        case TWO_FILLS:
            CHECK(result == ANVIL_PASS_RUN_CHANGED && fills == (outcome == FILL ? 1u : 2u) && copies + moves == 0,
                  "%s becomes fills (arch %d)", shape->name, arch);
            break;
        case COPY:
            CHECK(result == ANVIL_PASS_RUN_CHANGED && copies == 1 && fills + moves == 0, "%s becomes a copy (arch %d)", shape->name, arch);
            break;
        case MOVE:
            CHECK(result == ANVIL_PASS_RUN_CHANGED && moves == 1 && fills + copies == 0, "%s becomes a move (arch %d)", shape->name, arch);
            break;
        }
        if (outcome != KEPT) {
            CHECK(count_ops(f.func, ANVIL_OP_STORE) == 0 && count_ops(f.func, ANVIL_OP_BR_COND) == 0, "%s leaves no loop (arch %d)", shape->name, arch);
            size_t index = 0;
            for (const anvil_instr_t *phi = f.header->first; phi && phi->op == ANVIL_OP_PHI && index < phis; phi = phi->next, index++)
                CHECK(phi->num_phi_incoming == 1 && phi->operands[0] != starts[index], "%s enters a variable with its final value (arch %d)",
                      shape->name, arch);
        }
        release(&f);
    }
}

/* The operation's operands for a few shapes: the fill byte, the size, the
 * alignment. */
static void operands(void)
{
    fixture_t f = fixture(ANVIL_ARCH_X86_64, "bytes");
    fill_bytes_below(&f);
    anvil_pass_loop_idiom(f.func);
    const anvil_instr_t *fill = find_op(f.func, ANVIL_OP_MEM_FILL);
    CHECK(fill && fill->operands[ANVIL_MEM_OPERAND_SRC] == param(&f, PARAM_C), "a byte fill stores the variable byte");
    /* 0 u< u fails only for u = 0: the size is u itself, extended. */
    const anvil_value_t *size = fill ? fill->operands[ANVIL_MEM_OPERAND_SIZE] : NULL;
    CHECK(size && size->kind == ANVIL_VAL_INSTR && size->data.instr->op == ANVIL_OP_ZEXT && size->data.instr->operands[0] == param(&f, PARAM_U),
          "an unsigned count from zero takes no select");
    release(&f);

    f = fixture(ANVIL_ARCH_X86_64, "ones");
    fill_all_ones(&f);
    anvil_pass_loop_idiom(f.func);
    fill = find_op(f.func, ANVIL_OP_MEM_FILL);
    const anvil_value_t *byte = fill ? fill->operands[ANVIL_MEM_OPERAND_SRC] : NULL;
    CHECK(byte && byte->kind == ANVIL_VAL_CONST_INT && anvil_const_int_bits(byte) == 0xff, "-1 fills with 0xff");
    CHECK(fill && fill->memory_access.alignment == 4, "the fill claims the stores' alignment");
    release(&f);

    f = fixture(ANVIL_ARCH_X86_64, "copy");
    copy_globals(&f);
    anvil_pass_loop_idiom(f.func);
    const anvil_instr_t *copy = find_op(f.func, ANVIL_OP_MEM_COPY);
    CHECK(copy && copy->memory_access.alignment == 4 && copy->source_alignment == 4, "the copy claims both accesses' alignment");
    release(&f);
}

/* Every allocation failing in turn leaves verifiable IR and the loop. */
static void allocation_failures(anvil_arch_t arch)
{
    void (*builds[])(fixture_t *) = {copy_locals, move_up, fill_pointer_below, two_globals};
    for (size_t which = 0; which < sizeof builds / sizeof builds[0]; which++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 2000 && !completed; allowance++) {
            fixture_t f = fixture(arch, "failing");
            builds[which](&f);
            size_t stores = count_ops(f.func, ANVIL_OP_STORE);
            anvil_test_fail_alloc_after(f.ctx, allowance);
            anvil_pass_result_t result = anvil_pass_loop_idiom(f.func);
            anvil_test_disable_alloc_fail(f.ctx);
            bool valid = verified(f.mod);
            completed = result == ANVIL_PASS_RUN_CHANGED;
            CHECK(valid, "allowance %zu leaves verifiable IR (case %zu, arch %d)", allowance, which, arch);
            CHECK(completed || result == ANVIL_PASS_RUN_ERROR, "allowance %zu fails or completes (case %zu)", allowance, which);
            /* A failure after the rewrite (the analyses for the next loop) still reports an error. */
            size_t left = count_ops(f.func, ANVIL_OP_STORE);
            size_t operations = count_ops(f.func, ANVIL_OP_MEM_FILL) + count_ops(f.func, ANVIL_OP_MEM_COPY) + count_ops(f.func, ANVIL_OP_MEM_MOVE);
            CHECK(left == stores ? operations == 0 : left == 0 && operations > 0, "the loop stays whole or goes whole (case %zu)", which);
            release(&f);
            if (!valid)
                return;
        }
        CHECK(completed, "the pass completes with enough memory (case %zu, arch %d)", which, arch);
    }
}

/* Whether `value` is computed from a test of a count against zero
 * (`cmp_ne x, 0`), through at most `depth` instructions. */
static bool reads_runs_test(const anvil_value_t *value, int depth)
{
    if (!value || value->kind != ANVIL_VAL_INSTR || depth == 0)
        return false;
    const anvil_instr_t *instr = value->data.instr;
    if (instr->op == ANVIL_OP_CMP_NE && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT && instr->operands[1]->data.i == 0)
        return true;
    for (size_t operand = 0; operand < instr->num_operands; operand++)
        if (reads_runs_test(instr->operands[operand], depth - 1))
            return true;
    return false;
}

/* A stream going down starts its operation at the last pass's address,
 * trips - 1 elements on; for a loop that never runs it takes the first
 * pass's instead (trips - (trips != 0)), an address of the object, since
 * C's routines take only those even for no bytes. */
static void down_streams_never_run(anvil_arch_t arch)
{
    static const struct {
        void (*build)(fixture_t *);
        anvil_op_t op;
    } cases[] = {{fill_down, ANVIL_OP_MEM_FILL}, {fill_pointer_down, ANVIL_OP_MEM_FILL}, {move_up, ANVIL_OP_MEM_MOVE}};
    for (size_t which = 0; which < sizeof cases / sizeof cases[0]; which++) {
        fixture_t f = fixture(arch, "down");
        cases[which].build(&f);
        CHECK(anvil_pass_loop_idiom(f.func) == ANVIL_PASS_RUN_CHANGED && verified(f.mod), "the pass takes the downward stream (case %zu, arch %d)", which, arch);
        const anvil_instr_t *operation = find_op(f.func, cases[which].op);
        CHECK(operation && reads_runs_test(operation->operands[0], 8) &&
                  (operation->op == ANVIL_OP_MEM_FILL || reads_runs_test(operation->operands[1], 8)),
              "a downward address is the first pass's for a loop that never runs (case %zu, arch %d)", which, arch);
        release(&f);
    }
}

/* Code whose loops must stay loops goes only into a caller whose loops stay. */
static void inline_policy(void)
{
    for (int callee_off = 0; callee_off < 2; callee_off++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, "callee");
        fill_zero(&f);
        anvil_func_t *callee = f.func;
        anvil_func_set_loop_idioms(callee, !callee_off);
        anvil_type_t *params[] = {f.words, f.words, f.i32, f.u32, f.i8, f.bytes, f.bytes};
        anvil_func_t *caller = anvil_func_create(f.mod, "caller", anvil_type_func(f.ctx, f.i32, params, PARAM_COUNT, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_loop_idioms(caller, callee_off);
        anvil_set_insert_point(f.ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[PARAM_COUNT];
        for (size_t index = 0; index < PARAM_COUNT; index++)
            args[index] = anvil_func_get_param(caller, index);
        anvil_value_t *result = NULL;
        anvil_build_call_checked(f.ctx, anvil_func_get_value(callee), args, PARAM_COUNT, "result", &result);
        anvil_build_ret(f.ctx, result);
        anvil_ctx_set_opt_level(f.ctx, ANVIL_OPT_STANDARD);
        anvil_pass_inline(caller);
        CHECK(verified(f.mod), "the inliner leaves verifiable IR");
        CHECK((count_ops(caller, ANVIL_OP_CALL) == 1) == (callee_off != 0), "a callee keeping its loops is inlined only into a caller keeping them (callee off %d)",
              callee_off);
        release(&f);
    }
}

/* The optimization pipeline makes the operations, and code generation
 * lowers them, on every target. */
static void every_target(void)
{
    void (*builds[])(fixture_t *) = {fill_zero, fill_down, copy_globals, move_up, copy_locals, fill_pointer_below, fill_pointer_down,
                                     fill_counted_by_records};
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        for (size_t which = 0; which < sizeof builds / sizeof builds[0]; which++) {
            fixture_t f = fixture((anvil_arch_t)arch, "every");
            builds[which](&f);
            anvil_ctx_set_opt_level(f.ctx, ANVIL_OPT_STANDARD);
            anvil_pass_manager_t *manager = anvil_ctx_get_pass_manager(f.ctx);
            anvil_pass_result_t result = manager ? anvil_pass_manager_run_module(manager, f.mod) : ANVIL_PASS_RUN_ERROR;
            CHECK(result != ANVIL_PASS_RUN_ERROR && verified(f.mod), "the pipeline runs (arch %d, case %zu)", arch, which);
            CHECK(count_ops(f.func, ANVIL_OP_BR_COND) == 0, "the pipeline leaves no loop (arch %d, case %zu)", arch, which);
            char *assembly = NULL;
            size_t length = 0;
            anvil_error_t status = anvil_module_codegen(f.mod, &assembly, &length);
            CHECK(status == ANVIL_OK && assembly, "code generation for arch %d, case %zu: %s", arch, which, anvil_ctx_get_error(f.ctx));
            free(assembly);
            release(&f);
        }
    }
}

int main(void)
{
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        shapes_on((anvil_arch_t)arch);
        down_streams_never_run((anvil_arch_t)arch);
    }
    operands();
    allocation_failures(ANVIL_ARCH_X86_64);
    allocation_failures(ANVIL_ARCH_PPC32);
    inline_policy();
    every_target();
    if (failures) {
        fprintf(stderr, "loop_idiom_regression: %d failures\n", failures);
        return 1;
    }
    printf("loop_idiom_regression: passed\n");
    return 0;
}
