/* CTPOP, CTLZ, CTTZ and BSWAP: their types, constant folding (zero counts
 * its width) and known bits; on every target, the instruction each CPU
 * model has (and the fallback on a model without it), byte-reversed loads
 * and stores, lane-wise forms; the idioms the optimizer recognizes (byte
 * swaps by shifts, the SWAR population count, a select of a count at zero,
 * loops clearing or shifting out bits) and allocation failures in the
 * passes that rewrite them. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *what)
{
    if (!condition) {
        fprintf(stderr, "bit_count_regression: %s\n", what);
        failures++;
    }
}

static uint64_t reference(anvil_op_t op, uint64_t value, unsigned bits)
{
    uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1, result = 0;
    value &= mask;
    switch (op) {
    case ANVIL_OP_CTPOP:
        for (unsigned bit = 0; bit < bits; bit++)
            result += (value >> bit) & 1;
        return result;
    case ANVIL_OP_CTLZ:
        while (result < bits && !((value >> (bits - 1 - result)) & 1))
            result++;
        return result;
    case ANVIL_OP_CTTZ:
        while (result < bits && !((value >> result) & 1))
            result++;
        return result;
    default:
        for (unsigned byte = 0; byte < bits / 8; byte++)
            result |= ((value >> (8 * byte)) & 0xff) << (bits - 8 - 8 * byte);
        return result;
    }
}

static anvil_type_t *unsigned_type(anvil_ctx_t *ctx, unsigned bits)
{
    return bits == 8 ? anvil_type_u8(ctx) : bits == 16 ? anvil_type_u16(ctx) : bits == 32 ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
}

static anvil_value_t *unsigned_constant(anvil_ctx_t *ctx, unsigned bits, uint64_t value)
{
    return bits == 8 ? anvil_const_u8(ctx, (uint8_t)value) : bits == 16 ? anvil_const_u16(ctx, (uint16_t)value)
           : bits == 32 ? anvil_const_u32(ctx, (uint32_t)value) : anvil_const_u64(ctx, value);
}

static anvil_value_t *build_bit(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *value)
{
    switch (op) {
    case ANVIL_OP_CTPOP:
        return anvil_build_ctpop(ctx, value, "count");
    case ANVIL_OP_CTLZ:
        return anvil_build_ctlz(ctx, value, "count");
    case ANVIL_OP_CTTZ:
        return anvil_build_cttz(ctx, value, "count");
    default:
        return anvil_build_bswap(ctx, value, "swap");
    }
}

static const anvil_op_t operations[] = {ANVIL_OP_CTPOP, ANVIL_OP_CTLZ, ANVIL_OP_CTTZ, ANVIL_OP_BSWAP};

/* Every operation folds on zero, all ones, each single bit and a mixed
 * pattern, at each width it takes. */
static void fold_cases(void)
{
    static const unsigned widths[] = {8, 16, 32, 64};
    for (size_t o = 0; o < 4; o++) {
        for (size_t w = 0; w < 4; w++) {
            unsigned bits = widths[w];
            if (operations[o] == ANVIL_OP_BSWAP && bits == 8)
                continue;
            for (unsigned k = 0; k < bits + 3; k++) {
                uint64_t value = k == bits ? 0 : k == bits + 1 ? UINT64_MAX : k == bits + 2 ? UINT64_C(0x0123456789abcdef) : UINT64_C(1) << k;
                anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
                anvil_module_t *module = anvil_module_create(ctx, "fold");
                anvil_type_t *type = unsigned_type(ctx, bits);
                anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
                anvil_set_insert_point(ctx, func->entry);
                anvil_build_ret(ctx, build_bit(ctx, operations[o], unsigned_constant(ctx, bits, value)));
                bool valid = anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0);
                anvil_value_t *folded = func->entry->last->operands[0];
                valid = valid && folded->kind == ANVIL_VAL_CONST_INT && anvil_const_int_unsigned_value(folded) == reference(operations[o], value, bits);
                if (!valid)
                    fprintf(stderr, "fold: op=%d bits=%u value=%llx\n", (int)operations[o], bits, (unsigned long long)value);
                check(valid, "constant folding");
                anvil_module_destroy(module);
                anvil_ctx_destroy(ctx);
            }
        }
    }
}

