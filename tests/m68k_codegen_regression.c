/* The m68k family's instruction forms follow the CPU model's features
 * (src/core/cpu_table.c), one model at a time:
 *   - 32-bit multiplication in muls.l (MUL32), else __mulsi3; a constant
 *     factor as its immediate operand, in a register on ColdFire (whose
 *     muls.l reads no immediate); a power of two as a shift on every model;
 *   - 32-bit division in divs.l and remainders in divsl.l, rems.l on
 *     ColdFire (DIV32), else __divsi3 and __modsi3;
 *   - a signed byte load extended by extb.l (EXTB), ext.w and ext.l on the
 *     68000, mvs.b on ColdFire ISA_B;
 *   - floating addition in the FPU, rounded by the instruction (fsadd) where
 *     the FPU has the rounding forms, by the 68881 in extended precision
 *     (fadd) otherwise, and by __addsf3 without an FPU, the values in
 *     general registers;
 *   - a double constant read from the function's literal pool, through a0
 *     on ColdFire (its FPU reads no absolute address);
 *   - a square root in fsqrt (fdsqrt where the FPU rounds), priced 0
 *     without an FPU (front ends keep their library call);
 *   - a product's high word, and a 64-bit product's cross terms, in
 *     mulu.l/muls.l with a register pair (MUL64: not the 68060 or
 *     ColdFire), else __muldi3;
 *   - a float converted to a boolean through __fixunssfsi without an FPU;
 *   - an integer converted to float rounded to float: fsmove where the FPU
 *     has the rounding forms, the rounding slot on the 68881; so a double a
 *     call returns in fp0 (at the callee's precision: extended in GCC's
 *     68881 code) before it is used;
 *   - a float loaded from or stored at an indexed address through a0 on
 *     ColdFire, whose FPU takes no indexed address;
 *   - a pointer result copied to a0, a small aggregate result in d0 not;
 *   - a byte-aligned aggregate passed or returned by value copied byte by
 *     byte through an aligned object where word accesses at odd addresses
 *     fault (68000, 68010, CPU32), read and written in words elsewhere;
 *   - a long symbol name printed whole, and one longer than an operand's
 *     text can hold failing the function instead of being cut;
 *   - a loop's base in an address register, its index scaled where the CPU
 *     scales (68020 and later, CPU32, ColdFire), and its decrement's flags
 *     deciding the branch with no compare; a pointer advanced by its access
 *     (`move.l (An)+,Dn`) on every model; a byte copied with no extension,
 *     its store's condition codes deciding the loop;
 *   - the shared condition rules: btst for x & (one bit) tested with zero,
 *     one FPU compare read as a boolean and by its branch;
 *   - a branch on t == 0 after a spilled address register's store (whose
 *     move sets the condition codes) testing t again;
 *   - atomic read-modify-writes and compare-exchanges in cas (68020 to 68060),
 *     else by libgcc's __sync routines; 64-bit atomics by libatomic's
 *     __atomic_*_8 on every model, and anvil_atomic_is_lock_free answering
 *     by cas for words and false for 64-bit values. */
#include "anvil/anvil.h"
#include "anvil/anvil_m68k_mir.h"
#include "anvil/anvil_opt.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures;
#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

typedef struct {
    const char *name;
    anvil_cpu_model_t cpu;
} model_t;

static const model_t models[] = {
    {"68000", ANVIL_CPU_M68K_68000}, {"68010", ANVIL_CPU_M68K_68010}, {"68020", ANVIL_CPU_M68K_68020}, {"68030", ANVIL_CPU_M68K_68030},
    {"68040", ANVIL_CPU_M68K_68040}, {"68060", ANVIL_CPU_M68K_68060}, {"cpu32", ANVIL_CPU_M68K_CPU32}, {"5206", ANVIL_CPU_M68K_5206},
    {"5208", ANVIL_CPU_M68K_5208},   {"5475", ANVIL_CPU_M68K_5475},
};

/* Symbol names around the printer's operand text (512 bytes): one that fits
 * and one that does not. */
enum { LONG_SYMBOL = 400, OVERLONG_SYMBOL = 4000 };

static anvil_func_t *begin(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, anvil_type_t *ret, anvil_type_t **params, size_t count)
{
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, ret, params, count, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    return func;
}

/* The text of function `name` in `assembly`: from its label to the next
 * function's (a copy the caller frees). */
static char *function_text(const char *assembly, const char *name)
{
    char label[64];
    snprintf(label, sizeof(label), "\n%s:\n", name);
    const char *start = strstr(assembly, label);
    if (!start)
        return NULL;
    start += 1;
    const char *end = strstr(start + strlen(label), ":\n");
    while (end && end > start) {
        const char *line = end;
        while (line > start && line[-1] != '\n')
            line--;
        if (line[0] != '.')
            break;
        end = strstr(end + 2, ":\n");
    }
    size_t length = end ? (size_t)(end - start) : strlen(start);
    char *copy = malloc(length + 1);
    if (copy) {
        memcpy(copy, start, length);
        copy[length] = '\0';
    }
    return copy;
}

static void check_has(const char *model, const char *assembly, const char *function, const char *start, const char *holding, bool expected)
{
    char *text = function_text(assembly, function);
    char message[192];
    snprintf(message, sizeof(message), "%s: %s %s \"%s%s\"", model, function, expected ? "has" : "lacks", start, holding ? holding : "");
    bool found = text && has_line(text, start, holding);
    CHECK(found == expected, message);
    if (found != expected)
        fprintf(stderr, "%s", text ? text : "(no such function)\n");
    free(text);
}

/* Whether `line` (a whole line) in `function` is followed by a line
 * starting with `next`. */
static void check_follows(const char *model, const char *assembly, const char *function, const char *line, const char *next)
{
    char *text = function_text(assembly, function);
    const char *at = text ? strstr(text, line) : NULL;
    bool found = at && strncmp(at + strlen(line), next, strlen(next)) == 0;
    char message[192];
    snprintf(message, sizeof(message), "%s: %s follows \"%.40s\" with \"%.40s\"", model, function, line, next);
    CHECK(found, message);
    if (!found)
        fprintf(stderr, "%s", text ? text : "(no such function)\n");
    free(text);
}

