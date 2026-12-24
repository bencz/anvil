/* Generates functions that perform block memory operations (anvil_build_mem_*)
 * of every size in tests/mem_runtime_sizes.h and of a size known only when
 * they run, for one target and CPU; tests/mem_runtime_shim.c, compiled by
 * the platform C compiler, calls them and checks the bytes and results.
 *
 * Usage: mem_runtime_codegen <target>[/<bytes>] <cpu or -> <mode> <prefix> <out.s>
 * mode: inline (optimized, no routines), routine (optimized, the shim's
 * routines registered) or o0 (unoptimized, no routines).  /<bytes> lowers
 * as if every access wider than a byte had to sit at a multiple of the
 * smaller of its size and <bytes> (anvil_test_set_aligned_access_bytes),
 * which a CPU taking misaligned accesses runs whatever the lowering does. */
#include <anvil/anvil.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem_runtime_sizes.h"

typedef struct {
    anvil_ctx_t *ctx;
    anvil_module_t *mod;
    const char *prefix;
    anvil_type_t *bytes;
    anvil_type_t *i32;
    anvil_type_t *size;
    anvil_type_t *void_type;
} gen_t;

static int fail(const char *message, anvil_ctx_t *ctx)
{
    fprintf(stderr, "mem generator: %s%s%s\n", message, ctx ? ": " : "", ctx ? anvil_ctx_get_error(ctx) : "");
    return 1;
}

static anvil_func_t *function(gen_t *g, const char *what, int size, anvil_type_t *ret, anvil_type_t **params, size_t count)
{
    char name[64];
    if (size >= 0)
        snprintf(name, sizeof name, "%s_%s_%d", g->prefix, what, size);
    else
        snprintf(name, sizeof name, "%s_%s", g->prefix, what);
    anvil_type_t *type = anvil_type_func(g->ctx, ret, params, count, false);
    anvil_func_t *func = type ? anvil_func_create(g->mod, name, type, ANVIL_LINK_EXTERNAL) : NULL;
    if (func)
        anvil_set_insert_point(g->ctx, anvil_func_get_entry(func));
    return func;
}

static anvil_value_t *size_constant(gen_t *g, int size)
{
    return anvil_type_bit_width(g->size) == 64 ? anvil_const_u64(g->ctx, (uint64_t)size) : anvil_const_u32(g->ctx, (uint32_t)size);
}

/* void name(void *dst, const void *src[, size_t n]): a copy or a move. */
static bool transfer(gen_t *g, const char *what, int size, bool move, bool is_volatile)
{
    anvil_type_t *params[] = {g->bytes, g->bytes, g->size};
    anvil_func_t *func = function(g, what, size, g->void_type, params, size >= 0 ? 2 : 3);
    if (!func)
        return false;
    anvil_mem_op_attrs_t attrs = {.is_volatile = is_volatile};
    anvil_value_t *bytes = size >= 0 ? size_constant(g, size) : anvil_func_get_param(func, 2);
    anvil_value_t *dst = anvil_func_get_param(func, 0), *src = anvil_func_get_param(func, 1);
    bool built = move ? anvil_build_mem_move(g->ctx, dst, src, bytes, &attrs) : anvil_build_mem_copy(g->ctx, dst, src, bytes, &attrs);
    return built && anvil_build_ret_void(g->ctx);
}

/* void name(void *dst, int value[, size_t n]), or void name(void *dst) filling zeros; a volatile fill takes its byte
 * as a u8, the others as an i8. */
static bool fill(gen_t *g, const char *what, int size, bool zero, bool is_volatile)
{
    anvil_mem_op_attrs_t attrs = {.is_volatile = is_volatile};
    anvil_type_t *byte = is_volatile ? anvil_type_u8(g->ctx) : anvil_type_i8(g->ctx);
    anvil_type_t *params[] = {g->bytes, g->i32, g->size};
    size_t count = zero ? 1 : 2;
    anvil_func_t *func = function(g, what, size, g->void_type, params, size >= 0 ? count : 3);
    if (!func)
        return false;
    anvil_value_t *value = zero ? anvil_const_u8(g->ctx, 0) : anvil_build_trunc(g->ctx, anvil_func_get_param(func, 1), byte, "byte");
    anvil_value_t *bytes = size >= 0 ? size_constant(g, size) : anvil_func_get_param(func, 2);
    return value && anvil_build_mem_fill(g->ctx, anvil_func_get_param(func, 0), value, bytes, &attrs) && anvil_build_ret_void(g->ctx);
}

/* int32_t name(const void *a, const void *b[, size_t n]): the order, or 1 when equal and 0 otherwise. */
static bool compare(gen_t *g, const char *what, int size, bool equality, bool is_volatile)
{
    anvil_mem_op_attrs_t attrs = {.is_volatile = is_volatile};
    anvil_type_t *params[] = {g->bytes, g->bytes, g->size};
    anvil_func_t *func = function(g, what, size, g->i32, params, size >= 0 ? 2 : 3);
    if (!func)
        return false;
    anvil_value_t *bytes = size >= 0 ? size_constant(g, size) : anvil_func_get_param(func, 2);
    anvil_value_t *order = anvil_build_mem_compare(g->ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), bytes, &attrs, "order");
    if (order && equality) {
        anvil_value_t *equal = anvil_build_cmp_eq(g->ctx, order, anvil_const_i32(g->ctx, 0), "equal");
        order = equal ? anvil_build_zext(g->ctx, equal, g->i32, "result") : NULL;
    }
    return order && anvil_build_ret(g->ctx, order);
}