/* Integers and integer vectors; a byte swap needs whole bytes, at least
 * two; floating values take none. */
static void type_cases(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "types");
    anvil_type_t *params[] = {anvil_type_u8(ctx), anvil_type_f64(ctx), anvil_type_vector(ctx, anvil_type_u32(ctx), 4)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    check(anvil_build_ctpop(ctx, anvil_func_get_param(func, 0), "a") != NULL, "ctpop of u8");
    check(anvil_build_bswap(ctx, anvil_func_get_param(func, 0), "b") == NULL, "bswap of u8 refused");
    anvil_ctx_clear_error(ctx);
    check(anvil_build_ctlz(ctx, anvil_func_get_param(func, 1), "c") == NULL, "ctlz of f64 refused");
    anvil_ctx_clear_error(ctx);
    anvil_value_t *lanes = anvil_build_cttz(ctx, anvil_func_get_param(func, 2), "d");
    check(lanes && anvil_types_equal(lanes->type, params[2]), "cttz of <4 x u32>");
    anvil_build_ret_void(ctx);
    check(anvil_func_verify(func, NULL, 0), "verified");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A count's bits above its width's bit length are known zero: (ctlz x) &
 * ~63 of a u32 is 0. */
static void known_bits_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "known");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u32, &u32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *count = anvil_build_ctlz(ctx, anvil_func_get_param(func, 0), "count");
    anvil_build_ret(ctx, anvil_build_and(ctx, count, anvil_const_u32(ctx, ~UINT32_C(63)), "high"));
    bool valid = anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR &&
                 anvil_func_verify(func, NULL, 0);
    anvil_value_t *result = func->entry->last->operands[0];
    check(valid && result->kind == ANVIL_VAL_CONST_INT && result->data.i == 0, "known zero high bits of a count");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu; /* 0: the architecture's default */
    anvil_op_t op;
    unsigned bits;
    const char *expect; /* in the assembly (NULL: no check) */
    const char *reject; /* not in it (NULL: no check) */
} target_case_t;

