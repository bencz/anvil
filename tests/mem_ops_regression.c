/* Block memory operations (ANVIL_OP_MEM_COPY, _MOVE, _FILL, _COMPARE):
 * the builders' and the verifier's rules, the dump, the routine API, the
 * passes that must see their reads and writes, their lowering (straight,
 * loops, routine calls) with allocation failures, and code generation on
 * every target.  tests/run_mem_runtime.sh runs the generated code. */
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
            fprintf(stderr, "mem_ops_regression:%d: ", __LINE__);                                                                         \
            fprintf(stderr, __VA_ARGS__);                                                                                                  \
            fputc('\n', stderr);                                                                                                           \
            failures++;                                                                                                                    \
        }                                                                                                                                  \
    } while (0)

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    anvil_func_t *func;
    anvil_type_t *bytes;
    anvil_type_t *size;
} fixture_t;

/* A function (ptr<i8> a, ptr<i8> b, size n) returning `ret`, the builder at its entry. */
static fixture_t fixture(anvil_arch_t arch, anvil_type_t *(*ret)(anvil_ctx_t *), const char *name)
{
    fixture_t f = {.ctx = anvil_ctx_create_for_target(arch, NULL)};
    f.mod = anvil_module_create(f.ctx, "mem");
    f.bytes = anvil_type_ptr(f.ctx, anvil_type_i8(f.ctx));
    f.size = anvil_ctx_get_arch_info(f.ctx)->ptr_size == 8 ? anvil_type_u64(f.ctx) : anvil_type_u32(f.ctx);
    anvil_type_t *params[] = {f.bytes, f.bytes, f.size};
    f.func = anvil_func_create(f.mod, name, anvil_type_func(f.ctx, ret(f.ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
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

static anvil_value_t *size_constant(fixture_t *f, uint64_t size)
{
    return f->size->size == 8 ? anvil_const_u64(f->ctx, size) : anvil_const_u32(f->ctx, (uint32_t)size);
}

static size_t count_ops(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

static size_t count_mem_ops(const anvil_func_t *func)
{
    return count_ops(func, ANVIL_OP_MEM_COPY) + count_ops(func, ANVIL_OP_MEM_MOVE) + count_ops(func, ANVIL_OP_MEM_FILL) +
           count_ops(func, ANVIL_OP_MEM_COMPARE);
}

static bool verified(const anvil_module_t *mod)
{
    char error[256] = "";
    bool valid = anvil_module_verify(mod, error, sizeof error);
    if (!valid)
        fprintf(stderr, "mem_ops_regression: verifier: %s\n", error);
    return valid;
}

static bool refused(const anvil_module_t *mod)
{
    char error[256] = "";
    return !anvil_module_verify(mod, error, sizeof error);
}

static void builder_rules(void)
{
    fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "rules");
    anvil_mem_op_attrs_t odd = {.dst_align = 3};
    anvil_mem_op_attrs_t fill_source = {.src_align = 4};
    anvil_value_t *wide = anvil_const_i32(f.ctx, 7);
    CHECK(!anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &odd), "an alignment of 3 is refused");
    CHECK(!anvil_build_mem_fill(f.ctx, param(&f, 0), wide, param(&f, 2), NULL), "a fill of an i32 is refused");
    CHECK(!anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 1), param(&f, 2), &fill_source), "a fill has no source alignment");
    CHECK(!anvil_build_mem_copy(f.ctx, param(&f, 2), param(&f, 1), param(&f, 2), NULL), "a size is no pointer");
    CHECK(!anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), anvil_const_i1(f.ctx, true), NULL), "an i1 is no size");
    CHECK(count_mem_ops(f.func) == 0, "refused operations leave nothing");

    anvil_mem_op_attrs_t aligned = {.dst_align = 8, .src_align = 4, .is_volatile = true};
    CHECK(anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &aligned), "a copy");
    CHECK(anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 12), NULL), "a move");
    CHECK(anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0xFF), param(&f, 2), NULL), "a fill");
    anvil_value_t *order = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL, "order");
    CHECK(order && order->type->kind == ANVIL_TYPE_I32, "a compare gives an i32");
    anvil_value_t *loaded = anvil_build_load(f.ctx, anvil_type_i8(f.ctx), param(&f, 0), "byte");
    anvil_build_ret(f.ctx, order);
    CHECK(verified(f.mod), "the operations verify");

    char text[4096] = "";
    FILE *out = tmpfile();
    if (out) {
        anvil_dump_module(out, f.mod);
        rewind(out);
        text[fread(text, 1, sizeof text - 1, out)] = 0;
        fclose(out);
    }
    CHECK(strstr(text, "mem_copy") && strstr(text, "src_align(4)") && strstr(text, "mem_compare"), "the dump names them: %s", text);

    /* A source alignment belongs to the operations alone. */
    anvil_instr_t *copy = f.func->entry->first;
    loaded->data.instr->source_alignment = 4;
    CHECK(refused(f.mod), "a load with a source alignment is refused");
    loaded->data.instr->source_alignment = 0;
    copy->source_alignment = 6;
    CHECK(refused(f.mod), "a source alignment of 6 is refused");
    copy->source_alignment = 4;
    release(&f);
}

static void routine_api(void)
{
    fixture_t f = fixture(ANVIL_ARCH_ARM64, anvil_type_void, "api");
    CHECK(!anvil_module_get_mem_routine(f.mod, ANVIL_OP_MEM_COPY), "no routine by default");
    CHECK(anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "copy_bytes"), "a routine is registered");
    CHECK(!anvil_module_set_mem_routine(f.mod, ANVIL_OP_ADD, "copy_bytes"), "only for block memory operations");
    CHECK(!anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_FILL, "9fill"), "a name must be a symbol");
    const char *name = anvil_module_get_mem_routine(f.mod, ANVIL_OP_MEM_COPY);
    CHECK(name && strcmp(name, "copy_bytes") == 0, "the routine is read back");
    CHECK(anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, NULL) && !anvil_module_get_mem_routine(f.mod, ANVIL_OP_MEM_COPY),
          "NULL removes it");
    release(&f);
}

