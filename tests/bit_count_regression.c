/* CTPOP, CTLZ, CTTZ and BSWAP: their types, constant folding (zero counts
 * its width) and known bits; on every target, the instruction each CPU
 * model has (and the fallback on a model without it), byte-reversed loads
 * and stores, lane-wise forms; the idioms the optimizer recognizes (byte
 * swaps by shifts, the SWAR population count, a select of a count at zero,
 * loops clearing or shifting out bits, bytes loaded one by one and
 * assembled into a word); counts of operands known nonzero,
 * without the zero case; the x86 CPU models' features; and allocation
 * failures in the passes that rewrite them and in code generation. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_arm64_mir.h>
#include <anvil/anvil_mainframe_mir.h>
#include <anvil/anvil_ppc_mir.h>
#include <anvil/anvil_x86_64_mir.h>
#include <anvil/anvil_x86_mir.h>
#include <anvil/anvil_opt.h>
#include "../src/backend/common/ir_lower.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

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
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_K10, ANVIL_OP_CTTZ, 32, "bsfl", "tzcnt"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_BULLDOZER, ANVIL_OP_CTLZ, 64, "lzcntq", "bsr"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_BULLDOZER, ANVIL_OP_CTTZ, 64, "bsfq", "tzcnt"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_PILEDRIVER, ANVIL_OP_CTTZ, 64, "tzcntq", "bsf"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_PILEDRIVER, ANVIL_OP_BSWAP, 32, "bswapl", "movbe"},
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
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5, ANVIL_OP_CTPOP, 64, "popcntb", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5, ANVIL_OP_CTPOP, 32, ", 26\n", "popcntw"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5, ANVIL_OP_CTPOP, 64, ", 57\n", "popcntd"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, ANVIL_OP_CTPOP, 64, NULL, "popcnt"},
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
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTTZ, 32, "FLOGR", "POPCNT"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, ANVIL_OP_CTTZ, 64, "FLOGR", "POPCNT"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTTZ, 32, "POPCNT", "FLOGR"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTTZ, 64, "POPCNT", "FLOGR"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5, ANVIL_OP_CTTZ, 32, "cntlzw", "popcnt"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER5, ANVIL_OP_CTTZ, 64, "cntlzd", "popcnt"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTTZ, 32, "popcntw", "cntlzw"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTTZ, 64, "popcntd", "cntlzd"},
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
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 32, 1100, true, false, false, "LRV ", "LRVR"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 64, 600, false, false, false, "STRVG", "LRVGR"},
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
    anvil_memory_access_t access = { .is_volatile = target->is_volatile };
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

static anvil_func_t *unary_function(anvil_ctx_t *ctx, anvil_module_t *module, anvil_type_t *param, anvil_type_t *result)
{
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, &param, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    return func;
}

/* Whether every PowerPC byte-reversed access of `assembly` (an X-form:
 * "lwbrx rT, rA, rB", rA 0 for none) addresses the frame through its stack
 * or frame pointer, and there is one at least. */
static bool reversed_accesses_on_frame(const char *assembly)
{
    size_t count = 0;
    for (const char *line = strstr(assembly, "brx "); line; line = strstr(line + 1, "brx ")) {
        const char *first = strchr(line, ',');
        const char *second = first ? strchr(first + 1, ',') : NULL;
        const char *end = second ? strchr(second, '\n') : NULL;
        if (!end)
            return false;
        const char *base = strncmp(first + 2, "0,", 2) == 0 ? second + 2 : first + 2;
        size_t length = (size_t)(strchr(base, ',') && strchr(base, ',') < end ? strchr(base, ',') - base : end - base);
        if (!((length == 3 && strncmp(base, "%r1", 3) == 0) || (length == 4 && strncmp(base, "%r31", 4) == 0)))
            return false;
        count++;
    }
    return count > 0;
}

/* u f(u x) { u slot[2]; slot[1] = bswap(x); return bswap(slot[1]); } at
 * O0, which keeps the store and the load: both reversed accesses address
 * the frame slot. */
static void frame_access_case(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned bits)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "frame");
    anvil_type_t *type = unsigned_type(ctx, bits);
    anvil_func_t *func = unary_function(ctx, module, type, type);
    anvil_value_t *slot = anvil_build_alloca(ctx, anvil_type_array(ctx, type, 2), "slot");
    anvil_value_t *index = anvil_const_i64(ctx, 1);
    anvil_value_t *element = anvil_build_gep(ctx, type, anvil_build_bitcast(ctx, slot, anvil_type_ptr(ctx, type), "first"), &index, 1, "element");
    anvil_build_store(ctx, anvil_build_bswap(ctx, anvil_func_get_param(func, 0), "swapped"), element);
    anvil_build_ret(ctx, anvil_build_bswap(ctx, anvil_build_load(ctx, type, element, "loaded"), "back"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 reversed_accesses_on_frame(assembly);
    if (!valid)
        fprintf(stderr, "frame access: arch=%d bits=%u\n%s\n", (int)arch, bits, assembly ? assembly : "");
    check(valid, "a byte-reversed access of a frame slot addresses the frame");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* u g[4]; u get(void) { return bswap(g[1]); } void put(u v) { g[1] =
 * bswap(v); }: the address of g[1] has reversed accesses alone.  A
 * PowerPC printer folds a global's low part into the displacement of the
 * accesses based on it, and a SystemZ one addresses a global relative to
 * the instruction, but neither byte-reversed form (an X-form, LRV and
 * STRV) takes that operand: both functions put the whole address in a
 * register (`whole`, the instruction adding the low part or the one
 * loading the address) for their `reversed` access.  x86's movbe takes
 * any memory operand: `whole` is then the symbol operand itself. */
static void global_access_case(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned bits, const char *whole, const char *reversed)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "global");
    anvil_type_t *type = unsigned_type(ctx, bits);
    anvil_value_t *global = anvil_module_add_global(module, "g", anvil_type_array(ctx, type, 4), ANVIL_LINK_EXTERNAL);
    anvil_value_t *indices[] = {anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 1)};
    anvil_func_t *get = anvil_func_create(module, "get", anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, get->entry);
    anvil_value_t *element = anvil_build_gep(ctx, anvil_type_array(ctx, type, 4), global, indices, 2, "element");
    anvil_build_ret(ctx, anvil_build_bswap(ctx, anvil_build_load(ctx, type, element, "loaded"), "swapped"));
    anvil_func_t *put = anvil_func_create(module, "put", anvil_type_func(ctx, anvil_type_void(ctx), &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, put->entry);
    element = anvil_build_gep(ctx, anvil_type_array(ctx, type, 4), global, indices, 2, "element");
    anvil_build_store(ctx, anvil_build_bswap(ctx, anvil_func_get_param(put, 0), "swapped"), element);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(get, NULL, 0) && anvil_func_verify(put, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 assembly_matches(assembly, reversed, NULL);
    const char *first = valid ? strstr(assembly, whole) : NULL;
    valid = first && strstr(first + 1, whole);
    if (!valid)
        fprintf(stderr, "global access: arch=%d bits=%u whole=%s\n%s\n", (int)arch, bits, whole, assembly ? assembly : "");
    check(valid, "a byte-reversed access of a global has its whole address");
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
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_BSWAP, 16, "xxbrh %vs"},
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

/* Words assembled from loaded bytes, and near misses. */
typedef enum {
    BYTES_LE32,       /* p[0] | p[1] << 8 | p[2] << 16 | p[3] << 24 */
    BYTES_BE32,       /* p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] */
    BYTES_LE16_IN32,  /* p[0] | p[1] << 8, a u32 */
    BYTES_LE64,
    BYTES_BE16,       /* a u16 */
    BYTES_HALVES,     /* h[0] << 16 | h[1], two u16 loads */
    BYTES_HALVES_LE,  /* h[0] | h[1] << 16 */
    BYTES_PARTIAL,    /* (((u16 *)p)[0] & 0xff) | p[1] << 8: one byte of a u16 load, a u32 */
    BYTES_INDEXED,    /* p[i] | p[i + 1] << 8 ..., i a parameter */
    BYTES_STORE,      /* a store between the loads, before the first OR */
    BYTES_VOLATILE,   /* one load volatile */
    BYTES_ROOTS,      /* p[0], q[1], p[2], p[3] */
    BYTES_GAP,        /* p[0], p[1], p[3], p[4] */
    BYTES_REUSED,     /* p[1] also returned on its own */
    BYTES_SHARED,     /* w = p[0] | p[1] << 8, then w | p[2] << 16 | p[3] << 24, added to w */
} bytes_shape_t;

/* u f(u8 *p, u8 *q, idx i) { return <shape>; } */
static anvil_func_t *build_bytes(anvil_ctx_t *ctx, anvil_module_t *module, bytes_shape_t shape)
{
    unsigned count = shape == BYTES_LE64 ? 8 : shape == BYTES_LE16_IN32 || shape == BYTES_BE16 || shape == BYTES_PARTIAL ? 2 : 4;
    anvil_type_t *result = shape == BYTES_LE64 ? anvil_type_u64(ctx) : shape == BYTES_BE16 ? anvil_type_u16(ctx) : anvil_type_u32(ctx);
    bool halves = shape == BYTES_HALVES || shape == BYTES_HALVES_LE;
    anvil_type_t *element = halves ? anvil_type_u16(ctx) : anvil_type_u8(ctx);
    anvil_type_t *index_type = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), anvil_type_ptr(ctx, element), index_type};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *p = anvil_func_get_param(func, 0), *q = anvil_func_get_param(func, 1), *i = anvil_func_get_param(func, 2);
    if (halves)
        count = 2;
    anvil_value_t *word = NULL, *second = NULL, *pair = NULL;
    for (unsigned at = 0; at < count; at++) {
        int64_t offset = shape == BYTES_GAP && at >= 2 ? at + 1 : at;
        anvil_value_t *index = anvil_ctx_get_arch_info(ctx)->ptr_size == 8 ? anvil_const_i64(ctx, offset) : anvil_const_i32(ctx, (int32_t)offset);
        if (shape == BYTES_INDEXED)
            index = anvil_build_add(ctx, i, index, "index");
        anvil_value_t *base = shape == BYTES_ROOTS && at == 1 ? q : p;
        anvil_value_t *address = anvil_build_gep(ctx, element, base, &index, 1, "address");
        anvil_memory_access_t access = {.is_volatile = shape == BYTES_VOLATILE && at == 2};
        anvil_type_t *u16 = anvil_type_u16(ctx);
        anvil_value_t *loaded = shape == BYTES_PARTIAL && at == 0
                                    ? anvil_build_load(ctx, u16, anvil_build_bitcast(ctx, p, anvil_type_ptr(ctx, u16), "halves"), "half")
                                    : anvil_build_load_ex(ctx, element, address, &access, "loaded");
        if (shape == BYTES_STORE && at == 1)
            anvil_build_store(ctx, anvil_const_u8(ctx, 0), q);
        if (at == 1)
            second = loaded;
        anvil_value_t *wide = loaded->type == result ? loaded : anvil_build_zext(ctx, loaded, result, "wide");
        if (shape == BYTES_PARTIAL && at == 0)
            wide = anvil_build_and(ctx, wide, anvil_const_u32(ctx, 0xff), "low");
        bool big = shape == BYTES_BE32 || shape == BYTES_BE16 || shape == BYTES_HALVES;
        unsigned shift = (big ? count - 1 - at : at) * (unsigned)element->size * 8;
        anvil_value_t *amount = result->size == 8 ? anvil_const_u64(ctx, shift) : result->size == 2 ? anvil_const_u16(ctx, (uint16_t)shift)
                                                                                                    : anvil_const_u32(ctx, shift);
        anvil_value_t *placed = shift ? anvil_build_shl(ctx, wide, amount, "placed") : wide;
        word = word ? anvil_build_or(ctx, word, placed, "word") : placed;
        if (at == 1)
            pair = word;
    }
    if (shape == BYTES_REUSED)
        word = anvil_build_add(ctx, word, anvil_build_zext(ctx, second, result, "again"), "sum");
    if (shape == BYTES_SHARED)
        word = anvil_build_add(ctx, word, pair, "sum");
    anvil_build_ret(ctx, word);
    return func;
}

