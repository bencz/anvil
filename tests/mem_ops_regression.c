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
static fixture_t fixture_abi(anvil_arch_t arch, anvil_abi_t abi, anvil_type_t *(*ret)(anvil_ctx_t *), const char *name)
{
    fixture_t f = {.ctx = anvil_ctx_create_for_target(arch, NULL)};
    if (abi != ANVIL_ABI_DEFAULT)
        CHECK(anvil_ctx_set_abi(f.ctx, abi) == ANVIL_OK, "the ABI %d on arch %d", (int)abi, (int)arch);
    f.mod = anvil_module_create(f.ctx, "mem");
    f.bytes = anvil_type_ptr(f.ctx, anvil_type_i8(f.ctx));
    f.size = anvil_ctx_get_arch_info(f.ctx)->ptr_size == 8 ? anvil_type_u64(f.ctx) : anvil_type_u32(f.ctx);
    anvil_type_t *params[] = {f.bytes, f.bytes, f.size};
    f.func = anvil_func_create(f.mod, name, anvil_type_func(f.ctx, ret(f.ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(f.ctx, anvil_func_get_entry(f.func));
    return f;
}

static fixture_t fixture(anvil_arch_t arch, anvil_type_t *(*ret)(anvil_ctx_t *), const char *name)
{
    return fixture_abi(arch, ANVIL_ABI_DEFAULT, ret, name);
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

    /* The SystemZ HLASM forms perform every operation inline, routine or not; the Linux s390x form calls the routines
     * registered as the other GNU targets do. */
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        size_t calls;
    } systemz_forms[] = {
        {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, 0}, {ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, 0}, {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, 0},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, 0}, {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, 2},
    };
    for (size_t form = 0; form < sizeof(systemz_forms) / sizeof(systemz_forms[0]); form++) {
        f = fixture_abi(systemz_forms[form].arch, systemz_forms[form].abi, anvil_type_i32, "inline");
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_FILL, "fill_routine");
        anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_COMPARE, "compare_routine");
        anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0), size_constant(&f, 4000), NULL);
        anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL, "order"));
        CHECK(lower(&f, NULL) && count_ops(f.func, ANVIL_OP_CALL) == systemz_forms[form].calls, "%zu routine calls on arch %d abi %d",
              systemz_forms[form].calls, (int)systemz_forms[form].arch, (int)systemz_forms[form].abi);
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

    /* SLP: p[i] = q[i] + q[i] for 4 lanes, a fill of q[2..4) before q[2]: no vector load reads q[2] before the fill (one after
     * it reads q[0] and q[1], which the fill leaves alone, as the scalar loads did). */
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
        bool filled = false, read_before_fill = false;
        for (anvil_instr_t *instr = f.func->entry->first; instr; instr = instr->next) {
            filled |= instr->op == ANVIL_OP_MEM_FILL;
            bool vector_load = instr->op == ANVIL_OP_LOAD && instr->result->type->kind == ANVIL_TYPE_VECTOR;
            vector_loads += vector_load;
            read_before_fill |= vector_load && fill && !filled;
        }
        CHECK(vector_loads == 1 && !read_before_fill && verified(f.mod), "the SLP vectorizer packs the loads after the fill between (%d)", fill);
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

/* SROA, mem2reg and the cleanups; whether SROA changed the function. */
static bool split(fixture_t *f)
{
    bool changed = anvil_pass_sroa(f->func) == ANVIL_PASS_RUN_CHANGED;
    anvil_pass_mem2reg(f->func);
    anvil_pass_const_fold(f->func);
    anvil_pass_copy_prop(f->func);
    anvil_pass_dce(f->func);
    return changed;
}

static const anvil_value_t *returned_value(const fixture_t *f)
{
    for (const anvil_block_t *block = f->func->blocks; block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET && block->last->num_operands)
            return block->last->operands[0];
    return NULL;
}

static anvil_value_t *byte_at(fixture_t *f, anvil_value_t *pointer, int64_t offset, const char *name)
{
    anvil_value_t *bytes = anvil_build_bitcast(f->ctx, pointer, f->bytes, name);
    anvil_value_t *index[] = {anvil_const_i64(f->ctx, offset)};
    return offset ? anvil_build_gep(f->ctx, anvil_type_i8(f->ctx), bytes, index, 1, name) : bytes;
}

/* Small constant copies and fills of a local split into its slices on every target: the local and the operations go,
 * the fields flow as values. */