/* store x to p; `op` over p; load p: the load is not the stored value. */
static void passes_see_writes(void)
{
    static const anvil_op_t writers[] = {ANVIL_OP_MEM_COPY, ANVIL_OP_MEM_MOVE, ANVIL_OP_MEM_FILL};
    for (size_t w = 0; w < sizeof writers / sizeof writers[0]; w++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i8, "writes");
        anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 42), param(&f, 0));
        if (writers[w] == ANVIL_OP_MEM_FILL)
            anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0), param(&f, 2), NULL);
        else if (writers[w] == ANVIL_OP_MEM_COPY)
            anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        else
            anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_value_t *loaded = anvil_build_load(f.ctx, anvil_type_i8(f.ctx), param(&f, 0), "after");
        anvil_build_ret(f.ctx, loaded);
        anvil_pass_load_elim(f.func);
        anvil_pass_store_load_prop(f.func);
        anvil_pass_gvn(f.func);
        anvil_pass_dead_store(f.func);
        anvil_value_t *returned = f.func->entry->last->operands[0];
        CHECK(returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == ANVIL_OP_LOAD, "a load after a block write stays (%s)",
              anvil_op_info(writers[w])->name);
        CHECK(count_ops(f.func, ANVIL_OP_STORE) == 1, "the store before a block write stays when the write may be shorter");
        release(&f);
    }
    /* A store a copy or a compare reads stays. */
    static const anvil_op_t readers[] = {ANVIL_OP_MEM_COPY, ANVIL_OP_MEM_COMPARE};
    for (size_t r = 0; r < sizeof readers / sizeof readers[0]; r++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "reads");
        anvil_value_t *slot = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "slot");
        anvil_value_t *first = anvil_build_bitcast(f.ctx, slot, f.bytes, "first");
        anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 7), first);
        anvil_value_t *result = anvil_const_i32(f.ctx, 0);
        if (readers[r] == ANVIL_OP_MEM_COPY)
            anvil_build_mem_copy(f.ctx, param(&f, 0), first, size_constant(&f, 16), NULL);
        else
            result = anvil_build_mem_compare(f.ctx, param(&f, 0), first, size_constant(&f, 16), NULL, "order");
        anvil_build_ret(f.ctx, result);
        anvil_pass_dead_store(f.func);
        anvil_pass_dce(f.func);
        anvil_pass_mem2reg(f.func);
        anvil_pass_sroa(f.func);
        CHECK(count_ops(f.func, ANVIL_OP_STORE) == 1 && count_mem_ops(f.func) == 1, "a store a block read sees stays (%s)",
              anvil_op_info(readers[r])->name);
        CHECK(verified(f.mod), "the passes leave verifiable IR");
        release(&f);
    }
}

/* Facts the passes draw from the operations: zero sizes vanish, a covered write is dead, a fill forwards its bytes. */
static void passes_use_ranges(void)
{
    fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "empty");
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 0), NULL);
    anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 0), NULL, "none"));
    CHECK(anvil_pass_const_fold(f.func) == ANVIL_PASS_RUN_CHANGED && count_mem_ops(f.func) == 0, "zero sizes fold away");
    anvil_value_t *returned = f.func->entry->last->operands[0];
    CHECK(returned->kind == ANVIL_VAL_CONST_INT && returned->data.i == 0 && verified(f.mod), "a compare of nothing is 0");
    release(&f);

    /* store p[4]; fill p[0..16); fill p[0..16) again; load p[4..8): the store and the first fill are dead, the load 0x5A5A5A5A. */
    f = fixture(ANVIL_ARCH_PPC64, anvil_type_i32, "covered");
    anvil_value_t *slot = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i32(f.ctx), 4), "slot");
    anvil_value_t *base = anvil_build_bitcast(f.ctx, slot, f.bytes, "base");
    anvil_value_t *index[] = {anvil_const_i64(f.ctx, 4)};
    anvil_value_t *second = anvil_build_gep(f.ctx, anvil_type_i8(f.ctx), base, index, 1, "second");
    anvil_value_t *word = anvil_build_bitcast(f.ctx, second, anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "word");
    anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 9), word);
    anvil_build_mem_fill(f.ctx, base, anvil_const_u8(f.ctx, 0x11), size_constant(&f, 16), NULL);
    anvil_build_mem_fill(f.ctx, base, anvil_const_u8(f.ctx, 0x5A), size_constant(&f, 16), NULL);
    anvil_value_t *loaded = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), word, "loaded");
    anvil_build_ret(f.ctx, loaded);
    CHECK(anvil_pass_dead_store(f.func) == ANVIL_PASS_RUN_CHANGED, "covered writes are dead");
    CHECK(count_ops(f.func, ANVIL_OP_STORE) == 0 && count_ops(f.func, ANVIL_OP_MEM_FILL) == 1, "the last fill alone stays");
    CHECK(anvil_pass_load_elim(f.func) == ANVIL_PASS_RUN_CHANGED, "the fill forwards its bytes");
    returned = f.func->entry->last->operands[0];
    CHECK(returned->kind == ANVIL_VAL_CONST_INT && (uint32_t)returned->data.u == 0x5A5A5A5Au && verified(f.mod), "the load reads the fill");
    release(&f);

    /* A fill of a size known only at run time covers nothing for certain. */
    f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "uncovered");
    anvil_value_t *first = anvil_build_bitcast(f.ctx, param(&f, 0), anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "first");
    anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 9), first);
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0), param(&f, 2), NULL);
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), first, "loaded"));
    anvil_pass_dead_store(f.func);
    anvil_pass_load_elim(f.func);
    returned = f.func->entry->last->operands[0];
    CHECK(count_ops(f.func, ANVIL_OP_STORE) == 1 && returned->kind == ANVIL_VAL_INSTR, "a run-time size proves nothing");
    release(&f);
}