static bool sized(gen_t *g, int size)
{
    return transfer(g, "copy", size, false, false) && transfer(g, "move", size, true, false) && transfer(g, "vcopy", size, false, true) &&
           transfer(g, "vmove", size, true, true) && fill(g, "fill", size, false, false) && fill(g, "zero", size, true, false) &&
           fill(g, "vfill", size, false, true) && compare(g, "cmp", size, false, false) && compare(g, "eq", size, true, false) &&
           compare(g, "vcmp", size, false, true) && compare(g, "veq", size, true, true);
}

/* A copy from a constant global and a fill of a global, the globals operands themselves. */
static bool globals(gen_t *g)
{
    char name[64];
    static const char text[] = "block memory operations on globals!!";
    snprintf(name, sizeof name, "%s_text", g->prefix);
    anvil_type_t *text_type = anvil_type_array(g->ctx, anvil_type_i8(g->ctx), sizeof text);
    anvil_value_t *source = text_type ? anvil_module_add_global(g->mod, name, text_type, ANVIL_LINK_INTERNAL) : NULL;
    anvil_value_t *elements[sizeof text];
    for (size_t i = 0; i < sizeof text; i++)
        elements[i] = anvil_const_i8(g->ctx, (int8_t)text[i]);
    if (!source || !anvil_global_set_initializer(source, anvil_const_array(g->ctx, anvil_type_i8(g->ctx), elements, sizeof text)))
        return false;
    snprintf(name, sizeof name, "%s_area", g->prefix);
    anvil_type_t *area_type = anvil_type_array(g->ctx, anvil_type_i8(g->ctx), 64);
    anvil_value_t *area = area_type ? anvil_module_add_global(g->mod, name, area_type, ANVIL_LINK_EXTERNAL) : NULL;
    if (!area || !anvil_global_set_initializer(area, anvil_const_zero(g->ctx, area_type)))
        return false;
    anvil_type_t *params[] = {g->bytes};
    anvil_func_t *func = function(g, "gcopy", -1, g->void_type, params, 1);
    if (!func || !anvil_build_mem_copy(g->ctx, anvil_func_get_param(func, 0), source, size_constant(g, (int)sizeof text), NULL) ||
        !anvil_build_ret_void(g->ctx))
        return false;
    func = function(g, "gfill", -1, g->void_type, params, 0);
    if (!func || !anvil_build_mem_fill(g->ctx, area, anvil_const_u8(g->ctx, 0x5A), size_constant(g, 50), NULL) || !anvil_build_ret_void(g->ctx))
        return false;
    /* area[3..23) = area[0..20): a move between a global and an address in it. */
    func = function(g, "gmove", -1, g->void_type, params, 0);
    anvil_value_t *indices[] = {anvil_const_i32(g->ctx, 0), anvil_const_i32(g->ctx, 3)};
    anvil_value_t *inside = func ? anvil_build_gep(g->ctx, area_type, area, indices, 2, "inside") : NULL;
    return inside && anvil_build_mem_move(g->ctx, inside, area, size_constant(g, 20), NULL) && anvil_build_ret_void(g->ctx);
}

/* uint32_t <prefix>_inline_bytes: the sizes up to which these 1-aligned operations always expand inline, in at most
 * eight accesses: 16 bytes in overlapping words, or 8 bytes one by one where accesses must be aligned (doc/IR.md). */
static bool inline_bytes(gen_t *g)
{
    char name[64];
    snprintf(name, sizeof name, "%s_inline_bytes", g->prefix);
    anvil_type_t *u32 = anvil_type_u32(g->ctx);
    anvil_value_t *global = anvil_module_add_global(g->mod, name, u32, ANVIL_LINK_EXTERNAL);
    uint32_t bytes = anvil_ctx_get_arch_info(g->ctx)->aligned_access_bytes ? 8 : 16;
    return global && anvil_global_set_initializer(global, anvil_const_u32(g->ctx, bytes));
}

/* Constant sizes of narrow signed types: i8 200 copies 200 bytes, i16 40000 fills 40000. */
static bool narrow_sizes(gen_t *g)
{
    anvil_type_t *params[] = {g->bytes, g->bytes};
    anvil_func_t *func = function(g, "copy_i8", -1, g->void_type, params, 2);
    if (!func || !anvil_build_mem_copy(g->ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), anvil_const_i8(g->ctx, (int8_t)200), NULL) ||
        !anvil_build_ret_void(g->ctx))
        return false;
    func = function(g, "fill_i16", -1, g->void_type, params, 1);
    return func && anvil_build_mem_fill(g->ctx, anvil_func_get_param(func, 0), anvil_const_u8(g->ctx, 0x77), anvil_const_i16(g->ctx, (int16_t)40000), NULL) &&
           anvil_build_ret_void(g->ctx);
}