static void sroa_splits_blocks(anvil_arch_t arch)
{
    /* struct {i32 a; f64 b} t = *p0; return t.a: a load of p0's first word. */
    fixture_t f = fixture(arch, anvil_type_i32, "copy_in");
    anvil_type_t *pair_fields[] = {anvil_type_i32(f.ctx), anvil_type_f64(f.ctx)};
    anvil_type_t *pair = anvil_type_struct(f.ctx, "pair", pair_fields, 2);
    anvil_value_t *t = anvil_build_alloca(f.ctx, pair, "t");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "t.bytes"), param(&f, 0), size_constant(&f, pair->size), NULL);
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_struct_gep(f.ctx, pair, t, 0, "a.at"), "a"));
    CHECK(split(&f), "a copy into a struct splits (arch %d)", arch);
    const anvil_value_t *value = returned_value(&f);
    CHECK(count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && value && value->kind == ANVIL_VAL_INSTR &&
              value->data.instr->op == ANVIL_OP_LOAD && verified(f.mod),
          "the field is a load of the source (arch %d)", arch);
    release(&f);

    /* struct {i64; i32; i16; i8} t = *p0; *p1 = t: loads of p0 stored to p1, padding included. */
    f = fixture(arch, anvil_type_i32, "through");
    anvil_type_t *mixed_fields[] = {anvil_type_i64(f.ctx), anvil_type_i32(f.ctx), anvil_type_i16(f.ctx), anvil_type_i8(f.ctx)};
    anvil_type_t *mixed = anvil_type_struct(f.ctx, "mixed", mixed_fields, 4);
    t = anvil_build_alloca(f.ctx, mixed, "t");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "in"), param(&f, 0), size_constant(&f, mixed->size), NULL);
    anvil_build_mem_move(f.ctx, param(&f, 1), byte_at(&f, t, 0, "out"), size_constant(&f, mixed->size), NULL);
    anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
    CHECK(split(&f), "a copy through a struct splits (arch %d)", arch);
    size_t loads = count_ops(f.func, ANVIL_OP_LOAD), stores = count_ops(f.func, ANVIL_OP_STORE);
    CHECK(count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && loads && loads == stores && verified(f.mod),
          "the copy through is loads and stores (arch %d: %zu, %zu)", arch, loads, stores);
    release(&f);

    /* i32 t[4]; fill t with 0x5A; return t[2]: the constant. */
    f = fixture(arch, anvil_type_i32, "fill");
    anvil_type_t *words = anvil_type_array(f.ctx, anvil_type_i32(f.ctx), 4);
    t = anvil_build_alloca(f.ctx, words, "t");
    anvil_build_mem_fill(f.ctx, byte_at(&f, t, 0, "t.bytes"), anvil_const_u8(f.ctx, 0x5A), size_constant(&f, 16), NULL);
    anvil_value_t *two[] = {anvil_const_i64(f.ctx, 0), anvil_const_i64(f.ctx, 2)};
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_gep(f.ctx, words, t, two, 2, "t2"), "word"));
    CHECK(split(&f), "a fill splits (arch %d)", arch);
    value = returned_value(&f);
    CHECK(count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && value && value->kind == ANVIL_VAL_CONST_INT && (anvil_const_int_bits(value) & 0xFFFFFFFFu) == 0x5A5A5A5Au &&
              verified(f.mod),
          "the filled word is 0x5A5A5A5A (arch %d)", arch);
    release(&f);

    /* struct {ptr; f32; i16} t; fill t with a run-time byte; return (i32)t.c: the byte replicated by a multiplication. */
    f = fixture(arch, anvil_type_i32, "fill_variable");
    anvil_type_t *kinds_fields[] = {f.bytes, anvil_type_f32(f.ctx), anvil_type_i16(f.ctx)};
    anvil_type_t *kinds = anvil_type_struct(f.ctx, "kinds", kinds_fields, 3);
    t = anvil_build_alloca(f.ctx, kinds, "t");
    anvil_value_t *byte = anvil_build_trunc(f.ctx, param(&f, 2), anvil_type_u8(f.ctx), "byte");
    anvil_build_mem_fill(f.ctx, byte_at(&f, t, 0, "t.bytes"), byte, size_constant(&f, kinds->size), NULL);
    anvil_value_t *c = anvil_build_load(f.ctx, anvil_type_i16(f.ctx), anvil_build_struct_gep(f.ctx, kinds, t, 2, "c.at"), "c");
    anvil_value_t *b = anvil_build_load(f.ctx, anvil_type_f32(f.ctx), anvil_build_struct_gep(f.ctx, kinds, t, 1, "b.at"), "b");
    anvil_value_t *a = anvil_build_load(f.ctx, f.bytes, anvil_build_struct_gep(f.ctx, kinds, t, 0, "a.at"), "a");
    anvil_build_store(f.ctx, b, anvil_build_bitcast(f.ctx, param(&f, 1), anvil_type_ptr(f.ctx, anvil_type_f32(f.ctx)), "b.out"));
    anvil_build_store(f.ctx, a, anvil_build_bitcast(f.ctx, param(&f, 0), anvil_type_ptr(f.ctx, f.bytes), "a.out"));
    anvil_build_ret(f.ctx, anvil_build_sext(f.ctx, c, anvil_type_i32(f.ctx), "c.wide"));
    CHECK(split(&f), "a fill of a run-time byte splits (arch %d)", arch);
    CHECK(count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && count_ops(f.func, ANVIL_OP_MUL) >= 1 && verified(f.mod),
          "the byte is replicated into pointer, floating and integer fields (arch %d)", arch);
    release(&f);

    /* i32 t[4]; copy the global table (16 bytes) into t and t to it at 4: loads and stores of the global's address. */
    f = fixture(arch, anvil_type_i32, "global");
    anvil_value_t *table = anvil_module_add_global(f.mod, "table", anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 20), ANVIL_LINK_EXTERNAL);
    t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i32(f.ctx), 4), "t");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "t.bytes"), table, size_constant(&f, 16), NULL);
    anvil_value_t *index4[] = {anvil_const_i64(f.ctx, 0), anvil_const_i64(f.ctx, 4)};
    anvil_value_t *later = anvil_build_gep(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 20), table, index4, 2, "later");
    anvil_build_mem_copy(f.ctx, later, byte_at(&f, t, 0, "t.out"), size_constant(&f, 16), NULL);
    anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && verified(f.mod), "a copy from and to a global splits (arch %d)",
          arch);
    char *assembly = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(f.mod, &assembly, &length) == ANVIL_OK, "the split copies compile (arch %d)", arch);
    free(assembly);
    release(&f);

    /* i32 x; copy 4 bytes of p0 into x; return x: a scalar the copy touches is promoted. */
    f = fixture(arch, anvil_type_i32, "scalar");
    t = anvil_build_alloca(f.ctx, anvil_type_i32(f.ctx), "x");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "x.bytes"), param(&f, 0), size_constant(&f, 4), NULL);
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), t, "x.value"));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && verified(f.mod),
          "a scalar a copy fills is promoted (arch %d)", arch);
    release(&f);

    /* t.a = 9; copy or move t onto itself (through two addresses for the move); return t.a: 9. */
    for (int move = 0; move < 2; move++) {
        f = fixture(arch, anvil_type_i32, "itself");
        pair_fields[0] = anvil_type_i32(f.ctx);
        pair_fields[1] = anvil_type_f64(f.ctx);
        pair = anvil_type_struct(f.ctx, "pair", pair_fields, 2);
        t = anvil_build_alloca(f.ctx, pair, "t");
        anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 9), anvil_build_struct_gep(f.ctx, pair, t, 0, "a.at"));
        anvil_value_t *whole = byte_at(&f, t, 0, "t.bytes");
        if (move)
            anvil_build_mem_move(f.ctx, byte_at(&f, t, 0, "t.again"), whole, size_constant(&f, pair->size), NULL);
        else
            anvil_build_mem_copy(f.ctx, whole, whole, size_constant(&f, pair->size), NULL);
        anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_struct_gep(f.ctx, pair, t, 0, "a.again"), "a"));
        CHECK(split(&f), "a %s onto itself splits (arch %d)", move ? "move" : "copy", arch);
        value = returned_value(&f);
        CHECK(count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && value && value->kind == ANVIL_VAL_CONST_INT &&
                  anvil_const_int_bits(value) == 9 && verified(f.mod),
              "a %s onto itself goes (arch %d)", move ? "move" : "copy", arch);
        release(&f);
    }

    /* struct {i32 a; i32 b} t = *p0; return t.b: a load of p0 plus 4, on either byte order. */
    f = fixture(arch, anvil_type_i32, "offset");
    anvil_type_t *ab_fields[] = {anvil_type_i32(f.ctx), anvil_type_i32(f.ctx)};
    anvil_type_t *ab = anvil_type_struct(f.ctx, "ab", ab_fields, 2);
    t = anvil_build_alloca(f.ctx, ab, "t");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "t.bytes"), param(&f, 0), size_constant(&f, 8), NULL);
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_struct_gep(f.ctx, ab, t, 1, "b.at"), "b"));
    CHECK(split(&f), "a copy into a pair splits (arch %d)", arch);
    value = returned_value(&f);
    const anvil_value_t *root = NULL;
    int64_t at = -1;
    CHECK(value && value->kind == ANVIL_VAL_INSTR && value->data.instr->op == ANVIL_OP_LOAD &&
              anvil_memory_offset(value->data.instr->operands[0], &root, &at) && root == param(&f, 0) && at == 4 && verified(f.mod),
          "the second field is the load at the source's offset 4 (arch %d)", arch);
    release(&f);

    /* Two locals, a and b, created in either order: b.x = 5; b.y = 6; a = b; return a.y: 6. */
    for (int order = 0; order < 2; order++) {
        f = fixture(arch, anvil_type_i32, "locals");
        anvil_type_t *xy_fields[] = {anvil_type_i32(f.ctx), anvil_type_i32(f.ctx)};
        anvil_type_t *xy = anvil_type_struct(f.ctx, "xy", xy_fields, 2);
        anvil_value_t *first = anvil_build_alloca(f.ctx, xy, "first"), *second = anvil_build_alloca(f.ctx, xy, "second");
        anvil_value_t *a = order ? second : first, *b = order ? first : second;
        anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 5), anvil_build_struct_gep(f.ctx, xy, b, 0, "b.x"));
        anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 6), anvil_build_struct_gep(f.ctx, xy, b, 1, "b.y"));
        anvil_build_mem_copy(f.ctx, byte_at(&f, a, 0, "a.bytes"), byte_at(&f, b, 0, "b.bytes"), size_constant(&f, 8), NULL);
        anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_struct_gep(f.ctx, xy, a, 1, "a.y"), "y"));
        bool changed = split(&f);
        changed |= split(&f);
        value = returned_value(&f);
        CHECK(changed && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && value && value->kind == ANVIL_VAL_CONST_INT && anvil_const_int_bits(value) == 6 &&
                  verified(f.mod),
              "a copy between two locals splits both (order %d, arch %d)", order, arch);
        release(&f);
    }

    /* i8 t[16]: t[0] = 5 as an i8, v = t[0] read as a u8 (a load the slice's conversion replaces); fill t[4..8) with v and
     * read it; t[8..] holds p0 stored as an integer (a converted store) and q = it read as a pointer; copy 4 bytes of q
     * into t[4..8) and read them: the fill's byte is a load another rewrite replaces, the copy's pointer a value a
     * converted store wrote. */
    f = fixture(arch, anvil_type_i32, "rewritten");
    anvil_type_t *uptr = f.size;
    t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "t");
    anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 5), byte_at(&f, t, 0, "t0"));
    anvil_value_t *v = anvil_build_load(f.ctx, anvil_type_u8(f.ctx), anvil_build_bitcast(f.ctx, byte_at(&f, t, 0, "t0.again"),
                                                                                          anvil_type_ptr(f.ctx, anvil_type_u8(f.ctx)), "t0.u8"), "v");
    anvil_build_mem_fill(f.ctx, byte_at(&f, t, 4, "t4"), v, size_constant(&f, 4), NULL);
    anvil_value_t *slot = anvil_build_bitcast(f.ctx, byte_at(&f, t, 8, "t8"), anvil_type_ptr(f.ctx, uptr), "t8.int");
    anvil_build_store(f.ctx, anvil_build_ptrtoint(f.ctx, param(&f, 0), uptr, "p0.int"), slot);
    anvil_value_t *q = anvil_build_load(f.ctx, f.bytes, anvil_build_bitcast(f.ctx, byte_at(&f, t, 8, "t8.again"), anvil_type_ptr(f.ctx, f.bytes), "t8.ptr"), "q");
    anvil_value_t *filled = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_bitcast(f.ctx, byte_at(&f, t, 4, "t4.again"),
                                                                                                anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "t4.i32"), "filled");
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 4, "t4.copy"), q, size_constant(&f, 4), NULL);
    anvil_value_t *copied = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), anvil_build_bitcast(f.ctx, byte_at(&f, t, 4, "t4.last"),
                                                                                                anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "t4.i32.last"), "copied");
    anvil_build_ret(f.ctx, anvil_build_xor(f.ctx, filled, copied, "both"));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && verified(f.mod),
          "operations reading rewritten loads split (arch %d)", arch);
    const anvil_value_t *both = returned_value(&f);
    const anvil_instr_t *xor_instr = both && both->kind == ANVIL_VAL_INSTR ? both->data.instr : NULL;
    bool constant_fill = false, load_of_p0 = false;
    for (size_t side = 0; xor_instr && xor_instr->op == ANVIL_OP_XOR && side < 2; side++) {
        const anvil_value_t *operand = xor_instr->operands[side];
        constant_fill |= operand->kind == ANVIL_VAL_CONST_INT && (anvil_const_int_bits(operand) & 0xFFFFFFFFu) == 0x05050505u;
        /* The pointer read back is inttoptr(ptrtoint p0). */
        const anvil_instr_t *cast = NULL;
        if (operand->kind == ANVIL_VAL_INSTR && operand->data.instr->op == ANVIL_OP_LOAD && anvil_memory_offset(operand->data.instr->operands[0], &root, &at) &&
            at == 0 && root->kind == ANVIL_VAL_INSTR)
            cast = root->data.instr;
        load_of_p0 |= cast && cast->op == ANVIL_OP_INTTOPTR && cast->operands[0]->kind == ANVIL_VAL_INSTR &&
                      cast->operands[0]->data.instr->op == ANVIL_OP_PTRTOINT && cast->operands[0]->data.instr->operands[0] == param(&f, 0);
    }
    CHECK(constant_fill && load_of_p0, "the fill stores the loaded byte and the copy reads the loaded pointer (arch %d)", arch);
    release(&f);

    /* i8 t[2]; fill t with a run-time u8 byte; return t[1]: one-byte slices take the byte as it is. */
    f = fixture(arch, anvil_type_i32, "byte");
    t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 2), "t");
    anvil_build_mem_fill(f.ctx, byte_at(&f, t, 0, "t.bytes"), anvil_build_trunc(f.ctx, param(&f, 2), anvil_type_u8(f.ctx), "fill.byte"), size_constant(&f, 2), NULL);
    anvil_build_ret(f.ctx, anvil_build_sext(f.ctx, anvil_build_load(f.ctx, anvil_type_i8(f.ctx), byte_at(&f, t, 1, "t1"), "second"), anvil_type_i32(f.ctx), "wide"));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && count_ops(f.func, ANVIL_OP_MUL) == 0 && verified(f.mod),
          "a run-time fill of single bytes splits (arch %d)", arch);
    release(&f);

    /* u8 t[16]; fill t with 1; copy 8 bytes of p0 into t[4..12); copy t to p1: slices cut at 4 and 12, four stores. */
    f = fixture(arch, anvil_type_i32, "bounds");
    t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "t");
    anvil_build_mem_fill(f.ctx, byte_at(&f, t, 0, "t.bytes"), anvil_const_u8(f.ctx, 1), size_constant(&f, 16), NULL);
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 4, "t4"), param(&f, 0), size_constant(&f, 8), NULL);
    anvil_build_mem_copy(f.ctx, param(&f, 1), byte_at(&f, t, 0, "t.out"), size_constant(&f, 16), NULL);
    anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && count_ops(f.func, ANVIL_OP_STORE) == 4 && verified(f.mod),
          "slices are cut at both operations' bounds (arch %d)", arch);
    release(&f);

    /* i8 t[16]; t[0] = 7; copy t to p0: the uninitialized bytes are not stored. */
    f = fixture(arch, anvil_type_i32, "uninitialized");
    t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 16), "t");
    anvil_build_store(f.ctx, anvil_const_i8(f.ctx, 7), byte_at(&f, t, 0, "first"));
    anvil_build_mem_copy(f.ctx, param(&f, 0), byte_at(&f, t, 0, "t.bytes"), size_constant(&f, 16), NULL);
    anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && count_ops(f.func, ANVIL_OP_STORE) == 1 &&
              verified(f.mod),
          "a copy out stores the written byte alone (arch %d)", arch);
    release(&f);

    /* struct {i32 a; i32 b} t; t.a = 1; copy 4 bytes of p0 into t.b's bytes; return the 8 bytes as an i64: a wide load over
     * the field's slice and the copy's. */
    f = fixture(arch, anvil_type_i64, "wide");
    anvil_type_t *halves_fields[] = {anvil_type_i32(f.ctx), anvil_type_i32(f.ctx)};
    anvil_type_t *halves = anvil_type_struct(f.ctx, "halves", halves_fields, 2);
    t = anvil_build_alloca(f.ctx, halves, "t");
    anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 1), anvil_build_struct_gep(f.ctx, halves, t, 0, "a.at"));
    anvil_build_mem_copy(f.ctx, byte_at(&f, t, 4, "b.bytes"), param(&f, 0), size_constant(&f, 4), NULL);
    anvil_build_ret(f.ctx, anvil_build_load(f.ctx, anvil_type_i64(f.ctx), anvil_build_bitcast(f.ctx, t, anvil_type_ptr(f.ctx, anvil_type_i64(f.ctx)), "all"),
                                            "all.value"));
    CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && count_mem_ops(f.func) == 0 && count_ops(f.func, ANVIL_OP_LOAD) == 1 &&
              count_ops(f.func, ANVIL_OP_OR) == 1 && verified(f.mod),
          "a wide load reads the copied bytes (arch %d)", arch);
    release(&f);

    /* i8 t[N]; copy p0 into t; copy t to p1: N of 8 words splits, a larger one stays
     * (ANVIL_OPT_MEM_STRAIGHT_ACCESSES slices of anvil_opt_mem_scalar_bytes, src/opt/opt_utils.h). */
    for (int larger = 0; larger < 2; larger++) {
        f = fixture(arch, anvil_type_i32, "limit");
        size_t word = anvil_ctx_get_arch_info(f.ctx)->word_size >= 8 ? 8 : 4;
        size_t bytes = 8 * word + (larger ? word : 0);
        t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), bytes), "t");
        anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "in"), param(&f, 0), size_constant(&f, bytes), NULL);
        anvil_build_mem_copy(f.ctx, param(&f, 1), byte_at(&f, t, 0, "out"), size_constant(&f, bytes), NULL);
        anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
        CHECK(split(&f) == !larger && count_mem_ops(f.func) == (larger ? 2 : 0) && verified(f.mod), "a copy of %zu bytes %s (arch %d)", bytes,
              larger ? "stays" : "splits", arch);
        release(&f);
    }
}