/* Lowered with `routine` registered for every operation (NULL: none). */
static bool lower(fixture_t *f, const char *routine)
{
    if (routine) {
        anvil_module_set_mem_routine(f->mod, ANVIL_OP_MEM_COPY, routine);
        anvil_module_set_mem_routine(f->mod, ANVIL_OP_MEM_MOVE, routine);
        anvil_module_set_mem_routine(f->mod, ANVIL_OP_MEM_FILL, routine);
        anvil_module_set_mem_routine(f->mod, ANVIL_OP_MEM_COMPARE, routine);
    }
    return anvil_lower_mem_ops(f->mod) == ANVIL_OK && verified(f->mod) && count_mem_ops(f->func) == 0;
}

static void lowering_shapes(void)
{
    /* Small constant sizes: straight code, an equality compare without branches. */
    fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "straight");
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 24), NULL);
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0x11), size_constant(&f, 7), NULL);
    anvil_value_t *order = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 16), NULL, "order");
    anvil_value_t *equal = anvil_build_cmp_eq(f.ctx, order, anvil_const_i32(f.ctx, 0), "equal");
    anvil_build_ret(f.ctx, anvil_build_zext(f.ctx, equal, anvil_type_i32(f.ctx), "result"));
    CHECK(lower(&f, "routine"), "straight lowering");
    CHECK(f.func->num_blocks == 1 && count_ops(f.func, ANVIL_OP_CALL) == 0, "small sizes stay inline and branch-free");
    release(&f);

    /* A three-way compare branches to the first chunk that differs. */
    f = fixture(ANVIL_ARCH_PPC64, anvil_type_i32, "ordered");
    anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 12), NULL, "order"));
    CHECK(lower(&f, NULL), "ordered lowering");
    CHECK(f.func->num_blocks > 1 && count_ops(f.func, ANVIL_OP_BSWAP) == 0, "big-endian words compare unswapped");
    release(&f);

    /* Variable sizes: a call when a routine is registered, a loop otherwise; zero sizes vanish. */
    f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "variable");
    anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0), size_constant(&f, 0), NULL);
    anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 0), NULL, "none"));
    CHECK(lower(&f, "bytes_routine"), "variable lowering with a routine");
    CHECK(count_ops(f.func, ANVIL_OP_CALL) == 1 && f.func->num_blocks == 1, "one call, no loop");
    anvil_value_t *returned = f.func->entry->last->operands[0];
    CHECK(returned->kind == ANVIL_VAL_CONST_INT && returned->data.i == 0, "a compare of no bytes is 0");
    release(&f);

    f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "loop");
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
    anvil_build_ret_void(f.ctx);
    CHECK(lower(&f, NULL), "variable lowering without a routine");
    CHECK(count_ops(f.func, ANVIL_OP_CALL) == 0 && count_ops(f.func, ANVIL_OP_PHI) > 0, "a loop");
    release(&f);

    /* The SystemZ family performs every operation inline, routine or not. */
    for (int arch = ANVIL_ARCH_S370; arch <= ANVIL_ARCH_ZARCH; arch++) {
        f = fixture((anvil_arch_t)arch, anvil_type_i32, "inline");
        anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0), size_constant(&f, 4000), NULL);
        anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL, "order"));
        CHECK(lower(&f, "routine") && count_ops(f.func, ANVIL_OP_CALL) == 0, "no routine call on arch %d", arch);
        release(&f);
    }

    /* The routine is the function itself: never a call of itself. */
    f = fixture(ANVIL_ARCH_X86, anvil_type_void, "self_copy");
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
    anvil_build_ret_void(f.ctx);
    CHECK(lower(&f, "self_copy"), "lowering in the routine itself");
    CHECK(count_ops(f.func, ANVIL_OP_CALL) == 0, "the routine does not call itself");
    release(&f);

    /* A declaration of another shape: the expansion; of the same shape with its own types: a call. */
    f = fixture(ANVIL_ARCH_PPC32, anvil_type_void, "shapes");
    anvil_type_t *two[] = {f.bytes, f.bytes};
    anvil_func_declare(f.mod, "two_args", anvil_type_func(f.ctx, anvil_type_void(f.ctx), two, 2, false));
    anvil_type_t *own[] = {anvil_type_ptr(f.ctx, anvil_type_u32(f.ctx)), f.bytes, anvil_type_i32(f.ctx)};
    anvil_func_declare(f.mod, "own_types", anvil_type_func(f.ctx, anvil_type_void(f.ctx), own, 3, false));
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
    anvil_build_ret_void(f.ctx);
    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "two_args");
    CHECK(lower(&f, NULL) && count_ops(f.func, ANVIL_OP_CALL) == 0, "a routine of another shape is not called");
    release(&f);
    f = fixture(ANVIL_ARCH_PPC32, anvil_type_void, "shapes");
    own[0] = anvil_type_ptr(f.ctx, anvil_type_u32(f.ctx));
    own[1] = f.bytes;
    own[2] = anvil_type_i32(f.ctx);
    anvil_func_declare(f.mod, "own_types", anvil_type_func(f.ctx, anvil_type_void(f.ctx), own, 3, false));
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
    anvil_build_ret_void(f.ctx);
    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "own_types");
    CHECK(lower(&f, NULL) && count_ops(f.func, ANVIL_OP_CALL) == 1, "a routine declared with its own types is called");
    release(&f);

    /* A routine gets a constant's bits within its width: the fill byte 0xFF as 255, the i8 size 200 as 200. */
    f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "constants");
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0xFF), param(&f, 2), NULL);
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), anvil_const_i8(f.ctx, (int8_t)200), NULL);
    anvil_build_ret_void(f.ctx);
    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_FILL, "fill_routine");
    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "copy_routine");
    CHECK(lower(&f, NULL) && count_ops(f.func, ANVIL_OP_CALL) == 2, "constant operands reach the routines");
    size_t matched = 0;
    for (anvil_instr_t *instr = f.func->entry->first; instr; instr = instr->next)
        for (size_t i = 0; instr->op == ANVIL_OP_CALL && i < instr->num_operands; i++)
            if (instr->operands[i]->kind == ANVIL_VAL_CONST_INT)
                matched += instr->operands[i]->data.u == 255 || instr->operands[i]->data.u == 200;
    CHECK(matched == 2, "the routines get 255 and 200 (%zu matched)", matched);
    release(&f);

    /* Volatile operations stay inline even with routines registered. */
    f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "volatile");
    anvil_mem_op_attrs_t attrs = {.is_volatile = true};
    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &attrs);
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 1), size_constant(&f, 300), &attrs);
    anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &attrs, "order"));
    CHECK(lower(&f, "routine") && count_ops(f.func, ANVIL_OP_CALL) == 0, "volatile operations call no routine");
    release(&f);
}