static size_t count_op(anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

/* strength_reduce makes the assembly one load (and its byte swap in the
 * order opposite to the target's, where native; its zero extension where
 * narrower), erasing the byte loads, or leaves it, on `cpu` with the
 * features `on` enabled and `off` disabled. */
static void bytes_feature_case(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_cpu_features_t on, anvil_cpu_features_t off, bytes_shape_t shape,
                               anvil_op_t expected, size_t loads)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    check((!on || anvil_ctx_enable_feature(ctx, on) == ANVIL_OK) && (!off || anvil_ctx_disable_feature(ctx, off) == ANVIL_OK), "bytes: features set");
    anvil_module_t *module = anvil_module_create(ctx, "bytes");
    anvil_func_t *func = build_bytes(ctx, module, shape);
    bool valid = anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0);
    anvil_op_t got = returned_op(func);
    valid &= got == expected && count_op(func, ANVIL_OP_LOAD) == loads;
    if (!valid)
        fprintf(stderr, "bytes: arch=%d cpu=%d shape=%d got=%d loads=%zu\n", (int)arch, (int)cpu, (int)shape, (int)got, count_op(func, ANVIL_OP_LOAD));
    check(valid, "loaded bytes assembled");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void bytes_case(anvil_arch_t arch, anvil_cpu_model_t cpu, bytes_shape_t shape, anvil_op_t expected, size_t loads)
{
    bytes_feature_case(arch, cpu, 0, 0, shape, expected, loads);
}

/* Every target's code for a word assembled from bytes in either order:
 * one wide load, byte-reversed where the order is not the target's. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bytes_shape_t shape;
    const char *expect;
    const char *reject;
} bytes_code_case_t;

static const bytes_code_case_t bytes_code_cases[] = {
    {ANVIL_ARCH_X86_64, 0, BYTES_LE32, "movl (%rdi), %eax", "movzb"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, BYTES_BE32, "movbel (%rdi)", "movzb"},
    {ANVIL_ARCH_X86_64, 0, BYTES_LE64, "movq (%rdi), %rax", "movzb"},
    {ANVIL_ARCH_X86, 0, BYTES_LE32, "movl (%", "movzb"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, BYTES_BE32, "bswapl", "movzb"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, BYTES_BE32, "movzb", "bswap"},
    {ANVIL_ARCH_X86, 0, BYTES_LE64, "movl 4(%", "movzb"},
    {ANVIL_ARCH_ARM64, 0, BYTES_LE32, "ldr w0, [x0]", "ldrb"},
    {ANVIL_ARCH_ARM64, 0, BYTES_BE32, "rev w", "ldrb"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, BYTES_LE32, "lwz ", "lbz"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, BYTES_BE32, "lwbrx", "lbz"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, BYTES_BE32, "lwz ", "lbz"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, BYTES_LE64, "ldbrx", "lbz"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, BYTES_LE32, "lwbrx", "lbz"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, BYTES_BE32, "lwz ", "lbz"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, BYTES_LE64, "lwz %r12, 4(%r3)", "lbz"},
    {ANVIL_ARCH_ZARCH, 0, BYTES_LE32, "LRV ", "LLC "},
    {ANVIL_ARCH_ZARCH, 0, BYTES_BE32, "         L     ", "LLC "},
    {ANVIL_ARCH_S390, 0, BYTES_BE32, "         L     ", "IC "},
    {ANVIL_ARCH_S370_XA, 0, BYTES_BE32, "         L     ", "IC "},
    {ANVIL_ARCH_S370, 0, BYTES_BE32, "         L     ", "IC "},
};

static void bytes_code_case(const bytes_code_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "bytes");
    anvil_func_t *func = build_bytes(ctx, module, target->shape);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, target->expect, target->reject);
    if (!valid)
        fprintf(stderr, "bytes code: arch=%d cpu=%d shape=%d expect=%s reject=%s\n%s\n", (int)target->arch, (int)target->cpu, (int)target->shape, target->expect,
                target->reject, assembly ? assembly : "");
    check(valid, "assembled bytes code");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The order of every target and whether it swaps: the shapes on each. */
static void bytes_cases(void)
{
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_ctx_t *ctx = target_ctx(arch, 0);
        bool big = anvil_ctx_get_arch_info(ctx)->endian == ANVIL_ENDIAN_BIG;
        bool swap32 = anvil_bit_operation_native(ctx, ANVIL_OP_BSWAP, 32), swap64 = anvil_bit_operation_native(ctx, ANVIL_OP_BSWAP, 64);
        bool swap16 = anvil_bit_operation_native(ctx, ANVIL_OP_BSWAP, 16);
        anvil_ctx_destroy(ctx);
        bytes_case(arch, 0, BYTES_LE32, big ? (swap32 ? ANVIL_OP_BSWAP : ANVIL_OP_OR) : ANVIL_OP_LOAD, big && !swap32 ? 4 : 1);
        bytes_case(arch, 0, BYTES_BE32, big ? ANVIL_OP_LOAD : (swap32 ? ANVIL_OP_BSWAP : ANVIL_OP_OR), !big && !swap32 ? 4 : 1);
        bytes_case(arch, 0, BYTES_LE16_IN32, big && !swap16 ? ANVIL_OP_OR : ANVIL_OP_ZEXT, big && !swap16 ? 2 : 1);
        bytes_case(arch, 0, BYTES_LE64, big ? (swap64 ? ANVIL_OP_BSWAP : ANVIL_OP_OR) : ANVIL_OP_LOAD, big && !swap64 ? 8 : 1);
        bytes_case(arch, 0, BYTES_BE16, big ? ANVIL_OP_LOAD : (swap16 ? ANVIL_OP_BSWAP : ANVIL_OP_OR), !big && !swap16 ? 2 : 1);
        bytes_case(arch, 0, BYTES_HALVES, big ? ANVIL_OP_LOAD : ANVIL_OP_OR, big ? 1 : 2);
        bytes_case(arch, 0, BYTES_HALVES_LE, big ? ANVIL_OP_OR : ANVIL_OP_LOAD, big ? 2 : 1);
        /* On a little-endian target the low byte of the u16 is p[0] and
         * p[1] its high byte, so the whole is the u16 extended (one load);
         * on a big-endian one the low byte of the u16 is the byte p[1] loads
         * again, and both loads stay. */
        bytes_case(arch, 0, BYTES_PARTIAL, big ? ANVIL_OP_OR : ANVIL_OP_ZEXT, big ? 2 : 1);
        bytes_case(arch, 0, BYTES_INDEXED, big ? (swap32 ? ANVIL_OP_BSWAP : ANVIL_OP_OR) : ANVIL_OP_LOAD, big && !swap32 ? 4 : 1);
        bytes_case(arch, 0, BYTES_STORE, ANVIL_OP_OR, 4);
        /* The first two bytes are still one load where they combine. */
        size_t pair = big && !swap16 ? 4 : 3;
        bytes_case(arch, 0, BYTES_VOLATILE, ANVIL_OP_OR, pair);
        bytes_case(arch, 0, BYTES_ROOTS, ANVIL_OP_OR, 4);
        bytes_case(arch, 0, BYTES_GAP, ANVIL_OP_OR, pair);
        bytes_case(arch, 0, BYTES_REUSED, ANVIL_OP_ADD, big && !swap32 ? 4 : 2);
        /* The word and the pair it contains, each one load. */
        bytes_case(arch, 0, BYTES_SHARED, ANVIL_OP_ADD, big && !swap32 ? 4 : 2);
    }
    /* Before ISA 2.07 (POWER8) a little-endian access must be aligned;
     * another POWER8 feature does not lift that. */
    bytes_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER7, BYTES_LE32, ANVIL_OP_OR, 4);
    bytes_feature_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER7, ANVIL_FEATURE_PPC_PARTWORD_ATOMICS, 0, BYTES_LE32, ANVIL_OP_OR, 4);
    bytes_feature_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER7, ANVIL_FEATURE_PPC_ISA207, 0, BYTES_LE32, ANVIL_OP_LOAD, 1);
    bytes_feature_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 0, ANVIL_FEATURE_PPC_ISA207, BYTES_LE32, ANVIL_OP_OR, 4);
    bytes_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, BYTES_LE32, ANVIL_OP_LOAD, 1);
    /* The 68000 faults on a word at an odd address; the 68020 takes any. */
    bytes_case(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68000, BYTES_BE32, ANVIL_OP_OR, 4);
    bytes_case(ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68020, BYTES_BE32, ANVIL_OP_LOAD, 1);
    for (size_t i = 0; i < sizeof(bytes_code_cases) / sizeof(bytes_code_cases[0]); i++)
        bytes_code_case(&bytes_code_cases[i]);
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

/* x != 0 ? count(x) + INT32_MAX : the sum wrapped at zero: the add no-wrap
 * does not hold at zero, so the select stays; without the mark it folds. */
static void select_no_wrap_case(bool no_wrap)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "select");
    anvil_type_t *u64 = anvil_type_u64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_func_t *func = unary_function(ctx, module, u64, i32);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *count = anvil_build_trunc(ctx, build_bit(ctx, ANVIL_OP_CTLZ, x), i32, "count");
    anvil_value_t *sum = anvil_build_add(ctx, count, anvil_const_i32(ctx, INT32_MAX), "sum");
    anvil_value_t *wrapped = anvil_const_i32(ctx, (int32_t)((uint32_t)INT32_MAX + 64u));
    anvil_value_t *test = anvil_build_cmp_ne(ctx, x, anvil_const_u64(ctx, 0), "set");
    bool valid = anvil_set_no_wrap(sum, no_wrap);
    anvil_build_ret(ctx, anvil_build_select(ctx, test, sum, wrapped, "chosen"));
    valid = valid && anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) &&
            (returned_op(func) == ANVIL_OP_ADD) == !no_wrap;
    check(valid, "select of a no-wrap operation of a count at zero");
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

