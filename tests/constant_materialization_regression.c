/* Constants and global addresses in registers, on every target: floating
 * constants from one literal pool per function (their exact bit patterns:
 * -0.0, denormals, NaN payloads), zero and encodable values without memory,
 * integer constants in the fewest instructions, a global's address whose
 * low part each access adds itself when the access's form reaches the
 * address (alignment included; never an address read from the GOT), a
 * function larger than any PC-relative literal load reaches, and symbols
 * named like registers. */
#include <anvil/anvil.h>
#include <anvil/anvil_cpu.h>
#include <anvil/anvil_opt.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/host.h"

static int failures;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "[FAIL] %s\n", (m)); failures++; } } while (0)

enum { MAX_PATTERNS = 24 };

typedef struct {
    const char *name;
    anvil_arch_t arch;
    int cpu;                  /* anvil_cpu_model_t, or -1 for the default */
    anvil_fp_format_t fp;     /* ANVIL_FP_IEEE754 unless the case says otherwise */
    const char *cross_target; /* host cross-assembler target, NULL to skip */
    const char *present[MAX_PATTERNS];
    const char *absent[MAX_PATTERNS];
    anvil_abi_t abi;           /* ANVIL_ABI_DEFAULT unless the case says otherwise */
    anvil_reloc_model_t reloc; /* likewise ANVIL_RELOC_DEFAULT */
} target_case_t;

static anvil_value_t *f64_bits(anvil_ctx_t *ctx, uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return anvil_const_f64(ctx, value);
}

static anvil_value_t *f32_bits(anvil_ctx_t *ctx, uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return anvil_const_f32(ctx, value);
}

static void constant_function(anvil_ctx_t *ctx, anvil_module_t *mod, const char *name, anvil_type_t *type, anvil_value_t *value)
{
    anvil_func_t *fn = anvil_func_create(mod, name, anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, value);
}

/* A function of one `param` returning `ret`, its entry the insertion point. */
static anvil_func_t *unary_function(anvil_ctx_t *ctx, anvil_module_t *mod, const char *name, anvil_type_t *ret, anvil_type_t *param)
{
    anvil_type_t *params[] = { param };
    anvil_func_t *fn = anvil_func_create(mod, name, anvil_type_func(ctx, ret, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    return fn;
}

/* Stores of every width, extending loads and a stored constant: the
 * relative-long forms of SystemZ z10, the low parts elsewhere. */
static void access_functions(anvil_ctx_t *ctx, anvil_module_t *mod, anvil_value_t *word, anvil_value_t *wide, anvil_value_t *half)
{
    anvil_type_t *i16 = anvil_type_i16(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *void_type = anvil_type_void(ctx);
    anvil_func_t *fn = unary_function(ctx, mod, "write_wide", void_type, i64);
    anvil_build_store(ctx, anvil_func_get_param(fn, 0), wide);
    anvil_build_ret_void(ctx);
    fn = unary_function(ctx, mod, "write_half", void_type, i16);
    anvil_build_store(ctx, anvil_func_get_param(fn, 0), half);
    anvil_build_ret_void(ctx);
    fn = anvil_func_create(mod, "write_seven", anvil_type_func(ctx, void_type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_store(ctx, anvil_const_i32(ctx, 7), word);
    anvil_build_ret_void(ctx);
    fn = anvil_func_create(mod, "read_word_wide", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_sext(ctx, anvil_build_load(ctx, anvil_type_i32(ctx), word, "w"), i64, "wx"));
    fn = anvil_func_create(mod, "read_half_unsigned", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_load(ctx, i16, half, "h"), i64, "hx"));
}

/* Readers that are not accesses: the address passed to a call keeps the
 * whole address in a register, and a word constant above INT32_MAX passed
 * as an unsigned argument keeps its zero-extended value. */
static void escaping_functions(anvil_ctx_t *ctx, anvil_module_t *mod, anvil_value_t *word)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *void_type = anvil_type_void(ctx);
    anvil_value_t *address[] = { anvil_const_symbol_addr(word) };
    anvil_type_t *pointer_param[] = { anvil_value_get_type(address[0]) };
    anvil_type_t *word_param[] = { u32 };
    anvil_func_t *keep = anvil_func_declare(mod, "keep_address", anvil_type_func(ctx, void_type, pointer_param, 1, false));
    anvil_func_t *take = anvil_func_declare(mod, "take_word", anvil_type_func(ctx, void_type, word_param, 1, false));
    anvil_value_t *none = NULL;
    anvil_func_t *fn = anvil_func_create(mod, "read_and_keep", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *value = anvil_build_load(ctx, i32, word, "w");
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(keep), address, 1, "kept", &none), "the address should be passed");
    anvil_build_ret(ctx, value);
    fn = anvil_func_create(mod, "pass_word", anvil_type_func(ctx, void_type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *argument[] = { anvil_const_u32(ctx, 0x9e3779b9u) };
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(take), argument, 1, "taken", &none), "the word should be passed");
    anvil_build_ret_void(ctx);
}

/* An FP constant inside a loop: the target's cost of building it decides
 * whether it leaves the loop (anvil_mir_hoist_loop_constants). */
static void loop_function(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *f64 = anvil_type_f64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_func_t *fn = unary_function(ctx, mod, "sum_constant", f64, i32);
    anvil_block_t *entry = anvil_func_get_entry(fn);
    anvil_block_t *header = anvil_block_create(fn, "header");
    anvil_block_t *body = anvil_block_create(fn, "body");
    anvil_block_t *done = anvil_block_create(fn, "done");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *sum = anvil_build_phi(ctx, f64, "sum");
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(sum, anvil_const_f64(ctx, 0.0), entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(fn, 0), "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_phi_add_incoming(i, anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next"), body);
    anvil_phi_add_incoming(sum, anvil_build_fadd(ctx, sum, anvil_const_f64(ctx, 0.1), "added"), body);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, sum);
}