int main(int argc, char **argv)
{
    if (argc != 6)
        return fail("usage: mem_runtime_codegen <target>[/<bytes>] <cpu or -> <mode> <prefix> <out.s>", NULL);
    static const struct {
        const char *name;
        anvil_arch_t arch;
        anvil_abi_t abi;
    } targets[] = {
        {"x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_DEFAULT}, {"i386", ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT},   {"aarch64", ANVIL_ARCH_ARM64, ANVIL_ABI_DEFAULT},
        {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_DEFAULT},   {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_DEFAULT}, {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_DEFAULT},
        {"s390x", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV},
        {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_DEFAULT},
    };
    size_t chosen = sizeof targets / sizeof targets[0];
    const char *slash = strchr(argv[1], '/');
    size_t name_length = slash ? (size_t)(slash - argv[1]) : strlen(argv[1]);
    char *end = NULL;
    long aligned_access_bytes = slash ? strtol(slash + 1, &end, 10) : 0;
    bool bad_bytes = slash && (*end != '\0' || aligned_access_bytes < 2 || aligned_access_bytes > UINT8_MAX ||
                               (aligned_access_bytes & (aligned_access_bytes - 1)));
    for (size_t i = 0; i < sizeof targets / sizeof targets[0]; i++)
        if (strlen(targets[i].name) == name_length && strncmp(argv[1], targets[i].name, name_length) == 0)
            chosen = i;
    if (chosen == sizeof targets / sizeof targets[0] || bad_bytes)
        return fail("unknown target", NULL);
    bool routines = strcmp(argv[3], "routine") == 0, unoptimized = strcmp(argv[3], "o0") == 0;
    if (!routines && !unoptimized && strcmp(argv[3], "inline") != 0)
        return fail("unknown mode", NULL);
    gen_t g = {.ctx = anvil_ctx_create_for_target(targets[chosen].arch, NULL), .prefix = argv[4]};
    if (!g.ctx)
        return fail("no context", NULL);
    if (targets[chosen].abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(g.ctx, targets[chosen].abi) != ANVIL_OK)
        return fail("no such ABI", g.ctx);
    anvil_cpu_model_t cpu;
    if (strcmp(argv[2], "-") != 0 &&
        (!anvil_cpu_model_lookup(targets[chosen].arch, argv[2], &cpu) || anvil_ctx_set_cpu(g.ctx, cpu) != ANVIL_OK))
        return fail("no such CPU", g.ctx);
    anvil_test_set_aligned_access_bytes(g.ctx, (uint8_t)aligned_access_bytes);
    if (anvil_ctx_set_opt_level(g.ctx, unoptimized ? ANVIL_OPT_NONE : ANVIL_OPT_AGGRESSIVE) != ANVIL_OK)
        return fail("no optimization level", g.ctx);
    g.mod = anvil_module_create(g.ctx, "mem");
    g.bytes = anvil_type_ptr(g.ctx, anvil_type_i8(g.ctx));
    g.i32 = anvil_type_i32(g.ctx);
    g.size = anvil_ctx_get_arch_info(g.ctx)->ptr_size == 8 ? anvil_type_u64(g.ctx) : anvil_type_u32(g.ctx);
    g.void_type = anvil_type_void(g.ctx);
    bool ok = g.mod != NULL;
    if (ok && routines)
        ok = anvil_module_set_mem_routine(g.mod, ANVIL_OP_MEM_COPY, "shim_copy") && anvil_module_set_mem_routine(g.mod, ANVIL_OP_MEM_MOVE, "shim_move") &&
             anvil_module_set_mem_routine(g.mod, ANVIL_OP_MEM_FILL, "shim_fill") &&
             anvil_module_set_mem_routine(g.mod, ANVIL_OP_MEM_COMPARE, "shim_compare");
#define MEM_RUNTIME_SIZED(n) ok = ok && sized(&g, n);
    MEM_RUNTIME_SIZES(MEM_RUNTIME_SIZED)
#undef MEM_RUNTIME_SIZED
    ok = ok && sized(&g, -1) && globals(&g) && narrow_sizes(&g) && inline_bytes(&g);
    if (ok) {
        /* A 32-bit size on every target: widened to the pointer's width where that is wider. */
        anvil_type_t *params[] = {g.bytes, g.bytes, anvil_type_u32(g.ctx)};
        anvil_func_t *func = function(&g, "copy32", -1, g.void_type, params, 3);
        ok = func && anvil_build_mem_copy(g.ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), NULL) &&
             anvil_build_ret_void(g.ctx);
    }
    if (!ok)
        return fail("building the functions", g.ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(g.mod, &assembly, &length) != ANVIL_OK || !assembly)
        return fail("code generation", g.ctx);
    FILE *out = fopen(argv[5], "w");
    if (!out || fwrite(assembly, 1, length, out) != length || fclose(out) != 0)
        return fail("writing the assembly", NULL);
    free(assembly);
    anvil_module_destroy(g.mod);
    anvil_ctx_destroy(g.ctx);
    return 0;
}