/* What the models claim, against the vendors' documentation: the K7
 * before the Athlon XP has no SSE, the first K8 revisions no SSE3, family
 * 10h no SSSE3 or SSE4.1/4.2 (SSE4a and ABM), Bulldozer FMA4 but not FMA3
 * (Piledriver added FMA3 and BMI1). */
typedef struct {
    anvil_arch_t arch;
    const char *name;
    anvil_cpu_features_t has;
    anvil_cpu_features_t lacks;
} model_case_t;

static const model_case_t model_cases[] = {
    {ANVIL_ARCH_X86, "athlon", ANVIL_FEATURE_X86_CMOV | ANVIL_FEATURE_X86_MMX, ANVIL_FEATURE_X86_SSE | ANVIL_FEATURE_X86_SSE2},
    {ANVIL_ARCH_X86, "athlon-xp", ANVIL_FEATURE_X86_SSE, ANVIL_FEATURE_X86_SSE2},
    {ANVIL_ARCH_X86_64, "k8", ANVIL_FEATURE_X86_SSE2, ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_CX16},
    {ANVIL_ARCH_X86_64, "k8-sse3", ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_CX16, ANVIL_FEATURE_X86_SSSE3 | ANVIL_FEATURE_X86_POPCNT},
    {ANVIL_ARCH_X86_64, "k10", ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_SSE4A | ANVIL_FEATURE_X86_CX16 | ANVIL_FEATURE_X86_POPCNT | ANVIL_FEATURE_X86_LZCNT,
     ANVIL_FEATURE_X86_SSSE3 | ANVIL_FEATURE_X86_SSE41 | ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_BMI1},
    {ANVIL_ARCH_X86_64, "bulldozer",
     ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_SSE4A | ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_LZCNT | ANVIL_FEATURE_X86_AES | ANVIL_FEATURE_X86_PCLMUL,
     ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_BMI1 | ANVIL_FEATURE_X86_F16C | ANVIL_FEATURE_X86_MOVBE | ANVIL_FEATURE_X86_AVX2},
    {ANVIL_ARCH_X86_64, "piledriver", ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_BMI1 | ANVIL_FEATURE_X86_F16C | ANVIL_FEATURE_X86_SSE4A | ANVIL_FEATURE_X86_LZCNT,
     ANVIL_FEATURE_X86_BMI2 | ANVIL_FEATURE_X86_MOVBE | ANVIL_FEATURE_X86_AVX2},
    {ANVIL_ARCH_PPC64, "power4", 0, ANVIL_FEATURE_PPC_POPCNTB | ANVIL_FEATURE_PPC_POPCNTD},
    {ANVIL_ARCH_PPC64, "power5", ANVIL_FEATURE_PPC_POPCNTB, ANVIL_FEATURE_PPC_POPCNTD | ANVIL_FEATURE_PPC_FPRND},
    {ANVIL_ARCH_PPC64, "power5+", ANVIL_FEATURE_PPC_POPCNTB | ANVIL_FEATURE_PPC_FPRND, ANVIL_FEATURE_PPC_POPCNTD},
    {ANVIL_ARCH_PPC64, "power9", ANVIL_FEATURE_PPC_POPCNTB | ANVIL_FEATURE_PPC_POPCNTD | ANVIL_FEATURE_PPC_ISA300, ANVIL_FEATURE_PPC_ISA310},
    {ANVIL_ARCH_PPC64, "power10", ANVIL_FEATURE_PPC_ISA300 | ANVIL_FEATURE_PPC_ISA310, 0},
    {ANVIL_ARCH_PPC64, "power11", ANVIL_FEATURE_PPC_ISA310, 0},
    {ANVIL_ARCH_PPC32, "476fp", ANVIL_FEATURE_PPC_POPCNTB, ANVIL_FEATURE_PPC_POPCNTD},
    {ANVIL_ARCH_PPC32, "g4", 0, ANVIL_FEATURE_PPC_POPCNTB},
};

static anvil_ctx_t *model_ctx(anvil_arch_t arch, const char *name)
{
    anvil_cpu_model_t cpu;
    if (!anvil_cpu_model_lookup(arch, name, &cpu))
        return NULL;
    return target_ctx(arch, cpu);
}

static void model_case(const model_case_t *model)
{
    anvil_ctx_t *ctx = model_ctx(model->arch, model->name);
    bool valid = ctx != NULL;
    for (unsigned bit = 0; valid && bit < 64; bit++) {
        anvil_cpu_features_t feature = UINT64_C(1) << bit;
        if (((model->has | model->lacks) & feature) && anvil_ctx_has_feature(ctx, feature) != ((model->has & feature) != 0))
            valid = false;
    }
    if (!valid)
        fprintf(stderr, "model: %s\n", model->name);
    check(valid, "CPU model features");
    anvil_ctx_destroy(ctx);
}

/* The bit-count features and what they build on: enabling one brings
 * what it needs, disabling one removes what needs it. */
static void feature_dependency_case(void)
{
    anvil_ctx_t *ctx = model_ctx(ANVIL_ARCH_PPC64, "power4");
    bool valid = ctx && anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_PPC_POPCNTD) == ANVIL_OK &&
                 anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_POPCNTB) &&
                 anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_POPCNTB) == ANVIL_OK &&
                 !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_POPCNTD) &&
                 anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_PPC_ISA310) == ANVIL_OK &&
                 anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ISA300) &&
                 anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_ISA300) == ANVIL_OK &&
                 !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ISA310);
    check(valid, "bit-count feature dependencies");
    if (ctx)
        anvil_ctx_destroy(ctx);
}

typedef enum {
    EMITS_FLOAT_ADD,  /* float f(float a, float b) { return a + b; } */
    EMITS_VECTOR_MUL, /* void f(<4 x u32> *p) { *p = *p * *p; } (SSE4.1 pmulld) */
    EMITS_FMA,        /* double f(double a, double b, double c) { return fma(a, b, c); } (FMA3) */
} emits_t;

typedef struct {
    anvil_arch_t arch;
    const char *name;
    emits_t shape;
    const char *expect; /* NULL: the model has no price for it */
    const char *reject;
} model_code_case_t;

/* No instruction of a feature the model lacks is emitted: the code of
 * an operation the model has, and no price (so no vectorizer or front end
 * forms it) for one it lacks. */
static const model_code_case_t model_code_cases[] = {
    {ANVIL_ARCH_X86, "athlon", EMITS_FLOAT_ADD, "fadd", "xmm"},
    {ANVIL_ARCH_X86_64, "k10", EMITS_VECTOR_MUL, NULL, NULL},
    {ANVIL_ARCH_X86_64, "bulldozer", EMITS_VECTOR_MUL, "pmulld", NULL},
    {ANVIL_ARCH_X86_64, "bulldozer", EMITS_FMA, NULL, NULL},
    {ANVIL_ARCH_X86_64, "piledriver", EMITS_FMA, "vfmadd", NULL},
    {ANVIL_ARCH_X86_64, "k8", EMITS_FMA, NULL, NULL},
};

static void model_code_case(const model_code_case_t *target)
{
    anvil_ctx_t *ctx = model_ctx(target->arch, target->name);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "model") : NULL;
    bool valid = module != NULL;
    char *assembly = NULL;
    size_t length = 0;
    if (valid) {
        anvil_type_t *f32 = anvil_type_f32(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *lanes = anvil_type_vector(ctx, anvil_type_u32(ctx), 4), *pointer = anvil_type_ptr(ctx, lanes);
        anvil_type_t *floats[] = {f32, f32}, *doubles[] = {f64, f64, f64};
        bool priced = target->shape == EMITS_FLOAT_ADD ||
                      (target->shape == EMITS_FMA ? anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, f64, ANVIL_VECTOR_SHAPE_SCALAR)
                                                  : anvil_vector_operation_cost(ctx, ANVIL_OP_MUL, lanes)) != 0;
        valid = priced == (target->expect != NULL);
        anvil_type_t *type = target->shape == EMITS_FLOAT_ADD ? anvil_type_func(ctx, f32, floats, 2, false)
                             : target->shape == EMITS_FMA     ? anvil_type_func(ctx, f64, doubles, 3, false)
                                                              : anvil_type_func(ctx, anvil_type_void(ctx), &pointer, 1, false);
        anvil_func_t *func = anvil_func_create(module, "f", type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        if (target->shape == EMITS_FLOAT_ADD) {
            anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "sum"));
        } else if (target->shape == EMITS_FMA) {
            anvil_build_ret(ctx, anvil_build_fma(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), "fused"));
        } else {
            anvil_value_t *loaded = anvil_build_load(ctx, lanes, anvil_func_get_param(func, 0), "lanes");
            anvil_build_store(ctx, anvil_build_mul(ctx, loaded, loaded, "squares"), anvil_func_get_param(func, 0));
            anvil_build_ret_void(ctx);
        }
        if (valid && priced)
            valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                    assembly_matches(assembly, target->expect, target->reject);
    }
    if (!valid)
        fprintf(stderr, "model code: %s shape=%d expect=%s reject=%s\n%s\n", target->name, (int)target->shape, target->expect ? target->expect : "-",
                target->reject ? target->reject : "-", assembly ? assembly : "");
    check(valid, "CPU model code");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Where a count's operand is known nonzero (operand_nonzero, set by
 * anvil_opt_prepare_codegen), and where it is not. */
typedef enum {
    NONZERO_DOMINATED,   /* if (x != 0) return count(x); return 99; */
    NONZERO_FALSE_EDGE,  /* if (x == 0) return 99; return count(x); */
    NONZERO_KNOWN_BIT,   /* return count(x | 0x100); */
    NONZERO_ROTATED,     /* sum = 0; if (x) do { sum += count(x); x &= x - 1; } while (x); return sum; */
    NONZERO_SELECT,      /* return x != 0 ? count(x) : 7; */
    NONZERO_SELECT_CAST, /* return (unsigned)(x != 0 ? (signed)count(x) : 7); */
    NONZERO_GUARDED_PHI, /* if (x) { pre: rest = x; do { sum += count(rest); rest &= rest - 1; } while (rest); } (the guard on pre's edge) */
    NONZERO_UNTESTED,    /* return count(x); */
    NONZERO_OTHER_TEST,  /* if (x + 1 != 0) return count(x); return 99; */
    NONZERO_JOINED,      /* if (x != 0) goto join; join: return count(x); */
    NONZERO_ENTRY_LOOP,  /* entry: c = count(x); if (x != 0) goto entry; return c; (the call enters too) */
    NONZERO_SELECT_ZERO, /* return x == 0 ? count(x) : 7; */
    NONZERO_SELECT_ALSO, /* c = count(x); return (x != 0 ? c : 7) + c; */
    NONZERO_PHI_OPEN,    /* rest = x; do { sum += count(rest); rest &= rest - 1; } while (rest); (no guard on entry) */
} nonzero_shape_t;

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    nonzero_shape_t shape;
    anvil_op_t op;
    unsigned bits;
    const char *expect;
    const char *reject;
} nonzero_case_t;