static const target_case_t target_cases[] = {
    {ANVIL_ARCH_X86_64, 0, ANVIL_OP_CTPOP, 32, "imul", "popcnt"},
    {ANVIL_ARCH_X86_64, 0, ANVIL_OP_CTLZ, 32, "bsrl", "lzcnt"},
    {ANVIL_ARCH_X86_64, 0, ANVIL_OP_CTTZ, 64, "bsfq", "tzcnt"},
    {ANVIL_ARCH_X86_64, 0, ANVIL_OP_BSWAP, 32, "bswapl", NULL},
    {ANVIL_ARCH_X86_64, 0, ANVIL_OP_BSWAP, 16, "bswapl", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, ANVIL_OP_CTPOP, 64, "popcntq", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, ANVIL_OP_CTTZ, 16, "bsfl", "tzcnt"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_K10, ANVIL_OP_CTLZ, 32, "lzcntl", "bsr"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTLZ, 64, "lzcntq", "bsr"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTLZ, 8, "lzcntl", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTTZ, 32, "tzcntl", "bsf"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, ANVIL_OP_BSWAP, 32, "shl", "bswap"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, ANVIL_OP_CTLZ, 32, "jnz 1f", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ANVIL_OP_BSWAP, 32, "bswapl", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ANVIL_OP_BSWAP, 64, "bswapl", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_OP_CTPOP, 32, "imul", "popcnt"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTPOP, 64, "popcntl", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTTZ, 64, "tzcntl", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTLZ, 32, "lzcntl", "bsr"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_OP_CTTZ, 32, "bsfl", "tzcnt"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_OP_CTLZ, 32, "cmovel %ecx", "jnz 1f"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ANVIL_OP_CTTZ, 32, "jnz 1f", "cmov"},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTLZ, 32, "clz w", NULL},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 64, "rbit x", NULL},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTPOP, 32, "addv b", NULL},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_BSWAP, 64, "rev x", NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, ANVIL_OP_CTLZ, 32, "cntlzw", NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, ANVIL_OP_CTLZ, 64, "cntlzw", NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, ANVIL_OP_CTPOP, 32, "mullw", "popcnt"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, ANVIL_OP_BSWAP, 32, "rlwimi", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, ANVIL_OP_CTLZ, 64, "cntlzd", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, ANVIL_OP_CTPOP, 64, "mulld", "popcnt"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, ANVIL_OP_CTTZ, 32, "cntlzw", "cnttz"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5P, ANVIL_OP_CTPOP, 64, "popcntb", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTPOP, 32, "popcntw", "popcntb"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTPOP, 64, "popcntd", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_CTTZ, 64, "cnttzd", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_BSWAP, 32, "rlwimi", "brw"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, ANVIL_OP_BSWAP, 64, "brd", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, ANVIL_OP_BSWAP, 32, "brw", "rlwimi"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_CTLZ, 64, NULL, "FLOGR"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_BSWAP, 32, "LRVR", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_BSWAP, 64, "LRVGR", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, ANVIL_OP_CTLZ, 32, "FLOGR", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, ANVIL_OP_CTTZ, 64, "FLOGR", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTPOP, 64, "SRLG  R2,R0,56", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTPOP, 32, "LLGCR", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTPOP, 64, "POPCNT", "SRLG"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTPOP, 32, "LLGFR R1", NULL},
    {ANVIL_ARCH_S390, 0, ANVIL_OP_BSWAP, 32, "SRL", "LRVR"},
    {ANVIL_ARCH_S370, 0, ANVIL_OP_CTPOP, 32, "SRL", "POPCNT"},
};

static anvil_ctx_t *target_ctx(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    return ctx;
}

static bool assembly_matches(const char *assembly, const char *expect, const char *reject)
{
    return assembly && (!expect || strstr(assembly, expect)) && (!reject || !strstr(assembly, reject));
}

/* u<bits> f(u<bits> x) { return op(x); } on the target. */
static void target_case(const target_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "bits");
    anvil_type_t *type = unsigned_type(ctx, target->bits);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_ret(ctx, build_bit(ctx, target->op, anvil_func_get_param(func, 0)));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 assembly_matches(assembly, target->expect, target->reject);
    if (!valid)
        fprintf(stderr, "target: arch=%d cpu=%d op=%d bits=%u expect=%s reject=%s\n%s\n", (int)target->arch, (int)target->cpu, (int)target->op,
                target->bits, target->expect ? target->expect : "-", target->reject ? target->reject : "-", assembly ? assembly : "");
    check(valid, "target instruction");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    int64_t index;       /* the element accessed */
    bool load;           /* else a store */
    bool shared;         /* the loaded value has another reader */
    bool is_volatile;
    const char *expect;
    const char *reject;
} access_case_t;

static const access_case_t access_cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, 0, true, false, false, "movbel", "bswap"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 64, 3, false, false, false, "movbeq", "bswap"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, 0, true, true, false, "bswapl", "movbe"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, 0, true, false, true, "bswapl", "movbe"},
    {ANVIL_ARCH_X86_64, 0, 64, 0, true, false, false, "bswapq", "movbe"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, 1, false, false, false, "movbel", "bswap"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 64, 0, true, false, false, "bswapl", "movbe"},
    {ANVIL_ARCH_ARM64, 0, 32, 0, true, false, false, "rev w", NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, 32, 0, true, false, false, "lwbrx", "rlwimi"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, 32, 2, false, false, false, "stwbrx", "rlwimi"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, 64, 1, true, false, false, "ldbrx", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 64, 0, false, false, false, "stdbrx", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, 64, 0, true, false, false, "rlwimi", "ldbrx"},
    {ANVIL_ARCH_ZARCH, 0, 32, 1, true, false, false, "LRV ", "LRVR"},
    {ANVIL_ARCH_ZARCH, 0, 64, 0, false, false, false, "STRVG", "LRVGR"},
};