/* Functions and a global named like registers of some target, defined,
 * called (declared here, so no call is inlined) and read: each assembler
 * must still read them as symbols. */
static void register_named_functions(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    static const char *const defined[] = { "x1", "r1" };
    static const char *const called[] = { "w0", "r3", "f15", "eax", "vg", "fpcr" };
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *signature = anvil_type_func(ctx, i32, NULL, 0, false);
    for (size_t i = 0; i < sizeof(defined) / sizeof(defined[0]); i++) {
        anvil_func_t *fn = anvil_func_create(mod, defined[i], signature, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_build_ret(ctx, anvil_const_i32(ctx, (int32_t)i + 1));
    }
    anvil_value_t *sp = anvil_module_add_global(mod, "sp", i32, ANVIL_LINK_EXTERNAL);
    anvil_func_t *fn = anvil_func_create(mod, "call_registers", signature, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *sum = anvil_build_load(ctx, i32, sp, "sp");
    for (size_t i = 0; i < sizeof(called) / sizeof(called[0]); i++) {
        anvil_value_t *result = NULL;
        anvil_func_t *callee = anvil_func_declare(mod, called[i], signature);
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "r", &result) && result, "a register-named callee should be called");
        sum = anvil_build_add(ctx, sum, result, "sum");
    }
    anvil_build_ret(ctx, sum);
}

/* Forty constants the pool must hold, each read twice: one entry apiece,
 * numbered in the order of first use. */
static void many_constants_function(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    enum { CONSTANTS = 40 };
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_func_t *fn = unary_function(ctx, mod, "many", f64, f64);
    anvil_value_t *value = anvil_func_get_param(fn, 0);
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < CONSTANTS; i++) {
            anvil_value_t *constant = anvil_const_f64(ctx, 0.1 * (i + 1) + 1e-7);
            value = round ? anvil_build_fadd(ctx, value, constant, "added") : anvil_build_fmul(ctx, value, constant, "scaled");
        }
    anvil_build_ret(ctx, value);
}

/* x86's sign masks and the 2^63 limit of a conversion to unsigned come
 * from the pool as the constants do. */
static void float_operation_functions(anvil_ctx_t *ctx, anvil_module_t *mod)
{
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_func_t *fn = unary_function(ctx, mod, "negate", f64, f64);
    anvil_build_ret(ctx, anvil_build_fneg(ctx, anvil_func_get_param(fn, 0), "n"));
    fn = unary_function(ctx, mod, "to_unsigned", anvil_type_u64(ctx), f64);
    anvil_build_ret(ctx, anvil_build_fptoui(ctx, anvil_func_get_param(fn, 0), anvil_type_u64(ctx), "u"));
}

/* One function per access: reads and writes of naturally aligned globals,
 * an 8-byte read at byte 1 of a byte array (no form reaching it may take
 * the low part), and a struct read at two offsets (one high part, the low
 * parts differ: the address is built whole). */
