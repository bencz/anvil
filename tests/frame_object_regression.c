/* Stack objects and globals take the IR type's own layout on every MachineIR
 * back end: an ALLOCA's frame slot has the type's size and alignment, capped
 * at what the stack keeps (a packed struct is byte aligned, a vector keeps
 * its alignment), a dynamic ALLOCA counts in the address width (a 64-bit
 * count on a 32-bit target by its low word), and a global is aligned as its
 * type (a packed struct by the byte).  Aggregates passed or returned by
 * value in registers keep no frame object, and one the caller left in
 * memory is read there when the callee only reads it.  A stack restore
 * releases the dynamic allocations made since its save: a loop that saves,
 * allocates and restores keeps the stack where it was on every target. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_x86_64_mir.h"
#include "anvil/anvil_x86_mir.h"
#include "anvil/anvil_arm64_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_m68k_mir.h"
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

typedef struct {
    anvil_arch_t arch;
    size_t stack_alignment;
} target_t;

static const target_t targets[] = {
    {ANVIL_ARCH_X86_64, 16}, {ANVIL_ARCH_X86, 16},  {ANVIL_ARCH_ARM64, 16}, {ANVIL_ARCH_PPC32, 16}, {ANVIL_ARCH_PPC64, 16},
    {ANVIL_ARCH_PPC64LE, 16}, {ANVIL_ARCH_S370, 8}, {ANVIL_ARCH_S390, 8},   {ANVIL_ARCH_ZARCH, 8},  {ANVIL_ARCH_M68K, 4},
};

static anvil_mir_func_t *lower(anvil_arch_t arch, anvil_func_t *func)
{
    switch (arch) {
    case ANVIL_ARCH_X86_64:
        return anvil_x86_64_lower_func_to_mir(func);
    case ANVIL_ARCH_X86:
        return anvil_x86_lower_func_to_mir(func);
    case ANVIL_ARCH_ARM64:
        return anvil_arm64_lower_func_to_mir(func);
    case ANVIL_ARCH_PPC32:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC32);
    case ANVIL_ARCH_PPC64:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC64);
    case ANVIL_ARCH_PPC64LE:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC64LE);
    case ANVIL_ARCH_S370:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S370);
    case ANVIL_ARCH_S390:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S390);
    case ANVIL_ARCH_ZARCH:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_ZARCH);
    case ANVIL_ARCH_M68K:
        return anvil_m68k_lower_func_to_mir(func);
    default:
        return NULL;
    }
}

static bool has_op(const anvil_mir_func_t *mir, anvil_mir_opcode_t op)
{
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(mir, i, &info) && info.op == op)
            return true;
    }
    return false;
}

/* f(i64 n): a packed { i8, i32 }, an i64, a <4 x i32> and n bytes. */
static void test_frame_objects(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "frame");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *fields[] = {i8, i32};
    anvil_type_t *objects[] = {anvil_type_literal_struct(ctx, fields, 2, true), i64, anvil_type_vector(ctx, i32, 4)};
    anvil_type_t *params[] = {i64};
    anvil_func_t *func = anvil_func_create(module, "frame", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    for (size_t o = 0; o < 3; o++)
        anvil_build_alloca(ctx, objects[o], "object");
    anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(func, 0), "bytes");
    anvil_build_ret_void(ctx);

    char message[160];
    anvil_mir_func_t *mir = lower(target->arch, func);
    snprintf(message, sizeof(message), "arch %d: the function lowers", (int)target->arch);
    CHECK(mir != NULL, message);
    if (mir) {
        snprintf(message, sizeof(message), "arch %d: one frame slot per static ALLOCA", (int)target->arch);
        CHECK(anvil_mir_num_frame_slots(mir) == 3, message);
        for (size_t o = 0; o < 3 && o < anvil_mir_num_frame_slots(mir); o++) {
            anvil_mir_frame_slot_info_t slot;
            size_t align = anvil_type_align(objects[o]) < target->stack_alignment ? anvil_type_align(objects[o]) : target->stack_alignment;
            bool found = anvil_mir_get_frame_slot_info(mir, (int)o, &slot);
            snprintf(message, sizeof(message), "arch %d object %zu: slot of %zu bytes aligned to %zu (got %zu, %u)", (int)target->arch, o,
                     anvil_type_size(objects[o]), align, found ? slot.size_bytes : 0, found ? slot.align_bytes : 0);
            CHECK(found && slot.size_bytes == anvil_type_size(objects[o]) && slot.align_bytes == align, message);
        }
        snprintf(message, sizeof(message), "arch %d: the counted ALLOCA is a dynamic allocation", (int)target->arch);
        CHECK(has_op(mir, ANVIL_MIR_OP_DYN_ALLOCA), message);
        anvil_mir_func_destroy(mir);
    }

    char *assembly = NULL;
    size_t length = 0;
    snprintf(message, sizeof(message), "arch %d: the function compiles: %s", (int)target->arch, "");
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    if (!built)
        snprintf(message, sizeof(message), "arch %d: the function compiles: %s", (int)target->arch, anvil_ctx_get_error(ctx));
    CHECK(built, message);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Aggregates by value where the ABI moves them in registers: { i32, i32 }
 * and { f64, f64 } results (SRET) and arguments (BYVAL), defined and
 * called.  Code generation preparation copies them part by part at each
 * boundary and splits the function's own objects, and MachineIR forwards
 * the parts stored into the target's objects, which then take no frame
 * bytes.  `frameless` has bit f set when function f must keep none (0
 * make, 1 add, 2 use, 3 usecd); pick (a result returned from two blocks)
 * follows make and indirect (add called through a pointer) usecd.  On
 * every target the preparation leaves verifiable IR for those and for
 * spin (a BYVAL parameter in an entry block a loop re-enters) and
 * variadic (a call of a variadic function with an extra argument), an
 * allocation failing anywhere included. */
typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    unsigned frameless;
} register_case_t;

enum { AGGREGATE_FUNCS = 8 };