/* What keeps a local in memory: a compare, a volatile or variable-sized operation, a copy between two places of it, a slice
 * an operation's range cuts, a boolean slice. */
static void sroa_keeps_blocks(void)
{
    enum { COMPARE, VOLATILE, VARIABLE, INSIDE, CUT, BOOLEAN, SHAPES };
    for (int shape = COMPARE; shape < SHAPES; shape++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_i32, "keeps");
        anvil_value_t *t = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i32(f.ctx), 4), "t");
        anvil_value_t *bytes = byte_at(&f, t, 0, "t.bytes");
        anvil_value_t *first = anvil_build_bitcast(f.ctx, t, anvil_type_ptr(f.ctx, anvil_type_i32(f.ctx)), "first.at");
        anvil_value_t *result = anvil_build_load(f.ctx, anvil_type_i32(f.ctx), first, "first");
        anvil_mem_op_attrs_t observable = {.is_volatile = true};
        if (shape == COMPARE)
            result = anvil_build_mem_compare(f.ctx, bytes, param(&f, 0), size_constant(&f, 16), NULL, "order");
        else if (shape == VOLATILE)
            anvil_build_mem_copy(f.ctx, bytes, param(&f, 0), size_constant(&f, 16), &observable);
        else if (shape == VARIABLE)
            anvil_build_mem_copy(f.ctx, bytes, param(&f, 0), param(&f, 2), NULL);
        else if (shape == INSIDE)
            anvil_build_mem_move(f.ctx, bytes, byte_at(&f, t, 4, "later"), size_constant(&f, 12), NULL);
        else if (shape == CUT)
            anvil_build_mem_copy(f.ctx, byte_at(&f, t, 2, "middle"), param(&f, 0), size_constant(&f, 4), NULL);
        else
            anvil_build_store(f.ctx, anvil_const_i1(f.ctx, true), anvil_build_bitcast(f.ctx, byte_at(&f, t, 4, "flag"), anvil_type_ptr(f.ctx, anvil_type_i1(f.ctx)), "flag.at"));
        if (shape == BOOLEAN)
            anvil_build_mem_fill(f.ctx, byte_at(&f, t, 4, "flags"), anvil_const_u8(f.ctx, 0), size_constant(&f, 4), NULL);
        anvil_build_ret(f.ctx, result);
        CHECK(!split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 1 && count_mem_ops(f.func) == 1 && verified(f.mod), "shape %d keeps the local", shape);
        release(&f);
    }

    /* i32 x = 3; a compare, a volatile copy or a copy of a run-time size of x: SROA keeps it, and so does mem2reg. */
    for (int shape = COMPARE; shape <= VARIABLE; shape++) {
        fixture_t f = fixture(ANVIL_ARCH_ARM64, anvil_type_i32, "keeps_scalar");
        anvil_value_t *x = anvil_build_alloca(f.ctx, anvil_type_i32(f.ctx), "x");
        anvil_build_store(f.ctx, anvil_const_i32(f.ctx, 3), x);
        anvil_value_t *bytes = byte_at(&f, x, 0, "x.bytes");
        anvil_value_t *result = anvil_const_i32(f.ctx, 0);
        anvil_mem_op_attrs_t observable = {.is_volatile = true};
        if (shape == COMPARE)
            result = anvil_build_mem_compare(f.ctx, bytes, param(&f, 0), size_constant(&f, 4), NULL, "order");
        else
            anvil_build_mem_copy(f.ctx, param(&f, 0), bytes, shape == VARIABLE ? param(&f, 2) : size_constant(&f, 4), shape == VOLATILE ? &observable : NULL);
        anvil_build_ret(f.ctx, result);
        CHECK(!split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 1 && count_ops(f.func, ANVIL_OP_STORE) == 1 && count_mem_ops(f.func) == 1 && verified(f.mod),
              "shape %d keeps the scalar in memory", shape);
        release(&f);
    }
}