static void test_model(const model_t *model)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
    CHECK(ctx && anvil_ctx_set_cpu(ctx, model->cpu) == ANVIL_OK, "the m68k context takes the CPU model");
    if (!ctx)
        return;
    bool mul32 = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_MUL32);
    bool div32 = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_DIV32);
    bool extb = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_EXTB);
    bool fpu = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_FPU);
    bool rounding = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_FPU_ROUNDING);
    bool coldfire = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_COLDFIRE);
    bool isa_b = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_ISA_B);
    bool cas = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_CAS);
    bool mul64 = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_MUL64);
    bool unaligned = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_UNALIGNED);
    bool scaled = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_SCALED_INDEX);
    bool scaled8 = anvil_ctx_has_feature(ctx, ANVIL_FEATURE_M68K_SCALED_INDEX8);
    char message[128];
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    snprintf(message, sizeof(message), "%s: the passes see the CPU's index scales", model->name);
    CHECK(arch && arch->index_scales == (scaled8 ? 0x0f : scaled ? 0x07 : 0x01) && (arch->address_increments & ANVIL_ADDRESS_POST_INCREMENT) &&
              scaled8 == (scaled && (!coldfire || fpu)),
          message);

    anvil_module_t *module = anvil_module_create(ctx, "forms");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i16 = anvil_type_i16(ctx), *i8 = anvil_type_i8(ctx);
    anvil_type_t *f32 = anvil_type_f32(ctx), *f64 = anvil_type_f64(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *upair[] = {u32, u32};
    anvil_type_t *long_pair[] = {i64, i64};
    anvil_type_t *pair[] = {i32, i32};
    anvil_type_t *fpair[] = {f32, f32};
    anvil_type_t *byte_ptr[] = {anvil_type_ptr(ctx, i8)};
    anvil_type_t *f64_param[] = {f64};
    anvil_type_t *word_ptr[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_type_t *half_ptr[] = {anvil_type_ptr(ctx, i16), i16, i16};

    anvil_func_t *func = begin(ctx, module, "multiply", i32, pair, 2);
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "p"));
    func = begin(ctx, module, "thousandfold", i32, pair, 1);
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 1000), "k"));
    func = begin(ctx, module, "eightfold", i32, pair, 1);
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 8), "e"));
    func = begin(ctx, module, "divide", i32, pair, 2);
    anvil_build_ret(ctx, anvil_build_sdiv(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "q"));
    func = begin(ctx, module, "remainder", i32, pair, 2);
    anvil_build_ret(ctx, anvil_build_smod(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "r"));
    /* A zero stored: clr (ColdFire stores no immediate, a register), except to a volatile location (the 68000's clr reads
     * it first). */
    anvil_type_t *void_type = anvil_type_void(ctx);
    func = begin(ctx, module, "zero_store", void_type, byte_ptr, 1);
    anvil_build_store(ctx, anvil_const_i8(ctx, 0), anvil_func_get_param(func, 0));
    anvil_build_ret_void(ctx);
    func = begin(ctx, module, "zero_volatile", void_type, byte_ptr, 1);
    anvil_memory_access_t observed = {.is_volatile = true};
    anvil_build_store_ex(ctx, anvil_const_i8(ctx, 0), anvil_func_get_param(func, 0), &observed);
    anvil_build_ret_void(ctx);
    func = begin(ctx, module, "widen", i32, byte_ptr, 1);
    anvil_build_ret(ctx, anvil_build_sext(ctx, anvil_build_load(ctx, i8, anvil_func_get_param(func, 0), "b"), i32, "w"));
    func = begin(ctx, module, "fsum", f32, fpair, 2);
    anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "s"));
    func = begin(ctx, module, "scale", f64, f64_param, 1);
    anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_func_get_param(func, 0), anvil_const_f64(ctx, 1.25), "m"));
    /* A double from a call, added to: rounded from the callee's precision
     * first. */
    anvil_func_t *external_fp = anvil_func_declare(module, "external_fp", anvil_type_func(ctx, f64, f64_param, 1, false));
    func = begin(ctx, module, "called_fp", f64, f64_param, 1);
    anvil_value_t *called_arg[] = {anvil_func_get_param(func, 0)};
    anvil_value_t *called = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(external_fp), called_arg, 1, "called", &called);
    anvil_build_ret(ctx, anvil_build_fadd(ctx, called, anvil_func_get_param(func, 0), "plus"));
    func = begin(ctx, module, "fetch_add", i32, word_ptr, 2);
    anvil_build_ret(ctx, anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_ADD, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), ANVIL_ORDER_SEQ_CST, "old"));
    func = begin(ctx, module, "swap_half", i16, half_ptr, 3);
    anvil_build_ret(ctx, anvil_build_atomic_cmpxchg(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), anvil_func_get_param(func, 2),
                                                    ANVIL_ORDER_SEQ_CST, ANVIL_ORDER_SEQ_CST, "seen"));
    func = begin(ctx, module, "load_word", i32, word_ptr, 1);
    anvil_build_ret(ctx, anvil_build_atomic_load(ctx, anvil_func_get_param(func, 0), ANVIL_ORDER_SEQ_CST, "word"));
    /* sum += p[i] for i from n down to 1: the base in an address register,
     * the index scaled where the CPU scales, and the decrement's flags
     * deciding the loop. */
    func = begin(ctx, module, "count_down", i32, word_ptr, 2);
    {
        anvil_block_t *entry = anvil_func_get_entry(func);
        anvil_block_t *loop = anvil_block_create(func, "loop");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
        anvil_value_t *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_value_t *element = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &i, 1, "at"), "element");
        anvil_value_t *next_sum = anvil_build_add(ctx, sum, element, "next_sum");
        anvil_value_t *next = anvil_build_sub(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, anvil_const_i32(ctx, 0), "more"), loop, done);
        anvil_phi_add_incoming(i, anvil_func_get_param(func, 1), entry);
        anvil_phi_add_incoming(i, next, loop);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, loop);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, next_sum);
    }
    /* do { c = *s++; *d++ = c; } while (c): the byte loaded and stored as
     * it is, its store's condition codes deciding the loop. */
    anvil_type_t *two_strings[] = {anvil_type_ptr(ctx, i8), anvil_type_ptr(ctx, i8)};
    func = begin(ctx, module, "copy_string", NULL, two_strings, 2);
    {
        anvil_block_t *entry = anvil_func_get_entry(func);
        anvil_block_t *loop = anvil_block_create(func, "loop");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *d = anvil_build_phi(ctx, two_strings[0], "d");
        anvil_value_t *from = anvil_build_phi(ctx, two_strings[1], "from");
        anvil_value_t *c = anvil_build_load(ctx, i8, from, "c");
        anvil_build_store(ctx, c, d);
        anvil_value_t *one = anvil_const_i32(ctx, 1);
        anvil_value_t *next_from = anvil_build_gep(ctx, i8, from, &one, 1, "next_from");
        anvil_value_t *next_d = anvil_build_gep(ctx, i8, d, &one, 1, "next_d");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_i8(ctx, 0), "more"), loop, done);
        anvil_phi_add_incoming(d, anvil_func_get_param(func, 0), entry);
        anvil_phi_add_incoming(d, next_d, loop);
        anvil_phi_add_incoming(from, anvil_func_get_param(func, 1), entry);
        anvil_phi_add_incoming(from, next_from, loop);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret_void(ctx);
    }
    /* sum += *p++ while --n: the pointer advanced by its access, (An)+. */
    func = begin(ctx, module, "walk", i32, word_ptr, 2);
    {
        anvil_block_t *entry = anvil_func_get_entry(func);
        anvil_block_t *loop = anvil_block_create(func, "loop");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *p = anvil_build_phi(ctx, anvil_type_ptr(ctx, i32), "p");
        anvil_value_t *n = anvil_build_phi(ctx, i32, "n");
        anvil_value_t *sum = anvil_build_phi(ctx, i32, "sum");
        anvil_value_t *element = anvil_build_load(ctx, i32, p, "element");
        anvil_value_t *one = anvil_const_i32(ctx, 1);
        anvil_value_t *next_p = anvil_build_gep(ctx, i32, p, &one, 1, "next_p");
        anvil_value_t *next_sum = anvil_build_add(ctx, sum, element, "next_sum");
        anvil_value_t *next_n = anvil_build_sub(ctx, n, one, "next_n");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next_n, anvil_const_i32(ctx, 0), "more"), loop, done);
        anvil_phi_add_incoming(p, anvil_func_get_param(func, 0), entry);
        anvil_phi_add_incoming(p, next_p, loop);
        anvil_phi_add_incoming(n, anvil_func_get_param(func, 1), entry);
        anvil_phi_add_incoming(n, next_n, loop);
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(sum, next_sum, loop);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, next_sum);
    }
    unsigned sqrt_cost = anvil_vector_shape_cost(ctx, ANVIL_OP_FSQRT, f64, ANVIL_VECTOR_SHAPE_SCALAR);
    unsigned high_cost = anvil_vector_shape_cost(ctx, ANVIL_OP_UMULH, u32, ANVIL_VECTOR_SHAPE_SCALAR);
    snprintf(message, sizeof(message), "%s: fsqrt and the high product are priced by the FPU and MUL64", model->name);
    CHECK((sqrt_cost != 0) == fpu && (high_cost != 0) == mul64, message);
    if (sqrt_cost) {
        func = begin(ctx, module, "root", f64, f64_param, 1);
        anvil_build_ret(ctx, anvil_build_fsqrt(ctx, anvil_func_get_param(func, 0), "r"));
    }
    if (high_cost) {
        func = begin(ctx, module, "high", u32, upair, 2);
        anvil_build_ret(ctx, anvil_build_umulh(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "h"));
        func = begin(ctx, module, "signed_high", i32, pair, 2);
        anvil_build_ret(ctx, anvil_build_smulh(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "h"));
    }
    func = begin(ctx, module, "long_product", i64, long_pair, 2);
    anvil_build_ret(ctx, anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "p"));
    func = begin(ctx, module, "truth", anvil_type_i1(ctx), fpair, 1);
    anvil_build_ret(ctx, anvil_build_fptoui(ctx, anvil_func_get_param(func, 0), anvil_type_i1(ctx), "t"));
    func = begin(ctx, module, "to_float", f32, pair, 1);
    anvil_build_ret(ctx, anvil_build_sitofp(ctx, anvil_func_get_param(func, 0), f32, "f"));

    anvil_type_t *store_params[] = {anvil_type_ptr(ctx, f32), i32, f32};
    func = begin(ctx, module, "store_indexed", anvil_type_void(ctx), store_params, 3);
    anvil_value_t *index[] = {anvil_func_get_param(func, 1)};
    anvil_value_t *slot = anvil_build_gep(ctx, f32, anvil_func_get_param(func, 0), index, 1, "slot");
    anvil_build_store(ctx, anvil_func_get_param(func, 2), slot);
    anvil_build_ret_void(ctx);
    anvil_type_t *load_params[] = {anvil_type_ptr(ctx, f64), i32};
    func = begin(ctx, module, "load_indexed", f64, load_params, 2);
    index[0] = anvil_func_get_param(func, 1);
    slot = anvil_build_gep(ctx, f64, anvil_func_get_param(func, 0), index, 1, "slot");
    anvil_build_ret(ctx, anvil_build_load(ctx, f64, slot, "x"));
    anvil_type_t *pointer_param[] = {anvil_type_ptr(ctx, i32)};
    func = begin(ctx, module, "same_pointer", anvil_type_ptr(ctx, i32), pointer_param, 1);
    anvil_build_ret(ctx, anvil_func_get_param(func, 0));

    anvil_type_t *bytes_fields[] = {anvil_type_array(ctx, i8, 4)};
    anvil_type_t *bytes = anvil_type_struct(ctx, "bytes4", bytes_fields, 1);
    anvil_type_t *bytes_ptr[] = {anvil_type_ptr(ctx, bytes)};
    anvil_param_attr_t byval[] = {ANVIL_PARAM_BYVAL}, sret[] = {ANVIL_PARAM_SRET};
    anvil_func_t *take = anvil_func_declare(module, "take_bytes",
                                            anvil_type_func_attrs(ctx, anvil_type_void(ctx), bytes_ptr, byval, 1, false, ANVIL_CC_DEFAULT));
    anvil_func_t *make = anvil_func_declare(module, "make_bytes",
                                            anvil_type_func_attrs(ctx, anvil_type_void(ctx), bytes_ptr, sret, 1, false, ANVIL_CC_DEFAULT));
    anvil_value_t *ignored = NULL;
    func = begin(ctx, module, "pass_bytes", anvil_type_void(ctx), bytes_ptr, 1);
    anvil_value_t *bytes_arg[] = {anvil_func_get_param(func, 0)};
    anvil_build_call_checked(ctx, anvil_func_get_value(take), bytes_arg, 1, "", &ignored);
    anvil_build_ret_void(ctx);
    func = begin(ctx, module, "fetch_bytes", anvil_type_void(ctx), bytes_ptr, 1);
    bytes_arg[0] = anvil_func_get_param(func, 0);
    anvil_build_call_checked(ctx, anvil_func_get_value(make), bytes_arg, 1, "", &ignored);
    anvil_build_ret_void(ctx);
    func = anvil_func_create(module, "zero_bytes", anvil_type_func_attrs(ctx, anvil_type_void(ctx), bytes_ptr, sret, 1, false, ANVIL_CC_DEFAULT),
                             ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), anvil_build_bitcast(ctx, anvil_func_get_param(func, 0), anvil_type_ptr(ctx, i32), "word"));
    anvil_build_ret_void(ctx);

    char long_name[LONG_SYMBOL];
    memset(long_name, 'g', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    anvil_value_t *global = anvil_module_add_extern(module, long_name, i32);
    func = begin(ctx, module, "read_long_name", i32, pair, 0);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, global, "g"));

    char *assembly = NULL;
    size_t length = 0;
    snprintf(message, sizeof(message), "%s: the module generates", model->name);
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    CHECK(built, message);
    if (built) {
        const char *n = model->name;
        check_has(n, assembly, "multiply", "\tmuls.l", NULL, mul32);
        check_has(n, assembly, "multiply", "\tjsr __mulsi3", NULL, !mul32);
        check_has(n, assembly, "thousandfold", "\tmuls.l #1000,", NULL, mul32 && !coldfire);
        check_has(n, assembly, "thousandfold", "\tmuls.l %d", NULL, coldfire);
        check_has(n, assembly, "eightfold", "\tlsl.l #3,", NULL, true);
        check_has(n, assembly, "count_down", "\t", ".l*4)", scaled);
        check_has(n, assembly, "count_down", "\t", "*", scaled);
        check_has(n, assembly, "count_down", "\tmove.l %d", ",%a", false);
        check_has(n, assembly, "count_down", "\tsubq.l #1,%d", NULL, true);
        check_has(n, assembly, "count_down", "\ttst.l", NULL, false);
        check_has(n, assembly, "count_down", "\tcmp.l #0", NULL, false);
        check_has(n, assembly, "walk", "\tmove.l (%a", ")+,%d", true);
        check_has(n, assembly, "walk", "\taddq.l #4,%a", NULL, false);
        check_has(n, assembly, "copy_string", "\tmove.b (%a", ")+,%d", true);
        check_has(n, assembly, "copy_string", "\tmove.b %d", ")+", true);
        check_has(n, assembly, "copy_string", "\tand.l", NULL, false);
        check_has(n, assembly, "copy_string", "\tmvz.b", NULL, false);
        check_has(n, assembly, "copy_string", "\ttst", NULL, false);
        check_has(n, assembly, "eightfold", "\tjsr", NULL, false);
        check_has(n, assembly, "divide", "\tdivs.l", NULL, div32);
        check_has(n, assembly, "divide", "\tjsr __divsi3", NULL, !div32);
        check_has(n, assembly, "remainder", coldfire ? "\trems.l" : "\tdivsl.l", NULL, div32);
        check_has(n, assembly, "remainder", "\tjsr __modsi3", NULL, !div32);
        check_has(n, assembly, "zero_store", "\tclr.b ", NULL, !coldfire);
        check_has(n, assembly, "zero_volatile", "\tclr", NULL, false);
        check_has(n, assembly, "zero_volatile", "\tmove.b ", NULL, true);
        check_has(n, assembly, "widen", "\tmvs.b", NULL, isa_b);
        check_has(n, assembly, "widen", "\textb.l", NULL, extb && !isa_b);
        check_has(n, assembly, "widen", "\text.w", NULL, !extb);
        if (fpu && !coldfire)
            check_follows(n, assembly, "called_fp", "\tjsr external_fp\n", rounding ? "\tfdmove.x %fp0,%fp0\n" : "\tfmove.d %fp0,-");
        check_has(n, assembly, "fsum", "\tfsadd.", NULL, rounding);
        check_has(n, assembly, "fsum", "\tfadd.", NULL, fpu && !rounding);
        check_has(n, assembly, "fsum", "\tjsr __addsf3", NULL, !fpu);
        check_has(n, assembly, "scale", "\tlea ", "_fpc", fpu && coldfire);
        check_has(n, assembly, "scale", "\tfmove.d ", "_fpc", fpu && !coldfire);
        check_has(n, assembly, "fsum", "\tfmove.s -", ",%fp0", fpu && !rounding);
        check_has(n, assembly, "scale", "\tjsr __muldf3", NULL, !fpu);
        check_has(n, assembly, "fetch_add", "\tcas.l", NULL, cas);
        check_has(n, assembly, "fetch_add", "\tjsr __sync_fetch_and_add_4", NULL, !cas);
        check_has(n, assembly, "swap_half", "\tcas.w", NULL, cas);
        check_has(n, assembly, "swap_half", "\tjsr __sync_val_compare_and_swap_2", NULL, !cas);
        check_has(n, assembly, "load_word", "\tmove.l (%a1),%d0", NULL, true);
        check_has(n, assembly, "load_word", "\tjsr", NULL, false);
        if (sqrt_cost)
            check_has(n, assembly, "root", rounding ? "\tfdsqrt." : "\tfsqrt.x", NULL, true);
        if (high_cost) {
            check_has(n, assembly, "high", "\tmulu.l ", ":%d1", true);
            check_has(n, assembly, "signed_high", "\tmuls.l ", ":%d1", true);
        }
        check_has(n, assembly, "long_product", "\tmulu.l ", ":%d1", mul64);
        check_has(n, assembly, "long_product", "\tjsr __muldi3", NULL, !mul64);
        check_has(n, assembly, "truth", "\tjsr __fixunssfsi", NULL, !fpu);
        check_has(n, assembly, "to_float", "\tfsmove.", NULL, rounding);
        check_has(n, assembly, "to_float", "\tfmove.s -", NULL, fpu && !rounding);
        check_has(n, assembly, "to_float", "\tjsr __floatsisf", NULL, !fpu);
        check_has(n, assembly, "store_indexed", "\tfmove.s %fp", ".l*4)", fpu && !coldfire);
        check_has(n, assembly, "store_indexed", "\tfmove.s %fp", ",(%a0)", fpu && coldfire);
        check_has(n, assembly, "load_indexed", "\tfmove.d 0(%a", ".l*8),%fp", fpu && !coldfire);
        check_has(n, assembly, "load_indexed", "\tfmove.d (%a0),%fp", NULL, fpu && coldfire);
        check_has(n, assembly, "same_pointer", "\tmove.l %d0,%a0", NULL, true);
        check_has(n, assembly, "zero_bytes", "\tmove.l %d0,%a0", NULL, false);
        check_has(n, assembly, "pass_bytes", "\tmove.b", NULL, !unaligned);
        check_has(n, assembly, "pass_bytes", "\tmove.l 0(%a", NULL, unaligned);
        check_has(n, assembly, "fetch_bytes", "\tmove.b", NULL, !unaligned);
        check_has(n, assembly, "fetch_bytes", "\tmove.l %d0,0(%a", NULL, unaligned);
        snprintf(message, sizeof(message), "%s: a long symbol name is printed whole", model->name);
        CHECK(strstr(assembly, long_name) != NULL, message);
    }
    free(assembly);

    snprintf(message, sizeof(message), "%s: words are lock-free exactly where cas is", model->name);
    CHECK(anvil_atomic_is_lock_free(ctx, i32) == cas && anvil_atomic_is_lock_free(ctx, anvil_type_i64(ctx)) == false, message);

    anvil_module_t *wide = anvil_module_create(ctx, "wide_atomic");
    anvil_type_t *long_ptr[] = {anvil_type_ptr(ctx, i64), i64, i64};
    func = begin(ctx, wide, "fetch_add_long", i64, long_ptr, 2);
    anvil_build_ret(ctx, anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_ADD, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), ANVIL_ORDER_SEQ_CST, "old"));
    func = begin(ctx, wide, "exchange_long", i64, long_ptr, 2);
    anvil_build_ret(ctx, anvil_build_atomic_rmw(ctx, ANVIL_ATOMIC_EXCHANGE, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), ANVIL_ORDER_ACQUIRE, "old"));
    func = begin(ctx, wide, "swap_long", i64, long_ptr, 3);
    anvil_build_ret(ctx, anvil_build_atomic_cmpxchg(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), anvil_func_get_param(func, 2),
                                                    ANVIL_ORDER_SEQ_CST, ANVIL_ORDER_RELAXED, "seen"));
    func = begin(ctx, wide, "load_long", i64, long_ptr, 1);
    anvil_build_ret(ctx, anvil_build_atomic_load(ctx, anvil_func_get_param(func, 0), ANVIL_ORDER_SEQ_CST, "value"));
    func = begin(ctx, wide, "store_long", anvil_type_void(ctx), long_ptr, 2);
    anvil_build_atomic_store(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 0), ANVIL_ORDER_RELEASE);
    anvil_build_ret_void(ctx);
    assembly = NULL;
    snprintf(message, sizeof(message), "%s: 64-bit atomics compile", model->name);
    CHECK(anvil_module_codegen(wide, &assembly, &length) == ANVIL_OK && assembly, message);
    if (assembly) {
        check_has(model->name, assembly, "fetch_add_long", "\tjsr __atomic_fetch_add_8", NULL, true);
        check_has(model->name, assembly, "exchange_long", "\tjsr __atomic_exchange_8", NULL, true);
        check_has(model->name, assembly, "swap_long", "\tjsr __atomic_compare_exchange_8", NULL, true);
        /* libatomic's (pointer, expected pointer, desired pair, success order, failure order): six words, no weak flag. */
        check_has(model->name, assembly, "swap_long", "\t", "20(%sp)", true);
        check_has(model->name, assembly, "swap_long", "\t", "24(%sp)", false);
        check_has(model->name, assembly, "load_long", "\tjsr __atomic_load_8", NULL, true);
        check_has(model->name, assembly, "store_long", "\tjsr __atomic_store_8", NULL, true);
        check_has(model->name, assembly, "store_long", "\tcas", NULL, false);
    }
    free(assembly);
    anvil_ctx_destroy(ctx);
}