/* u f(u *p) { return bswap(p[i]); } or void f(u *p, u v) { p[i] = bswap(v); },
 * a shared load also added to the swap. */
static void access_case(const access_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "access");
    anvil_type_t *type = unsigned_type(ctx, target->bits), *pointer = anvil_type_ptr(ctx, type);
    anvil_type_t *params[] = {pointer, type};
    anvil_type_t *func_type = anvil_type_func(ctx, target->load ? type : anvil_type_void(ctx), params, target->load ? 1 : 2, false);
    anvil_func_t *func = anvil_func_create(module, "f", func_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *index = anvil_const_i64(ctx, target->index);
    anvil_value_t *address = anvil_build_gep(ctx, type, anvil_func_get_param(func, 0), &index, 1, "element");
    anvil_memory_access_t access = {0, target->is_volatile};
    if (target->load) {
        anvil_value_t *loaded = anvil_build_load_ex(ctx, type, address, &access, "loaded");
        anvil_value_t *swapped = anvil_build_bswap(ctx, loaded, "swapped");
        anvil_build_ret(ctx, target->shared ? anvil_build_add(ctx, swapped, loaded, "sum") : swapped);
    } else {
        anvil_build_store_ex(ctx, anvil_build_bswap(ctx, anvil_func_get_param(func, 1), "swapped"), address, &access);
        anvil_build_ret_void(ctx);
    }
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 assembly_matches(assembly, target->expect, target->reject);
    if (!valid)
        fprintf(stderr, "access: arch=%d cpu=%d bits=%u load=%d expect=%s\n%s\n", (int)target->arch, (int)target->cpu, target->bits, target->load,
                target->expect, assembly ? assembly : "");
    check(valid, "byte-reversed access");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    anvil_op_t op;
    unsigned lane_bits;
    const char *expect; /* NULL: not priced */
} lanes_case_t;

static const lanes_case_t lanes_cases[] = {
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTPOP, 32, "uaddlp"},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTLZ, 16, "clz v"},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_BSWAP, 64, "rev64"},
    {ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 32, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, ANVIL_OP_CTPOP, 64, "vpopcntd"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, ANVIL_OP_CTTZ, 32, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_CTTZ, 8, "vctzb"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_BSWAP, 16, "xxbrh"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTPOP, 32, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTPOP, 8, NULL},
};

/* void f(<n x u> *p) { *p = op(*p); } where the table prices the lanes. */
static void lanes_case(const lanes_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "lanes");
    anvil_type_t *type = anvil_type_vector(ctx, unsigned_type(ctx, target->lane_bits), 128 / target->lane_bits);
    bool priced = anvil_vector_operation_cost(ctx, target->op, type) != 0;
    bool valid = priced == (target->expect != NULL);
    char *assembly = NULL;
    size_t length = 0;
    if (valid && priced) {
        anvil_type_t *pointer = anvil_type_ptr(ctx, type);
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *lanes = anvil_build_load(ctx, type, anvil_func_get_param(func, 0), "lanes");
        anvil_build_store(ctx, build_bit(ctx, target->op, lanes), anvil_func_get_param(func, 0));
        anvil_build_ret_void(ctx);
        valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && strstr(assembly, target->expect);
    }
    if (!valid)
        fprintf(stderr, "lanes: arch=%d op=%d lane_bits=%u priced=%d\n%s\n", (int)target->arch, (int)target->op, target->lane_bits, priced,
                assembly ? assembly : "");
    check(valid, "lane-wise form");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The returned value's defining operation. */