/* On an i386 without SSE2 (x87 loads quiet a signalling NaN) a copy moves a floating field's bytes as an integer; with
 * SSE2 the field stays floating. */
static void sroa_block_float_bits(void)
{
    for (int exact = 0; exact < 2; exact++) {
        fixture_t f = fixture(ANVIL_ARCH_X86, anvil_type_i32, "bits");
        CHECK(anvil_ctx_set_cpu(f.ctx, exact ? ANVIL_CPU_X86_PENTIUM4 : ANVIL_CPU_X86_I486) == ANVIL_OK, "the CPU is set");
        anvil_type_t *fields[] = {anvil_type_f64(f.ctx)};
        anvil_type_t *real = anvil_type_struct(f.ctx, "real", fields, 1);
        anvil_value_t *t = anvil_build_alloca(f.ctx, real, "t");
        anvil_build_store(f.ctx, anvil_const_f64(f.ctx, 1.5), anvil_build_struct_gep(f.ctx, real, t, 0, "d.at"));
        anvil_build_mem_copy(f.ctx, param(&f, 0), byte_at(&f, t, 0, "t.bytes"), size_constant(&f, 8), NULL);
        anvil_build_ret(f.ctx, anvil_const_i32(f.ctx, 0));
        CHECK(split(&f) && count_ops(f.func, ANVIL_OP_ALLOCA) == 0 && verified(f.mod), "the floating field splits (exact %d)", exact);
        anvil_type_t *stored = NULL;
        for (const anvil_instr_t *instr = f.func->entry->first; instr; instr = instr->next)
            if (instr->op == ANVIL_OP_STORE)
                stored = instr->operands[0]->type;
        CHECK(stored && anvil_type_is_floating(stored) == (exact != 0), "the copy stores %s (exact %d)", exact ? "a double" : "the bits", exact);
        release(&f);
    }
}