/* d = a op b, b = a + a, with d and b in one floating register and a elsewhere (the
 * allocator avoids it, but may give it): a subtraction negates b and adds a
 * (x - y is x + (-y)), a division goes through the stack. */
static void test_fp_result_in_second_operand(anvil_cpu_model_t cpu, const char *model)
{
    static const struct {
        anvil_mir_opcode_t op;
        const char *name, *expected, *expected_holding, *absent, *absent_holding;
    } cases[] = {
        {ANVIL_MIR_OP_SUB, "subtract_into_subtrahend", "\tfneg.", "%fp3", "\tfmove.", "-(%sp)"},
        {ANVIL_MIR_OP_FDIV, "divide_into_divisor", "\tf", "(%sp)+,%fp3", "\tfneg.", NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create(cases[c].name);
        CHECK(mir != NULL, "the MIR function is created");
        if (!mir)
            continue;
        anvil_mir_func_set_cpu_features(mir, anvil_cpu_model_features(cpu));
        anvil_mir_vreg_t pointer = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t result = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t from[] = {pointer}, twice[] = {a, a}, operands[] = {a, b}, stored[] = {result, pointer};
        bool built = anvil_mir_set_fixed_reg(mir, a, 2) && anvil_mir_set_fixed_reg(mir, b, 3) && anvil_mir_set_fixed_reg(mir, result, 3) &&
                     anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pointer, 0) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, a, from, 1) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, b, twice, 2) && anvil_mir_add_instr(mir, cases[c].op, result, operands, 2) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
                     anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        char error[160] = {0}, message[160];
        char *assembly = NULL;
        size_t length = 0;
        built = built && anvil_m68k_verify_mir_legal(mir, error, sizeof(error)) && anvil_m68k_regalloc_mir(mir) &&
                anvil_m68k_emit_mir(mir, NULL, &assembly, &length);
        snprintf(message, sizeof(message), "%s: %s is printed (%s)", model, cases[c].name, error);
        CHECK(built && assembly, message);
        if (assembly) {
            check_has(model, assembly, cases[c].name, cases[c].expected, cases[c].expected_holding, true);
            check_has(model, assembly, cases[c].name, cases[c].absent, cases[c].absent_holding, false);
        }
        free(assembly);
        anvil_mir_func_destroy(mir);
    }
}