static anvil_module_t *aggregate_module(anvil_ctx_t *ctx, anvil_func_t **funcs)
{
    anvil_module_t *module = anvil_module_create(ctx, "aggregates");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *ints[] = {i32, i32}, *reals[] = {f64, f64};
    anvil_type_t *pair = anvil_type_struct(ctx, "pair", ints, 2), *complex = anvil_type_struct(ctx, "complex", reals, 2);
    anvil_type_t *pair_p = anvil_type_ptr(ctx, pair), *complex_p = anvil_type_ptr(ctx, complex);
    const anvil_param_attr_t make_attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_PLAIN, ANVIL_PARAM_PLAIN};
    const anvil_param_attr_t add_attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_BYVAL, ANVIL_PARAM_BYVAL};
    anvil_type_t *make_params[] = {pair_p, i32, i32}, *add_params[] = {complex_p, complex_p, complex_p};
    anvil_type_t *make_type = anvil_type_func_attrs(ctx, void_type, make_params, make_attrs, 3, false, ANVIL_CC_DEFAULT);
    anvil_type_t *add_type = anvil_type_func_attrs(ctx, void_type, add_params, add_attrs, 3, false, ANVIL_CC_DEFAULT);
    anvil_type_t *use_params[] = {i32, i32}, *usecd_params[] = {f64, f64};
    funcs[0] = anvil_func_create(module, "make", make_type, ANVIL_LINK_EXTERNAL);
    funcs[1] = anvil_func_create(module, "add", add_type, ANVIL_LINK_EXTERNAL);
    funcs[2] = anvil_func_create(module, "use", anvil_type_func(ctx, i32, use_params, 2, false), ANVIL_LINK_EXTERNAL);
    funcs[3] = anvil_func_create(module, "usecd", anvil_type_func(ctx, f64, usecd_params, 2, false), ANVIL_LINK_EXTERNAL);

    anvil_set_insert_point(ctx, funcs[0]->entry);
    for (unsigned f = 0; f < 2; f++)
        anvil_build_store(ctx, anvil_func_get_param(funcs[0], f + 1), anvil_build_struct_gep(ctx, pair, anvil_func_get_param(funcs[0], 0), f, "field"));
    anvil_build_ret_void(ctx);

    anvil_set_insert_point(ctx, funcs[1]->entry);
    for (unsigned f = 0; f < 2; f++) {
        anvil_value_t *x = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[1], 1), f, "x.at"), "x");
        anvil_value_t *y = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[1], 2), f, "y.at"), "y");
        anvil_build_store(ctx, anvil_build_fadd(ctx, x, y, "sum"), anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[1], 0), f, "r.at"));
    }
    anvil_build_ret_void(ctx);

    anvil_set_insert_point(ctx, funcs[2]->entry);
    anvil_value_t *made = anvil_build_alloca(ctx, pair, "made");
    anvil_value_t *make_args[] = {made, anvil_func_get_param(funcs[2], 0), anvil_func_get_param(funcs[2], 1)}, *unused = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(funcs[0]), make_args, 3, "", &unused);
    anvil_value_t *a = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, pair, made, 0, "a.at"), "a");
    anvil_value_t *b = anvil_build_load(ctx, i32, anvil_build_struct_gep(ctx, pair, made, 1, "b.at"), "b");
    anvil_build_ret(ctx, anvil_build_add(ctx, a, b, "sum"));

    anvil_set_insert_point(ctx, funcs[3]->entry);
    anvil_value_t *value = anvil_build_alloca(ctx, complex, "value"), *result = anvil_build_alloca(ctx, complex, "result");
    for (unsigned f = 0; f < 2; f++)
        anvil_build_store(ctx, anvil_func_get_param(funcs[3], f), anvil_build_struct_gep(ctx, complex, value, f, "v.at"));
    anvil_value_t *add_args[] = {result, value, value};
    anvil_build_call_checked(ctx, anvil_func_get_value(funcs[1]), add_args, 3, "", &unused);
    anvil_value_t *re = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, result, 0, "re.at"), "re");
    anvil_value_t *im = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, result, 1, "im.at"), "im");
    anvil_build_ret(ctx, anvil_build_fmul(ctx, re, im, "product"));

    anvil_type_t *pick_params[] = {pair_p, i32};
    const anvil_param_attr_t pick_attrs[] = {ANVIL_PARAM_SRET, ANVIL_PARAM_PLAIN};
    funcs[4] = anvil_func_create(module, "pick", anvil_type_func_attrs(ctx, void_type, pick_params, pick_attrs, 2, false, ANVIL_CC_DEFAULT),
                                 ANVIL_LINK_EXTERNAL);
    anvil_block_t *left = anvil_block_create(funcs[4], "left"), *right = anvil_block_create(funcs[4], "right");
    anvil_set_insert_point(ctx, funcs[4]->entry);
    anvil_value_t *chosen = anvil_func_get_param(funcs[4], 1);
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, chosen, anvil_const_i32(ctx, 0), "chosen"), left, right);
    for (unsigned side = 0; side < 2; side++) {
        anvil_set_insert_point(ctx, side ? right : left);
        for (unsigned f = 0; f < 2; f++)
            anvil_build_store(ctx, side ? anvil_const_i32(ctx, (int32_t)f) : chosen, anvil_build_struct_gep(ctx, pair, anvil_func_get_param(funcs[4], 0), f, "field"));
        anvil_build_ret_void(ctx);
    }

    anvil_value_t *flag = anvil_module_add_global(module, "flag", i32, ANVIL_LINK_EXTERNAL);
    funcs[5] = anvil_func_create(module, "spin", add_type, ANVIL_LINK_EXTERNAL);
    anvil_block_t *done = anvil_block_create(funcs[5], "done");
    anvil_set_insert_point(ctx, funcs[5]->entry);
    anvil_value_t *spun = anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[5], 1), 0, "spun.at");
    anvil_build_store(ctx, anvil_build_fadd(ctx, anvil_build_load(ctx, f64, spun, "spun"), anvil_const_f64(ctx, 1.0), "next"), spun);
    anvil_value_t *again = anvil_build_cmp_ne(ctx, anvil_build_load(ctx, i32, flag, "flag"), anvil_const_i32(ctx, 0), "again");
    anvil_build_br_cond(ctx, again, funcs[5]->entry, done);
    anvil_set_insert_point(ctx, done);
    for (unsigned f = 0; f < 2; f++) {
        anvil_value_t *part = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[5], 1), f, "v.at"), "v");
        anvil_build_store(ctx, part, anvil_build_struct_gep(ctx, complex, anvil_func_get_param(funcs[5], 0), f, "r.at"));
    }
    anvil_build_ret_void(ctx);

    anvil_type_t *variadic_type = anvil_type_func_attrs(ctx, void_type, add_params, add_attrs, 2, true, ANVIL_CC_DEFAULT);
    anvil_func_t *variadic_callee = anvil_func_declare(module, "vsum", variadic_type);
    funcs[6] = anvil_func_create(module, "variadic", anvil_type_func(ctx, f64, usecd_params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, funcs[6]->entry);
    value = anvil_build_alloca(ctx, complex, "value");
    result = anvil_build_alloca(ctx, complex, "result");
    for (unsigned f = 0; f < 2; f++)
        anvil_build_store(ctx, anvil_func_get_param(funcs[6], f), anvil_build_struct_gep(ctx, complex, value, f, "v.at"));
    anvil_value_t *variadic_args[] = {result, value, anvil_const_i32(ctx, 3)};
    anvil_build_call_checked(ctx, anvil_func_get_value(variadic_callee), variadic_args, 3, "", &unused);
    anvil_build_ret(ctx, anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, result, 1, "im.at"), "im"));

    anvil_type_t *indirect_params[] = {f64, f64, anvil_type_ptr(ctx, add_type)};
    funcs[7] = anvil_func_create(module, "indirect", anvil_type_func(ctx, f64, indirect_params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, funcs[7]->entry);
    value = anvil_build_alloca(ctx, complex, "value");
    result = anvil_build_alloca(ctx, complex, "result");
    for (unsigned f = 0; f < 2; f++)
        anvil_build_store(ctx, anvil_func_get_param(funcs[7], f), anvil_build_struct_gep(ctx, complex, value, f, "v.at"));
    anvil_value_t *indirect_args[] = {result, value, value};
    anvil_build_call_checked(ctx, anvil_func_get_param(funcs[7], 2), indirect_args, 3, "", &unused);
    re = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, result, 0, "re.at"), "re");
    im = anvil_build_load(ctx, f64, anvil_build_struct_gep(ctx, complex, result, 1, "im.at"), "im");
    anvil_build_ret(ctx, anvil_build_fmul(ctx, re, im, "product"));
    return module;
}