/* A routine the module defines with internal linkage survives the removal of dead functions at every level. */
static void defined_routine(void)
{
    for (int level = 0; level < 2; level++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "user");
        anvil_ctx_set_opt_level(f.ctx, level ? ANVIL_OPT_AGGRESSIVE : ANVIL_OPT_NONE);
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_ret_void(f.ctx);
        anvil_type_t *params[] = {f.bytes, f.bytes, f.size};
        anvil_func_t *routine = anvil_func_create(f.mod, "local_copy", anvil_type_func(f.ctx, anvil_type_void(f.ctx), params, 3, false),
                                                  ANVIL_LINK_INTERNAL);
        anvil_set_insert_point(f.ctx, anvil_func_get_entry(routine));
        anvil_build_ret_void(f.ctx);
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "local_copy");
        char *assembly = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(f.mod, &assembly, &length) == ANVIL_OK && assembly, "code generation with a defined routine");
        CHECK(assembly && strstr(assembly, "local_copy:"), "the defined routine is kept (level %d)", level);
        free(assembly);
        release(&f);
    }
}

/* Whether a `.loc` row of `assembly` names `line` (with prologue_end when `prologue_end`); the file number follows the object format. */
static bool has_row(const char *assembly, unsigned line, bool prologue_end)
{
    for (const char *row = strstr(assembly, ".loc "); row; row = strstr(row + 1, ".loc ")) {
        unsigned file, row_line;
        if (sscanf(row, ".loc %u %u", &file, &row_line) != 2 || row_line != line)
            continue;
        const char *end = strchr(row, '\n');
        const char *mark = strstr(row, "prologue_end");
        if (!prologue_end || (mark && (!end || mark < end)))
            return true;
    }
    return false;
}

/* Every instruction the lowering makes but the PHIs carries the operation's location, and the line table shows it. */
static void lowering_locations(void)
{
    enum { EXPANDED, CALLED, GENERATED };
    for (int mode = EXPANDED; mode <= GENERATED; mode++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "located");
        unsigned file = anvil_module_add_debug_file(f.mod, "mem.c", "/src");
        anvil_set_debug_loc(f.ctx, file, 3, 1);
        anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_set_debug_loc(f.ctx, file, 4, 1);
        anvil_value_t *order = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 12), NULL, "order");
        anvil_set_debug_loc(f.ctx, file, 5, 1);
        anvil_build_ret(f.ctx, order);
        anvil_clear_debug_loc(f.ctx);
        if (mode == GENERATED) {
            anvil_ctx_set_opt_level(f.ctx, ANVIL_OPT_STANDARD);
            char *assembly = NULL;
            size_t length = 0;
            CHECK(anvil_module_codegen(f.mod, &assembly, &length) == ANVIL_OK && assembly, "code generation with locations");
            CHECK(assembly && has_row(assembly, 3, false) && has_row(assembly, 4, false), "the line table names the operations' lines");
            CHECK(assembly && !has_row(assembly, 5, true), "prologue_end is not on the return");
            free(assembly);
            release(&f);
            continue;
        }
        if (mode == CALLED)
            anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_MOVE, "move_routine");
        CHECK(lower(&f, NULL), "lowering with locations");
        size_t third = 0, fourth = 0, missing = 0, called = 0;
        for (anvil_block_t *block = f.func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
                if (instr->op == ANVIL_OP_PHI)
                    continue;
                third += instr->loc.line == 3;
                fourth += instr->loc.line == 4;
                missing += instr->loc.file != file;
                called += instr->op == ANVIL_OP_CALL && instr->loc.line == 3;
            }
        CHECK(missing == 0 && third > (mode == CALLED ? 0u : 4u) && fourth > 4,
              "every instruction made has its operation's line (%zu, %zu, %zu missing)", third, fourth, missing);
        CHECK(called == (mode == CALLED ? 1u : 0u), "the routine call has the move's line");
        release(&f);
    }
}

/* A store before a covering copy stays when the copy may fault reading its source first (a weak declaration may be
 * absent); with a source that cannot fault (a stack object), the copy kills it. */
static void dse_trapping_cover(void)
{
    for (int known = 0; known < 2; known++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i8, "trapping");
        anvil_type_t *array = anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16);
        anvil_value_t *slot = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, array, "slot"), f.bytes, "bytes");
        anvil_value_t *other = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, array, "other"), f.bytes, "other.bytes");
        anvil_build_mem_fill(f.ctx, other, anvil_const_u8(f.ctx, 3), size_constant(&f, 16), NULL);
        anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 1), slot);
        anvil_value_t *weak = anvil_module_declare_global(f.mod, "weak", array, ANVIL_LINK_WEAK);
        anvil_build_mem_copy(f.ctx, slot, known ? other : weak, size_constant(&f, 16), NULL);
        anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i8(f.ctx), slot, "first"));
        CHECK(count_ops(f.func, ANVIL_OP_MEM_COPY) == 1, "the copy is built");
        anvil_pass_dead_store(f.func);
        CHECK(count_ops(f.func, ANVIL_OP_STORE) == (known ? 0u : 1u), "a covering copy kills the store only when it cannot fault (%d)", known);
        CHECK(verified(f.mod), "dead store elimination leaves verifiable IR");
        release(&f);
    }
}

