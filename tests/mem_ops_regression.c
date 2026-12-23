/* Block memory operations (ANVIL_OP_MEM_COPY, _MOVE, _FILL, _COMPARE):
 * the builders' and the verifier's rules, the dump, the routine API, the
 * passes that must see their reads and writes, their lowering (straight,
 * loops, routine calls) with allocation failures, and code generation on
 * every target.  tests/run_mem_runtime.sh runs the generated code. */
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
    allocation_failures();
    every_target();
    if (failures) {
        fprintf(stderr, "mem_ops_regression: %d failures\n", failures);
        return 1;
    }
    printf("mem_ops_regression: passed\n");
    return 0;
}