/* Every allocation of SROA failing in turn over a copy in, a copy out and a run-time fill, and over copies making more
 * slices than the function has instructions (the slice list grows): verifiable IR each time. */
static void sroa_block_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 2000 && !completed; allowance++) {
        fixture_t f = fixture(ANVIL_ARCH_PPC32, anvil_type_i32, "failing");
        anvil_type_t *fields[] = {anvil_type_i8(f.ctx), anvil_type_f64(f.ctx), anvil_type_i16(f.ctx)};
        anvil_type_t *record = anvil_type_struct(f.ctx, "record", fields, 3);
        enum { PIECES = 6, PIECE = 32 };
        anvil_value_t *w = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), PIECES * PIECE), "w");
        for (int piece = 0; piece < PIECES; piece++)
            anvil_build_mem_copy(f.ctx, byte_at(&f, w, piece * PIECE, "piece"), param(&f, 1), size_constant(&f, PIECE), NULL);
        anvil_value_t *t = anvil_build_alloca(f.ctx, record, "t");
        anvil_value_t *u = anvil_build_alloca(f.ctx, anvil_type_array(f.ctx, anvil_type_i8(f.ctx), 24), "u");
        anvil_build_mem_copy(f.ctx, byte_at(&f, t, 0, "in"), param(&f, 0), size_constant(&f, record->size), NULL);
        anvil_value_t *loaded = anvil_build_load(f.ctx, anvil_type_i16(f.ctx), anvil_build_struct_gep(f.ctx, record, t, 2, "c.at"), "c");
        anvil_build_mem_copy(f.ctx, param(&f, 1), byte_at(&f, t, 0, "out"), size_constant(&f, record->size), NULL);
        anvil_build_mem_fill(f.ctx, byte_at(&f, u, 0, "u.bytes"), anvil_build_trunc(f.ctx, param(&f, 2), anvil_type_u8(f.ctx), "byte"), size_constant(&f, 24), NULL);
        anvil_build_mem_copy(f.ctx, param(&f, 0), byte_at(&f, u, 0, "u.out"), size_constant(&f, 24), NULL);
        anvil_build_ret(f.ctx, anvil_build_sext(f.ctx, loaded, anvil_type_i32(f.ctx), "wide"));
        size_t instructions = 0;
        for (anvil_op_t op = 0; op < ANVIL_OP_COUNT; op++)
            instructions += count_ops(f.func, op);
        anvil_test_fail_alloc_after(f.ctx, allowance);
        anvil_pass_result_t status = anvil_pass_sroa(f.func);
        anvil_test_disable_alloc_fail(f.ctx);
        bool valid = verified(f.mod);
        completed = status == ANVIL_PASS_RUN_CHANGED && count_mem_ops(f.func) == 0;
        CHECK(!completed || count_ops(f.func, ANVIL_OP_ALLOCA) > instructions, "the copies make more slices than there were instructions");
        CHECK(valid, "allowance %zu leaves verifiable IR", allowance);
        CHECK(completed || status == ANVIL_PASS_RUN_ERROR || status == ANVIL_PASS_RUN_CHANGED, "allowance %zu fails for memory alone", allowance);
        release(&f);
        if (!valid)
            return;
    }
    CHECK(completed, "SROA splits the operations with enough memory");
}

/* A store through one base and index value covers the fill under it at the same element (anvil_memory_covers), never
 * one at the next element or at another index value. */
static void dse_indexed_cover(void)
{
    enum { SAME_ELEMENT, NEXT_ELEMENT, OTHER_INDEX };
    for (int shape = SAME_ELEMENT; shape <= OTHER_INDEX; shape++) {
        fixture_t f = fixture(ANVIL_ARCH_X86_64, anvil_type_void, "indexed");
        anvil_type_t *word = anvil_type_i64(f.ctx);
        anvil_value_t *words = anvil_build_bitcast(f.ctx, param(&f, 0), anvil_type_ptr(f.ctx, word), "words");
        anvil_value_t *index[] = {param(&f, 2)}, *next[] = {anvil_const_i64(f.ctx, 1)};
        anvil_value_t *element = anvil_build_gep(f.ctx, word, words, index, 1, "element");
        anvil_value_t *target = element;
        if (shape == NEXT_ELEMENT)
            target = anvil_build_gep(f.ctx, word, element, next, 1, "next");
        if (shape == OTHER_INDEX) {
            anvil_value_t *other[] = {anvil_build_add(f.ctx, param(&f, 2), size_constant(&f, 1), "other")};
            target = anvil_build_gep(f.ctx, word, words, other, 1, "other.element");
        }
        anvil_build_mem_fill(f.ctx, element, anvil_const_u8(f.ctx, 0), size_constant(&f, 8), NULL);
        anvil_build_store(f.ctx, anvil_const_i64(f.ctx, 7), target);
        anvil_build_ret_void(f.ctx);
        anvil_pass_dead_store(f.func);
        size_t fills = count_ops(f.func, ANVIL_OP_MEM_FILL);
        CHECK(fills == (shape == SAME_ELEMENT ? 0u : 1u) && count_ops(f.func, ANVIL_OP_STORE) == 1 && verified(f.mod),
              "a store kills the fill of its own element only (%d)", shape);
        release(&f);
    }
}

/* Every allocation of the lowering failing in turn: verifiable IR each time, then success; on a CPU whose accesses
 * must be aligned too (the 68000, and x86-64 lowering as if they had to sit at multiples of 8), with the loops that
 * check the alignment when they run. */
static void allocation_failures(void)
{
    for (int strict = 0; strict < 3; strict++) {
        for (int routines = 0; routines < 2; routines++) {
            bool completed = false;
            for (size_t allowance = 0; allowance < 6000 && !completed; allowance++) {
                fixture_t f = fixture(strict == 1 ? ANVIL_ARCH_M68K : ANVIL_ARCH_X86_64, anvil_type_i32, "failing");
                anvil_cpu_model_t cpu;
                if (strict == 1)
                    CHECK(anvil_cpu_model_lookup(ANVIL_ARCH_M68K, "68000", &cpu) && anvil_ctx_set_cpu(f.ctx, cpu) == ANVIL_OK, "m68k 68000");
                if (strict == 2)
                    anvil_test_set_aligned_access_bytes(f.ctx, 8);
                if (routines)
                    anvil_module_set_mem_routine(f.mod, ANVIL_OP_MEM_MOVE, "move_routine");
                if (strict) {
                    /* And a move from the end over ranges known aligned, which checks nothing. */
                    anvil_mem_op_attrs_t aligned = {8, 8, false};
                    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
                    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 5), param(&f, 2), NULL);
                    anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), &aligned);
                }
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
            CHECK(completed, "the lowering completes with enough memory (strict %d, routines %d)", strict, routines);
        }
    }
}