static anvil_mem_lowering_t routine_hook(anvil_backend_t *backend, const anvil_mem_request_t *request)
{
    (void)backend;
    (void)request;
    return ANVIL_MEM_LOWER_ROUTINE;
}

static anvil_mem_lowering_t native_hook(anvil_backend_t *backend, const anvil_mem_request_t *request)
{
    (void)backend;
    (void)request;
    return ANVIL_MEM_LOWER_NATIVE;
}

/* A volatile operation is expanded whatever a backend hook answers; the others follow the hook. */
static void volatile_ignores_hook(void)
{
    anvil_mem_lowering_t (*hooks[])(anvil_backend_t *, const anvil_mem_request_t *) = {routine_hook, native_hook};
    for (size_t h = 0; h < sizeof hooks / sizeof hooks[0]; h++) {
        fixture_t f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "hooked");
        anvil_mem_op_attrs_t attrs = {.is_volatile = true};
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &attrs);
        anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 9), size_constant(&f, 200), &attrs);
        anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "copy_routine");
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_FILL, "fill_routine");
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_MOVE, "move_routine");
        anvil_backend_ops_t ops = *f.ctx->backend->ops;
        const anvil_backend_ops_t *saved = f.ctx->backend->ops;
        ops.mem_lowering = hooks[h];
        f.ctx->backend->ops = &ops;
        CHECK(anvil_lower_mem_ops(f.mod) == ANVIL_OK && verified(f.mod), "lowering under a custom hook");
        bool native = hooks[h] == native_hook;
        CHECK(count_ops(f.func, ANVIL_OP_CALL) == (native ? 0u : 1u) && count_mem_ops(f.func) == (native ? 1u : 0u),
              "the volatile operations expand, the move follows the hook (%zu)", h);
        f.ctx->backend->ops = saved;
        release(&f);
    }
}