static const nonzero_case_t nonzero_cases[] = {
    {ANVIL_ARCH_X86_64, 0, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "bsfq", "cmov"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_FALSE_EDGE, ANVIL_OP_CTLZ, 32, "bsrl", "cmov"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_KNOWN_BIT, ANVIL_OP_CTTZ, 32, "bsfl", "cmov"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_ROTATED, ANVIL_OP_CTTZ, 64, "bsfq", "cmov"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_SELECT, ANVIL_OP_CTTZ, 32, "bsfl", "$32"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_UNTESTED, ANVIL_OP_CTTZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_OTHER_TEST, ANVIL_OP_CTTZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_JOINED, ANVIL_OP_CTLZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_SELECT_CAST, ANVIL_OP_CTTZ, 32, "bsfl", "$32"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_GUARDED_PHI, ANVIL_OP_CTLZ, 64, "bsrq", "cmov"},
    {ANVIL_ARCH_X86_64, 0, NONZERO_ENTRY_LOOP, ANVIL_OP_CTTZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_SELECT_ZERO, ANVIL_OP_CTTZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_SELECT_ALSO, ANVIL_OP_CTLZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_PHI_OPEN, ANVIL_OP_CTTZ, 64, "cmoveq", NULL},
    {ANVIL_ARCH_X86_64, 0, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 16, "bsfl", "cmov"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 32, "bsfl", "cmovel"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, NONZERO_DOMINATED, ANVIL_OP_CTLZ, 32, "bsrl", "jnz 1f"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "cmovne", "$32, %ecx"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NONZERO_ROTATED, ANVIL_OP_CTLZ, 64, "cmovne", "$63, %ecx"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NONZERO_UNTESTED, ANVIL_OP_CTTZ, 64, "$32, %ecx", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "bsfl", NULL},
    {ANVIL_ARCH_ARM64, 0, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "rbit x", NULL},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 32, "neg", "addi"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, NONZERO_UNTESTED, ANVIL_OP_CTTZ, 32, "cntlzw", "neg"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "neg", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "cnttzd", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, "ALGFI R", NULL},   /* -x, logical under MVS (doc/MAINFRAME.md, "The program mask") */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, NONZERO_UNTESTED, ANVIL_OP_CTTZ, 64, "FLOGR", "ALGFI"},
    {ANVIL_ARCH_S390, 0, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64, " MR ", NULL},
};

static anvil_instr_t *find_op(anvil_func_t *func, anvil_op_t op)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == op)
                return instr;
        }
    }
    return NULL;
}

static anvil_func_t *build_nonzero(anvil_ctx_t *ctx, anvil_module_t *module, nonzero_shape_t shape, anvil_op_t op, unsigned bits)
{
    anvil_type_t *type = unsigned_type(ctx, bits);
    anvil_func_t *func = unary_function(ctx, module, type, type);
    anvil_value_t *x = anvil_func_get_param(func, 0), *zero = unsigned_constant(ctx, bits, 0), *other = unsigned_constant(ctx, bits, 99);
    bool single = shape == NONZERO_KNOWN_BIT || shape == NONZERO_SELECT || shape == NONZERO_UNTESTED || shape == NONZERO_SELECT_ZERO ||
                  shape == NONZERO_SELECT_ALSO || shape == NONZERO_SELECT_CAST;
    anvil_block_t *entry = func->entry, *then = single ? NULL : anvil_block_create(func, "then");
    anvil_block_t *otherwise = single || shape == NONZERO_ENTRY_LOOP ? NULL : anvil_block_create(func, "otherwise");
    switch (shape) {
    case NONZERO_DOMINATED:
    case NONZERO_OTHER_TEST: {
        anvil_value_t *tested = shape == NONZERO_DOMINATED ? x : anvil_build_add(ctx, x, unsigned_constant(ctx, bits, 1), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, tested, zero, "set"), then, otherwise);
        break;
    }
    case NONZERO_FALSE_EDGE:
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, x, zero, "empty"), otherwise, then);
        break;
    case NONZERO_JOINED:
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), otherwise, then);
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_br(ctx, then);
        anvil_set_insert_point(ctx, then);
        anvil_build_ret(ctx, build_bit(ctx, op, x));
        return func;
    case NONZERO_ROTATED: {
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), then, otherwise);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *rest = anvil_build_phi(ctx, type, "rest"), *sum = anvil_build_phi(ctx, type, "sum");
        anvil_value_t *total = anvil_build_add(ctx, sum, build_bit(ctx, op, rest), "total");
        anvil_value_t *next = anvil_build_and(ctx, rest, anvil_build_sub(ctx, rest, unsigned_constant(ctx, bits, 1), "below"), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, zero, "more"), then, otherwise);
        anvil_phi_add_incoming(rest, x, entry);
        anvil_phi_add_incoming(rest, next, then);
        anvil_phi_add_incoming(sum, zero, entry);
        anvil_phi_add_incoming(sum, total, then);
        anvil_set_insert_point(ctx, otherwise);
        anvil_value_t *result = anvil_build_phi(ctx, type, "result");
        anvil_phi_add_incoming(result, zero, entry);
        anvil_phi_add_incoming(result, total, then);
        anvil_build_ret(ctx, result);
        return func;
    }
    case NONZERO_KNOWN_BIT:
        anvil_build_ret(ctx, build_bit(ctx, op, anvil_build_or(ctx, x, unsigned_constant(ctx, bits, 0x10), "marked")));
        return func;
    case NONZERO_SELECT:
        anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), build_bit(ctx, op, x), unsigned_constant(ctx, bits, 7),
                                                "chosen"));
        return func;
    case NONZERO_UNTESTED:
        anvil_build_ret(ctx, build_bit(ctx, op, x));
        return func;
    case NONZERO_ENTRY_LOOP: {
        anvil_value_t *count = build_bit(ctx, op, x);
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), entry, then);
        anvil_set_insert_point(ctx, then);
        anvil_build_ret(ctx, count);
        return func;
    }
    case NONZERO_SELECT_CAST: {
        anvil_type_t *signed_type = bits == 64 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
        anvil_value_t *count = anvil_build_bitcast(ctx, build_bit(ctx, op, x), signed_type, "signed");
        anvil_value_t *seven = bits == 64 ? anvil_const_i64(ctx, 7) : anvil_const_i32(ctx, 7);
        anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), count, seven, "chosen");
        anvil_build_ret(ctx, anvil_build_bitcast(ctx, chosen, type, "result"));
        return func;
    }
    case NONZERO_GUARDED_PHI: {
        anvil_block_t *pre = anvil_block_create(func, "pre");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), pre, otherwise);
        anvil_set_insert_point(ctx, pre);
        anvil_build_br(ctx, then);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *rest = anvil_build_phi(ctx, type, "rest"), *sum = anvil_build_phi(ctx, type, "sum");
        anvil_value_t *total = anvil_build_add(ctx, sum, build_bit(ctx, op, rest), "total");
        anvil_value_t *next = anvil_build_and(ctx, rest, anvil_build_sub(ctx, rest, unsigned_constant(ctx, bits, 1), "below"), "next");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, zero, "more"), then, done);
        anvil_phi_add_incoming(rest, x, pre);
        anvil_phi_add_incoming(rest, next, then);
        anvil_phi_add_incoming(sum, zero, pre);
        anvil_phi_add_incoming(sum, total, then);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, total);
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_ret(ctx, other);
        return func;
    }
    case NONZERO_SELECT_ZERO:
        anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_eq(ctx, x, zero, "empty"), build_bit(ctx, op, x), unsigned_constant(ctx, bits, 7),
                                                "chosen"));
        return func;
    case NONZERO_SELECT_ALSO: {
        anvil_value_t *count = build_bit(ctx, op, x);
        anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, x, zero, "set"), count, unsigned_constant(ctx, bits, 7), "chosen");
        anvil_build_ret(ctx, anvil_build_add(ctx, chosen, count, "both"));
        return func;
    }
    case NONZERO_PHI_OPEN: {
        anvil_build_br(ctx, then);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *rest = anvil_build_phi(ctx, type, "rest"), *sum = anvil_build_phi(ctx, type, "sum");
        anvil_value_t *total = anvil_build_add(ctx, sum, build_bit(ctx, op, rest), "total");
        anvil_value_t *next = anvil_build_and(ctx, rest, anvil_build_sub(ctx, rest, unsigned_constant(ctx, bits, 1), "below"), "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, next, zero, "more"), then, otherwise);
        anvil_phi_add_incoming(rest, x, entry);
        anvil_phi_add_incoming(rest, next, then);
        anvil_phi_add_incoming(sum, zero, entry);
        anvil_phi_add_incoming(sum, total, then);
        anvil_set_insert_point(ctx, otherwise);
        anvil_build_ret(ctx, total);
        return func;
    }
    }
    anvil_set_insert_point(ctx, then);
    anvil_build_ret(ctx, build_bit(ctx, op, x));
    anvil_set_insert_point(ctx, otherwise);
    anvil_build_ret(ctx, other);
    return func;
}

static void nonzero_case(const nonzero_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "nonzero");
    anvil_func_t *func = build_nonzero(ctx, module, target->shape, target->op, target->bits);
    bool nonzero = target->shape < NONZERO_UNTESTED;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_opt_prepare_codegen(module);
    anvil_instr_t *count = find_op(func, target->op);
    valid &= count && count->operand_nonzero == nonzero;
    char *assembly = NULL;
    size_t length = 0;
    anvil_error_t status = valid ? anvil_module_codegen(module, &assembly, &length) : ANVIL_ERR_INVALID_ARG;
    valid = valid && status == ANVIL_OK && assembly_matches(assembly, target->expect, target->reject);
    if (!valid)
        fprintf(stderr, "nonzero: arch=%d cpu=%d shape=%d op=%d bits=%u expect=%s reject=%s\n%s\n", (int)target->arch, (int)target->cpu,
                (int)target->shape, (int)target->op, target->bits, target->expect, target->reject ? target->reject : "-", assembly ? assembly : "");
    check(valid, "count of a nonzero operand");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Code generation without its preparation (O0) keeps no mark an earlier
 * preparation set. */