static anvil_ctx_t *aggregate_context(const register_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (ctx && test->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, test->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    if (ctx)
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    return ctx;
}

static void test_aggregate_registers(const register_case_t *test)
{
    char message[200];
    anvil_ctx_t *ctx = aggregate_context(test);
    anvil_func_t *funcs[AGGREGATE_FUNCS];
    anvil_module_t *module = ctx ? aggregate_module(ctx, funcs) : NULL;
    unsigned frameless = test->frameless | (test->frameless & 1u) << 4 | (test->frameless & 8u) << 4;
    char error[256] = "";
    bool prepared = module && anvil_opt_prepare_codegen(module) && anvil_module_verify(module, error, sizeof(error));
    snprintf(message, sizeof(message), "arch %d abi %d: by-value aggregates prepared: %s", (int)test->arch, (int)test->abi, error);
    CHECK(prepared, message);
    for (unsigned f = 0; prepared && f < AGGREGATE_FUNCS; f++) {
        anvil_mir_func_t *mir = lower(test->arch, funcs[f]);
        bool optimized = mir && anvil_mir_optimize_before_allocation(mir, NULL, NULL, NULL) && anvil_mir_verify(mir, error, sizeof(error));
        size_t bytes = 0;
        for (size_t slot = 0; optimized && slot < anvil_mir_num_frame_slots(mir); slot++) {
            anvil_mir_frame_slot_info_t info;
            bytes += anvil_mir_get_frame_slot_info(mir, (int)slot, &info) && !info.incoming ? info.size_bytes : 0;
        }
        snprintf(message, sizeof(message), "arch %d abi %d function %u: lowers and verifies (%s)", (int)test->arch, (int)test->abi, f, error);
        CHECK(optimized, message);
        snprintf(message, sizeof(message), "arch %d abi %d function %u: no frame bytes for its aggregates (%zu)", (int)test->arch, (int)test->abi, f, bytes);
        CHECK(!(frameless & (1u << f)) || bytes == 0, message);
        anvil_mir_func_destroy(mir);
    }
    if (module)
        anvil_module_destroy(module);
    if (ctx)
        anvil_ctx_destroy(ctx);

    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 2000; allowance++) {
        ctx = aggregate_context(test);
        module = ctx ? aggregate_module(ctx, funcs) : NULL;
        if (!module)
            break;
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_opt_prepare_codegen(module);
        anvil_test_disable_alloc_fail(ctx);
        bool valid = anvil_module_verify(module, error, sizeof(error));
        snprintf(message, sizeof(message), "arch %d abi %d: IR verifies after an allocation failure at %zu (%s)", (int)test->arch, (int)test->abi, allowance, error);
        CHECK(valid, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    snprintf(message, sizeof(message), "arch %d abi %d: preparation completes", (int)test->arch, (int)test->abi);
    CHECK(completed, message);
}

/* Accesses of a value bitcast between an integer and a floating type, which
 * code generation preparation turns into accesses of the other type: a
 * global used as the address itself (not of pointer type), read as f32 and
 * written from f64, keeps its bitcast; a store of the bitcast of a load in
 * a block listed before the load's, and that load read through a second
 * bitcast, become one load and one store of the same type, where floating
 * loads keep every bit pattern (`exact`; not an i386 without SSE2, such as
 * the i486, nor an m68k with its FPU, the 68020's default, whose bitcasts
 * stay; the 68000 has none).  The IR verifies and compiles on every target. */
static void test_unconverted_accesses(anvil_arch_t arch, anvil_cpu_model_t cpu, bool exact)
{
    char message[200];
    char error[256] = "";
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && cpu != ANVIL_CPU_GENERIC && anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        ctx = NULL;
    }
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "unconverted") : NULL;
    if (!module) {
        CHECK(false, "unconverted-access module should be created");
        anvil_ctx_destroy(ctx);
        return;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_type_t *i32 = anvil_type_i32(ctx), *u64 = anvil_type_u64(ctx), *f32 = anvil_type_f32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_value_t *word = anvil_module_add_global(module, "word", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *bits = anvil_module_add_global(module, "bits", u64, ANVIL_LINK_EXTERNAL);

    anvil_func_t *read = anvil_func_create(module, "read", anvil_type_func(ctx, f32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, read->entry);
    anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_build_load(ctx, i32, word, "word"), f32, "real"));

    anvil_func_t *write = anvil_func_create(module, "write", anvil_type_func(ctx, anvil_type_void(ctx), &f64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, write->entry);
    anvil_build_store(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(write, 0), u64, "bits"), bits);
    anvil_build_ret_void(ctx);

    anvil_type_t *move_params[] = {anvil_type_ptr(ctx, u64), anvil_type_ptr(ctx, f64), anvil_type_ptr(ctx, f64)};
    anvil_func_t *move = anvil_func_create(module, "move", anvil_type_func(ctx, f64, move_params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *store_block = anvil_block_create(move, "store"), *load_block = anvil_block_create(move, "load");
    anvil_set_insert_point(ctx, move->entry);
    anvil_build_br(ctx, load_block);
    anvil_set_insert_point(ctx, load_block);
    anvil_value_t *loaded = anvil_build_load(ctx, u64, anvil_func_get_param(move, 0), "loaded");
    anvil_value_t *other = anvil_build_load(ctx, u64, anvil_func_get_param(move, 0), "other");
    anvil_value_t *real = anvil_build_bitcast(ctx, other, f64, "real");
    anvil_build_br(ctx, store_block);
    anvil_set_insert_point(ctx, store_block);
    anvil_build_store(ctx, anvil_build_bitcast(ctx, loaded, f64, "moved"), anvil_func_get_param(move, 1));
    anvil_build_ret(ctx, real);

    bool prepared = anvil_opt_prepare_codegen(module) && anvil_module_verify(module, error, sizeof(error));
    snprintf(message, sizeof(message), "arch %d: accesses of bitcast values prepare into valid IR (%s)", (int)arch, error);
    CHECK(prepared, message);
    size_t casts = 0;
    for (anvil_block_t *block = move->blocks; prepared && block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            casts += instr->op == ANVIL_OP_BITCAST && instr->result->type->kind != ANVIL_TYPE_PTR;
    snprintf(message, sizeof(message), "arch %d cpu %d: the moved values cross no register file where floating loads are exact (%zu bitcasts left)",
             (int)arch, (int)cpu, casts);
    CHECK(!prepared || (casts == 0) == exact, message);
    char *assembly = NULL;
    size_t length = 0;
    snprintf(message, sizeof(message), "arch %d: accesses of bitcast values compile", (int)arch);
    CHECK(prepared && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A BYVAL { i32, i32 } after eight i64 arguments, which take every
 * argument register, lies in the caller's stack area where the ABI passes
 * it by value (every target but PPC32 and SystemZ, which pass a reference:
 * `in_memory` false).  The callee reads it there, through an incoming frame
 * slot with no frame bytes of its own, when it only loads from it (reads,
 * forward) or copies or compares it (copies, which code generation
 * preparation would lower first: checked by the analysis alone); one
 * storing into it (writes),
 * passing its address to a call (escapes), comparing that address
 * (compares) or storing it as an integer (leaks, a bitcast) keeps its own
 * copy.  Passing it on by value is a read too
 * (forward, which also calls a function whose stack arguments would
 * overwrite the object read in place: an ordinary call).
 * A { i32 } aligned to 8 after one i32 (aligned) lies 4 bytes into the
 * i386 area, short of its alignment: copied there, in registers or passed
 * by reference elsewhere.
 * Every function lowers into verifiable MachineIR, compiles,
 * and lowers without a leak or invalid MachineIR when an allocation fails. */
typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    bool in_memory;
} in_place_case_t;

enum { IN_PLACE_READS, IN_PLACE_COPIES, IN_PLACE_WRITES, IN_PLACE_ESCAPES, IN_PLACE_COMPARES, IN_PLACE_LEAKS, IN_PLACE_FORWARD, IN_PLACE_ALIGNED, IN_PLACE_FUNCS };
enum { IN_PLACE_REGISTERS = 8 };

static const char *const in_place_names[IN_PLACE_FUNCS] = {"reads", "copies", "writes", "escapes", "compares", "leaks", "forward", "aligned"};

static anvil_module_t *in_place_module(anvil_ctx_t *ctx, anvil_func_t **funcs)
{
    anvil_module_t *module = anvil_module_create(ctx, "in_place");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx);
    anvil_type_t *ints[] = {i32, i32};
    anvil_type_t *pair = anvil_type_struct(ctx, "pair", ints, 2), *pair_p = anvil_type_ptr(ctx, pair);
    anvil_type_t *params[IN_PLACE_REGISTERS + 1];
    anvil_param_attr_t attrs[IN_PLACE_REGISTERS + 1];
    for (size_t p = 0; p < IN_PLACE_REGISTERS; p++) {
        params[p] = i64;
        attrs[p] = ANVIL_PARAM_PLAIN;
    }
    params[IN_PLACE_REGISTERS] = pair_p;
    attrs[IN_PLACE_REGISTERS] = ANVIL_PARAM_BYVAL;
    anvil_type_t *type = anvil_type_func_attrs(ctx, i32, params, attrs, IN_PLACE_REGISTERS + 1, false, ANVIL_CC_DEFAULT);
    anvil_type_t *forward_type = anvil_type_func_attrs(ctx, i64, params, attrs, IN_PLACE_REGISTERS + 1, false, ANVIL_CC_DEFAULT);
    anvil_type_t *callee_params[IN_PLACE_REGISTERS + 1];
    for (size_t p = 0; p <= IN_PLACE_REGISTERS; p++)
        callee_params[p] = i64;
    anvil_func_t *callee = anvil_func_declare(module, "callee", anvil_type_func(ctx, i64, callee_params, IN_PLACE_REGISTERS + 1, false));
    anvil_type_t *ptr_i8 = anvil_type_ptr(ctx, i8);
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, anvil_type_void(ctx), &pair_p, 1, false));
    const anvil_param_attr_t by_value = ANVIL_PARAM_BYVAL;
    anvil_func_t *consume = anvil_func_declare(module, "consume", anvil_type_func_attrs(ctx, i32, &pair_p, &by_value, 1, false, ANVIL_CC_DEFAULT));
    anvil_value_t *other = anvil_module_add_global(module, "other", pair, ANVIL_LINK_EXTERNAL);
    anvil_type_t *address_int = pair_p->size == 8 ? i64 : i32;
    anvil_value_t *address = anvil_module_add_global(module, "address", address_int, ANVIL_LINK_EXTERNAL);
    anvil_type_t *wide = anvil_type_named_struct(ctx, "wide");
    const size_t wide_align[] = {8};
    anvil_type_struct_set_body_aligned(wide, &i32, wide_align, 1);
    anvil_type_t *aligned_params[] = {i32, anvil_type_ptr(ctx, wide)};
    const anvil_param_attr_t aligned_attrs[] = {ANVIL_PARAM_PLAIN, ANVIL_PARAM_BYVAL};
    funcs[IN_PLACE_ALIGNED] = anvil_func_create(module, in_place_names[IN_PLACE_ALIGNED],
                                                anvil_type_func_attrs(ctx, i32, aligned_params, aligned_attrs, 2, false, ANVIL_CC_DEFAULT), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, funcs[IN_PLACE_ALIGNED]->entry);
    anvil_value_t *field = anvil_build_struct_gep(ctx, wide, anvil_func_get_param(funcs[IN_PLACE_ALIGNED], 1), 0, "field.at");
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, field, "field"));
    for (size_t f = 0; f < IN_PLACE_ALIGNED; f++) {
        funcs[f] = anvil_func_create(module, in_place_names[f], f == IN_PLACE_FORWARD ? forward_type : type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, funcs[f]->entry);
        anvil_value_t *x = anvil_func_get_param(funcs[f], IN_PLACE_REGISTERS), *unused = NULL;
        anvil_value_t *first = anvil_build_struct_gep(ctx, pair, x, 0, "first.at");
        anvil_value_t *second = anvil_build_struct_gep(ctx, pair, x, 1, "second.at");
        if (f == IN_PLACE_WRITES)
            anvil_build_store(ctx, anvil_const_i32(ctx, 7), first);
        if (f == IN_PLACE_ESCAPES)
            anvil_build_call_checked(ctx, anvil_func_get_value(touch), &x, 1, "", &unused);
        if (f == IN_PLACE_LEAKS)
            anvil_build_store(ctx, anvil_build_bitcast(ctx, x, address_int, "bits"), address);
        anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i32, first, "a"), anvil_build_load(ctx, i32, second, "b"), "sum");
        if (f == IN_PLACE_COPIES) {
            anvil_value_t *bytes = anvil_build_bitcast(ctx, x, ptr_i8, "bytes");
            anvil_build_mem_copy(ctx, other, bytes, anvil_const_i64(ctx, 8), NULL);
            sum = anvil_build_add(ctx, sum, anvil_build_mem_compare(ctx, bytes, other, anvil_const_i64(ctx, 8), NULL, "order"), "total");
        }
        if (f == IN_PLACE_COMPARES)
            sum = anvil_build_add(ctx, sum, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_null(ctx, pair_p), "same"), i32, "same.int"), "total");
        if (f != IN_PLACE_FORWARD) {
            anvil_build_ret(ctx, sum);
            continue;
        }
        anvil_value_t *consumed = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(consume), &x, 1, "consumed", &consumed);
        sum = anvil_build_add(ctx, sum, consumed, "total");
        anvil_value_t *args[IN_PLACE_REGISTERS + 1];
        for (size_t p = 0; p < IN_PLACE_REGISTERS; p++)
            args[p] = anvil_func_get_param(funcs[f], p);
        args[IN_PLACE_REGISTERS] = anvil_build_sext(ctx, sum, i64, "wide");
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, IN_PLACE_REGISTERS + 1, "result", &result);
        anvil_build_ret(ctx, result);
    }
    return module;
}