/* LICM, CSE, SLP and call effects see the operations' reads and writes; volatile ones are neither removed nor forwarded. */
static void passes_respect_blocks(void)
{
    /* loop: v = load q; fill q; the load stays in the loop. */
    fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "licm");
    anvil_block_t *loop = anvil_block_create(f.func, "loop"), *done = anvil_block_create(f.func, "done");
    anvil_value_t *word = anvil_build_bitcast(f.ctx, param(&f, 1), anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "word");
    anvil_block_t *entry = anvil_func_get_entry(f.func);
    anvil_build_br(f.ctx, loop);
    anvil_set_insert_point(f.ctx, loop);
    anvil_value_t *index = anvil_build_phi(f.ctx, f.size, "index");
    anvil_value_t *value = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), word, "value");
    anvil_build_mem_fill(f.ctx, param(&f, 1), anvil_const_u8(f.ctx, 7), size_constant(&f, 4), NULL);
    anvil_value_t *next = anvil_build_add(f.ctx, index, size_constant(&f, 1), "next");
    anvil_phi_add_incoming(index, size_constant(&f, 0), entry);
    anvil_phi_add_incoming(index, next, loop);
    anvil_build_br_cond(f.ctx, anvil_build_cmp_ult(f.ctx, next, param(&f, 2), "more"), loop, done);
    anvil_set_insert_point(f.ctx, done);
    anvil_build_ret(f.ctx, value);
    anvil_pass_licm(f.func);
    size_t in_loop = 0;
    for (anvil_instr_t *instr = loop->first; instr; instr = instr->next)
        in_loop += instr->op == ANVIL_OP_LOAD;
    CHECK(in_loop == 1 && verified(f.mod), "a load a fill in its loop writes stays in the loop");
    release(&f);

    /* peek(b); volatile store to another local; peek(b); fill b; peek(b): the second call merges into the first, the third stays. */
    f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "cse");
    anvil_type_t *peek_params[] = {f.bytes};
    anvil_func_t *peek = anvil_func_declare(f.mod, "peek", anvil_type_func(f.ctx, anvil_type_i32(f.ctx), peek_params, 1, false));
    anvil_func_set_effects(peek, ANVIL_EFFECT_READ_MEMORY);
    anvil_func_set_argument_memory_only(peek, true);
    anvil_value_t *local = anvil_build_alloca(f.ctx, anvil_type_i32(f.ctx), "local");
    anvil_value_t *buffer = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "buffer"), f.bytes, "b");
    anvil_value_t *argument[] = {buffer}, *first = NULL, *second = NULL, *third = NULL;
    anvil_build_call_checked(f.ctx, anvil_func_get_value(peek), argument, 1, "first", &first);
    anvil_memory_access_t volatile_access = {.is_volatile = true};
    anvil_build_store_ex(f.ctx, anvil_const_i32(f.ctx, 1), local, &volatile_access);
    anvil_build_call_checked(f.ctx, anvil_func_get_value(peek), argument, 1, "second", &second);
    anvil_build_mem_fill(f.ctx, buffer, anvil_const_u8(f.ctx, 0), size_constant(&f, 16), NULL);
    anvil_build_call_checked(f.ctx, anvil_func_get_value(peek), argument, 1, "third", &third);
    anvil_build_ret(f.ctx, anvil_build_add(f.ctx, anvil_build_add(f.ctx, first, second, "pair"), third, "total"));
    anvil_pass_cse(f.func);
    CHECK(count_ops(f.func, ANVIL_OP_CALL) == 2 && verified(f.mod),
          "a volatile store elsewhere keeps the call merged; a fill of what it reads keeps the next call");
    release(&f);

    /* SLP: p[i] = q[i] + q[i] for 4 lanes, a fill of q[2..4) before q[2]: no vector load reads q[2] before the fill. */
    for (int fill = 0; fill < 2; fill++) {
        f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "slp");
        anvil_type_t *i32 = anvil_type_i32(f.ctx), *words = anvil_type_ptr(f.ctx, i32);
        anvil_value_t *to = anvil_build_bitcast(f.ctx, param(&f, 0), words, "to"), *from = anvil_build_bitcast(f.ctx, param(&f, 1), words, "from");
        anvil_value_t *loaded[4];
        for (int lane = 0; lane < 4; lane++) {
            if (fill && lane == 2) {
                anvil_value_t *at[] = {anvil_const_i64(f.ctx, 2)};
                anvil_value_t *upper = anvil_build_bitcast(f.ctx, anvil_build_gep(f.ctx, i32, from, at, 1, "upper"), f.bytes, "upper.bytes");
                anvil_build_mem_fill(f.ctx, upper, anvil_const_u8(f.ctx, 0), size_constant(&f, 8), NULL);
            }
            anvil_value_t *at[] = {anvil_const_i64(f.ctx, lane)};
            loaded[lane] = anvil_build_load(f.ctx, i32, anvil_build_gep(f.ctx, i32, from, at, 1, "source"), "lane");
        }
        for (int lane = 0; lane < 4; lane++) {
            anvil_value_t *at[] = {anvil_const_i64(f.ctx, lane)};
            anvil_value_t *twice = anvil_build_add(f.ctx, loaded[lane], loaded[lane], "twice");
            anvil_build_store(f.ctx, twice, anvil_build_gep(f.ctx, i32, to, at, 1, "target"));
        }
        anvil_build_ret_void(f.ctx);
        anvil_pass_vectorize(f.func);
        size_t vector_loads = 0;
        for (anvil_instr_t *instr = f.func->entry->first; instr; instr = instr->next)
            vector_loads += instr->op == ANVIL_OP_LOAD && instr->result->type->kind == ANVIL_TYPE_VECTOR;
        CHECK(vector_loads == (fill ? 0u : 1u) && verified(f.mod), "the SLP vectorizer packs the loads only without the fill between (%d)", fill);
        release(&f);
    }

    /* A body that fills its own stack object has no effect: its unused call goes; a copy through its arguments stays. */
    f = fixture(ANVIL_ARCH_PPC64LE, anvil_type_void, "user");
    anvil_func_t *quiet = anvil_func_create(f.mod, "quiet", anvil_type_func(f.ctx, anvil_type_void(f.ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_type_t *copy_params[] = {f.bytes, f.bytes, f.size};
    anvil_func_t *copier = anvil_func_create(f.mod, "copier", anvil_type_func(f.ctx, anvil_type_void(f.ctx), copy_params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *copy_args[] = {param(&f, 0), param(&f, 1), param(&f, 2)};
    anvil_build_call_checked(f.ctx, anvil_func_get_value(quiet), NULL, 0, NULL, NULL);
    anvil_build_call_checked(f.ctx, anvil_func_get_value(copier), copy_args, 3, NULL, NULL);
    anvil_build_ret_void(f.ctx);
    anvil_set_insert_point(f.ctx, anvil_func_get_entry(quiet));
    anvil_value_t *own = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "own");
    anvil_build_mem_fill(f.ctx, anvil_build_bitcast(f.ctx, own, f.bytes, "own.bytes"), anvil_const_u8(f.ctx, 1), size_constant(&f, 16), NULL);
    anvil_build_ret_void(f.ctx);
    anvil_set_insert_point(f.ctx, anvil_func_get_entry(copier));
    anvil_build_mem_copy(f.ctx, anvil_func_get_param(copier, 0), anvil_func_get_param(copier, 1), anvil_func_get_param(copier, 2), NULL);
    anvil_build_ret_void(f.ctx);
    anvil_pass_manager_t *manager = anvil_pass_manager_create(f.ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    anvil_pass_manager_disable(manager, ANVIL_PASS_INLINE);
    CHECK(anvil_pass_manager_run_module(manager, f.mod) != ANVIL_PASS_RUN_ERROR, "the pipeline runs");
    anvil_pass_manager_destroy(manager);
    CHECK(count_ops(f.func, ANVIL_OP_CALL) == 1 && verified(f.mod), "the call of the quiet body goes, the copier's stays");
    release(&f);

    /* volatile fill; fill: the volatile one stays (and a volatile write stops the scan of the fill before it).  volatile
     * fill 0x5A; load: the load stays. */
    f = fixture(ANVIL_ARCH_X86, anvil_type_i32, "volatile");
    anvil_mem_op_attrs_t attrs = {.is_volatile = true};
    anvil_value_t *slot = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i32(f.ctx), 4), "slot"), f.bytes, "bytes");
    anvil_build_mem_fill(f.ctx, slot, anvil_const_u8(f.ctx, 1), size_constant(&f, 16), &attrs);
    anvil_build_mem_fill(f.ctx, slot, anvil_const_u8(f.ctx, 2), size_constant(&f, 16), NULL);
    anvil_build_mem_fill(f.ctx, slot, anvil_const_u8(f.ctx, 0x5A), size_constant(&f, 16), &attrs);
    anvil_value_t *read = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_bitcast(f.ctx, slot, anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "w"), "read");
    anvil_build_ret(f.ctx, read);
    anvil_pass_dead_store(f.func);
    anvil_pass_load_elim(f.func);
    anvil_pass_store_load_prop(f.func);
    CHECK(count_ops(f.func, ANVIL_OP_MEM_FILL) == 3 && count_ops(f.func, ANVIL_OP_LOAD) == 1 && verified(f.mod),
          "volatile fills are neither removed nor forwarded");
    release(&f);
}

/* LICM: a call reading only its argument's memory leaves the loop past a volatile store to another object, not past a
 * fill of what it reads. */