static void stale_nonzero_case(void)
{
    anvil_ctx_t *ctx = target_ctx(ANVIL_ARCH_X86_64, 0);
    anvil_module_t *module = anvil_module_create(ctx, "stale");
    anvil_func_t *func = build_nonzero(ctx, module, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64);
    bool valid = anvil_opt_prepare_codegen(module) && find_op(func, ANVIL_OP_CTTZ)->operand_nonzero;
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, "cmoveq", NULL) &&
            !find_op(func, ANVIL_OP_CTTZ)->operand_nonzero;
    check(valid, "code generation at O0 clears the nonzero marks");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Code generation, then a change that leaves the count unguarded (the
 * branch's targets exchanged: the count runs for zero), then the function
 * lowered alone through a per-function entry point: no stale mark drops
 * the zero case. */
typedef enum { LOWER_X86_64, LOWER_X86, LOWER_ARM64, LOWER_PPC32, LOWER_PPC64, LOWER_PPC64LE, LOWER_ZARCH, LOWER_BACKEND } lower_entry_t;

static anvil_ppc_variant_t ppc_variant(lower_entry_t entry)
{
    return entry == LOWER_PPC32 ? ANVIL_PPC_VARIANT_PPC32 : entry == LOWER_PPC64LE ? ANVIL_PPC_VARIANT_PPC64LE : ANVIL_PPC_VARIANT_PPC64;
}

static anvil_mir_func_t *lower_alone(lower_entry_t entry, anvil_func_t *func)
{
    switch (entry) {
    case LOWER_X86_64:
        return anvil_x86_64_lower_func_to_mir(func);
    case LOWER_X86:
        return anvil_x86_lower_func_to_mir(func);
    case LOWER_ARM64:
        return anvil_arm64_lower_func_to_mir(func);
    case LOWER_PPC32:
    case LOWER_PPC64:
    case LOWER_PPC64LE:
        return anvil_ppc_lower_func_to_mir(func, ppc_variant(entry));
    case LOWER_ZARCH:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_ZARCH);
    default:
        return NULL;
    }
}

static void changed_after_codegen(anvil_arch_t arch, anvil_cpu_model_t cpu, lower_entry_t entry)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "changed");
    anvil_func_t *func = build_nonzero(ctx, module, NONZERO_DOMINATED, ANVIL_OP_CTTZ, 64);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    free(assembly);
    assembly = NULL;
    anvil_instr_t *branch = func->entry->last;
    valid = valid && branch && branch->op == ANVIL_OP_BR_COND && !find_op(func, ANVIL_OP_CTTZ)->operand_nonzero;
    if (valid) {
        anvil_block_t *taken = branch->true_block;
        branch->true_block = branch->false_block;
        branch->false_block = taken;
    }
    if (valid && entry == LOWER_BACKEND) {
        valid = ctx->backend->ops->codegen_func(ctx->backend, func, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, "cmoveq", NULL);
    } else if (valid) {
        anvil_mir_func_t *mir = lower_alone(entry, func);
        valid = mir != NULL;
        for (size_t index = 0; valid && index < anvil_mir_num_instrs(mir); index++) {
            anvil_mir_instr_info_t info;
            valid = anvil_mir_get_instr_info(mir, index, &info) && !info.no_zero_case;
        }
        anvil_mir_func_destroy(mir);
    }
    if (!valid)
        fprintf(stderr, "changed after code generation: arch=%d entry=%d\n%s\n", (int)arch, (int)entry, assembly ? assembly : "");
    check(valid, "a count unguarded after code generation keeps its zero case");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Allocates and prints `mir` for `entry` on a CPU with `features`: the
 * text, which the caller frees, or NULL. */
static char *print_mir(lower_entry_t entry, anvil_cpu_features_t features, anvil_mir_func_t *mir)
{
    char *assembly = NULL;
    size_t length = 0;
    bool printed = false;
    anvil_mir_func_set_cpu_features(mir, features);
    switch (entry) {
    case LOWER_X86_64:
        printed = anvil_x86_64_regalloc_mir(mir) && anvil_x86_64_emit_mir(mir, &assembly, &length);
        break;
    case LOWER_X86:
        printed = anvil_x86_regalloc_mir(mir) && anvil_x86_emit_mir(mir, &assembly, &length);
        break;
    case LOWER_PPC32:
    case LOWER_PPC64:
    case LOWER_PPC64LE:
        printed = anvil_ppc_regalloc_mir_features(mir, ppc_variant(entry), features) &&
                  anvil_ppc_emit_mir_features(mir, ppc_variant(entry), features, &assembly, &length);
        break;
    case LOWER_ZARCH:
        printed = anvil_mainframe_regalloc_mir_features(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, features) &&
                  anvil_mainframe_emit_mir_features(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, features, &assembly, &length);
        break;
    default:
        break;
    }
    if (!printed) {
        free(assembly);
        return NULL;
    }
    return assembly;
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    lower_entry_t entry;
    unsigned bits;
    const char *load;     /* the constant's move into a register, as printed */
    const char *reversed; /* the store's mnemonic */
} constant_store_case_t;

static const constant_store_case_t constant_store_cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, LOWER_X86_64, 32, "$4660, %", "movbel"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, LOWER_X86_64, 64, "$4660, %", "movbeq"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, LOWER_X86, 32, "$4660, %", "movbel"},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, LOWER_PPC32, 32, ", 4660\n", "stwbrx"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, LOWER_PPC64, 64, ", 4660\n", "stdbrx"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, LOWER_PPC64LE, 32, ", 4660\n", "stwbrx"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, LOWER_ZARCH, 32, ",4660\n", "STRV "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, LOWER_ZARCH, 64, ",4660\n", "STRVG"},
};

/* u g; void put(void) { g = bswap(0x1234); } at O0 (the swap of a constant
 * folds from O1 on), and the MachineIR it lowers to, a constant moved to a
 * register and stored byte-reversed, built directly.  No byte-reversed form
 * takes an immediate, and a plain store of one would drop the swap: the
 * constant stays in a register, which the reversed store writes. */
static void constant_store_case(const constant_store_case_t *target)
{
    anvil_ctx_t *ctx = target_ctx(target->arch, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "constant");
    anvil_type_t *type = unsigned_type(ctx, target->bits);
    anvil_value_t *global = anvil_module_add_global(module, "g", type, ANVIL_LINK_EXTERNAL);
    anvil_func_t *func = anvil_func_create(module, "put", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_store(ctx, anvil_build_bswap(ctx, unsigned_constant(ctx, target->bits, 0x1234), "swapped"), global);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 assembly_matches(assembly, target->load, NULL) && assembly_matches(assembly, target->reversed, NULL);
    if (!valid)
        fprintf(stderr, "constant store: arch=%d bits=%u expect=%s, %s\n%s\n", (int)target->arch, target->bits, target->load, target->reversed,
                assembly ? assembly : "");
    check(valid, "a byte-reversed store of a constant stores it from a register");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);

    anvil_mir_func_t *mir = anvil_mir_func_create("put");
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, (uint16_t)target->bits);
    anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, target->entry == LOWER_X86 || target->entry == LOWER_PPC32 ? 32 : 64);
    anvil_mir_vreg_t stored[] = {value, address};
    bool built = mir && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 0x1234) &&
                 anvil_mir_add_instr_symbol(mir, ANVIL_MIR_OP_SYMBOL_ADDR, address, NULL, 0, "g") &&
                 anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
                 anvil_mir_set_instr_byte_reversed(mir, anvil_mir_num_instrs(mir) - 1, true) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    assembly = built ? print_mir(target->entry, anvil_cpu_model_features(target->cpu), mir) : NULL;
    valid = assembly_matches(assembly, target->load, NULL) && assembly_matches(assembly, target->reversed, NULL);
    if (!valid)
        fprintf(stderr, "constant store, MachineIR: entry=%d bits=%u expect=%s, %s\n%s\n", (int)target->entry, target->bits, target->load, target->reversed,
                assembly ? assembly : "");
    check(valid, "a byte-reversed MachineIR store of a constant stores it from a register");
    free(assembly);
    anvil_mir_func_destroy(mir);
}

/* Only a leading or trailing count can drop its zero case. */
static void no_zero_case_setter(void)
{
    anvil_mir_func_t *func = anvil_mir_func_create("counts");
    anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(func, ANVIL_MIR_REG_GPR, 64, false);
    anvil_mir_vreg_t population = anvil_mir_add_vreg_typed(func, ANVIL_MIR_REG_GPR, 64, false);
    anvil_mir_vreg_t trailing = anvil_mir_add_vreg_typed(func, ANVIL_MIR_REG_GPR, 64, false);
    anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, value, 12);
    anvil_mir_add_scalar(func, ANVIL_OP_CTPOP, population, &value, 1, 64);
    anvil_mir_add_scalar(func, ANVIL_OP_CTTZ, trailing, &value, 1, 64);
    anvil_mir_vreg_t kept[] = {population, trailing};
    anvil_mir_add_instr(func, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 2);
    anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    check(!anvil_mir_set_instr_no_zero_case(func, 0, true), "a constant has no zero case to drop");
    check(!anvil_mir_set_instr_no_zero_case(func, 1, true), "a population count has no zero case to drop");
    check(anvil_mir_set_instr_no_zero_case(func, 2, true), "a trailing count drops its zero case");
    anvil_mir_instr_info_t info;
    check(anvil_mir_get_instr_info(func, 2, &info) && info.no_zero_case, "the count reports no zero case");
    char error[256] = {0};
    check(anvil_mir_verify(func, error, sizeof(error)), error);
    anvil_mir_func_destroy(func);
}

/* Whether a line of `assembly` moves a register to itself: `mnemonic`, then
 * one operand twice ("movl %r8d, %r8d", "mov w9, w9"). */
static bool moves_to_itself(const char *assembly, const char *mnemonic)
{
    size_t length = strlen(mnemonic);
    for (const char *line = assembly; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        while (*line == '\t' || *line == ' ')
            line++;
        if (strncmp(line, mnemonic, length) != 0)
            continue;
        const char *source = line + length, *comma = strchr(source, ',');
        const char *end = strchr(source, '\n');
        if (!comma || (end && comma > end))
            continue;
        size_t source_length = (size_t)(comma - source);
        const char *target = comma + 2;
        size_t target_length = end ? (size_t)(end - target) : strlen(target);
        if (source_length == target_length && strncmp(source, target, source_length) == 0)
            return true;
    }
    return false;
}

/* The de Bruijn lookup's multiplier and table give every one bit's index,
 * a zero operand entry 0 (the count of 1, which the zero correction makes
 * the width), and no count byte is the literal's terminator. */
static void trailing_table_math(unsigned bits)
{
    char table[ANVIL_IR_TRAILING_TABLE_BYTES];
    unsigned shift;
    uint64_t multiplier = anvil_ir_trailing_table(bits, table, &shift);
    uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    bool valid = shift == (bits == 64 ? 58u : 27u) && strlen(table) == bits && table[0] == 1;
    for (unsigned count = 0; count < bits; count++)
        valid = valid && table[((multiplier << count) & mask) >> shift] == (char)(count + 1);
    check(valid, "de Bruijn trailing count table");
}