/* After seven i64 arguments, a BYVAL { i64, i64, i64 } that starts in the
 * last argument register and ends on the stack (64-bit PowerPC splits it)
 * is copied, never read in place; a BYVAL { i64, i64 } that skips that
 * register (ARM64 places a composite whole) is read in place. */
static void test_byval_straddle(anvil_arch_t arch, size_t words, bool in_place)
{
    char message[160];
    char error[256] = "";
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "straddle") : NULL;
    anvil_type_t *i64 = ctx ? anvil_type_i64(ctx) : NULL;
    anvil_type_t *fields[] = {i64, i64, i64};
    anvil_type_t *record = module ? anvil_type_struct(ctx, "record", fields, words) : NULL;
    anvil_type_t *params[8];
    anvil_param_attr_t attrs[8];
    for (size_t p = 0; p < 7; p++) {
        params[p] = i64;
        attrs[p] = ANVIL_PARAM_PLAIN;
    }
    params[7] = record ? anvil_type_ptr(ctx, record) : NULL;
    attrs[7] = ANVIL_PARAM_BYVAL;
    anvil_func_t *func = params[7] ? anvil_func_create(module, "straddle", anvil_type_func_attrs(ctx, i64, params, attrs, 8, false, ANVIL_CC_DEFAULT),
                                                       ANVIL_LINK_EXTERNAL)
                                   : NULL;
    anvil_mir_func_t *mir = NULL;
    if (func) {
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *sum = anvil_func_get_param(func, 6);
        for (size_t w = 0; w < words; w++) {
            anvil_value_t *at = anvil_build_struct_gep(ctx, record, anvil_func_get_param(func, 7), (unsigned)w, "word.at");
            sum = anvil_build_add(ctx, sum, anvil_build_load(ctx, i64, at, "word"), "sum");
        }
        anvil_build_ret(ctx, sum);
        mir = lower(arch, func);
    }
    bool valid = mir && anvil_mir_verify(mir, error, sizeof(error));
    snprintf(message, sizeof(message), "arch %d: a record of %zu words after seven lowers into valid MachineIR (%s)", (int)arch, words, error);
    CHECK(valid, message);
    size_t incoming = 0;
    for (size_t slot = 0; valid && slot < anvil_mir_num_frame_slots(mir); slot++) {
        anvil_mir_frame_slot_info_t info;
        incoming += anvil_mir_get_frame_slot_info(mir, (int)slot, &info) && info.incoming;
    }
    snprintf(message, sizeof(message), "arch %d: a record of %zu words after seven is read in place: %s", (int)arch, words, in_place ? "yes" : "no");
    CHECK(!valid || incoming == (in_place ? 1u : 0u), message);
    anvil_mir_func_destroy(mir);
    if (module)
        anvil_module_destroy(module);
    if (ctx)
        anvil_ctx_destroy(ctx);
}