/* w = zext(byte load) on one path, zext(word load) on the other, w only
 * tested with zero: the loads may stay unextended, but an extension with
 * two definitions is no copy of either, so each extends and the test
 * reads the whole word. */
static void test_extension_defined_twice(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("extension_defined_twice");
    CHECK(mir != NULL, "the MIR function is created");
    if (!mir)
        return;
    anvil_mir_func_set_cpu_features(mir, anvil_cpu_model_features(ANVIL_CPU_M68K_68020));
    anvil_mir_block_t entry = anvil_mir_current_block(mir);
    anvil_mir_block_t bytes = anvil_mir_add_block(mir, "bytes");
    anvil_mir_block_t words = anvil_mir_add_block(mir, "words");
    anvil_mir_block_t test = anvil_mir_add_block(mir, "test");
    anvil_mir_vreg_t pointer = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t choice = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t byte = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 8, false);
    anvil_mir_vreg_t word = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 16, false);
    anvil_mir_vreg_t wide = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t zero = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t nonzero = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t from[] = {pointer}, of_byte[] = {byte}, of_word[] = {word}, compared[] = {wide, zero}, returned[] = {nonzero};
    /* Adding a block makes it the current one. */
    bool built = anvil_mir_set_current_block(mir, entry) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pointer, 0) &&
                 anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, choice, 4) && anvil_mir_add_cond_branch(mir, choice, bytes, words) &&
                 anvil_mir_set_current_block(mir, bytes) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, byte, from, 1) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_ZEXT, wide, of_byte, 1) && anvil_mir_add_branch(mir, test) &&
                 anvil_mir_set_current_block(mir, words) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, word, from, 1) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_ZEXT, wide, of_word, 1) && anvil_mir_add_branch(mir, test) &&
                 anvil_mir_set_current_block(mir, test) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, zero, 0) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_NE, nonzero, compared, 2) &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, returned, 1);
    char *assembly = NULL;
    size_t length = 0;
    char error[160] = {0}, message[224];
    built = built && anvil_m68k_verify_mir_legal(mir, error, sizeof(error)) && anvil_m68k_regalloc_mir(mir) &&
            anvil_m68k_emit_mir(mir, NULL, &assembly, &length);
    snprintf(message, sizeof(message), "68020: extension_defined_twice is printed (%s)", error);
    CHECK(built && assembly, message);
    if (assembly) {
        check_has("68020", assembly, "extension_defined_twice", "\tand.l #255,", NULL, true);
        check_has("68020", assembly, "extension_defined_twice", "\tand.l #65535,", NULL, true);
        check_has("68020", assembly, "extension_defined_twice", "\ttst.l", NULL, true);
        check_has("68020", assembly, "extension_defined_twice", "\ttst.w", NULL, false);
    }
    free(assembly);
    anvil_mir_func_destroy(mir);
}