static void global_functions(anvil_ctx_t *ctx, anvil_module_t *mod, bool ieee)
{
    anvil_type_t *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx);
    anvil_value_t *word = anvil_module_add_global(mod, "word", i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *wide = anvil_module_add_global(mod, "wide", i64, ANVIL_LINK_EXTERNAL);
    anvil_value_t *half = anvil_module_add_global(mod, "half", i16, ANVIL_LINK_EXTERNAL);
    anvil_value_t *bytes = anvil_module_add_global(mod, "bytes", anvil_type_array(ctx, i8, 16), ANVIL_LINK_EXTERNAL);
    anvil_type_t *fields[] = { i32, i32 };
    anvil_type_t *pair_type = anvil_type_struct(ctx, "pair_t", fields, 2);
    anvil_value_t *pair = anvil_module_add_global(mod, "pair", pair_type, ANVIL_LINK_EXTERNAL);

    anvil_func_t *fn = anvil_func_create(mod, "read_word", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, word, "w"));

    anvil_type_t *params[] = { i32 };
    fn = anvil_func_create(mod, "write_word", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_store(ctx, anvil_func_get_param(fn, 0), word);
    anvil_build_ret_void(ctx);

    fn = anvil_func_create(mod, "read_wide", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i64, wide, "l"), anvil_build_sext(ctx, anvil_build_load(ctx, i16, half, "h"), i64, "hx"), "sum");
    anvil_build_ret(ctx, sum);

    fn = anvil_func_create(mod, "read_unaligned", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *one[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 1) };
    anvil_value_t *second = anvil_build_gep(ctx, anvil_type_array(ctx, i8, 16), bytes, one, 2, "second");
    anvil_build_ret(ctx, anvil_build_load(ctx, i64, anvil_build_bitcast(ctx, second, anvil_type_ptr(ctx, i64), "second64"), "u"));

    fn = anvil_func_create(mod, "read_pair", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *first = anvil_build_struct_gep(ctx, pair_type, pair, 0, "first");
    anvil_value_t *last = anvil_build_struct_gep(ctx, pair_type, pair, 1, "last");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, first, "a"), anvil_build_load(ctx, i32, last, "b"), "both"));

    /* A word at byte 2 of an array of halves: aligned to 2, not 4. */
    anvil_value_t *halves = anvil_module_add_global(mod, "halves", anvil_type_array(ctx, i16, 4), ANVIL_LINK_EXTERNAL);
    fn = anvil_func_create(mod, "read_half_aligned_word", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *half_index[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 1) };
    anvil_value_t *second_half = anvil_build_gep(ctx, anvil_type_array(ctx, i16, 4), halves, half_index, 2, "second_half");
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, anvil_build_bitcast(ctx, second_half, anvil_type_ptr(ctx, i32), "second32"), "hw"));

    /* A global defined elsewhere: position-independent code reads its
     * address from the GOT, whose entry no access may take as a low part. */
    anvil_value_t *outside = anvil_module_declare_global(mod, "outside", i32, ANVIL_LINK_EXTERNAL);
    fn = anvil_func_create(mod, "read_outside", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, outside, "o"));

    /* A word above INT32_MAX that only word-sized operations read. */
    fn = anvil_func_create(mod, "mix", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(fn, 0), anvil_const_i32(ctx, (int32_t)0x9e3779b9u), "mixed"));

    access_functions(ctx, mod, word, wide, half);
    register_named_functions(ctx, mod);
    many_constants_function(ctx, mod);
    loop_function(ctx, mod);
    escaping_functions(ctx, mod, word);
    constant_function(ctx, mod, "int_orr_movk", i64, anvil_const_i64(ctx, 0x5555555555551234));
    constant_function(ctx, mod, "int_movk", i32, anvil_const_i32(ctx, -1840700269));
    constant_function(ctx, mod, "int_high", i32, anvil_const_i32(ctx, 0x12340000));
    constant_function(ctx, mod, "int_movn", i64, anvil_const_i64(ctx, (int64_t)0xffffffff1234ffffu));

    anvil_type_t *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx);
    constant_function(ctx, mod, "d_one_half", f64, f64_bits(ctx, 0x3ff8000000000000u));
    constant_function(ctx, mod, "d_zero", f64, f64_bits(ctx, 0));
    constant_function(ctx, mod, "d_negative_zero", f64, f64_bits(ctx, 0x8000000000000000u));
    constant_function(ctx, mod, "f_one_half", f32, f32_bits(ctx, 0x3fc00000u));
    constant_function(ctx, mod, "f_zero", f32, f32_bits(ctx, 0));
    if (!ieee)
        return;
    float_operation_functions(ctx, mod);
    constant_function(ctx, mod, "d_denormal", f64, f64_bits(ctx, 1));
    constant_function(ctx, mod, "d_nan", f64, f64_bits(ctx, 0x7ff8000000000abcu));
    constant_function(ctx, mod, "d_hundred", f64, f64_bits(ctx, 0x4059000000000000u));
    constant_function(ctx, mod, "f_denormal", f32, f32_bits(ctx, 1));
    constant_function(ctx, mod, "f_nan", f32, f32_bits(ctx, 0x7fc00123u));
}