static anvil_ctx_t *in_place_context(const in_place_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (ctx && test->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, test->abi) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    if (ctx)
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    return ctx;
}

static void test_byval_in_place(const in_place_case_t *test)
{
    char message[240];
    char error[256] = "";
    anvil_ctx_t *ctx = in_place_context(test);
    anvil_func_t *funcs[IN_PLACE_FUNCS];
    anvil_module_t *module = ctx ? in_place_module(ctx, funcs) : NULL;
    bool verified = module && anvil_module_verify(module, error, sizeof(error));
    snprintf(message, sizeof(message), "the in-place module verifies (%s)", error);
    CHECK(verified, message);
    for (size_t f = 0; module && f < IN_PLACE_FUNCS; f++) {
        bool only_read = f == IN_PLACE_READS || f == IN_PLACE_COPIES || f == IN_PLACE_FORWARD || f == IN_PLACE_ALIGNED;
        size_t last = f == IN_PLACE_ALIGNED ? 1 : IN_PLACE_REGISTERS;
        snprintf(message, sizeof(message), "%s: the analysis sees whether the function only reads its argument", in_place_names[f]);
        CHECK(anvil_memory_only_read(funcs[f], anvil_func_get_param(funcs[f], last)) == only_read, message);
        if (f == IN_PLACE_COPIES)
            continue;
        anvil_mir_func_t *mir = lower(test->arch, funcs[f]);
        bool valid = mir && anvil_mir_verify(mir, error, sizeof(error));
        snprintf(message, sizeof(message), "arch %d abi %d %s: lowers into valid MachineIR (%s)", (int)test->arch, (int)test->abi, in_place_names[f], error);
        CHECK(valid, message);
        size_t incoming = 0;
        for (size_t slot = 0; valid && slot < anvil_mir_num_frame_slots(mir); slot++) {
            anvil_mir_frame_slot_info_t info;
            incoming += anvil_mir_get_frame_slot_info(mir, (int)slot, &info) && info.incoming;
        }
        bool expected = test->in_memory && only_read && f != IN_PLACE_ALIGNED;
        snprintf(message, sizeof(message), "arch %d abi %d %s: the argument is read in place: %s (%zu incoming slots)", (int)test->arch, (int)test->abi,
                 in_place_names[f], expected ? "yes" : "no", incoming);
        CHECK(!valid || incoming == (expected ? 1u : 0u), message);
        snprintf(message, sizeof(message), "arch %d abi %d %s: no frame bytes of its own for the argument", (int)test->arch, (int)test->abi, in_place_names[f]);
        CHECK(!valid || !expected || f == IN_PLACE_FORWARD || !anvil_mir_has_local_frame_slots(mir), message);
        bool tail = false;
        for (size_t index = 0; valid && index < anvil_mir_num_instrs(mir); index++) {
            anvil_mir_instr_info_t info;
            tail |= anvil_mir_get_instr_info(mir, index, &info) && info.op == ANVIL_MIR_OP_CALL && info.tail;
        }
        snprintf(message, sizeof(message), "arch %d abi %d %s: no sibling call", (int)test->arch, (int)test->abi, in_place_names[f]);
        CHECK(!valid || !tail, message);
        anvil_mir_func_destroy(mir);
    }
    char *assembly = NULL;
    size_t length = 0;
    snprintf(message, sizeof(message), "arch %d abi %d: the in-place module compiles", (int)test->arch, (int)test->abi);
    CHECK(module && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly, message);
    free(assembly);
    if (module)
        anvil_module_destroy(module);
    if (ctx)
        anvil_ctx_destroy(ctx);

    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 4000; allowance++) {
        ctx = in_place_context(test);
        module = ctx ? in_place_module(ctx, funcs) : NULL;
        if (!module)
            break;
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_mir_func_t *mir = lower(test->arch, funcs[IN_PLACE_READS]);
        anvil_test_disable_alloc_fail(ctx);
        completed = mir != NULL;
        bool valid = !mir || anvil_mir_verify(mir, error, sizeof(error));
        snprintf(message, sizeof(message), "arch %d abi %d: MachineIR verifies after an allocation failure at %zu (%s)", (int)test->arch, (int)test->abi,
                 allowance, error);
        CHECK(valid, message);
        anvil_mir_func_destroy(mir);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    snprintf(message, sizeof(message), "arch %d abi %d: the in-place lowering completes", (int)test->arch, (int)test->abi);
    CHECK(completed, message);
}

/* A leaf reading its ninth and tenth word arguments, and the second word
 * of a by-value record after them where the target leaves it in the
 * caller's area, needs no frame record: it reads the area from the stack
 * pointer, at `ninth`, `tenth` and `record` (NULL: no record), and prints
 * no `frame` instruction.  The same function calling out keeps its frame
 * and reads the ninth at `framed`; reading a word of a three-word record
 * at a variable index instead, the leaf addresses it from the stack pointer
 * as `indexed` (NULL: not checked, where the target copies such a record or
 * passes it by reference). */
typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    const char *ninth, *tenth, *record, *frame, *framed, *indexed;
} frameless_case_t;

enum { FRAMELESS_WORDS = 10 };

/* The function's assembly (NULL: it did not compile), calling a void
 * function before it returns when `call` is set, reading the word of a
 * three-word record the first argument's low bit picks when `indexed` is. */
static char *frameless_assembly(const frameless_case_t *test, bool call, bool indexed)
{
    in_place_case_t context = {test->arch, test->abi, true};
    anvil_ctx_t *ctx = in_place_context(&context);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "frameless") : NULL;
    anvil_type_t *word = ctx ? anvil_type_int_of_width(ctx, (unsigned)(8 * anvil_ctx_get_arch_info(ctx)->ptr_size), true) : NULL;
    anvil_type_t *fields[] = {word, word, word};
    anvil_type_t *record = module ? anvil_type_struct(ctx, "words", fields, indexed ? 3 : 2) : NULL;
    anvil_type_t *params[FRAMELESS_WORDS + 1];
    anvil_param_attr_t attrs[FRAMELESS_WORDS + 1];
    size_t count = test->record ? FRAMELESS_WORDS + 1 : FRAMELESS_WORDS;
    for (size_t p = 0; p < FRAMELESS_WORDS; p++) {
        params[p] = word;
        attrs[p] = ANVIL_PARAM_PLAIN;
    }
    params[FRAMELESS_WORDS] = record ? anvil_type_ptr(ctx, record) : NULL;
    attrs[FRAMELESS_WORDS] = ANVIL_PARAM_BYVAL;
    anvil_type_t *type = word && params[FRAMELESS_WORDS] ? anvil_type_func_attrs(ctx, word, params, attrs, count, false, ANVIL_CC_DEFAULT) : NULL;
    anvil_type_t *touch_type = type ? anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false) : NULL;
    anvil_func_t *touch = touch_type ? anvil_func_declare(module, "touch", touch_type) : NULL;
    anvil_func_t *func = touch ? anvil_func_create(module, "frameless", type, ANVIL_LINK_EXTERNAL) : NULL;
    char *assembly = NULL;
    size_t length = 0;
    if (func) {
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *value = anvil_build_sub(ctx, anvil_func_get_param(func, 8), anvil_func_get_param(func, 9), "difference");
        if (test->record) {
            anvil_value_t *base = anvil_func_get_param(func, FRAMELESS_WORDS), *at = NULL;
            if (indexed) {
                anvil_value_t *one = anvil_ctx_get_arch_info(ctx)->ptr_size == 4 ? anvil_const_i32(ctx, 1) : anvil_const_i64(ctx, 1);
                anvil_value_t *index = anvil_build_and(ctx, anvil_func_get_param(func, 0), one, "index");
                anvil_value_t *words = anvil_build_bitcast(ctx, base, anvil_type_ptr(ctx, word), "words");
                at = anvil_build_gep(ctx, word, words, &index, 1, "word.at");
            } else {
                at = anvil_build_struct_gep(ctx, record, base, 1, "second.at");
            }
            value = anvil_build_add(ctx, value, anvil_build_load(ctx, word, at, "second"), "sum");
        }
        bool called = !call || anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "", NULL);
        anvil_build_ret(ctx, value);
        if (!called)
            func = NULL;
    }
    if (func && (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK || !assembly)) {
        free(assembly);
        assembly = NULL;
    }
    if (module)
        anvil_module_destroy(module);
    if (ctx)
        anvil_ctx_destroy(ctx);
    return assembly;
}

static void test_frameless_incoming(const frameless_case_t *test)
{
    char message[240];
    char *assembly = frameless_assembly(test, false, false);
    snprintf(message, sizeof(message), "arch %d abi %d: the frameless leaf compiles", (int)test->arch, (int)test->abi);
    CHECK(assembly, message);
    snprintf(message, sizeof(message), "arch %d abi %d: no frame record (%s), arguments at %s and %s, the record's word at %s", (int)test->arch,
             (int)test->abi, test->frame, test->ninth, test->tenth, test->record ? test->record : "none");
    bool frameless = assembly && !strstr(assembly, test->frame) && strstr(assembly, test->ninth) && strstr(assembly, test->tenth) &&
                     (!test->record || strstr(assembly, test->record));
    CHECK(!assembly || frameless, message);
    if (assembly && !frameless)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);

    assembly = frameless_assembly(test, true, false);
    snprintf(message, sizeof(message), "arch %d abi %d: calling out, the function keeps its frame (%s) and reads the ninth at %s", (int)test->arch,
             (int)test->abi, test->frame, test->framed);
    bool framed = assembly && strstr(assembly, test->frame) && strstr(assembly, test->framed);
    CHECK(framed, message);
    if (assembly && !framed)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    if (!test->indexed)
        return;

    assembly = frameless_assembly(test, false, true);
    snprintf(message, sizeof(message), "arch %d abi %d: no frame record (%s), the record's address taken as %s", (int)test->arch, (int)test->abi,
             test->frame, test->indexed);
    bool addressed = assembly && !strstr(assembly, test->frame) && strstr(assembly, test->indexed);
    CHECK(addressed, message);
    if (assembly && !addressed)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
}

typedef struct {
    anvil_arch_t arch;
    anvil_abi_t abi;
    int variant; /* the mainframe variant; -1 elsewhere */
    /* The save copies the stack pointer to a register (between the save's
     * prefix and suffix); the restore copies that register back, then the
     * restore's tail when there is one.  The frame register (NULL: none)
     * takes such copies in the prologue and the epilogue, so it is not the
     * save's register. */
    const char *save_prefix, *save_suffix, *restore_prefix, *restore_suffix, *restore_tail, *frame_reg;
} stack_target_t;

static const stack_target_t stack_targets[] = {
    {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, -1, "\tmovq %rsp, ", "\n", "\tmovq ", ", %rsp\n", NULL, "%rbp"},
    {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, -1, "\tmovq %rsp, ", "\n", "\tmovq ", ", %rsp\n", NULL, "%rbp"},
    {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, -1, "\tmovq %rsp, ", "\n", "\tmovq ", ", %rsp\n", NULL, "%rbp"},
    {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, -1, "\tmovl %esp, ", "\n", "\tmovl ", ", %esp\n", NULL, "%ebp"},
    {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, -1, "\tmov ", ", sp\n", "\tmov sp, ", "\n", NULL, "x29"},
    {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, -1, "\tmov ", ", sp\n", "\tmov sp, ", "\n", NULL, "x29"},
    {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, -1, "\tmr ", ", %r1\n", "\tmr %r1, ", "\n", NULL, "%r12"},
    {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, -1, "\tmr ", ", %r1\n", "\tmr %r1, ", "\n", NULL, "%r12"},
    {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, -1, "\tmr ", ", %r1\n", "\tmr %r1, ", "\n", NULL, "%r12"},
    {ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT, ANVIL_MAINFRAME_VARIANT_S370, "         LR    ", ",R13\n", "         LR    R13,", "\n",
     "         ST    R13,8(,R11)\n", NULL},
    {ANVIL_ARCH_S370_XA, ANVIL_ABI_DEFAULT, ANVIL_MAINFRAME_VARIANT_S370_XA, "         LR    ", ",R13\n", "         LR    R13,", "\n",
     "         ST    R13,8(,R11)\n", NULL},
    {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_MAINFRAME_VARIANT_S390, "         LR    ", ",R13\n", "         LR    R13,", "\n",
     "         ST    R13,8(,R11)\n", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_MAINFRAME_VARIANT_ZARCH, "         LGR   ", ",R13\n", "         LGR   R13,", "\n",
     "         STG   R13,16(,R11)\n", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX, "\tlgr\t", ",%r15\n", "\tlgr\t%r15,", "\n", NULL, "%r11"},
    {ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, -1, "\tmove.l %sp,", "\n", "\tmove.l ", ",%sp\n", NULL, "%fp"},
};