/* Whether a conditional branch directly follows a store of an address
 * register (`move.l %aN,...`), which sets the condition codes from aN. */
static bool branches_on_address_store(const char *text)
{
    for (const char *line = text; line && *line;) {
        const char *next = strchr(line, '\n');
        if (!next)
            break;
        bool store = strncmp(line, "\tmove.l %a", 10) == 0 && memchr(line, '(', (size_t)(next - line)) != NULL;
        if (store && next[1] == '\t' && next[2] == 'j' && strncmp(next + 1, "\tjra", 4) != 0 && strncmp(next + 1, "\tjmp", 4) != 0 &&
            strncmp(next + 1, "\tjsr", 4) != 0)
            return true;
        line = next + 1;
    }
    return false;
}

/* The shared condition rules (mir_cond.h, the flag readers): x & 8 and
 * x & 0x80000000 tested with zero are btst, x & 3 stays and.l (no test
 * under a mask of two bits); an integer compare read as a boolean and by
 * its branch branches on the boolean (scc and and.l set the flags); an FPU
 * compare read as a boolean and by its branch is compared once, the branch
 * on the FPU's condition, unless a call comes between. */
static void test_shared_conditions(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        const char *name;
        bool fpu;
    } models[] = {{ANVIL_CPU_M68K_68000, "68000", false}, {ANVIL_CPU_M68K_68020, "68020", true}, {ANVIL_CPU_M68K_5475, "5475", true}};
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
        const char *n = models[m].name;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
        CHECK(ctx && anvil_ctx_set_cpu(ctx, models[m].cpu) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK,
              "the m68k context takes the model at O2");
        if (!ctx)
            return;
        anvil_module_t *module = anvil_module_create(ctx, "conditions");
        anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *pair[] = {i32, i32};
        anvil_func_t *func = begin(ctx, module, "bit_clear", i32, pair, 2);
        anvil_block_t *clear = anvil_block_create(func, "clear"), *set = anvil_block_create(func, "set");
        anvil_value_t *x = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1);
        anvil_value_t *bit = anvil_build_and(ctx, x, anvil_const_i32(ctx, 8), "bit");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, bit, anvil_const_i32(ctx, 0), "none"), clear, set);
        anvil_set_insert_point(ctx, clear);
        anvil_build_ret(ctx, y);
        anvil_set_insert_point(ctx, set);
        anvil_build_ret(ctx, anvil_build_add(ctx, y, anvil_const_i32(ctx, 5), "more"));
        static const struct {
            const char *name;
            int32_t mask;
        } masks[] = {{"top_clear", INT32_MIN}, {"pair_clear", 3}};
        for (size_t k = 0; k < sizeof(masks) / sizeof(masks[0]); k++) {
            func = begin(ctx, module, masks[k].name, i32, pair, 2);
            clear = anvil_block_create(func, "clear");
            set = anvil_block_create(func, "set");
            x = anvil_func_get_param(func, 0);
            y = anvil_func_get_param(func, 1);
            bit = anvil_build_and(ctx, x, anvil_const_i32(ctx, masks[k].mask), "bits");
            anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, bit, anvil_const_i32(ctx, 0), "none"), clear, set);
            anvil_set_insert_point(ctx, clear);
            anvil_build_ret(ctx, y);
            anvil_set_insert_point(ctx, set);
            anvil_build_ret(ctx, anvil_build_add(ctx, y, anvil_const_i32(ctx, 5), "more"));
        }
        anvil_type_t *flag_params[] = {i32, i32, anvil_type_ptr(ctx, i32)};
        func = begin(ctx, module, "int_flag", i32, flag_params, 3);
        anvil_block_t *lower = anvil_block_create(func, "lower"), *higher = anvil_block_create(func, "higher");
        anvil_value_t *lt = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "lt");
        anvil_build_store(ctx, anvil_build_zext(ctx, lt, i32, "flag"), anvil_func_get_param(func, 2));
        anvil_build_br_cond(ctx, lt, lower, higher);
        anvil_set_insert_point(ctx, lower);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, higher);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        if (models[m].fpu) {
            anvil_func_t *external = anvil_func_declare(module, "external_void", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
            anvil_type_t *two[] = {f64, f64};
            func = begin(ctx, module, "fp_call", i32, two, 2);
            anvil_block_t *first = anvil_block_create(func, "first"), *second = anvil_block_create(func, "second");
            anvil_value_t *gt = anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "gt");
            anvil_value_t *none = NULL;
            anvil_build_call_checked(ctx, anvil_func_get_value(external), NULL, 0, "", &none);
            anvil_build_br_cond(ctx, gt, first, second);
            anvil_set_insert_point(ctx, first);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 3));
            anvil_set_insert_point(ctx, second);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 4));
            anvil_type_t *params[] = {f64, f64, anvil_type_ptr(ctx, i32)};
            func = begin(ctx, module, "fp_flag", i32, params, 3);
            anvil_block_t *below = anvil_block_create(func, "below"), *above = anvil_block_create(func, "above");
            anvil_value_t *less = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "less");
            anvil_build_store(ctx, anvil_build_zext(ctx, less, i32, "flag"), anvil_func_get_param(func, 2));
            anvil_build_br_cond(ctx, less, below, above);
            anvil_set_insert_point(ctx, below);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
            anvil_set_insert_point(ctx, above);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        }
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        CHECK(built, "the condition cases generate");
        if (built) {
            check_has(n, assembly, "bit_clear", "\tbtst #3,%d", NULL, true);
            check_has(n, assembly, "bit_clear", "\tand.l #8", NULL, false);
            check_has(n, assembly, "top_clear", "\tbtst #31,%d", NULL, true);
            check_has(n, assembly, "pair_clear", "\tbtst", NULL, false);
            check_has(n, assembly, "pair_clear", "\tand.l #3,", NULL, true);
            check_follows(n, assembly, "int_flag", "\tand.l #1,%d0\n", "\tmove.l %d0,");
            check_has(n, assembly, "int_flag", "\ttst.b %d", NULL, true);
            if (models[m].fpu) {
                check_has(n, assembly, "fp_flag", "\ttst.b", NULL, false);
                check_has(n, assembly, "fp_call", "\ttst.b %d", NULL, true);
                char *text = function_text(assembly, "fp_flag");
                size_t compares = count_occurrences(text, "\tfcmp."), fp_branches = count_occurrences(text, "\tfj");
                char message[96];
                snprintf(message, sizeof(message), "%s: fp_flag compares once and branches on the FPU's condition twice", n);
                CHECK(compares == 1 && fp_branches == 2, message);
                if (compares != 1 || fp_branches != 2)
                    fprintf(stderr, "%s", text ? text : "(no fp_flag)\n");
                free(text);
            }
        }
        free(assembly);
        anvil_ctx_destroy(ctx);
    }
}