static anvil_op_t returned_op(anvil_func_t *func)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *last = block->last;
        if (last && last->op == ANVIL_OP_RET && last->num_operands == 1)
            return last->operands[0]->kind == ANVIL_VAL_INSTR ? last->operands[0]->data.instr->op : ANVIL_OP_NOP;
    }
    return ANVIL_OP_NOP;
}

static anvil_func_t *unary_function(anvil_ctx_t *ctx, anvil_module_t *module, anvil_type_t *param, anvil_type_t *result)
{
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, &param, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    return func;
}

/* The idioms, and near misses that are not the operation. */
typedef enum {
    IDIOM_SWAP32,
    IDIOM_SWAP16,
    IDIOM_SWAR64,
    IDIOM_SWAP32_PART_BYTE,    /* a mask 0xfe00 */
    IDIOM_SWAP32_SIGN_FILLED,  /* x >> 24 arithmetic */
    IDIOM_SWAP32_OVERLAPPING,  /* bytes 1 and 2 both from two sources */
    IDIOM_SWAR64_WRONG_SHIFT,  /* (x >> 2) & 0x55.. */
    IDIOM_SWAR64_WRONG_SUM,    /* a multiplier 0x01..00 */
} idiom_t;

/* (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24), and
 * a 16-bit swap computed in 32 bits then truncated. */
static void build_swap32(anvil_ctx_t *ctx, anvil_value_t *x, idiom_t idiom)
{
    anvil_value_t *high = anvil_const_u32(ctx, 24);
    anvil_value_t *a = idiom == IDIOM_SWAP32_SIGN_FILLED ? anvil_build_sar(ctx, x, high, "a") : anvil_build_shr(ctx, x, high, "a");
    uint32_t mask_b = idiom == IDIOM_SWAP32_PART_BYTE ? 0xfe00 : 0xff00, mask_c = idiom == IDIOM_SWAP32_OVERLAPPING ? 0xffff00 : 0xff0000;
    anvil_value_t *b = anvil_build_and(ctx, anvil_build_shr(ctx, x, anvil_const_u32(ctx, 8), "b"), anvil_const_u32(ctx, mask_b), "b");
    anvil_value_t *c = anvil_build_and(ctx, anvil_build_shl(ctx, x, anvil_const_u32(ctx, 8), "c"), anvil_const_u32(ctx, mask_c), "c");
    anvil_value_t *d = anvil_build_shl(ctx, x, anvil_const_u32(ctx, 24), "d");
    anvil_build_ret(ctx, anvil_build_or(ctx, anvil_build_or(ctx, a, b, "ab"), anvil_build_or(ctx, c, d, "cd"), "swap"));
}

static void build_swap16(anvil_ctx_t *ctx, anvil_value_t *x)
{
    anvil_value_t *wide = anvil_build_zext(ctx, x, anvil_type_u32(ctx), "wide");
    anvil_value_t *high = anvil_build_shr(ctx, wide, anvil_const_u32(ctx, 8), "high");
    anvil_value_t *low = anvil_build_shl(ctx, wide, anvil_const_u32(ctx, 8), "low");
    anvil_build_ret(ctx, anvil_build_trunc(ctx, anvil_build_or(ctx, high, low, "both"), anvil_type_u16(ctx), "swap"));
}