/* The loops of a variable-size fill and move, at O2 with no routine: where accesses advance their base, a loop
 * counts its passes and the late streams make it a counter loop of accesses that advance (`present`; ARM64's
 * forward loop, of four pairs a pass, advances once after them, its backward loop with its accesses); where they
 * fold an index, and for vectors wider than an access that advances (PPC64LE's VSX), the index is the byte offset,
 * with no shift per pass (`absent`). */
static void loop_forms(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *present[3];
        const char *absent;
    } targets[] = {
        {ANVIL_ARCH_PPC32, {"\tbdnz ", "\tstwu ", "\tlwzu "}, NULL},
        {ANVIL_ARCH_PPC64, {"\tbdnz ", "\tstdu ", "\tldu "}, NULL},
        {ANVIL_ARCH_PPC64LE, {"\tstxvd2x ", "\tlxvd2x ", NULL}, NULL},
        {ANVIL_ARCH_ARM64, {"\tstp q", ", #96]", "], #-32"}, NULL},
        {ANVIL_ARCH_X86_64, {"\tmovups ", NULL, NULL}, "\tshl"},
        {ANVIL_ARCH_X86, {NULL, NULL, NULL}, "\tshl"},
        {ANVIL_ARCH_ZARCH, {NULL, NULL, NULL}, " SLLG "},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        fixture_t f = fixture(targets[t].arch, anvil_type_void, "loops");
        anvil_ctx_set_opt_level(f.ctx, ANVIL_OPT_STANDARD);
        anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0x40), param(&f, 2), NULL);
        anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_ret_void(f.ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_module_codegen(f.mod, &assembly, &length) == ANVIL_OK && assembly;
        for (size_t i = 0; ok && i < 3; i++)
            ok = !targets[t].present[i] || strstr(assembly, targets[t].present[i]);
        ok = ok && (!targets[t].absent || !strstr(assembly, targets[t].absent));
        CHECK(ok, "arch %d: the fill and move loops take the target's address forms", (int)targets[t].arch);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        release(&f);
    }
}

/* In the blocks named `name`: the stores and the loads. */
static void body_accesses(const anvil_func_t *func, const char *name, size_t *stores, size_t *loads)
{
    *stores = *loads = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        if (!block->name || strcmp(block->name, name) != 0)
            continue;
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            *stores += instr->op == ANVIL_OP_STORE;
            *loads += instr->op == ANVIL_OP_LOAD;
        }
    }
}

/* On PPC32 (the G3: a counter branch and no loop buffer, where runtime unrolling gives a loop of two to four
 * accesses eight copies), a forward loop's step at -O2 is eight steps of two words, at -O0 two words as runtime
 * unrolling is off there; a constant size's rest is chosen at lowering, with no test of its bits. */
static void unrolled_loops(void)
{
    fixture_t f = fixture(ANVIL_ARCH_PPC32, anvil_type_void, "fill");
    anvil_ctx_set_opt_level(f.ctx, ANVIL_OPT_STANDARD);
    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 7), size_constant(&f, 1000), NULL);
    anvil_build_ret_void(f.ctx);
    size_t stores, loads;
    CHECK(lower(&f, NULL), "a constant fill lowers");
    body_accesses(f.func, "mem.body", &stores, &loads);
    CHECK(stores == 16 && count_ops(f.func, ANVIL_OP_BR_COND) == 1, "a constant fill: 16 stores a pass, the loop's test alone (%zu, %zu)", stores,
          count_ops(f.func, ANVIL_OP_BR_COND));
    release(&f);

    for (int level = 0; level < 2; level++) {
        f = fixture(ANVIL_ARCH_PPC32, anvil_type_void, "copy");
        anvil_ctx_set_opt_level(f.ctx, level ? ANVIL_OPT_STANDARD : ANVIL_OPT_NONE);
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_ret_void(f.ctx);
        CHECK(lower(&f, NULL), "a variable copy lowers");
        body_accesses(f.func, "mem.body", &stores, &loads);
        size_t accesses = level ? 16 : 2;
        CHECK(stores == accesses && loads == accesses, "a variable copy: 16 loads and stores a pass at -O2, 2 at -O0 (%zu, %zu)", stores, loads);
        release(&f);
    }
}

/* SystemZ copies, moves and fills 16 bytes at a time with the vector facility (z13: VL, VST, VREPIB for a constant byte,
 * VLVGB and VREPB for one known at run time), in both assembler forms and the 31-bit S/390 target, straight and in the
 * loops for run-time sizes; in general registers before it (zEC12). */
static void systemz_vector_chunks(void)
{
    enum { LOAD, STORE, SPLAT_CONSTANT, INSERT_BYTE, SPLAT_REGISTER, WORD_LOAD, WORD_STORE, FORMS };
    static const char *const gnu[FORMS] = {"\tvl\t", "\tvst\t", "\tvrepib\t", "\tvlvgb\t", "\tvrepb\t", "\tlg\t", "\tstg\t"};
    static const char *const hlasm[FORMS] = {"         VL    ", "         VST   ", "         VREPIB ", "         VLVGB ", "         VREPB ",
                                             "         LG    ", "         STG   "};
    static const struct {
        anvil_arch_t arch;
        anvil_abi_t abi;
        anvil_cpu_model_t cpu;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13},   {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_Z13},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13},    {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_ZEC12},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_CPU_ZARCH_ZEC12},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        fixture_t f = fixture_abi(cases[c].arch, cases[c].abi, anvil_type_void, "chunks");
        CHECK(anvil_ctx_set_cpu(f.ctx, cases[c].cpu) == ANVIL_OK, "SystemZ CPU %d", (int)cases[c].cpu);
        anvil_value_t *byte = anvil_build_trunc(f.ctx, param(&f, 2), anvil_type_u8(f.ctx), "byte");
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 64), NULL);
        anvil_build_mem_fill(f.ctx, param(&f, 1), anvil_const_u8(f.ctx, 0x40), size_constant(&f, 48), NULL);
        anvil_build_mem_fill(f.ctx, param(&f, 0), byte, size_constant(&f, 32), NULL);
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), NULL);
        anvil_build_mem_fill(f.ctx, param(&f, 1), byte, param(&f, 2), NULL);
        anvil_build_ret_void(f.ctx);
        char *assembly = NULL;
        size_t length = 0;
        CHECK(anvil_module_codegen(f.mod, &assembly, &length) == ANVIL_OK && assembly, "SystemZ chunks case %zu: %s", c, anvil_ctx_get_error(f.ctx));
        const char *const *forms = cases[c].abi == ANVIL_ABI_SYSV ? gnu : hlasm;
        bool vectors = cases[c].cpu == ANVIL_CPU_ZARCH_Z13;
        for (int form = 0; assembly && form < FORMS; form++) {
            /* Doubleword general-register chunks are checked before the z13, on z/Architecture only. */
            if (form >= WORD_LOAD && (vectors || cases[c].arch == ANVIL_ARCH_S390))
                continue;
            bool expected = form >= WORD_LOAD || vectors;
            CHECK((strstr(assembly, forms[form]) != NULL) == expected, "SystemZ chunks case %zu: `%s` %s", c, forms[form], expected ? "printed" : "absent");
        }
        free(assembly);
        release(&f);
    }
}

/* The bytes `instr` loads or stores (0: neither). */
static size_t access_bytes(const anvil_instr_t *instr)
{
    return instr->op == ANVIL_OP_LOAD ? instr->result->type->size : instr->op == ANVIL_OP_STORE ? instr->operands[0]->type->size : 0;
}