/* t = x - y with fifteen pointers live: the pointer loaded after the
 * subtraction is spilled at once, and its store, move.l %aN,-n(%fp), sets
 * the condition codes from it, so t == 0 is tested again (tst.l), never
 * decided by the subtraction's flags. */
static void test_flags_after_address_spill(void)
{
    enum { POINTERS = 15 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
    CHECK(ctx && anvil_ctx_set_cpu(ctx, ANVIL_CPU_M68K_68020) == ANVIL_OK && anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) == ANVIL_OK,
          "the m68k context takes the 68020 at O2");
    if (!ctx)
        return;
    anvil_module_t *module = anvil_module_create(ctx, "address_spill");
    anvil_type_t *i32 = anvil_type_i32(ctx), *word = anvil_type_ptr(ctx, i32), *table = anvil_type_ptr(ctx, word);
    anvil_type_t *params[] = {i32, i32, table, table};
    anvil_func_t *func = begin(ctx, module, "address_spill", i32, params, 4);
    anvil_block_t *zero = anvil_block_create(func, "zero"), *other = anvil_block_create(func, "other");
    anvil_value_t *pointers[POINTERS];
    for (int k = 0; k < POINTERS; k++) {
        anvil_value_t *index = anvil_const_i32(ctx, k);
        pointers[k] = anvil_build_load(ctx, word, anvil_build_gep(ctx, word, anvil_func_get_param(func, 2), &index, 1, "at"), "pointer");
    }
    anvil_value_t *t = anvil_build_sub(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "t");
    anvil_value_t *three = anvil_const_i32(ctx, 3);
    anvil_value_t *late = anvil_build_load(ctx, word, anvil_build_gep(ctx, word, anvil_func_get_param(func, 3), &three, 1, "at"), "late");
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, t, anvil_const_i32(ctx, 0), "same"), zero, other);
    anvil_set_insert_point(ctx, zero);
    anvil_value_t *sum = anvil_const_i32(ctx, 0);
    for (int k = 0; k < POINTERS; k++)
        sum = anvil_build_add(ctx, sum, anvil_build_load(ctx, i32, pointers[k], "v"), "sum");
    anvil_build_ret(ctx, sum);
    anvil_set_insert_point(ctx, other);
    sum = anvil_build_mul(ctx, t, anvil_const_i32(ctx, 7), "scaled");
    for (int k = POINTERS; k-- > 0;)
        sum = anvil_build_add(ctx, sum, anvil_build_load(ctx, i32, pointers[k], "v"), "sum");
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_value_t *second = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, late, &one, 1, "at"), "second");
    sum = anvil_build_add(ctx, sum, anvil_build_load(ctx, i32, late, "first"), "sum");
    anvil_build_ret(ctx, anvil_build_add(ctx, sum, anvil_build_mul(ctx, second, three, "tripled"), "sum"));
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    CHECK(built, "68020: address_spill generates");
    char *text = built ? function_text(assembly, "address_spill") : NULL;
    if (text) {
        check_has("68020", assembly, "address_spill", "\tmove.l %a", "(%fp)", true);
        CHECK(!branches_on_address_store(text), "68020: no branch reads the flags of an address register's store");
        if (branches_on_address_store(text))
            fprintf(stderr, "%s", text);
    }
    free(text);
    free(assembly);
    anvil_ctx_destroy(ctx);
}