/* u<bits> f(u<bits> x) { return cttz(x); } (of x | 1 << 20 at 32 or 64
 * bits where `nonzero`; a narrow value's count is never of zero) where
 * neither a population nor a leading count is priced: the `word`-bit table
 * (a narrow value's is its 32-bit extension's, a word pair's its words')
 * is the literal (once, though a word pair counts each word), read with
 * the multiplier, a zero operand's correction only where it may be zero. */
static void trailing_table_case(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned bits, unsigned word, bool nonzero, const char *multiply,
                                const char *correction)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "table");
    anvil_type_t *type = unsigned_type(ctx, bits);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    if (nonzero && bits >= 32)
        x = anvil_build_or(ctx, x, bits == 64 ? anvil_const_u64(ctx, UINT64_C(1) << 20) : anvil_const_u32(ctx, UINT32_C(1) << 20), "odd");
    anvil_build_ret(ctx, anvil_build_cttz(ctx, x, "count"));
    char table[ANVIL_IR_TRAILING_TABLE_BYTES], literal[2 * ANVIL_IR_TRAILING_TABLE_BYTES + 1];
    unsigned shift;
    anvil_ir_trailing_table(word, table, &shift);
    for (unsigned b = 0; b < 24; b++)
        snprintf(literal + 2 * b, 3, "%02X", (unsigned char)table[b]);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, literal, "FLOGR") &&
                 assembly_matches(assembly, multiply, "POPCNT") && (nonzero ? !strstr(assembly, correction) : strstr(assembly, correction) != NULL);
    valid = valid && !strstr(strstr(assembly, literal) + 1, literal);
    if (!valid)
        fprintf(stderr, "trailing table: arch=%d cpu=%d bits=%u nonzero=%d expect=%s\n%s\n", (int)arch, (int)cpu, bits, (int)nonzero, literal,
                assembly ? assembly : "");
    check(valid, "trailing count by its de Bruijn table");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static const anvil_backend_ops_t *route_base_ops;
static anvil_backend_ops_t route_priced_ops;
static anvil_op_t route_op;
static unsigned route_bits;
static unsigned route_price;
static bool route_invented;

/* The target's prices, route_op's scalar one at route_bits replaced by
 * route_price where the target has one or `route_invented`. */
static unsigned route_priced_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    unsigned cost = route_base_ops->vector_operation_cost(be, operation, type, shape);
    if (operation == route_op && shape == ANVIL_VECTOR_SHAPE_SCALAR && type && anvil_type_bit_width(type) == route_bits && (cost || route_invented))
        return route_price;
    return cost;
}

/* A bit operation's own form is one route among the others, by its price:
 * dearer than another route, it gives way to it (printed without it), and
 * it stays on a tie or where it is cheaper; an idiom becomes the
 * operation only where its route is not the generic sequence
 * (anvil_bit_operation_native).  The operand is never zero where
 * `nonzero`.  `expect` and `reject` NULL: the route alone (where the
 * target prints no such form, its price invented). */
static void priced_route_case(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op, unsigned bits, unsigned price, bool invented, bool nonzero,
                              anvil_bit_route_t route, const char *expect, const char *reject)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    route_base_ops = ctx->backend->ops;
    route_priced_ops = *route_base_ops;
    route_priced_ops.vector_operation_cost = route_priced_cost;
    ctx->backend->ops = &route_priced_ops;
    route_op = op;
    route_bits = bits;
    route_price = price;
    route_invented = invented;
    bool valid = anvil_bit_route(ctx, op, bits) == route && anvil_bit_operation_native(ctx, op, bits) == (route != ANVIL_BIT_ROUTE_GENERIC);
    char *assembly = NULL;
    if (expect || reject) {
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "priced");
        anvil_type_t *type = unsigned_type(ctx, bits);
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        if (nonzero)
            x = anvil_build_or(ctx, x, bits == 64 ? anvil_const_u64(ctx, UINT64_C(1) << 20) : anvil_const_u32(ctx, UINT32_C(1) << 20), "odd");
        anvil_build_ret(ctx, build_bit(ctx, op, x));
        size_t length = 0;
        valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, expect, reject);
        anvil_module_destroy(module);
    }
    if (!valid)
        fprintf(stderr, "priced route: arch=%d cpu=%d op=%d bits=%u price=%u route=%d (got %d)\n%s\n", (int)arch, (int)cpu, (int)op, bits, price, (int)route,
                (int)anvil_bit_route(ctx, op, bits), assembly ? assembly : "");
    check(valid, "bit operation route by the price of its own form");
    free(assembly);
    anvil_ctx_destroy(ctx);
}

/* What a scalar count costs the loop vectorizer: its route's cost, a
 * narrow value's that of its 32-bit word, two words' twice one word's. */
static void bit_operation_costs(void)
{
    anvil_ctx_t *plain = target_ctx(ANVIL_ARCH_X86_64, 0), *nehalem = target_ctx(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM);
    anvil_ctx_t *pentium4 = target_ctx(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4);
    unsigned swar = anvil_bit_operation_cost(plain, ANVIL_OP_CTPOP, 32), popcnt = anvil_bit_operation_cost(nehalem, ANVIL_OP_CTPOP, 32);
    bool valid = anvil_bit_route(plain, ANVIL_OP_CTPOP, 32) == ANVIL_BIT_ROUTE_GENERIC && swar > popcnt && popcnt == 1;
    valid &= anvil_bit_operation_cost(nehalem, ANVIL_OP_CTPOP, 8) == popcnt && anvil_bit_operation_cost(nehalem, ANVIL_OP_CTPOP, 64) == popcnt;
    valid &= anvil_bit_operation_cost(pentium4, ANVIL_OP_CTPOP, 64) == 2 * anvil_bit_operation_cost(pentium4, ANVIL_OP_CTPOP, 32);
    valid &= anvil_bit_operation_cost(nehalem, ANVIL_OP_ADD, 32) == 0 && anvil_bit_operation_cost(nehalem, ANVIL_OP_CTPOP, 128) == 0;
    check(valid, "bit operation costs by route");
    anvil_ctx_destroy(plain);
    anvil_ctx_destroy(nehalem);
    anvil_ctx_destroy(pentium4);
}

/* A 32-bit count or byte swap clears the upper half of its register: its
 * zero extension to 64 bits in the same register prints nothing. */