static anvil_mir_func_t *lower_stack_target(const stack_target_t *target, anvil_func_t *func)
{
    if (target->variant >= 0)
        return anvil_mainframe_lower_func_to_mir(func, (anvil_mainframe_variant_t)target->variant);
    return lower(target->arch, func);
}

/* Index of the first instruction of `op` (its block in *block), SIZE_MAX
 * if none. */
static size_t first_op(const anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_block_t *block)
{
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(mir, i, &info) && info.op == op) {
            *block = info.block;
            return i;
        }
    }
    return SIZE_MAX;
}

/* void loop(long n, long rounds) { for (long i = 0; i < rounds; i++) {
 * saved = stack_save; stack_save (unused); char *area = alloca n;
 * *area = 1; sink(area); stack_restore saved; } } */
static anvil_module_t *build_stack_loop(anvil_ctx_t *ctx, anvil_func_t **out)
{
    anvil_module_t *module = anvil_module_create(ctx, "stack");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *bytes = anvil_type_ptr(ctx, i8);
    anvil_type_t *sink_type = anvil_type_func(ctx, anvil_type_void(ctx), &bytes, 1, false);
    anvil_type_t *params[] = {i64, i64};
    anvil_func_t *sink = anvil_func_declare(module, "sink", sink_type);
    anvil_func_t *func = anvil_func_create(module, "loop", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *head = anvil_block_create(func, "head"), *body = anvil_block_create(func, "body"), *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *counter = anvil_build_alloca(ctx, i64, "i");
    anvil_build_store(ctx, anvil_const_i64(ctx, 0), counter);
    anvil_build_br(ctx, head);
    anvil_set_insert_point(ctx, head);
    anvil_value_t *i = anvil_build_load(ctx, i64, counter, "iv");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 1), "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *saved = anvil_build_stack_save(ctx, "saved");
    anvil_build_stack_save(ctx, "unused");
    anvil_value_t *area = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(func, 0), "area");
    anvil_build_store(ctx, anvil_const_i8(ctx, 1), area);
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &area, 1, NULL, NULL);
    CHECK(anvil_build_stack_restore(ctx, saved), "a stack restore of a saved extent builds");
    anvil_build_store(ctx, anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "next"), counter);
    anvil_build_br(ctx, head);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret_void(ctx);
    *out = func;
    return module;
}

static void test_stack_restore(const stack_target_t *target, bool optimize)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->abi != ANVIL_ABI_DEFAULT)
        CHECK(anvil_ctx_set_abi(ctx, target->abi) == ANVIL_OK, "the ABI is selectable");
    anvil_func_t *func = NULL;
    anvil_module_t *module = build_stack_loop(ctx, &func);
    char message[200];
    char name[64];
    snprintf(name, sizeof(name), "%s%s", anvil_ctx_get_arch_info(ctx)->name,
             target->abi == ANVIL_ABI_WIN64 ? " Win64" : target->abi == ANVIL_ABI_DARWIN ? " Darwin" : target->abi == ANVIL_ABI_SYSV ? " SysV" : "");

    char *ir = anvil_module_to_string(module);
    snprintf(message, sizeof(message), "%s: the IR prints the save and the restore", name);
    CHECK(ir && strstr(ir, "stack_save") && strstr(ir, "stack_restore"), message);
    free(ir);

    /* In the MIR the save, the allocation and the restore share the loop's
     * body, in that order: each iteration gives its storage back. */
    if (!optimize) {
        anvil_mir_func_t *mir = lower_stack_target(target, func);
        anvil_mir_block_t save_block = ANVIL_MIR_NO_BLOCK, alloca_block = ANVIL_MIR_NO_BLOCK, restore_block = ANVIL_MIR_NO_BLOCK;
        size_t save_at = mir ? first_op(mir, ANVIL_MIR_OP_STACK_SAVE, &save_block) : SIZE_MAX;
        size_t alloca_at = mir ? first_op(mir, ANVIL_MIR_OP_DYN_ALLOCA, &alloca_block) : SIZE_MAX;
        size_t restore_at = mir ? first_op(mir, ANVIL_MIR_OP_STACK_RESTORE, &restore_block) : SIZE_MAX;
        snprintf(message, sizeof(message), "%s: save, allocation and restore follow one another in the loop's body", name);
        CHECK(restore_at != SIZE_MAX && save_at < alloca_at && alloca_at < restore_at && save_block == alloca_block && alloca_block == restore_block,
              message);
        snprintf(message, sizeof(message), "%s: a function that restores the stack moves its stack pointer", name);
        CHECK(mir && anvil_mir_moves_stack_pointer(mir) && anvil_mir_needs_frame_record(mir), message);
        anvil_mir_func_destroy(mir);
    }

    if (optimize)
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    snprintf(message, sizeof(message), "%s%s: the loop compiles: %s", name, optimize ? " -O2" : "", built ? "" : anvil_ctx_get_error(ctx));
    CHECK(built, message);

    /* A register other than the frame's that a copy of the stack pointer
     * writes is the one a restore after it reads. */
    bool restored = false;
    for (const char *save = built ? strstr(assembly, target->save_prefix) : NULL; save && !restored; save = strstr(save + 1, target->save_prefix)) {
        const char *reg = save + strlen(target->save_prefix);
        const char *reg_end = strstr(reg, target->save_suffix);
        char restore[96];
        if (!reg_end || reg_end - reg >= 16)
            continue;
        if (target->frame_reg && (size_t)(reg_end - reg) == strlen(target->frame_reg) && strncmp(reg, target->frame_reg, (size_t)(reg_end - reg)) == 0)
            continue;
        snprintf(restore, sizeof(restore), "%s%.*s%s%s", target->restore_prefix, (int)(reg_end - reg), reg, target->restore_suffix,
                 target->restore_tail ? target->restore_tail : "");
        restored = strstr(save, restore) != NULL;
    }
    snprintf(message, sizeof(message), "%s%s: the stack pointer is saved and set back from the same register", name, optimize ? " -O2" : "");
    CHECK(restored, message);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* DCE removes an unused save and keeps the restore and the save it reads;
 * a restore of what is not an i8* is refused. */