static void test_overlong_symbol(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
    CHECK(ctx != NULL, "the m68k context is created");
    if (!ctx)
        return;
    anvil_module_t *module = anvil_module_create(ctx, "overlong");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    static char name[OVERLONG_SYMBOL];
    memset(name, 'h', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    anvil_value_t *global = anvil_module_add_extern(module, name, i32);
    begin(ctx, module, "read_overlong_name", i32, NULL, 0);
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, global, "g"));
    char *assembly = NULL;
    size_t length = 0;
    CHECK(anvil_module_codegen(module, &assembly, &length) != ANVIL_OK, "a symbol longer than an operand fails the function");
    free(assembly);
    anvil_ctx_destroy(ctx);
}

/* A symbol whose last dot-separated part is a size letter (`tab.b`, the
 * static `b` as MCC names it) is printed in quotes wherever it stands:
 * GNU as would read `tab.w` as tab addressed by an absolute short word and
 * refuse `tab.b`.  Another dotted name keeps its plain spelling. */
static void test_size_suffixed_symbols(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
    CHECK(ctx != NULL, "the m68k context is created");
    if (!ctx)
        return;
    anvil_module_t *module = anvil_module_create(ctx, "suffixed");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_value_t *table = anvil_module_add_global(module, "tab.b", anvil_type_array(ctx, i32, 4), ANVIL_LINK_INTERNAL);
    anvil_value_t *word = anvil_module_add_extern(module, "v.w", i32);
    anvil_value_t *plain = anvil_module_add_extern(module, "plain.d", i32);
    anvil_func_t *callee = anvil_func_declare(module, "g.l", anvil_type_func(ctx, i32, NULL, 0, false));
    begin(ctx, module, "f.s", i32, NULL, 0);
    anvil_value_t *indices[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 1)};
    anvil_value_t *second = anvil_build_gep(ctx, anvil_type_array(ctx, i32, 4), table, indices, 2, "second");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i32, second, "t"), anvil_build_load(ctx, i32, word, "w"), "sum");
    sum = anvil_build_add(ctx, sum, anvil_build_load(ctx, i32, plain, "p"), "sum");
    anvil_value_t *called = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "c", &called);
    sum = anvil_build_add(ctx, sum, called, "sum");
    anvil_build_ret(ctx, sum);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    CHECK(built, "a module of size-suffixed symbols is generated");
    if (built) {
        CHECK(strstr(assembly, "\"tab.b\"+4") && strstr(assembly, "\"v.w\"") && strstr(assembly, "\tjsr \"g.l\"\n"), "the operands quote them");
        CHECK(strstr(assembly, "\n\"f.s\":\n") && strstr(assembly, "\t.size \"f.s\", .-\"f.s\"\n") && strstr(assembly, "\n\"tab.b\":\n"),
              "so do their definitions");
        CHECK(strstr(assembly, "plain.d") && !strstr(assembly, "\"plain.d\""), "another dotted name stays plain");
        if (failures)
            fprintf(stderr, "%s", assembly);
    }
    free(assembly);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); i++)
        test_model(&models[i]);
    test_fp_result_in_second_operand(ANVIL_CPU_M68K_68040, "68040");
    test_fp_result_in_second_operand(ANVIL_CPU_M68K_68020, "68020");
    test_fp_result_in_second_operand(ANVIL_CPU_M68K_5475, "5475");
    test_extension_defined_twice();
    test_flags_after_address_spill();
    test_shared_conditions();
    test_overlong_symbol();
    test_size_suffixed_symbols();
    if (failures) {
        fprintf(stderr, "m68k_codegen_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("m68k_codegen_regression: passed\n");
    return 0;
}