/* The widest load or store of `func`, and how many stores it holds. */
static size_t widest_access(const anvil_func_t *func, size_t *stores)
{
    size_t widest = 0;
    *stores = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            size_t bytes = access_bytes(instr);
            widest = bytes > widest ? bytes : widest;
            *stores += instr->op == ANVIL_OP_STORE;
        }
    }
    return widest;
}

/* Whether `name` is `stop` or one the function numbered after it (stop.1). */
static bool named(const char *name, const char *stop)
{
    size_t length = strlen(stop);
    return name && strncmp(name, stop, length) == 0 && (name[length] == '\0' || name[length] == '.');
}

/* The widest load or store of the blocks reachable from the one named `from` (NULL: the entry) without entering one
 * named `stop`. */
static size_t widest_reachable(const anvil_func_t *func, const char *from, const char *stop)
{
    size_t count = func->num_blocks, top = 0, widest = 0;
    /* A block joins `seen` and `pending` once, when first reached: `count` entries hold every block. */
    anvil_block_t **seen = calloc(count ? count : 1, sizeof(*seen)), **pending = calloc(count ? count : 1, sizeof(*pending));
    size_t num_seen = 0;
    anvil_block_t *first = NULL;
    for (anvil_block_t *block = func->blocks; block && !first; block = block->next)
        if (from ? block->name && strcmp(block->name, from) == 0 : block == func->entry)
            first = block;
    anvil_block_t *reached[] = {first, NULL};
    for (anvil_block_t **next = reached; seen && pending; ) {
        for (size_t i = 0; i < 2; i++) {
            bool known = !next[i] || named(next[i]->name, stop);
            for (size_t j = 0; j < num_seen && !known; j++)
                known = seen[j] == next[i];
            if (!known && num_seen < count) {
                seen[num_seen++] = next[i];
                pending[top++] = next[i];
            }
        }
        if (!top)
            break;
        anvil_block_t *block = pending[--top];
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            size_t bytes = access_bytes(instr);
            widest = bytes > widest ? bytes : widest;
        }
        anvil_instr_t *last = block->last;
        reached[0] = last ? last->true_block : NULL;
        reached[1] = last && last->op == ANVIL_OP_BR_COND ? last->false_block : NULL;
    }
    free(seen);
    free(pending);
    return widest;
}

/* A target whose scalar accesses must be aligned (the 68000's words and longs at odd addresses fault, at even ones
 * not) accesses no wider than the ranges' alignment allows, without overlapping chunks; its loops reach wider accesses
 * only through a block that checks the addresses when they run (mem.align), except a move from the end over ranges
 * known aligned (move_back, move_odd), which moves the end's odd byte first and checks nothing.  A CPU of the same
 * family that takes misaligned accesses (the 68020) keeps the widest. */
static void aligned_accesses(void)
{
    static const struct {
        const char *cpu;
        bool aligned_only;
    } models[] = {{"68000", true}, {"68010", true}, {"cpu32", true}, {"68020", false}, {"5208", false}};
    enum { COPY, FILL, ORDER, MOVE };
    static const anvil_mem_op_attrs_t none = {0, 0, false}, halves = {4, 2, false}, fill_halves = {2, 0, false}, words = {4, 4, false};
    static const anvil_mem_op_attrs_t volatile_words = {4, 4, true};
    /* `size` 0: a size known when it runs.  Where accesses must be aligned: the widest access reachable from `region`
     * (NULL: the entry) before an alignment check, the widest of all, and the stores (0: not counted); otherwise the
     * widest of all and the stores. */
    static const struct {
        const char *name;
        int op;
        uint64_t size;
        const anvil_mem_op_attrs_t *attrs;
        const char *region;
        size_t strict_unchecked, strict_widest, strict_stores, widest, stores;
    } cases[] = {
        {"copy_bytes", COPY, 7, &none, NULL, 1, 1, 7, 4, 2},
        {"copy_halves", COPY, 7, &halves, NULL, 4, 4, 3, 4, 2},
        {"fill_halves", FILL, 7, &fill_halves, NULL, 4, 4, 3, 4, 2},
        {"order_bytes", ORDER, 7, &none, NULL, 1, 1, 0, 4, 0},
        {"copy_loop", COPY, 0, &none, NULL, 1, 4, 0, 4, 0},
        {"fill_loop", FILL, 0, &none, NULL, 1, 4, 0, 4, 0},
        {"order_loop", ORDER, 0, &none, NULL, 1, 4, 0, 4, 0},
        {"order_words", ORDER, 0, &words, NULL, 4, 4, 0, 4, 0},
        {"move_back", MOVE, 0, &words, "mem.backward", 4, 4, 0, 4, 0},
        {"move_forward", MOVE, 0, &words, "mem.forward", 4, 4, 0, 4, 0},
        {"move_bytes_back", MOVE, 0, &none, "mem.backward", 1, 4, 0, 4, 0},
        {"move_bytes_forward", MOVE, 0, &none, "mem.forward", 1, 4, 0, 4, 0},
        {"move_even", MOVE, 34, &volatile_words, "mem.backward", 4, 4, 0, 4, 0},
        {"move_odd", MOVE, 33, &volatile_words, "mem.backward", 4, 4, 0, 4, 0},
    };
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
        bool strict = models[m].aligned_only;
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            fixture_t f = fixture(ANVIL_ARCH_M68K, cases[c].op == ORDER ? anvil_type_i32 : anvil_type_void, cases[c].name);
            anvil_cpu_model_t cpu;
            CHECK(anvil_cpu_model_lookup(ANVIL_ARCH_M68K, models[m].cpu, &cpu) && anvil_ctx_set_cpu(f.ctx, cpu) == ANVIL_OK, "m68k %s", models[m].cpu);
            CHECK(anvil_ctx_get_arch_info(f.ctx)->aligned_access_bytes == (strict ? 2 : 0), "%s: the alignment accesses need", models[m].cpu);
            anvil_value_t *size = cases[c].size ? size_constant(&f, cases[c].size) : param(&f, 2);
            if (cases[c].op == COPY)
                anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size, cases[c].attrs);
            else if (cases[c].op == FILL)
                anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0x5A), size, cases[c].attrs);
            else if (cases[c].op == MOVE)
                anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), size, cases[c].attrs);
            if (cases[c].op == ORDER)
                anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), size, cases[c].attrs, "order"));
            else
                anvil_build_ret_void(f.ctx);
            CHECK(lower(&f, NULL), "%s: %s lowering", models[m].cpu, cases[c].name);
            size_t stores = 0, widest = widest_access(f.func, &stores);
            size_t unchecked = widest_reachable(f.func, cases[c].region, "mem.align");
            size_t want_unchecked = strict ? cases[c].strict_unchecked : cases[c].widest, want_widest = strict ? cases[c].strict_widest : cases[c].widest;
            size_t want_stores = strict ? cases[c].strict_stores : cases[c].stores;
            CHECK(unchecked == want_unchecked && widest == want_widest && (!want_stores || stores == want_stores),
                  "%s: %s takes %zu-byte accesses unchecked (%zu), %zu-byte ones in all (%zu), in %zu stores (%zu)", models[m].cpu, cases[c].name,
                  want_unchecked, unchecked, want_widest, widest, want_stores, stores);
            release(&f);
        }
    }
    /* Little-endian PowerPC before ISA 2.07 (POWER8) takes an alignment interrupt at a doubleword not at a multiple
     * of 8: a 7-byte copy of unknown alignment goes a byte at a time there, in wider accesses from POWER8. */
    static const struct {
        const char *cpu;
        unsigned required;
    } power[] = {{"power7", 8}, {"power8", 0}};
    for (size_t m = 0; m < sizeof(power) / sizeof(power[0]); m++) {
        fixture_t f = fixture(ANVIL_ARCH_PPC64LE, anvil_type_void, "copy_bytes");
        anvil_cpu_model_t cpu;
        CHECK(anvil_cpu_model_lookup(ANVIL_ARCH_PPC64LE, power[m].cpu, &cpu) && anvil_ctx_set_cpu(f.ctx, cpu) == ANVIL_OK, "ppc64le %s", power[m].cpu);
        CHECK(anvil_ctx_get_arch_info(f.ctx)->aligned_access_bytes == power[m].required, "ppc64le %s: the alignment accesses need", power[m].cpu);
        anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), size_constant(&f, 7), &none);
        anvil_build_ret_void(f.ctx);
        CHECK(lower(&f, NULL), "ppc64le %s: copy lowering", power[m].cpu);
        size_t stores = 0, widest = widest_access(f.func, &stores);
        CHECK(power[m].required ? widest == 1 && stores == 7 : widest > 1, "ppc64le %s: a 7-byte copy in %zu-byte accesses, %zu stores", power[m].cpu,
              widest, stores);
        release(&f);
    }
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target((anvil_arch_t)arch, NULL);
        CHECK(ctx && !anvil_ctx_get_arch_info(ctx)->aligned_access_bytes, "arch %d's default CPU takes misaligned accesses", arch);
        anvil_ctx_destroy(ctx);
    }
}