static void licm_calls(void)
{
    for (int fill = 0; fill < 2; fill++) {
        fixture_t f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "hoist");
        anvil_type_t *peek_params[] = {f.bytes};
        anvil_func_t *peek = anvil_func_declare(f.mod, "peek", anvil_type_func(f.ctx, anvil_type_i32(f.ctx), peek_params, 1, false));
        anvil_func_set_effects(peek, ANVIL_EFFECT_READ_MEMORY);
        anvil_func_set_argument_memory_only(peek, true);
        anvil_block_t *entry = anvil_func_get_entry(f.func);
        anvil_block_t *loop = anvil_block_create(f.func, "loop"), *done = anvil_block_create(f.func, "done");
        anvil_value_t *buffer = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "buffer"), f.bytes, "b");
        anvil_value_t *local = anvil_build_alloca(f.ctx, anvil_type_i32(f.ctx), "local");
        anvil_build_mem_fill(f.ctx, buffer, anvil_const_u8(f.ctx, 0), size_constant(&f, 16), NULL);
        anvil_build_br(f.ctx, loop);
        anvil_set_insert_point(f.ctx, loop);
        anvil_value_t *index = anvil_build_phi(f.ctx, f.size, "index");
        anvil_value_t *argument[] = {buffer}, *value = NULL;
        anvil_build_call_checked(f.ctx, anvil_func_get_value(peek), argument, 1, "value", &value);
        anvil_memory_access_t volatile_access = {.is_volatile = true};
        anvil_build_store_ex(f.ctx, value, local, &volatile_access);
        if (fill)
            anvil_build_mem_fill(f.ctx, buffer, anvil_const_u8(f.ctx, 7), size_constant(&f, 16), NULL);
        anvil_value_t *next = anvil_build_add(f.ctx, index, size_constant(&f, 1), "next");
        anvil_phi_add_incoming(index, size_constant(&f, 0), entry);
        anvil_phi_add_incoming(index, next, loop);
        anvil_build_br_cond(f.ctx, anvil_build_cmp_ult(f.ctx, next, param(&f, 2), "more"), loop, done);
        anvil_set_insert_point(f.ctx, done);
        anvil_build_ret(f.ctx, value);
        anvil_pass_licm(f.func);
        size_t in_loop = 0;
        for (anvil_instr_t *instr = loop->first; instr; instr = instr->next)
            in_loop += instr->op == ANVIL_OP_CALL;
        CHECK(count_ops(f.func, ANVIL_OP_CALL) == 1 && in_loop == (fill ? 1u : 0u) && verified(f.mod),
              "the call leaves the loop only without the fill (%d)", fill);
        release(&f);
    }
}

/* The alias facts block operations rest on. */
static void alias_facts(void)
{
    fixture_t f = fixture(ANVIL_ARCH_ARM64, anvil_type_void, "facts");
    anvil_value_t *slot = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 32), "slot"), f.bytes, "bytes");
    anvil_value_t *spare = anvil_build_bitcast(f.ctx, anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 32), "spare"), f.bytes, "spare.bytes");
    anvil_value_t *at4[] = {anvil_const_i64(f.ctx, 4)}, *at20[] = {anvil_const_i64(f.ctx, 20)};
    anvil_value_t *fourth = anvil_build_gep(f.ctx, anvil_type_i8(f.ctx), slot, at4, 1, "fourth");
    anvil_value_t *twentieth = anvil_build_gep(f.ctx, anvil_type_i8(f.ctx), slot, at20, 1, "twentieth");
    anvil_build_mem_fill(f.ctx, slot, anvil_const_u8(f.ctx, 0), size_constant(&f, 16), NULL);
    anvil_instr_t *fill = f.func->entry->last;
    anvil_build_mem_copy(f.ctx, spare, slot, size_constant(&f, 16), NULL);
    anvil_instr_t *copy = f.func->entry->last;
    anvil_build_mem_copy(f.ctx, spare, slot, param(&f, 2), NULL);
    anvil_instr_t *variable = f.func->entry->last;
    anvil_build_ret_void(f.ctx);
    CHECK(anvil_memory_alias(slot, ANVIL_MEMORY_SIZE_UNKNOWN, slot, 4) != ANVIL_ALIAS_MUST, "an unknown size is never a must-alias");
    CHECK(anvil_memory_alias(slot, ANVIL_MEMORY_SIZE_UNKNOWN, twentieth, 4) != ANVIL_ALIAS_NO, "an unknown size reaches the object's end");
    CHECK(anvil_memory_covers(slot, 16, fourth, 8) && !anvil_memory_covers(slot, 8, fourth, 8) && !anvil_memory_covers(param(&f, 0), 16, slot, 4),
          "covers: one root, the inner range inside the outer");
    CHECK(anvil_memory_block_touches(fill, fourth, 4, true) && !anvil_memory_block_touches(fill, twentieth, 4, true) &&
          !anvil_memory_block_touches(fill, fourth, 4, false), "a fill writes its range only and reads nothing");
    CHECK(anvil_memory_block_touches(copy, fourth, 4, false) && !anvil_memory_block_touches(copy, twentieth, 4, false) &&
          !anvil_memory_block_touches(copy, fourth, 4, true), "a copy reads its source range and writes elsewhere");
    const anvil_value_t *pointer;
    size_t size;
    CHECK(anvil_memory_block_range(variable, ANVIL_MEM_OPERAND_SRC, &pointer, &size) && pointer == slot && size == ANVIL_MEMORY_SIZE_UNKNOWN &&
              anvil_memory_block_touches(variable, twentieth, 4, false) && !anvil_memory_block_touches(variable, twentieth, 4, true),
          "a variable size reaches the end of its object, and only its own object");
    release(&f);
}

/* A copy onto itself (doc/IR.md: a copy's ranges are the same or do not overlap) reads what the store before it wrote:
 * dead store elimination keeps the store, and a load after it sees the stored value; the lowering stays verifiable. */