/* The SWAR population count of a u64. */
static void build_swar64(anvil_ctx_t *ctx, anvil_value_t *x, idiom_t idiom)
{
    anvil_value_t *first = anvil_const_u64(ctx, idiom == IDIOM_SWAR64_WRONG_SHIFT ? 2 : 1);
    anvil_value_t *halves = anvil_build_and(ctx, anvil_build_shr(ctx, x, first, "h"), anvil_const_u64(ctx, 0x5555555555555555ull), "h");
    anvil_value_t *pairs = anvil_build_sub(ctx, x, halves, "pairs");
    anvil_value_t *low = anvil_build_and(ctx, pairs, anvil_const_u64(ctx, 0x3333333333333333ull), "low");
    anvil_value_t *high = anvil_build_and(ctx, anvil_build_shr(ctx, pairs, anvil_const_u64(ctx, 2), "s"), anvil_const_u64(ctx, 0x3333333333333333ull), "high");
    anvil_value_t *nibbles = anvil_build_add(ctx, high, low, "nibbles");
    anvil_value_t *bytes = anvil_build_and(ctx, anvil_build_add(ctx, anvil_build_shr(ctx, nibbles, anvil_const_u64(ctx, 4), "n4"), nibbles, "b"),
                                           anvil_const_u64(ctx, 0x0f0f0f0f0f0f0f0full), "bytes");
    uint64_t multiplier = idiom == IDIOM_SWAR64_WRONG_SUM ? 0x0101010101010100ull : 0x0101010101010101ull;
    anvil_value_t *sum = anvil_build_mul(ctx, anvil_const_u64(ctx, multiplier), bytes, "sum");
    anvil_build_ret(ctx, anvil_build_shr(ctx, sum, anvil_const_u64(ctx, 56), "count"));
}

static void build_idiom(anvil_ctx_t *ctx, anvil_module_t *module, idiom_t idiom, anvil_func_t **out)
{
    bool swar = idiom == IDIOM_SWAR64 || idiom == IDIOM_SWAR64_WRONG_SHIFT || idiom == IDIOM_SWAR64_WRONG_SUM;
    anvil_type_t *type = swar ? anvil_type_u64(ctx) : idiom == IDIOM_SWAP16 ? anvil_type_u16(ctx) : anvil_type_u32(ctx);
    anvil_func_t *func = unary_function(ctx, module, type, type);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    if (swar)
        build_swar64(ctx, x, idiom);
    else if (idiom == IDIOM_SWAP16)
        build_swap16(ctx, x);
    else
        build_swap32(ctx, x, idiom);
    *out = func;
}

/* strength_reduce turns the idiom into the operation where the target has
 * it, and leaves it where only the generic sequence would compute it. */
static void idiom_case(anvil_arch_t arch, anvil_cpu_model_t cpu, idiom_t idiom, anvil_op_t expected)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "idiom");
    anvil_func_t *func;
    build_idiom(ctx, module, idiom, &func);
    bool valid = anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) && returned_op(func) == expected;
    if (!valid)
        fprintf(stderr, "idiom: arch=%d cpu=%d idiom=%d got=%d\n", (int)arch, (int)cpu, (int)idiom, (int)returned_op(func));
    check(valid, "idiom recognition");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* x != 0 ? count(x) : width (and x == 0 ? width : count(x)) is the count;
 * another constant keeps the select. */
static void select_case(anvil_op_t op, bool equal, int64_t at_zero, bool folds)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "select");
    anvil_type_t *u64 = anvil_type_u64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = unary_function(ctx, module, u64, i32);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *count = anvil_build_trunc(ctx, build_bit(ctx, op, x), i32, "count");
    anvil_value_t *test = equal ? anvil_build_cmp_eq(ctx, x, anvil_const_u64(ctx, 0), "zero") : anvil_build_cmp_ne(ctx, x, anvil_const_u64(ctx, 0), "set");
    anvil_value_t *width = anvil_const_i32(ctx, (int32_t)at_zero);
    anvil_build_ret(ctx, anvil_build_select(ctx, test, equal ? width : count, equal ? count : width, "chosen"));
    bool valid = anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) &&
                 (returned_op(func) == ANVIL_OP_TRUNC) == folds;
    check(valid, "select of a count at zero");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* u f(u x) { u c = 0; while (x) { x = step(x); c += 3; } return c; } with
 * step x & (x - amount), x >> amount (logical or arithmetic) or x << amount;
 * amount 1 empties x, 2 is a near miss. */