static void check_case(const target_case_t *tc)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    if (!ctx || anvil_ctx_set_target(ctx, tc->arch) != ANVIL_OK || (tc->cpu >= 0 && anvil_ctx_set_cpu(ctx, (anvil_cpu_model_t)tc->cpu) != ANVIL_OK) ||
        (tc->fp != ANVIL_FP_IEEE754 && anvil_ctx_set_fp_format(ctx, tc->fp) != ANVIL_OK) ||
        (tc->abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, tc->abi) != ANVIL_OK) ||
        (tc->reloc != ANVIL_RELOC_DEFAULT && anvil_ctx_set_reloc_model(ctx, tc->reloc) != ANVIL_OK)) {
        fprintf(stderr, "[FAIL] %s: target should be available\n", tc->name);
        failures++;
        anvil_ctx_destroy(ctx);
        return;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *mod = anvil_module_create(ctx, "constants");
    global_functions(ctx, mod, tc->fp == ANVIL_FP_IEEE754);
    char *text = NULL;
    size_t len = 0;
    if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK || !text) {
        fprintf(stderr, "[FAIL] %s: module should emit: %s\n", tc->name, anvil_ctx_get_error(ctx));
        failures++;
    }
    for (size_t p = 0; text && p < MAX_PATTERNS && tc->present[p]; p++) {
        if (!strstr(text, tc->present[p])) {
            fprintf(stderr, "[FAIL] %s: expected '%s' in:\n%s\n", tc->name, tc->present[p], text);
            failures++;
        }
    }
    for (size_t a = 0; text && a < MAX_PATTERNS && tc->absent[a]; a++) {
        if (strstr(text, tc->absent[a])) {
            fprintf(stderr, "[FAIL] %s: unexpected '%s' in:\n%s\n", tc->name, tc->absent[a], text);
            failures++;
        }
    }
    if (text && tc->cross_target && anvil_test_host.cross_assemble(text, tc->cross_target) > 0) {
        fprintf(stderr, "[FAIL] %s: output should assemble\n", tc->name);
        failures++;
    }
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* An FP constant at each end of a function of over a megabyte of calls:
 * no PC-relative literal load (ARM64's reaches 1 MiB) may be needed to
 * read them, so the output still assembles. */
static void check_large_function(void)
{
    enum { CALLS = 280000 };
    _Static_assert(CALLS * 4 > 1 << 20, "four-byte calls past one megabyte");
    anvil_ctx_t *ctx = anvil_ctx_create();
    if (!ctx || anvil_ctx_set_target(ctx, ANVIL_ARCH_ARM64) != ANVIL_OK) {
        fprintf(stderr, "[FAIL] large function: ARM64 should be available\n");
        failures++;
        anvil_ctx_destroy(ctx);
        return;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *mod = anvil_module_create(ctx, "large");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_func_t *tick = anvil_func_declare(mod, "tick", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *fn = unary_function(ctx, mod, "large", f64, f64);
    anvil_value_t *first = anvil_build_fmul(ctx, anvil_func_get_param(fn, 0), anvil_const_f64(ctx, 0.1), "first");
    for (int i = 0; i < CALLS; i++) {
        anvil_value_t *none = NULL;
        if (!anvil_build_call_checked(ctx, anvil_func_get_value(tick), NULL, 0, "", &none)) {
            CHECK(false, "large function: the call should be built");
            break;
        }
    }
    anvil_build_ret(ctx, anvil_build_fmul(ctx, first, anvil_const_f64(ctx, 0.3), "last"));
    char *text = NULL;
    size_t len = 0;
    if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK || !text) {
        fprintf(stderr, "[FAIL] large function: module should emit: %s\n", anvil_ctx_get_error(ctx));
        failures++;
    }
    CHECK(!text || (strstr(text, "adrp x16, .Llarge_lit0\n") && strstr(text, "adrp x16, .Llarge_lit1\n")), "large function: both constants by page and offset");
    if (text && anvil_test_host.cross_assemble(text, "aarch64-linux-gnu") > 0) {
        fprintf(stderr, "[FAIL] large function: output should assemble\n");
        failures++;
    }
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    /* The FP bit patterns every ELF literal pool holds. */
#define POOL_IEEE "0x8000000000000000", "\t.quad 0x1\n", "0x7ff8000000000abc", "\t.long 0x1\n", "0x7fc00123", "0x4059000000000000"
    static const target_case_t cases[] = {
        { "x86-64", ANVIL_ARCH_X86_64, -1, ANVIL_FP_IEEE754, "x86_64-linux-gnu",
          { POOL_IEEE, ".rodata.cst8", "word(%rip)", "xorps %xmm0, %xmm0", "0x3ff8000000000000", ".rodata.cst16", "0x43e0000000000000", "call eax",
            ".Lmany_lit0:\n\t.quad 0x3fb9999b4718c346", ".Lmany_lit39:\n\t.quad 0x4010000006b5fca7" },
          { "%r11, %xmm", "%rax, %xmm", ".Lmany_lit40" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "x86-64 Mach-O", ANVIL_ARCH_X86_64, -1, ANVIL_FP_IEEE754, "x86_64-apple-macos", { "__literal8", "__literal16", "Ld_nan_lit0(%rip)" }, { NULL },
          ANVIL_ABI_DARWIN, ANVIL_RELOC_DEFAULT },
        { "x86-64 COFF", ANVIL_ARCH_X86_64, -1, ANVIL_FP_IEEE754, NULL, { ".rdata", "0x7ff8000000000abc" }, { NULL }, ANVIL_ABI_WIN64, ANVIL_RELOC_DEFAULT },
        { "i386 SSE2", ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_FP_IEEE754, "i386-linux-gnu",
          { "0x7ff8000000000abc", "0x7fc00123", ".rodata.cst8", ".rodata.cst4", ".rodata.cst16" }, { NULL }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "ARM64", ANVIL_ARCH_ARM64, -1, ANVIL_FP_IEEE754, "aarch64-linux-gnu",
          { "0x7ff8000000000abc", "0x7fc00123", ", :lo12:word]", "\tstr w0, [x9, :lo12:word]", "orr x0, xzr, #0x5555555555555555", "movk w0, #37449, lsl #16",
            "mov w0, #305397760", "mov x0, #-3989504001", "movk x0, #4660", "add x0, x0, :lo12:word\n", "adrp x16, .Ld_nan_lit0\n\tldr d0, [x16, :lo12:.Ld_nan_lit0]",
            "mov x16, #4636737291354636288\n\tfmov d0, x16", "mov x16, #-9223372036854775808\n\tfmov d0, x16", "mov x16, #1\n\tfmov d0, x16",
            "mov w16, #1\n\tfmov s0, w16", "bl \"w0\"", "bl \"fpcr\"", "bl \"vg\"", "\"x1\":", ":lo12:\"sp\"]", "bl r3\n", ".rodata.cst8", ".rodata.cst4" },
          { ", =", ":lo12:bytes+1]", "add x9, x9, :lo12:word", "#0x3ff8000000000000", ":lo12:halves+2]", "\"r3\"", "0x4059000000000000" }, ANVIL_ABI_DEFAULT,
          ANVIL_RELOC_DEFAULT },
        { "ARM64 PIC", ANVIL_ARCH_ARM64, -1, ANVIL_FP_IEEE754, "aarch64-linux-gnu", { ":got:outside", ":got_lo12:outside]", ":got:word", "bl \"x1\"" },
          { ":lo12:outside]", ":lo12:word]" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_PIC },
        { "ARM64 PIE", ANVIL_ARCH_ARM64, -1, ANVIL_FP_IEEE754, "aarch64-linux-gnu", { ":got:outside", ":got_lo12:outside]", ", :lo12:word]" },
          { ":lo12:outside]" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_PIE },
        { "ARM64 Darwin", ANVIL_ARCH_ARM64, -1, ANVIL_FP_IEEE754, "arm64-apple-macos",
          { "_word@PAGE\n", ", _word@PAGEOFF]", "adrp x16, Ld_nan_lit0@PAGE\n\tldr d0, [x16, Ld_nan_lit0@PAGEOFF]", "__literal8", "_outside@GOTPAGE\n",
            "_outside@GOTPAGEOFF]", "bl _w0\n" },
          { ", =", "_outside@PAGEOFF]", "\"_w0\"" }, ANVIL_ABI_DARWIN, ANVIL_RELOC_DEFAULT },
        { "ARM64 encodable FP", ANVIL_ARCH_ARM64, -1, ANVIL_FP_IEEE754, NULL,
          { "fmov d0, #1.50000000", "fmov s0, #1.50000000", "movi d0, #0" }, { NULL }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "PPC64LE POWER9", ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_FP_IEEE754, "powerpc64le-linux-gnu",
          { POOL_IEEE, "word@toc@l(%r11)", "xxlxor %vs1, %vs1, %vs1", "@toc@ha", "lis %r11, 40503", "addi %r3, %r3, word@toc@l\n",
            "li %r3, 0\n\toris %r3, %r3, 40503\n" },
          { "bytes+1@toc@l(%r11)\n", "oris %r11, %r11, 40503", "addi %r11, %r11, word@toc@l" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "PPC64 PIC", ANVIL_ARCH_PPC64, -1, ANVIL_FP_IEEE754, "powerpc64-linux-gnu", { "outside@got" }, { "outside@toc@l(" }, ANVIL_ABI_DEFAULT,
          ANVIL_RELOC_PIC },
        { "PPC64", ANVIL_ARCH_PPC64, -1, ANVIL_FP_IEEE754, "powerpc64-linux-gnu",
          { POOL_IEEE, "word@toc@l(%r11)", "0x3ff8000000000000", "lfd %f1, .Ld_zero_lit0@toc@l(%r11)" }, { "addi %r11, %r11, word@toc@l", "xxlxor" },
          ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "PPC32", ANVIL_ARCH_PPC32, -1, ANVIL_FP_IEEE754, "powerpc-linux-gnu",
          { POOL_IEEE, "word@l(%r11)", "@ha", "addi %r3, %r3, word@l\n" }, { "addi %r11, %r11, word@l" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "PPC32 PIC", ANVIL_ARCH_PPC32, -1, ANVIL_FP_IEEE754, "powerpc-linux-gnu", { POOL_IEEE, "bcl 20, 31", "lfd %f1, 0(%r11)" }, { "word@l(%r11)" },
          ANVIL_ABI_DEFAULT, ANVIL_RELOC_PIC },
        { "z/Architecture z10", ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ANVIL_FP_IEEE754, NULL,
          { "LRL   R2,WORD", "STRL  R2,WORD", "LGRL", "LGHRL", "XL8'8000000000000000'", "XL8'0000000000000001'", "XL8'7FF8000000000ABC'",
            "=X'7FC00123'", "STGRL", "STHRL", "LGFRL", "LLGHRL", "STRL  R1,WORD", "ALIAS C'f15'", "ALIAS C'r3'", "ALIAS C'r1'",
            "LARL  R2,HALVES\n         L     R2,2(,R2)\n" },
          { "LGRL  R2,BYTES+1", "HALVES+2\n", "EXTRN F15\n", "EXTRN R3\n", "ENTRY R1\n", "\nR1       DS" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "z/Architecture z9", ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, ANVIL_FP_IEEE754, NULL, { "LARL  R2,WORD" }, { "LRL ", "STRL " }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
        { "S/390 HFP", ANVIL_ARCH_S390, -1, ANVIL_FP_HFP, NULL, { "XL8'4118000000000000'", "=X'41180000'", "ALIAS C'f15'" },
          { "LRL ", "EXTRN F15\n" }, ANVIL_ABI_DEFAULT, ANVIL_RELOC_DEFAULT },
    };
#undef POOL_IEEE
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
        check_case(&cases[c]);
    check_large_function();
    if (failures) {
        fprintf(stderr, "%d constant materialization check(s) failed\n", failures);
        return 1;
    }
    printf("constant materialization regression checks passed (x86-64, i386, ARM64, PPC64LE, PPC64, PPC32, z/Architecture, S/390)\n");
    return 0;
}