/* Whether `func` has a block named `name`. */
static bool has_block(const anvil_func_t *func, const char *name)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        if (named(block->name, name))
            return true;
    return false;
}

/* The same rules at alignments no target needs yet (4 and 8, set for the test), on a 32-bit and a 64-bit target with
 * a vector unit and on the 386, which has none: a loop over ranges below the alignment reaches accesses wider than a
 * byte only through the run-time check, after which it takes words, whose edge takes each power of two below the
 * alignment once (below the widest access: the 386's longs need 4 at most), and the lowering stays verifiable.  A move
 * from the end over ranges known aligned splits nothing: the edge is the size's low bits. */
static void wider_alignments(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *cpu;
        unsigned word, widest;
    } archs[] = {{ANVIL_ARCH_X86, NULL, 4, 16}, {ANVIL_ARCH_X86_64, NULL, 8, 16}, {ANVIL_ARCH_X86, "i386", 4, 4}};
    static const uint8_t alignments[] = {4, 8};
    enum { COPY, FILL, ORDER, MOVE };
    static const anvil_mem_op_attrs_t none = {0, 0, false}, aligned = {8, 8, false};
    static const struct {
        const char *name;
        int op;
        const anvil_mem_op_attrs_t *attrs;
        const char *region;
    } cases[] = {
        {"copy_loop", COPY, &none, NULL}, {"fill_loop", FILL, &none, NULL}, {"order_loop", ORDER, &none, NULL},
        {"move_back", MOVE, &none, "mem.backward"}, {"move_forward", MOVE, &none, "mem.forward"},
    };
    for (size_t a = 0; a < sizeof(archs) / sizeof(archs[0]); a++) {
        for (size_t r = 0; r < sizeof(alignments) / sizeof(alignments[0]); r++) {
            unsigned required = alignments[r], effective = required < archs[a].widest ? required : archs[a].widest;
            for (size_t c = 0; c <= sizeof(cases) / sizeof(cases[0]); c++) {
                bool known = c == sizeof(cases) / sizeof(cases[0]);
                int op = known ? MOVE : cases[c].op;
                const char *name = known ? "move_aligned" : cases[c].name;
                fixture_t f = fixture(archs[a].arch, op == ORDER ? anvil_type_i32 : anvil_type_void, name);
                anvil_cpu_model_t cpu;
                if (archs[a].cpu)
                    CHECK(anvil_cpu_model_lookup(archs[a].arch, archs[a].cpu, &cpu) && anvil_ctx_set_cpu(f.ctx, cpu) == ANVIL_OK, "%s", archs[a].cpu);
                anvil_test_set_aligned_access_bytes(f.ctx, (uint8_t)required);
                const anvil_mem_op_attrs_t *attrs = known ? &aligned : cases[c].attrs;
                if (op == COPY)
                    anvil_build_mem_copy(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), attrs);
                else if (op == FILL)
                    anvil_build_mem_fill(f.ctx, param(&f, 0), anvil_const_u8(f.ctx, 0x5A), param(&f, 2), attrs);
                else if (op == MOVE)
                    anvil_build_mem_move(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), attrs);
                if (op == ORDER)
                    anvil_build_ret(f.ctx, anvil_build_mem_compare(f.ctx, param(&f, 0), param(&f, 1), param(&f, 2), attrs, "order"));
                else
                    anvil_build_ret_void(f.ctx);
                CHECK(lower(&f, NULL), "arch %d, alignment %u: %s lowering", archs[a].arch, required, name);
                /* Between an edge's parts (each power of two below the alignment), a block named mem.edge. */
                size_t joins = 0;
                for (const anvil_block_t *block = f.func->blocks; block; block = block->next)
                    joins += named(block->name, "mem.edge");
                if (known) {
                    CHECK(!has_block(f.func, "mem.unaligned") && !has_block(f.func, "mem.align"),
                          "arch %d, alignment %u: a move from the end over aligned ranges checks no address", archs[a].arch, required);
                } else {
                    /* A move's forward and backward paths each take the edge; a compare's is a byte loop. */
                    size_t want_joins = op == ORDER ? 0 : (op == MOVE ? 2 : 1) * (effective == 8 ? 2 : 1);
                    size_t unchecked = widest_reachable(f.func, cases[c].region, "mem.align"), stores = 0;
                    size_t widest = widest_access(f.func, &stores);
                    CHECK(unchecked == 1 && widest >= archs[a].word && joins == want_joins,
                          "arch %d, alignment %u: %s takes 1-byte accesses unchecked (%zu), %u-byte ones after (%zu), %zu edge joins (%zu)", archs[a].arch,
                          required, name, unchecked, archs[a].word, widest, want_joins, joins);
                }
                release(&f);
            }
        }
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
    loop_forms();
    unrolled_loops();
    defined_routine();
    lowering_locations();
    dse_trapping_cover();
    dse_covering_destination();
    dse_indexed_cover();
    copy_onto_itself();
    volatile_ignores_hook();
    passes_respect_blocks();
    licm_calls();
    alias_facts();
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++)
        sroa_splits_blocks((anvil_arch_t)arch);
    sroa_keeps_blocks();
    sroa_block_float_bits();
    sroa_block_failures();
    allocation_failures();
    aligned_accesses();
    wider_alignments();
    every_target();
    systemz_vector_chunks();
    if (failures) {
        fprintf(stderr, "mem_ops_regression: %d failures\n", failures);
        return 1;
    }
    printf("mem_ops_regression: passed\n");
    return 0;
}