static void zero_extended_count(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op, const char *expect, const char *move)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "extend");
    anvil_type_t *u64 = anvil_type_u64(ctx), *params[] = {anvil_type_u32(ctx), anvil_type_ptr(ctx, u64)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_store(ctx, anvil_build_zext(ctx, build_bit(ctx, op, anvil_func_get_param(func, 0)), u64, "wide"), anvil_func_get_param(func, 1));
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly_matches(assembly, expect, NULL) &&
                 !moves_to_itself(assembly, move);
    if (!valid)
        fprintf(stderr, "zero-extended count: arch=%d op=%d\n%s\n", (int)arch, (int)op, assembly ? assembly : "");
    check(valid, "a 32-bit count needs no zero extension");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A count or byte swap of a `bits`-wide value truncated from a parameter
 * is zero above that width, so its extension to 64 bits takes no mask; the
 * truncated value's own extension keeps one: `mask` appears exactly
 * `masks` times (once, or twice where the count's lowering masks its
 * operand the same way). */
static void narrow_count_in(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits, const char *mask, size_t masks)
{
    anvil_arch_t arch = anvil_ctx_get_arch_info(ctx)->arch;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "narrow");
    anvil_type_t *u64 = anvil_type_u64(ctx), *params[] = {u64, anvil_type_ptr(ctx, u64)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *out = anvil_func_get_param(func, 1);
    anvil_value_t *narrow = anvil_build_trunc(ctx, anvil_func_get_param(func, 0), unsigned_type(ctx, bits), "narrow");
    anvil_build_store(ctx, anvil_build_zext(ctx, build_bit(ctx, op, narrow), u64, "counted"), out);
    anvil_value_t *next = anvil_build_gep(ctx, u64, out, (anvil_value_t *[]){anvil_const_i64(ctx, 1)}, 1, "next");
    anvil_build_store(ctx, anvil_build_zext(ctx, narrow, u64, "kept"), next);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && count_occurrences(assembly, mask) == masks;
    if (!valid)
        fprintf(stderr, "narrow count extension: arch=%d op=%d bits=%u\n%s\n", (int)arch, (int)op, bits, assembly ? assembly : "");
    check(valid, "the extension of a narrow count takes no mask");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void narrow_count_extension(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op, unsigned bits, const char *mask, size_t masks)
{
    narrow_count_in(target_ctx(arch, cpu), op, bits, mask, masks);
}

/* zext((uN)x >> 3) to 64 bits keeps its extension (`extension` appears
 * `kept` times): x86 prints a narrow shift at its own width, keeping the
 * bits above it.  zext(((uN)x & 0xf0) >> 4) takes one fewer (`bounded`),
 * the shifted operand bounded within its width; the other targets' narrow
 * shift lowering extends its result itself. */
static void narrow_shift_extension(anvil_arch_t arch, anvil_cpu_model_t cpu, unsigned bits, const char *extension, size_t kept, size_t bounded)
{
    for (int masked = 0; masked < 2; masked++) {
        anvil_ctx_t *ctx = target_ctx(arch, cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "shifted");
        anvil_type_t *u64 = anvil_type_u64(ctx), *params[] = { u64, anvil_type_ptr(ctx, u64) };
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *narrow = anvil_build_trunc(ctx, anvil_func_get_param(func, 0), unsigned_type(ctx, bits), "narrow");
        if (masked)
            narrow = anvil_build_and(ctx, narrow, unsigned_constant(ctx, bits, 0xf0), "masked");
        anvil_value_t *shifted = anvil_build_shr(ctx, narrow, unsigned_constant(ctx, bits, masked ? 4 : 3), "shifted");
        anvil_build_store(ctx, anvil_build_zext(ctx, shifted, u64, "wide"), anvil_func_get_param(func, 1));
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && count_occurrences(assembly, extension) == (masked ? bounded : kept);
        if (!valid)
            fprintf(stderr, "narrow shift extension: arch=%d bits=%u masked=%d\n%s\n", (int)arch, bits, masked, assembly ? assembly : "");
        check(valid, masked ? "a narrow shift of a bounded operand needs no extension" : "a narrow shift of an unbounded operand keeps its extension");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A count or byte swap of a truncated parameter (and the truncation
 * masked) kept across a call, then extended to 64 bits: the register
 * keeping it is written whole, so the extension that the width facts drop
 * finds nothing above the value (an 8- or 16-bit register copy would keep
 * the bits the caller left there).  The x86-64 printer writes no narrow
 * register. */
static void narrow_result_across_call(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op, unsigned bits)
{
    anvil_ctx_t *ctx = target_ctx(arch, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "kept");
    anvil_type_t *u64 = anvil_type_u64(ctx), *narrow = unsigned_type(ctx, bits);
    anvil_value_t *use = anvil_module_add_extern(module, "use", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, &u64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *truncated = anvil_build_trunc(ctx, anvil_func_get_param(func, 0), narrow, "narrow");
    anvil_value_t *counted = build_bit(ctx, op, truncated);
    anvil_value_t *masked = anvil_build_and(ctx, truncated, unsigned_constant(ctx, bits, 15), "masked");
    bool called = anvil_build_call_checked(ctx, use, NULL, 0, NULL, NULL);
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_zext(ctx, counted, u64, "counted"), anvil_build_zext(ctx, masked, u64, "low"), "sum");
    anvil_build_ret(ctx, sum);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = called && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    if (valid && arch == ANVIL_ARCH_X86_64)
        valid = !has_line(assembly, "\tmovb %", NULL) && !has_line(assembly, "\tmovw %", NULL) && !has_line(assembly, "\tandb ", NULL) &&
                !has_line(assembly, "\tandw ", NULL);
    if (!valid)
        fprintf(stderr, "narrow result across a call: arch=%d op=%d bits=%u\n%s\n", (int)arch, (int)op, bits, assembly ? assembly : "");
    check(valid, "a narrow result kept across a call is written whole");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* SystemZ extends a byte or halfword in one instruction with the
 * extended-immediate facility (z9), with a mask or two shifts and a word
 * extension before it: each one-instruction form appears `count` times. */
static void systemz_narrow_extensions(anvil_cpu_model_t cpu, anvil_cpu_features_t disabled, size_t count)
{
    static const char *const forms[] = { " LLGCR ", " LGBR ", " LLGHR ", " LGHR " };
    anvil_ctx_t *ctx = target_ctx(ANVIL_ARCH_ZARCH, cpu);
    if (disabled)
        anvil_ctx_disable_feature(ctx, disabled);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
    anvil_module_t *module = anvil_module_create(ctx, "extend");
    anvil_type_t *u64 = anvil_type_u64(ctx), *params[] = { u64, anvil_type_ptr(ctx, u64) };
    anvil_type_t *narrow[] = { anvil_type_u8(ctx), anvil_type_i8(ctx), anvil_type_u16(ctx), anvil_type_i16(ctx) };
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    for (int i = 0; i < 4; i++) {
        anvil_value_t *value = anvil_build_trunc(ctx, anvil_func_get_param(func, 0), narrow[i], "narrow");
        value = i % 2 ? anvil_build_sext(ctx, value, u64, "wide") : anvil_build_zext(ctx, value, u64, "wide");
        anvil_value_t *at = anvil_build_gep(ctx, u64, anvil_func_get_param(func, 1), (anvil_value_t *[]){ anvil_const_i64(ctx, i) }, 1, "at");
        anvil_build_store(ctx, value, at);
    }
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    for (int i = 0; valid && i < 4; i++)
        valid = count_occurrences(assembly, forms[i]) == count;
    if (!valid)
        fprintf(stderr, "systemz narrow extensions: cpu=%d\n%s\n", (int)cpu, assembly ? assembly : "");
    check(valid, "SystemZ extends a byte or a halfword by the facility's form");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A narrow load extended to the register, read after another use of the
 * loaded value: the load extends (LLGC, LLGH, LGH on 64-bit models, LGB
 * with the long-displacement facility; IC with SLL and SRA, or a cleared
 * register, otherwise), so no 64-bit extension follows it but the LGFR
 * after a 32-bit sign extension, and an extension the CPU lacks (LGBR,
 * LLGCR without the extended-immediate facility) is never printed: the
 * `absent` column checks that on z900 and S/390, and on z9 that the load
 * takes no redundant extension after it. */
static void systemz_loaded_extension(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        unsigned bits;
        bool is_signed;
        const char *load, *absent, *other;
        size_t others;
    } cases[] = {
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 8, false, " LLGC ", " LLGCR ", " LLGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 8, true, " IC ", " LGBR ", " LGFR ", 1 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 16, false, " LLGH ", " LLGHR ", " LLGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 16, true, " LGH ", " LGHR ", " LGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 8, false, " LLGC ", " LLGCR ", " LLGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 8, true, " LGB ", " LGBR ", " LGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 16, false, " LLGH ", " LLGHR ", " LLGFR ", 0 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 16, true, " LGH ", " LGHR ", " LGFR ", 0 },
        { ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, 8, true, " IC ", " LGFR ", " SRA ", 1 },
        { ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, 16, true, " LH ", " LGFR ", " SRA ", 0 },
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        anvil_ctx_t *ctx = target_ctx(cases[k].arch, cases[k].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "loaded");
        bool is_signed = cases[k].is_signed, wide = cases[k].arch == ANVIL_ARCH_ZARCH;
        anvil_type_t *narrow = cases[k].bits == 8 ? (is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx)) : (is_signed ? anvil_type_i16(ctx) : anvil_type_u16(ctx));
        anvil_type_t *result = wide ? (is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx)) : (is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx));
        anvil_type_t *params[] = { anvil_type_ptr(ctx, narrow), anvil_type_ptr(ctx, narrow) };
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *loaded = anvil_build_load(ctx, narrow, anvil_func_get_param(func, 0), "loaded");
        anvil_value_t *one = cases[k].bits == 8 ? (is_signed ? anvil_const_i8(ctx, 1) : anvil_const_u8(ctx, 1)) : (is_signed ? anvil_const_i16(ctx, 1) : anvil_const_u16(ctx, 1));
        anvil_build_store(ctx, anvil_build_add(ctx, loaded, one, "next"), anvil_func_get_param(func, 1));
        anvil_build_ret(ctx, is_signed ? anvil_build_sext(ctx, loaded, result, "wide") : anvil_build_zext(ctx, loaded, result, "wide"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && count_occurrences(assembly, cases[k].load) == 1 &&
                     count_occurrences(assembly, cases[k].absent) == 0 && count_occurrences(assembly, cases[k].other) == cases[k].others;
        if (!valid)
            fprintf(stderr, "systemz loaded extension %zu:\n%s\n", k, assembly ? assembly : "");
        check(valid, "a narrow load extends once, with instructions the CPU has");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Code generation of counts, byte swaps and reversed accesses on every
 * target with each context allocation failing in turn: an error or the
 * code, never a crash or unverifiable IR. */
static void codegen_allocation_failures(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 4000 && !completed; allowance++) {
        anvil_ctx_t *ctx = target_ctx(arch, cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "failure");
        anvil_type_t *u64 = anvil_type_u64(ctx), *pointer = anvil_type_ptr(ctx, u64);
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, &pointer, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *p = anvil_func_get_param(func, 0);
        anvil_value_t *loaded = anvil_build_bswap(ctx, anvil_build_load(ctx, u64, p, "loaded"), "swapped");
        anvil_value_t *counts = anvil_build_add(ctx, anvil_build_cttz(ctx, anvil_build_or(ctx, loaded, anvil_const_u64(ctx, 1), "odd"), "trailing"),
                                                anvil_build_ctpop(ctx, loaded, "population"), "counts");
        anvil_build_store(ctx, anvil_build_bswap(ctx, counts, "stored"), p);
        anvil_build_ret(ctx, anvil_build_ctlz(ctx, counts, "leading"));
        anvil_test_fail_alloc_after(ctx, allowance);
        char *assembly = NULL;
        size_t length = 0;
        anvil_error_t status = anvil_module_codegen(module, &assembly, &length);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        bool valid = anvil_func_verify(func, error, sizeof(error)) && (status != ANVIL_OK || assembly);
        completed = status == ANVIL_OK;
        if (!valid)
            fprintf(stderr, "codegen allocation failure: arch=%d allowance=%zu status=%d error=%s\n", (int)arch, allowance, (int)status, error);
        check(valid, "code generation after an allocation failure");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    check(completed, "code generation allocation failure run completed");
}

/* Every allocation failing in turn leaves verifiable IR. */
static void allocation_failures(void)
{
    for (int which = 0; which < 7; which++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 200 && !completed; allowance++) {
            /* The last: a narrower swapped load, zero extended. */
            anvil_ctx_t *ctx = which == 5 ? target_ctx(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7) : target_ctx(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL);
            anvil_module_t *module = anvil_module_create(ctx, "failure");
            anvil_func_t *func;
            if (which == 2)
                func = build_bit_loop(ctx, module, 32, ANVIL_OP_AND, 1);
            else if (which >= 3)
                func = build_bytes(ctx, module, which == 4 ? BYTES_BE32 : which == 6 ? BYTES_LE32 : BYTES_LE16_IN32);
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
    frame_access_case(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, 32);
    frame_access_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, 64);
    frame_access_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 32);
    frame_access_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 64);
    global_access_case(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, 32, ", g@l\n", "lwbrx");
    global_access_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, 64, ", g@toc@l\n", "stdbrx");
    global_access_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 32, ", g@toc@l\n", "stwbrx");
    global_access_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, ",G\n", "LRV ");
    global_access_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 64, ",G\n", "STRVG");
    global_access_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, "g+4(%rip)", "movbel");
    global_access_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, "g+4", "movbel");
    for (size_t i = 0; i < sizeof(constant_store_cases) / sizeof(constant_store_cases[0]); i++)
        constant_store_case(&constant_store_cases[i]);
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

    bytes_cases();

    select_case(ANVIL_OP_CTLZ, false, 64, true);
    select_case(ANVIL_OP_CTTZ, true, 64, true);
    select_case(ANVIL_OP_CTPOP, false, 0, true);
    select_case(ANVIL_OP_CTLZ, false, 63, false);
    select_case(ANVIL_OP_CTTZ, true, 32, false);
    select_no_wrap_case(true);
    select_no_wrap_case(false);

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
    no_zero_case_setter();
    stale_nonzero_case();
    changed_after_codegen(ANVIL_ARCH_X86_64, 0, LOWER_BACKEND);
    changed_after_codegen(ANVIL_ARCH_X86_64, 0, LOWER_X86_64);
    changed_after_codegen(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, LOWER_X86);
    changed_after_codegen(ANVIL_ARCH_ARM64, 0, LOWER_ARM64);
    changed_after_codegen(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, LOWER_PPC64);
    changed_after_codegen(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, LOWER_ZARCH);
    trailing_table_math(32);
    trailing_table_math(64);
    bit_operation_costs();
    /* Trailing counts: ARM64 rbit+clz, x86 bsf and POWER9 cnttz made dearer
     * than the leading or population count around the zeros below the
     * lowest one; SystemZ, PPC32 and S/370 given a form of their own,
     * dearer than FLOGR, cntlzw or the de Bruijn table, or as cheap as the
     * table. */
    priced_route_case(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 64, 50, false, false, ANVIL_BIT_ROUTE_LEADING, "\tclz ", "rbit");
    priced_route_case(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 32, 50, false, true, ANVIL_BIT_ROUTE_LEADING, "\tneg ", "rbit");
    priced_route_case(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 32, 6, false, false, ANVIL_BIT_ROUTE_LEADING, "\tclz ", "rbit");
    priced_route_case(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTTZ, 64, 5, false, false, ANVIL_BIT_ROUTE_PRICED, "rbit", NULL);
    priced_route_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, ANVIL_OP_CTTZ, 32, 50, false, false, ANVIL_BIT_ROUTE_POPULATION, "popcntl", "bsfl");
    priced_route_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, ANVIL_OP_CTTZ, 64, 4, false, false, ANVIL_BIT_ROUTE_PRICED, "bsfq", "popcnt");
    priced_route_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_OP_CTTZ, 32, 50, false, false, ANVIL_BIT_ROUTE_LEADING, "bsrl", "bsfl");
    priced_route_case(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_CTTZ, 32, 50, false, false, ANVIL_BIT_ROUTE_POPULATION, "popcntw", "cnttzw");
    priced_route_case(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_CTTZ, 64, 50, false, false, ANVIL_BIT_ROUTE_POPULATION, "popcntd", "cnttzd");
    priced_route_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, ANVIL_OP_CTTZ, 64, 50, true, false, ANVIL_BIT_ROUTE_LEADING, NULL, NULL);
    priced_route_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, ANVIL_OP_CTTZ, 64, 1, true, false, ANVIL_BIT_ROUTE_PRICED, NULL, NULL);
    priced_route_case(ANVIL_ARCH_PPC32, 0, ANVIL_OP_CTTZ, 32, 50, true, false, ANVIL_BIT_ROUTE_LEADING, NULL, NULL);
    priced_route_case(ANVIL_ARCH_S390, 0, ANVIL_OP_CTTZ, 32, 50, true, false, ANVIL_BIT_ROUTE_TABLE, NULL, NULL);
    priced_route_case(ANVIL_ARCH_S390, 0, ANVIL_OP_CTTZ, 32, 12, true, false, ANVIL_BIT_ROUTE_PRICED, NULL, NULL);
    priced_route_case(ANVIL_ARCH_S370, 0, ANVIL_OP_CTTZ, 32, 50, true, false, ANVIL_BIT_ROUTE_TABLE, NULL, NULL);
    /* The other operations: a population count dearer than the SWAR sum, a
     * 32-bit leading count dearer than the 64-bit one around its zero
     * extension, a 64-bit leading count dearer than the smear and its
     * population count, a 64-bit byte swap dearer than its halves' and a
     * 32-bit one dearer than the exchanges of halves and bytes. */
    priced_route_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, ANVIL_OP_CTPOP, 32, 50, false, false, ANVIL_BIT_ROUTE_GENERIC, "imull", "popcnt");
    priced_route_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTPOP, 64, 13, false, false, ANVIL_BIT_ROUTE_GENERIC, NULL, "POPCNT");
    priced_route_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTPOP, 64, 12, false, false, ANVIL_BIT_ROUTE_PRICED, "POPCNT", NULL);
    priced_route_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTLZ, 32, 50, false, false, ANVIL_BIT_ROUTE_WIDER, "lzcntq", "lzcntl");
    priced_route_case(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTLZ, 64, 50, false, false, ANVIL_BIT_ROUTE_GENERIC, "\tcnt ", "\tclz ");
    priced_route_case(ANVIL_ARCH_X86_64, 0, ANVIL_OP_BSWAP, 64, 50, false, false, ANVIL_BIT_ROUTE_HALVES, "bswapl", "bswapq");
    priced_route_case(ANVIL_ARCH_PPC32, 0, ANVIL_OP_BSWAP, 32, 50, false, false, ANVIL_BIT_ROUTE_GENERIC, NULL, NULL);
    trailing_table_case(ANVIL_ARCH_S370, 0, 32, 32, false, "=F'125613361'", "SRA ");
    trailing_table_case(ANVIL_ARCH_S370, 0, 32, 32, true, "=F'125613361'", "SRA ");
    trailing_table_case(ANVIL_ARCH_S370_XA, 0, 64, 32, false, "=F'125613361'", "SRA ");
    trailing_table_case(ANVIL_ARCH_S390, 0, 32, 32, false, "=F'125613361'", "SRA ");
    trailing_table_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 64, 64, false, "=FD'285870213051386505'", "SRAG");
    trailing_table_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 64, 64, true, "=FD'285870213051386505'", "SRAG");
    trailing_table_case(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 16, 32, true, "=F'125613361'", "SRA ");
    zero_extended_count(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTTZ, "tzcntl", "movl ");
    zero_extended_count(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTPOP, "popcntl", "movl ");
    zero_extended_count(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, ANVIL_OP_BSWAP, "bswapl", "movl ");
    zero_extended_count(ANVIL_ARCH_ARM64, 0, ANVIL_OP_BSWAP, "rev w", "mov ");
    zero_extended_count(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTLZ, "clz w", "mov ");
    zero_extended_count(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, ANVIL_OP_CTTZ, "bsfl", "movl %e");
    narrow_count_extension(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, ANVIL_OP_CTPOP, 8, "movzbl", 2);
    narrow_count_extension(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTTZ, 16, "movzwl", 2);
    narrow_count_extension(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ANVIL_OP_BSWAP, 16, "movzwl", 1);
    narrow_count_extension(ANVIL_ARCH_ARM64, 0, ANVIL_OP_CTPOP, 8, "uxtb", 2);
    narrow_count_extension(ANVIL_ARCH_ARM64, 0, ANVIL_OP_BSWAP, 16, "uxth", 2);
    narrow_count_extension(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, ANVIL_OP_CTPOP, 8, "24, 31", 2);
    narrow_count_extension(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, ANVIL_OP_CTTZ, 16, "16, 31", 2);
    narrow_count_extension(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, ANVIL_OP_BSWAP, 16, "16, 31", 1);
    narrow_count_extension(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, ANVIL_OP_CTPOP, 8, "LLGCR", 2);
    narrow_count_extension(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_CTPOP, 8, "=X'000000FF'", 2);
    narrow_count_extension(ANVIL_ARCH_S390, 0, ANVIL_OP_CTPOP, 8, "=X'000000FF'", 1);
    narrow_count_extension(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTPOP, 8, "24, 31", 2);
    narrow_count_extension(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, ANVIL_OP_CTPOP, 8, "LLGCR", 3);
    narrow_count_extension(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, ANVIL_OP_CTPOP, 16, "LLGHR", 2);
    narrow_count_extension(ANVIL_ARCH_S370, 0, ANVIL_OP_CTPOP, 8, "=X'000000FF'", 1);
    /* A word count of an unbounded operand: popcntw counts each word of a
     * 64-bit register, so its extension stays. */
    narrow_count_extension(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, ANVIL_OP_CTPOP, 32, "rldicl", 2);
    narrow_count_extension(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_CTPOP, 32, "movl", 1);
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *extension;
        size_t kept, bounded;
    } shift_targets[] = {
        { ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC, "movz", 1, 0 },
        { ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "movz", 1, 0 },
        /* ubfx extracts the unbounded operand's field: its truncation's
         * extension goes, the shift's stays. */
        { ANVIL_ARCH_ARM64, 0, "uxt", 1, 1 },
        /* PowerPC prints the bounded operand's shift as a rotate-and-mask of
         * its known field (`rlwinm r, r, 28, 28, 31`, where srwi is 28, 4,
         * 31): one rlwinm each besides the extension. */
        { ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, "rlwinm", 2, 2 },
        { ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "rlwinm", 2, 2 },
        { ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, "rlwinm", 2, 2 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, " LLG", 2, 1 },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, " LLGFR ", 2, 1 },
        { ANVIL_ARCH_S390, 0, "=X'0000", 2, 1 },
        { ANVIL_ARCH_S370, 0, "=X'0000", 2, 1 },
    };
    for (size_t t = 0; t < sizeof(shift_targets) / sizeof(shift_targets[0]); t++)
        for (unsigned bits = 8; bits <= 16; bits *= 2)
            narrow_shift_extension(shift_targets[t].arch, shift_targets[t].cpu, bits, shift_targets[t].extension, shift_targets[t].kept,
                                   shift_targets[t].bounded);
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } kept_targets[] = { { ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC }, { ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL }, { ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4 },
                         { ANVIL_ARCH_ARM64, 0 }, { ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4 }, { ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9 },
                         { ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3 }, { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9 }, { ANVIL_ARCH_S390, 0 },
                         { ANVIL_ARCH_S370, 0 } };
    static const anvil_op_t kept_ops[] = { ANVIL_OP_CTPOP, ANVIL_OP_CTTZ, ANVIL_OP_BSWAP };
    for (size_t t = 0; t < sizeof(kept_targets) / sizeof(kept_targets[0]); t++)
        for (size_t o = 0; o < sizeof(kept_ops) / sizeof(kept_ops[0]); o++) {
            narrow_result_across_call(kept_targets[t].arch, kept_targets[t].cpu, kept_ops[o], 16);
            if (kept_ops[o] != ANVIL_OP_BSWAP)
                narrow_result_across_call(kept_targets[t].arch, kept_targets[t].cpu, kept_ops[o], 8);
        }
    systemz_narrow_extensions(ANVIL_CPU_ZARCH_Z9, 0, 1);
    systemz_narrow_extensions(ANVIL_CPU_ZARCH_Z900, 0, 0);
    systemz_narrow_extensions(ANVIL_CPU_ZARCH_Z196, ANVIL_FEATURE_ZARCH_EIMM, 0);
    /* A z196 without the extended-immediate facility: its population count
     * of a byte ends in a copy and a mask, never LLGCR. */
    for (int pass = 0; pass < 2; pass++) {
        anvil_ctx_t *ctx = target_ctx(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196);
        anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_ZARCH_EIMM);
        narrow_count_in(ctx, ANVIL_OP_CTPOP, 8, pass ? "=X'000000FF'" : "LLGCR", pass ? 3 : 0);
    }
    systemz_loaded_extension();
    codegen_allocation_failures(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL);
    codegen_allocation_failures(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC);
    codegen_allocation_failures(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4);
    codegen_allocation_failures(ANVIL_ARCH_ARM64, 0);
    codegen_allocation_failures(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3);
    codegen_allocation_failures(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4);
    codegen_allocation_failures(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9);
    codegen_allocation_failures(ANVIL_ARCH_S390, 0);
    codegen_allocation_failures(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900);
    feature_dependency_case();
    for (size_t i = 0; i < sizeof(model_cases) / sizeof(model_cases[0]); i++)
        model_case(&model_cases[i]);
    for (size_t i = 0; i < sizeof(model_code_cases) / sizeof(model_code_cases[0]); i++)
        model_code_case(&model_code_cases[i]);
    for (size_t i = 0; i < sizeof(nonzero_cases) / sizeof(nonzero_cases[0]); i++)
        nonzero_case(&nonzero_cases[i]);

    if (failures) {
        fprintf(stderr, "bit_count_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("bit_count_regression: all checks passed\n");
    return 0;
}