static anvil_func_t *build_bit_loop(anvil_ctx_t *ctx, anvil_module_t *module, unsigned bits, anvil_op_t step, unsigned amount)
{
    anvil_type_t *type = unsigned_type(ctx, bits);
    anvil_func_t *func = unary_function(ctx, module, type, type);
    anvil_block_t *entry = func->entry, *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *x = anvil_build_phi(ctx, type, "x"), *count = anvil_build_phi(ctx, type, "count");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, unsigned_constant(ctx, bits, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *by = unsigned_constant(ctx, bits, amount), *next;
    if (step == ANVIL_OP_AND)
        next = anvil_build_and(ctx, x, anvil_build_sub(ctx, x, by, "less"), "next");
    else if (step == ANVIL_OP_SHR)
        next = anvil_build_shr(ctx, x, by, "next");
    else if (step == ANVIL_OP_SAR)
        next = anvil_build_sar(ctx, x, by, "next");
    else
        next = anvil_build_shl(ctx, x, by, "next");
    anvil_value_t *counted = anvil_build_add(ctx, count, unsigned_constant(ctx, bits, 3), "counted");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(x, anvil_func_get_param(func, 0), entry);
    anvil_phi_add_incoming(x, next, body);
    anvil_phi_add_incoming(count, unsigned_constant(ctx, bits, 0), entry);
    anvil_phi_add_incoming(count, counted, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, count);
    return func;
}

static bool body_has(anvil_func_t *func, anvil_op_t op)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == op)
                return true;
        }
    }
    return false;
}

/* closed_form computes the trips with a bit count where the target has it;
 * the loop keeps its step elsewhere, and a step that is not the form. */
static void loop_case(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned bits, anvil_op_t step, unsigned amount, anvil_op_t count, bool rewritten)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "loop");
    anvil_func_t *func = build_bit_loop(ctx, module, bits, step, amount);
    anvil_pass_result_t status = anvil_pass_closed_form(func);
    bool valid = status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) && body_has(func, count) == rewritten &&
                 (status == ANVIL_PASS_RUN_CHANGED) == rewritten && body_has(func, step) == !rewritten;
    if (!valid)
        fprintf(stderr, "loop: arch=%d cpu=%d bits=%u step=%d amount=%u status=%d\n", (int)arch, (int)cpu, bits, (int)step, amount, (int)status);
    check(valid, "bit-counting loop in closed form");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Every allocation failing in turn leaves verifiable IR. */
static void allocation_failures(void)
{
    for (int which = 0; which < 3; which++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 200 && !completed; allowance++) {
            anvil_ctx_t *ctx = target_ctx(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL);
            anvil_module_t *module = anvil_module_create(ctx, "failure");
            anvil_func_t *func;
            if (which == 2)
                func = build_bit_loop(ctx, module, 32, ANVIL_OP_AND, 1);
            else
                build_idiom(ctx, module, which == 0 ? IDIOM_SWAP16 : IDIOM_SWAR64, &func);
            anvil_test_fail_alloc_after(ctx, allowance);
            anvil_pass_result_t status = which == 2 ? anvil_pass_closed_form(func) : anvil_pass_strength_reduce(func);
            anvil_test_disable_alloc_fail(ctx);
            anvil_ctx_clear_error(ctx);
            char error[256] = {0};
            bool valid = anvil_func_verify(func, error, sizeof(error));
            completed = status == ANVIL_PASS_RUN_CHANGED;
            if (!valid)
                fprintf(stderr, "allocation failure: which=%d allowance=%zu status=%d error=%s\n", which, allowance, (int)status, error);
            check(valid, "verifiable IR after an allocation failure");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
        check(completed, "allocation failure run completed");
    }
}