static void test_stack_restore_ir(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_func_t *func = NULL;
    anvil_module_t *module = build_stack_loop(ctx, &func);
    char error[256];
    CHECK(anvil_func_verify(func, error, sizeof(error)), "the loop verifies");
    CHECK(anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR, "DCE runs");
    size_t saves = 0, restores = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            saves += instr->op == ANVIL_OP_STACK_SAVE;
            restores += instr->op == ANVIL_OP_STACK_RESTORE;
        }
    }
    CHECK(saves == 1 && restores == 1, "DCE removes the unused save, keeps the restore and the save it reads");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *count = anvil_build_alloca(ctx, anvil_type_i64(ctx), "count");
    CHECK(!anvil_build_stack_restore(ctx, count), "a stack restore of an i64* is refused");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Two saves around nested allocations read different extents: CSE and GVN
 * keep both, and each restore keeps its own. */
static void test_stack_saves_kept_apart(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "nested");
    anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *bytes = anvil_type_ptr(ctx, i8);
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &bytes, 1, false));
    anvil_func_t *func = anvil_func_create(module, "nested", anvil_type_func(ctx, anvil_type_void(ctx), &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *outer_saved = anvil_build_stack_save(ctx, "outer.saved");
    anvil_value_t *outer = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(func, 0), "outer");
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &outer, 1, NULL, NULL);
    anvil_value_t *inner_saved = anvil_build_stack_save(ctx, "inner.saved");
    anvil_value_t *inner = anvil_build_alloca_dyn(ctx, i8, anvil_func_get_param(func, 0), "inner");
    anvil_build_call_checked(ctx, anvil_func_get_value(sink), &inner, 1, NULL, NULL);
    anvil_build_stack_restore(ctx, inner_saved);
    anvil_build_stack_restore(ctx, outer_saved);
    anvil_build_ret_void(ctx);
    CHECK(anvil_pass_cse(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_gvn(func) != ANVIL_PASS_RUN_ERROR, "CSE and GVN run");
    CHECK(anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR, "DCE runs");
    anvil_instr_t *saves[2] = {NULL, NULL}, *restores[2] = {NULL, NULL};
    size_t num_saves = 0, num_restores = 0;
    for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next) {
        if (instr->op == ANVIL_OP_STACK_SAVE && num_saves < 2)
            saves[num_saves++] = instr;
        else if (instr->op == ANVIL_OP_STACK_RESTORE && num_restores < 2)
            restores[num_restores++] = instr;
    }
    CHECK(num_saves == 2 && num_restores == 2, "both saves and both restores stay");
    CHECK(num_saves == 2 && num_restores == 2 && restores[0]->operands[0] == saves[1]->result && restores[1]->operands[0] == saves[0]->result,
          "each restore reads its own save");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A packed struct global takes no alignment directive. */
static void test_packed_global(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "globals");
    anvil_type_t *fields[] = {anvil_type_i8(ctx), anvil_type_i32(ctx)};
    anvil_module_add_global(module, "wide", anvil_type_i64(ctx), ANVIL_LINK_EXTERNAL);
    anvil_module_add_global(module, "packed", anvil_type_literal_struct(ctx, fields, 2, true), ANVIL_LINK_EXTERNAL);
    char *assembly = NULL;
    size_t length = 0;
    char message[128];
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *start = built ? strstr(assembly, "\t.globl packed\n") : NULL;
    const char *label = start ? strstr(start, "packed:") : NULL;
    const char *align = start ? strstr(start, ".p2align") : NULL;
    snprintf(message, sizeof(message), "arch %d: a packed struct global is byte aligned", (int)arch);
    CHECK(label && (!align || align > label), message);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++)
        test_frame_objects(&targets[t]);
    static const register_case_t register_cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, 0xf}, {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, 0x5}, {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, 0xf},
        {ANVIL_ARCH_X86, ANVIL_ABI_DARWIN, 0x5},     {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, 0xf},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, 0xf},   {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, 0xf}, {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, 0},
        {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, 0},    {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, 0},       {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, 0x5},
        {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, 0},     {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, 0},     {ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT, 0x5},
    };
    for (size_t c = 0; c < sizeof(register_cases) / sizeof(register_cases[0]); c++)
        test_aggregate_registers(&register_cases[c]);
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++)
        test_unconverted_accesses(targets[t].arch, ANVIL_CPU_GENERIC, targets[t].arch != ANVIL_ARCH_M68K);
    test_unconverted_accesses(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, false);
    test_unconverted_accesses(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68000, true);
    static const in_place_case_t in_place_cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, true}, {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, true}, {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, true},
        {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, true},    {ANVIL_ARCH_X86, ANVIL_ABI_WIN64, true},    {ANVIL_ARCH_X86, ANVIL_ABI_DARWIN, true},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, true},  {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, true},  {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, true},
        {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, true}, {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, false}, {ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, false},
        {ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, false},
    };
    for (size_t c = 0; c < sizeof(in_place_cases) / sizeof(in_place_cases[0]); c++)
        test_byval_in_place(&in_place_cases[c]);
    test_byval_straddle(ANVIL_ARCH_PPC64, 3, false);
    test_byval_straddle(ANVIL_ARCH_PPC64LE, 3, false);
    test_byval_straddle(ANVIL_ARCH_ARM64, 2, true);
    static const frameless_case_t frameless_cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT, " 24(%rsp)", " 32(%rsp)", " 48(%rsp)", "%rbp", " 32(%rbp)", " 40(%rsp,%"},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_DARWIN, " 24(%rsp)", " 32(%rsp)", " 48(%rsp)", "%rbp", " 32(%rbp)", " 40(%rsp,%"},
        {ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, " 72(%rsp)", " 80(%rsp)", NULL, "%rbp", " 128(%rbp)", NULL},
        {ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, " 36(%esp)", " 40(%esp)", " 48(%esp)", "subl $", " 48(%esp)", " 44(%esp,%"},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT, "[sp, #0]", "[sp, #8]", "[sp, #24]", "x29", "[x29, #16]", NULL},
        {ANVIL_ARCH_ARM64, ANVIL_ABI_DARWIN, "[sp, #0]", "[sp, #8]", "[sp, #24]", "x29", "[x29, #16]", NULL},
        {ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT, ", 112(%r1)", ", 120(%r1)", ", 136(%r1)", "stdu", ", 224(%r1)", NULL},
        {ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT, ", 96(%r1)", ", 104(%r1)", ", 120(%r1)", "stdu", ", 144(%r1)", NULL},
        {ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT, ", 8(%r1)", ", 12(%r1)", NULL, "stwu", ", 40(%r1)", NULL},
    };
    for (size_t c = 0; c < sizeof(frameless_cases) / sizeof(frameless_cases[0]); c++)
        test_frameless_incoming(&frameless_cases[c]);
    test_packed_global(ANVIL_ARCH_X86_64);
    test_packed_global(ANVIL_ARCH_X86);
    test_packed_global(ANVIL_ARCH_ARM64);
    test_packed_global(ANVIL_ARCH_PPC64LE);
    for (size_t t = 0; t < sizeof(stack_targets) / sizeof(stack_targets[0]); t++) {
        test_stack_restore(&stack_targets[t], false);
        test_stack_restore(&stack_targets[t], true);
    }
    test_stack_restore_ir();
    test_stack_saves_kept_apart();
    test_packed_global(ANVIL_ARCH_M68K);
    if (failures) {
        fprintf(stderr, "%d frame object regression check(s) failed\n", failures);
        return 1;
    }
    printf("frame object regression tests passed\n");
    return 0;
}