static void copy_onto_itself(void)
{
    for (int lowered = 0; lowered < 2; lowered++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "itself");
        anvil_value_t *slot = anvil_build_alloca(f.ctx, anvil_type_i32(f.ctx), "slot");
        anvil_value_t *bytes = anvil_build_bitcast(f.ctx, slot, f.bytes, "bytes");
        anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 5), slot);
        anvil_build_mem_copy(f.ctx, bytes, bytes, size_constant(&f, 4), NULL);
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 0), param(&f, 2), NULL);
        anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), slot, "value"));
        CHECK(count_ops(f.func, ANVIL_OP_MEM_COPY) == 2 && verified(f.mod), "a copy onto itself is valid IR");
        anvil_pass_dead_store(f.func);
        CHECK(count_ops(f.func, ANVIL_OP_STORE) == 1, "the store a copy onto itself reads stays");
        anvil_pass_load_elim(f.func);
        anvil_pass_store_load_prop(f.func);
        const anvil_value_t *returned = f.func->entry->last->operands[0];
        CHECK((returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == ANVIL_OP_LOAD) ||
                  (returned->kind == ANVIL_VAL_CONST_INT && returned->data.u == 5),
              "the load sees the stored value");
        if (lowered)
            CHECK(lower(&f, NULL), "a copy onto itself lowers");
        release(&f);
    }
}

/* The destination half: a covering write at a parameter (which may fault) keeps a store under it, unless it writes
 * exactly the bytes already written. */
static void dse_covering_destination(void)
{
    enum { STORE_UNDER_FILL, FILL_TWICE, OFFSET_STORE_UNDER_FILL };
    for (int shape = STORE_UNDER_FILL; shape <= OFFSET_STORE_UNDER_FILL; shape++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "destination");
        anvil_value_t *at4[] = {anvil_const_i64(f.ctx, 4)};
        anvil_value_t *target = shape == OFFSET_STORE_UNDER_FILL ? anvil_build_gep(f.ctx, anvil_type_i8(f.ctx), param(&f, 0), at4, 1, "inner") : param(&f, 0);
        if (shape == FILL_TWICE)
            anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 1), size_constant(&f, 16), NULL);
        else
            anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 1), target);
        anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 2), size_constant(&f, 16), NULL);
        anvil_build_ret_void(f.ctx);
        anvil_pass_dead_store(f.func);
        size_t stores = count_ops(f.func, ANVIL_OP_STORE), fills = count_ops(f.func, ANVIL_OP_MEM_FILL);
        CHECK(shape == FILL_TWICE ? fills == 1 : stores == 1 && fills == 1, "a covering write that may fault kills only the same bytes (%d)", shape);
        CHECK(verified(f.mod), "dead store elimination leaves verifiable IR");
        release(&f);
    }
}

/* Every allocation of the lowering failing in turn: verifiable IR each time, then success. */
static void allocation_failures(void)
{
    for (int routines = 0; routines < 2; routines++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 2000 && !completed; allowance++) {
            fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "failing");
            if (routines)
                anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_MOVE, "move_routine");
            anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
            anvil_build_mem_fill(f.ctx, param(&f, 1), anvil_const_u8(f.ctx, 3), size_constant(&f, 40), NULL);
            anvil_value_t *order = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 24), NULL, "order");
            anvil_value_t *rest = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL, "rest");
            anvil_build_ret(f.ctx, anvil_build_add(f.ctx, order, rest, "sum"));
            anvil_test_fail_alloc_after(f.ctx, allowance);
            anvil_error_t status = anvil_lower_mem_ops(f.mod);
            anvil_test_disable_alloc_fail(f.ctx);
            bool valid = verified(f.mod);
            completed = status == ANVIL_OK;
            CHECK(valid, "allowance %zu leaves verifiable IR", allowance);
            CHECK(completed || status == ANVIL_ERR_NOMEM, "allowance %zu fails for memory alone", allowance);
            CHECK(!completed || count_mem_ops(f.func) == 0, "success lowers everything");
            release(&f);
            if (!valid)
                return;
        }
        CHECK(completed, "the lowering completes with enough memory (routines %d)", routines);
    }
}

/* Code generation on every target and optimization level, inline and with routines. */
static void every_target(void)
{
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        for (int routines = 0; routines < 2; routines++) {
            for (int level = 0; level < 2; level++) {
                fixture_t f = fixture((anvil_arch_t)arch, anvil_type_i32, "every");
                anvil_ctx_set_opt_level(f.ctx, level ? ANVIL_OPT_AGGRESSIVE : ANVIL_OPT_NONE);
                if (routines)
                    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COPY, "copy_routine");
                anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
                anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 6), NULL);
                anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
                anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0x40), size_constant(&f, 100), NULL);
                anvil_value_t *order = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 9), NULL, "order");
                anvil_value_t *rest = anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL, "rest");
                anvil_build_ret(f.ctx, anvil_build_or(f.ctx, order, rest, "any"));
                char *assembly = NULL;
                size_t length = 0;
                anvil_error_t status = anvil_module_codegen(f.mod, &assembly, &length);
                CHECK(status == ANVIL_OK && assembly, "code generation for arch %d (routines %d, level %d): %s", arch, routines, level,
                      anvil_ctx_get_error(f.ctx));
                /* HLASM spells external names its own way (lowering_shapes checks it calls none). */
                bool hlasm = arch >= ANVIL_ARCH_S370 && arch <= ANVIL_ARCH_ZARCH;
                CHECK(!assembly || hlasm || (strstr(assembly, "copy_routine") != NULL) == (routines != 0),
                      "the routine is called exactly when registered (arch %d)", arch);
                free(assembly);
                release(&f);
            }
        }
    }
}

int main(void)
{
    builder_rules();
    routine_api();
    passes_see_writes();
    passes_use_ranges();
    lowering_shapes();
    defined_routine();
    lowering_locations();
    dse_trapping_cover();
    dse_covering_destination();
    copy_onto_itself();
    volatile_ignores_hook();
    passes_respect_blocks();
    licm_calls();
    alias_facts();
    allocation_failures();
    every_target();
    if (failures) {
        fprintf(stderr, "mem_ops_regression: %d failures\n", failures);
        return 1;
    }
    printf("mem_ops_regression: passed\n");
    return 0;
}