int main(void)
{
    fold_cases();
    type_cases();
    known_bits_case();
    for (size_t i = 0; i < sizeof(target_cases) / sizeof(target_cases[0]); i++)
        target_case(&target_cases[i]);
    for (size_t i = 0; i < sizeof(access_cases) / sizeof(access_cases[0]); i++)
        access_case(&access_cases[i]);
    for (size_t i = 0; i < sizeof(lanes_cases) / sizeof(lanes_cases[0]); i++)
        lanes_case(&lanes_cases[i]);

    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAP32, ANVIL_OP_BSWAP);
    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAP16, ANVIL_OP_BSWAP);
    idiom_case(ANVIL_ARCH_ARM64, 0, IDIOM_SWAP32, ANVIL_OP_BSWAP);
    idiom_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, IDIOM_SWAP32, ANVIL_OP_BSWAP);
    idiom_case(ANVIL_ARCH_ZARCH, 0, IDIOM_SWAP16, ANVIL_OP_BSWAP);
    idiom_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, IDIOM_SWAP32, ANVIL_OP_OR);
    idiom_case(ANVIL_ARCH_S390, 0, IDIOM_SWAP32, ANVIL_OP_OR);
    idiom_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, IDIOM_SWAR64, ANVIL_OP_CTPOP);
    idiom_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, IDIOM_SWAR64, ANVIL_OP_CTPOP);
    idiom_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, IDIOM_SWAR64, ANVIL_OP_CTPOP);
    idiom_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, IDIOM_SWAR64, ANVIL_OP_CTPOP);
    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAR64, ANVIL_OP_SHR);
    idiom_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, IDIOM_SWAR64, ANVIL_OP_SHR);
    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAP32_PART_BYTE, ANVIL_OP_OR);
    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAP32_SIGN_FILLED, ANVIL_OP_OR);
    idiom_case(ANVIL_ARCH_X86_64, 0, IDIOM_SWAP32_OVERLAPPING, ANVIL_OP_OR);
    idiom_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, IDIOM_SWAR64_WRONG_SHIFT, ANVIL_OP_SHR);
    idiom_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, IDIOM_SWAR64_WRONG_SUM, ANVIL_OP_SHR);

    select_case(ANVIL_OP_CTLZ, false, 64, true);
    select_case(ANVIL_OP_CTTZ, true, 64, true);
    select_case(ANVIL_OP_CTPOP, false, 0, true);
    select_case(ANVIL_OP_CTLZ, false, 63, false);
    select_case(ANVIL_OP_CTTZ, true, 32, false);

    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, 32, ANVIL_OP_AND, 1, ANVIL_OP_CTPOP, true);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 32, ANVIL_OP_AND, 1, ANVIL_OP_CTPOP, false);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 32, ANVIL_OP_SHR, 1, ANVIL_OP_CTLZ, true);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 32, ANVIL_OP_SHL, 1, ANVIL_OP_CTTZ, true);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 16, ANVIL_OP_SHR, 1, ANVIL_OP_CTLZ, true);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 32, ANVIL_OP_SAR, 1, ANVIL_OP_CTLZ, false);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 32, ANVIL_OP_SHR, 2, ANVIL_OP_CTLZ, false);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, 64, ANVIL_OP_SHL, 2, ANVIL_OP_CTTZ, false);
    loop_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, 32, ANVIL_OP_AND, 2, ANVIL_OP_CTPOP, false);
    loop_case(ANVIL_ARCH_ARM64, 0, 64, ANVIL_OP_AND, 1, ANVIL_OP_CTPOP, true);
    loop_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, 32, ANVIL_OP_SHL, 1, ANVIL_OP_CTTZ, true);
    loop_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, 64, ANVIL_OP_AND, 1, ANVIL_OP_CTPOP, false);
    loop_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 32, ANVIL_OP_SHR, 1, ANVIL_OP_CTLZ, true);
    loop_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 64, ANVIL_OP_SHR, 1, ANVIL_OP_CTLZ, false);
    loop_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 64, ANVIL_OP_SHR, 1, ANVIL_OP_CTLZ, true);
    loop_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 64, ANVIL_OP_AND, 1, ANVIL_OP_CTPOP, false);

    allocation_failures();

    if (failures) {
        fprintf(stderr, "bit_count_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("bit_count_regression: all checks passed\n");
    return 0;
}
