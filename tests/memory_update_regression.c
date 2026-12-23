/* Read-modify-writes in one instruction (anvil_mir_fold_memory_updates):
 * x86 add, sub, and, or and xor with memory as the destination, the
 * operand a register or an immediate, at every width and address form;
 * SystemZ NI, OI and XI on a byte (NIY, OIY, XIY with a long displacement)
 * and, from z10, ALSI and ALGSI with a signed byte; ARM64 and PowerPC,
 * load/store architectures, keep the load and the store.  The shapes the
 * rule must refuse keep them on every target: another write to memory
 * between, the loaded or computed value read elsewhere, another address,
 * a volatile access, memory on the right of a subtract.  A narrow update
 * computed wide (an extended load, the operation, a truncation) is the
 * narrow operation on memory.  A memory update
 * sets the flags: a compare whose result is read after it prints after
 * it. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "anvil/anvil_opt.h"
#include "asm_text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef enum {
    UPDATE,         /* p[slot] = p[slot] OP operand */
    SUB_REVERSED,   /* p[slot] = x - p[slot] */
    STORE_BETWEEN,  /* v = p[slot]; *q = 0; p[slot] = v OP x */
    VALUE_READ,     /* v = p[slot] OP x; p[slot] = v; return v */
    LOAD_READ,      /* v = p[slot]; p[slot] = v OP x; return v */
    OTHER_ADDRESS,  /* p[slot + 1] = p[slot] OP x */
    VOLATILE,       /* the same through volatile accesses */
    INDEXED,        /* p[i] = p[i] OP operand */
    PROMOTED,       /* p[slot] = (T)((int)p[slot] OP (int)operand), C's promotions */
    PROMOTED_READ,  /* the same, the wide result also returned */
    PROMOTED_SIGNED, /* PROMOTED through a sign extension */
    LOAD_RIGHT,     /* p[slot] = operand OP p[slot] */
    CALL_BETWEEN,   /* v = p[slot]; g(); p[slot] = v OP operand */
    FENCE_BETWEEN,  /* v = p[slot]; a fence; p[slot] = v OP operand */
    FLAGS           /* c = x < 7; a = c ? x : 9; p[slot] += 1; return a + (c ? 5 : x) */
} shape_t;

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    unsigned bits;
    anvil_op_t op;
    bool constant;  /* the operand: the constant `value`, else x */
    int64_t value;
    int64_t slot;   /* the element accessed (the displacement in elements) */
    const char *line;
    const char *holding;
    const char *absent;
    const char *absent_holding;
} update_case_t;

static anvil_type_t *int_type(anvil_ctx_t *ctx, unsigned bits)
{
    return bits == 8 ? anvil_type_i8(ctx) : bits == 16 ? anvil_type_i16(ctx) : bits == 32 ? anvil_type_i32(ctx) : anvil_type_i64(ctx);
}

static anvil_value_t *int_constant(anvil_ctx_t *ctx, unsigned bits, int64_t value)
{
    return bits == 8    ? anvil_const_i8(ctx, (int8_t)value)
           : bits == 16 ? anvil_const_i16(ctx, (int16_t)value)
           : bits == 32 ? anvil_const_i32(ctx, (int32_t)value)
                        : anvil_const_i64(ctx, value);
}

static anvil_value_t *apply(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *a, anvil_value_t *b)
{
    switch (op) {
    case ANVIL_OP_SUB:
        return anvil_build_sub(ctx, a, b, "r");
    case ANVIL_OP_AND:
        return anvil_build_and(ctx, a, b, "r");
    case ANVIL_OP_OR:
        return anvil_build_or(ctx, a, b, "r");
    case ANVIL_OP_XOR:
        return anvil_build_xor(ctx, a, b, "r");
    default:
        return anvil_build_add(ctx, a, b, "r");
    }
}

/* f(T *p, T x, T *q, i64 i) for the case's shape; with `fail_after`
 * other than SIZE_MAX, the context's allocations fail after that many
 * (*failed then tells whether code generation failed). */
static char *generate_failing(const update_case_t *test, size_t fail_after, bool *failed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "UPDATE");
    anvil_type_t *type = int_type(ctx, test->bits);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, type), type, anvil_type_ptr(ctx, type), anvil_type_i64(ctx)};
    anvil_func_t *func = anvil_func_create(module, "UPDATE", anvil_type_func(ctx, type, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *p = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1), *q = anvil_func_get_param(func, 2);
    anvil_value_t *slot[] = {test->shape == INDEXED ? anvil_func_get_param(func, 3) : anvil_const_i64(ctx, test->slot)};
    anvil_value_t *next[] = {anvil_const_i64(ctx, test->slot + 1)};
    anvil_value_t *at = anvil_build_gep(ctx, type, p, slot, 1, "at");
    anvil_value_t *operand = test->constant ? int_constant(ctx, test->bits, test->value) : x;
    anvil_memory_access_t access = {.is_volatile = test->shape == VOLATILE};
    anvil_value_t *result = x, *flag = NULL, *first = NULL;
    if (test->shape == FLAGS) {
        flag = anvil_build_cmp_lt(ctx, x, int_constant(ctx, test->bits, 7), "c");
        first = anvil_build_select(ctx, flag, x, int_constant(ctx, test->bits, 9), "first");
    }
    anvil_value_t *loaded = anvil_build_load_ex(ctx, type, at, &access, "v");
    if (test->shape == STORE_BETWEEN)
        anvil_build_store(ctx, int_constant(ctx, test->bits, 0), q);
    if (test->shape == CALL_BETWEEN) {
        anvil_func_t *callee = anvil_func_declare(module, "G", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL);
    }
    if (test->shape == FENCE_BETWEEN)
        anvil_build_atomic_fence(ctx, ANVIL_ORDER_SEQ_CST);
    anvil_value_t *updated = test->shape == SUB_REVERSED ? anvil_build_sub(ctx, x, loaded, "r") : NULL, *wide = NULL;
    if (test->shape == PROMOTED || test->shape == PROMOTED_READ || test->shape == PROMOTED_SIGNED) {
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_value_t *wide_operand = test->constant ? anvil_const_i32(ctx, (int32_t)test->value) : anvil_build_sext(ctx, x, i32, "xw");
        anvil_value_t *extended = test->shape == PROMOTED_SIGNED ? anvil_build_sext(ctx, loaded, i32, "vw") : anvil_build_zext(ctx, loaded, i32, "vw");
        wide = apply(ctx, test->op, extended, wide_operand);
        updated = anvil_build_trunc(ctx, wide, type, "narrow");
    } else if (test->shape == LOAD_RIGHT) {
        updated = apply(ctx, test->op, operand, loaded);
    } else if (!updated) {
        updated = apply(ctx, test->op, loaded, operand);
    }
    anvil_value_t *target = test->shape == OTHER_ADDRESS ? anvil_build_gep(ctx, type, p, next, 1, "next") : at;
    anvil_build_store_ex(ctx, updated, target, &access);
    if (test->shape == VALUE_READ)
        result = updated;
    if (test->shape == LOAD_READ)
        result = loaded;
    if (test->shape == PROMOTED_READ)
        result = anvil_build_trunc(ctx, anvil_build_mul(ctx, wide, wide, "square"), type, "squared");
    if (flag)
        result = anvil_build_add(ctx, first, anvil_build_select(ctx, flag, int_constant(ctx, test->bits, 5), x, "second"), "both");
    anvil_build_ret(ctx, result);
    char *assembly = NULL;
    size_t length = 0;
    if (fail_after != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, fail_after);
    anvil_error_t error = anvil_module_codegen(module, &assembly, &length);
    anvil_test_disable_alloc_fail(ctx);
    *failed = error != ANVIL_OK;
    if (*failed && fail_after == SIZE_MAX) {
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static char *generate(const update_case_t *test)
{
    bool failed;
    return generate_failing(test, SIZE_MAX, &failed);
}

static const update_case_t cases[] = {
    {ANVIL_ARCH_X86_64, 0, UPDATE, 32, ANVIL_OP_ADD, false, 0, 1, "\taddl %esi, 4(%rdi)", NULL, "\tmovl 4(%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "\taddl $1, 8(%rdi)", NULL, "\tmovl 8(%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 32, ANVIL_OP_SUB, false, 0, 0, "\tsubl %esi, (%rdi)", NULL, "\tmovl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 64, ANVIL_OP_XOR, false, 0, 0, "\txorq %rsi, (%rdi)", NULL, "\tmovq (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 64, ANVIL_OP_ADD, true, -100000, 0, "\taddq $-100000, (%rdi)", NULL, "\tmovq (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 64, ANVIL_OP_ADD, true, INT64_C(0x123456789), 0, "\taddq %r", ", (%rdi)", "\tmovq (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN, UPDATE, 16, ANVIL_OP_OR, true, 0x100, 0, "\torw $256, (%rdi)", NULL, "\tmovzwl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 8, ANVIL_OP_AND, true, 0xf0, 0, "\tandb $240, (%rdi)", NULL, "\tmovzbl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, INDEXED, 32, ANVIL_OP_ADD, false, 0, 0, "\taddl %esi, (%rdi,%rcx,4)", NULL, "\tmovl (%rdi", NULL},
    {ANVIL_ARCH_X86_64, 0, SUB_REVERSED, 32, ANVIL_OP_SUB, false, 0, 0, "\tsubl (%rdi), %", NULL, "\tsubl %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, STORE_BETWEEN, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%rdi), %", NULL, "\taddl %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, VALUE_READ, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%rdi), %", NULL, "\taddl %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, LOAD_READ, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%rdi), %", NULL, "\taddl %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, OTHER_ADDRESS, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%rdi), %", NULL, "\taddl %", ", 4(%rdi)"},
    {ANVIL_ARCH_X86_64, 0, VOLATILE, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%rdi), %", NULL, "\taddl %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, PROMOTED, 16, ANVIL_OP_ADD, false, 0, 1, "\taddw %", ", 2(%rdi)", "\tmovzwl 2(%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, PROMOTED, 8, ANVIL_OP_SUB, true, 100, 0, "\tsubb $100, (%rdi)", NULL, "\tmovzbl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, PROMOTED, 8, ANVIL_OP_OR, true, 0x1f0, 0, "\torb $", ", (%rdi)", "\tmovzbl (%rdi)", NULL},
    /* Only the low byte of the wide sum is read (the product returned as T): demanded bits drop the zero extension. */
    {ANVIL_ARCH_X86_64, 0, PROMOTED_READ, 8, ANVIL_OP_ADD, false, 0, 0, "\tmovsbl (%rdi), %", NULL, "\taddb %", ", (%rdi)"},
    {ANVIL_ARCH_X86_64, 0, PROMOTED_SIGNED, 16, ANVIL_OP_SUB, false, 0, 0, "\tsubw %", ", (%rdi)", "\tmovswl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, LOAD_RIGHT, 32, ANVIL_OP_ADD, false, 0, 1, "\taddl %esi, 4(%rdi)", NULL, "\tmovl 4(%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, LOAD_RIGHT, 8, ANVIL_OP_AND, true, 0x3c, 0, "\tandb $60, (%rdi)", NULL, "\tmovzbl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 32, ANVIL_OP_ADD, true, 0xffffffff, 0, "\taddl $4294967295, (%rdi)", NULL, "\tmovl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 32, ANVIL_OP_XOR, true, 0x80000000, 0, "\txorl $2147483648, (%rdi)", NULL, "\tmovl (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE, 64, ANVIL_OP_SUB, true, INT32_MIN, 0, "\tsubq $-2147483648, (%rdi)", NULL, "\tmovq (%rdi)", NULL},
    {ANVIL_ARCH_X86_64, 0, CALL_BETWEEN, 32, ANVIL_OP_ADD, true, 1, 0, "\tcall ", NULL, "\taddl $1, (%", NULL},
    {ANVIL_ARCH_X86_64, 0, FENCE_BETWEEN, 32, ANVIL_OP_ADD, true, 1, 0, "\tmfence", NULL, "\taddl $1, (%", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, PROMOTED, 8, ANVIL_OP_XOR, false, 0, 2, "\txorb %", ", 2(%e", "\tmovzbl 2(%e", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, UPDATE, 32, ANVIL_OP_ADD, false, 0, 1, "\taddl %e", ", 4(%e", "\tmovl %e", ", 4(%e"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, UPDATE, 32, ANVIL_OP_SUB, true, 3, 2, "\tsubl $3, 8(%e", NULL, "\tmovl %e", ", 8(%e"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, UPDATE, 8, ANVIL_OP_XOR, false, 0, 3, "\txorb %", ", 3(%e", "\tmovzbl 3(%e", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, UPDATE, 16, ANVIL_OP_AND, true, 0x7ff, 0, "\tandw $2047, (%e", NULL, "\tmovzwl (%e", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, STORE_BETWEEN, 32, ANVIL_OP_ADD, false, 0, 0, "\tmovl (%e", NULL, "\taddl %", ", (%e"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "         ALSI  8(R", ",1", "         ST    R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_SUB, true, 5, 0, "         ALSI  0(R", ",-5", "         ST    R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, -128, 0, "         ALSI  0(R", ",-128", "         ST    R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_SUB, true, -128, 0, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, 128, 0, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_ADD, true, 3, 0, "         ALGSI 0(R", ",3", "         AGHI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, 1, 100000, "         ALSI  400000(R", ",1", "         STY   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, 1, 200000, NULL, NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, false, 0, 0, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 16, ANVIL_OP_ADD, true, 1, 0, "         STH   R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, INDEXED, 32, ANVIL_OP_ADD, true, 1, 0, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_AND, true, 0xf0, 0, "         NI    0(R", ",240", "         STC   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_OR, true, 0x81, 1, "         OI    1(R", ",129", "         STC   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_XOR, true, 3, 5000, "         XIY   5000(R", ",3", "         STCY  R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_ADD, true, 3, 0, "         STC   R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, PROMOTED, 8, ANVIL_OP_AND, true, 0x10f, 4, "         NI    4(R", ",15", "         STC   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, PROMOTED, 8, ANVIL_OP_XOR, false, 0, 4, "         STC   R", NULL, "         XI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_SUB, true, 5, 0, "         ALGSI 0(R", ",-5", "         STG   R", ",0(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_ADD, true, 127, 0, "         ALGSI 0(R", ",127", "         STG   R", ",0(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_SUB, true, 128, 0, "         ALGSI 0(R", ",-128", "         STG   R", ",0(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_ADD, true, 128, 0, NULL, NULL, "         ALGSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 64, ANVIL_OP_SUB, true, INT64_MIN, 0, NULL, NULL, "         ALGSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_AND, true, 0x7f, 6000, "         NIY   6000(R", ",127", "         STCY  R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 8, ANVIL_OP_OR, true, 0x02, 7000, "         OIY   7000(R", ",2", "         STCY  R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, PROMOTED_SIGNED, 8, ANVIL_OP_XOR, true, 0x55, 1, "         XI    1(R", ",85", "         STC   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, LOAD_RIGHT, 32, ANVIL_OP_ADD, true, 9, 1, "         ALSI  4(R", ",9", "         ST    R", ",4(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, UPDATE, 32, ANVIL_OP_SUB, true, 1, 1, "         ALSI  4(R", ",-1", "         ST    R", ",4(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, CALL_BETWEEN, 32, ANVIL_OP_ADD, true, 1, 0, NULL, NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, STORE_BETWEEN, 32, ANVIL_OP_ADD, true, 1, 0, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, VOLATILE, 8, ANVIL_OP_AND, true, 0xf0, 0, "         STC   R", NULL, "         NI    0(R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "         ST    R", NULL, "         ALSI", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, UPDATE, 8, ANVIL_OP_XOR, true, 3, 0, "         XI    0(R", ",3", "         STC   R", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, UPDATE, 8, ANVIL_OP_XOR, true, 3, 5000, NULL, NULL, "         XIY", NULL},
    {ANVIL_ARCH_S390, 0, UPDATE, 8, ANVIL_OP_OR, true, 0x40, 0, "         OI    0(R", ",64", "         STC   R", NULL},
    {ANVIL_ARCH_S390, 0, UPDATE, 32, ANVIL_OP_ADD, true, 1, 0, "         ST    R", ",0(,R", "         ALSI", NULL},
    {ANVIL_ARCH_S370, 0, UPDATE, 8, ANVIL_OP_AND, true, 0x0f, 7, "         NI    7(R", ",15", "         STC   R", NULL},
    {ANVIL_ARCH_ARM64, 0, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "\tstr w", ", [x0, #8]", NULL, NULL},
    {ANVIL_ARCH_PPC64LE, 0, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "\tstw ", NULL, NULL, NULL},
    {ANVIL_ARCH_PPC32, 0, UPDATE, 8, ANVIL_OP_XOR, true, 3, 0, "\tstb ", NULL, NULL, NULL},
    {ANVIL_ARCH_ARM64, 0, PROMOTED, 16, ANVIL_OP_ADD, false, 0, 0, "\tstrh w", NULL, NULL, NULL},
    {ANVIL_ARCH_PPC64LE, 0, PROMOTED, 8, ANVIL_OP_OR, true, 0x40, 0, "\tstb ", NULL, NULL, NULL},
};

static void test_cases(void)
{
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const update_case_t *test = &cases[c];
        char *assembly = generate(test);
        bool ok = assembly && (!test->line || has_line(assembly, test->line, test->holding)) &&
                  (!test->absent || !has_line(assembly, test->absent, test->absent_holding));
        char message[200];
        snprintf(message, sizeof(message), "case %zu (arch %d, shape %d, %u bits): `%s%s` and no `%s%s`", c, (int)test->arch, (int)test->shape,
                 test->bits, test->line ? test->line + 1 : "-", test->holding ? test->holding : "", test->absent ? test->absent + 1 : "-",
                 test->absent_holding ? test->absent_holding : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

/* A compare read by a select before the update and by one after it: the
 * update sets the flags (condition code), so after it they are set again
 * (a compare or a test) before anything reads them. */
static const update_case_t flag_cases[] = {
    {ANVIL_ARCH_X86_64, 0, FLAGS, 32, ANVIL_OP_ADD, true, 1, 2, "\taddl $1, 8(%rdi)", NULL, NULL, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, FLAGS, 32, ANVIL_OP_ADD, true, 1, 2, "\taddl $1, 8(%e", NULL, NULL, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, FLAGS, 32, ANVIL_OP_ADD, true, 1, 2, "         ALSI  8(R", NULL, NULL, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, FLAGS, 8, ANVIL_OP_XOR, true, 1, 2, "         XI    2(R", NULL, NULL, NULL},
};

/* Lines that set the flags, and lines that read them, per printer. */
static const char *const x86_setters[] = {"\tcmp", "\ttest", NULL};
static const char *const x86_readers[] = {"\tj", "\tcmov", "\tset", "\tadc", "\tsbb", NULL};
static const char *const systemz_setters[] = {"         C", "         LT", "         TM", NULL};
static const char *const systemz_readers[] = {"         BRC", "         BC ", "         J", "         LOC", "         ALC", "         SLB", NULL};

static bool starts_with_any(const char *line, const char *const *starts)
{
    for (size_t i = 0; starts[i]; i++)
        if (strncmp(line, starts[i], strlen(starts[i])) == 0)
            return true;
    return false;
}

/* Whether, after the line starting with `update`, a setter comes before
 * any reader. */
static bool set_again_after(const char *text, const char *update, const char *const *setters, const char *const *readers)
{
    const char *line = text;
    while (line && *line && strncmp(line, update, strlen(update)) != 0)
        line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL;
    for (line = line && strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (starts_with_any(line, setters))
            return true;
        if (starts_with_any(line, readers))
            return false;
    }
    return false;
}

static void test_flags_after_update(void)
{
    for (size_t c = 0; c < sizeof(flag_cases) / sizeof(flag_cases[0]); c++) {
        const update_case_t *test = &flag_cases[c];
        bool x86 = test->arch == ANVIL_ARCH_X86_64 || test->arch == ANVIL_ARCH_X86;
        char *assembly = generate(test);
        bool ok = assembly && has_line(assembly, test->line, NULL) &&
                  set_again_after(assembly, test->line, x86 ? x86_setters : systemz_setters, x86 ? x86_readers : systemz_readers);
        char message[160];
        snprintf(message, sizeof(message), "flags case %zu (arch %d): the flags are set again after `%s`", c, (int)test->arch, test->line + 1);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

/* Code generation fails cleanly (an error, no assembly) while the
 * context's allocations fail, then prints the update once they succeed. */
static void test_allocation_failures(void)
{
    static const update_case_t failing[] = {
        {ANVIL_ARCH_X86_64, 0, PROMOTED, 16, ANVIL_OP_ADD, false, 0, 1, "\taddw %", ", 2(%rdi)", NULL, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, UPDATE, 32, ANVIL_OP_ADD, true, 1, 2, "         ALSI  8(R", ",1", NULL, NULL},
    };
    for (size_t c = 0; c < sizeof(failing) / sizeof(failing[0]); c++) {
        bool succeeded = false, clean = true;
        for (size_t successes = 0; successes < 4096 && !succeeded && clean; successes++) {
            bool failed = false;
            char *assembly = generate_failing(&failing[c], successes, &failed);
            if (failed)
                clean = assembly == NULL;
            else
                succeeded = assembly && has_line(assembly, failing[c].line, failing[c].holding);
            free(assembly);
        }
        char message[128];
        snprintf(message, sizeof(message), "allocation failures, case %zu: clean failures, then the update", c);
        CHECK(succeeded && clean, message);
    }
}

typedef struct {
    bool accept;
    size_t calls;
    anvil_mir_memory_update_t last;
} recording_hook_t;

static bool record_update(void *user, const anvil_mir_memory_update_t *update)
{
    recording_hook_t *hook = user;
    hook->calls++;
    hook->last = *update;
    return hook->accept;
}

/* The pass on MachineIR built directly: v = load 32 bits at p + 8;
 * r = v + x; store r at p + 8, x the constant 5 or a loaded value.  The
 * hook sees the operation, width, operand, index and displacement; a
 * hook that refuses, or none, leaves the function as it was. */
static void test_mir_pass(void)
{
    for (unsigned variant = 0; variant < 4; variant++) {
        bool constant = variant & 1, accept = variant & 2;
        anvil_mir_func_t *func = anvil_mir_func_create("update");
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 64), x = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 32), r = anvil_mir_add_vreg_ex(func, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t added[] = {v, x}, stored[] = {r, p};
        bool built = anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, p, 4096) &&
                     (constant ? anvil_mir_add_instr_imm(func, ANVIL_MIR_OP_MOV, x, 5) : anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_LOAD, x, &p, 1, 16)) &&
                     anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_LOAD, v, &p, 1, 8) && anvil_mir_add_instr(func, ANVIL_MIR_OP_ADD, r, added, 2) &&
                     anvil_mir_add_instr_imm_uses(func, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2, 8) &&
                     anvil_mir_add_instr(func, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        recording_hook_t hook = {accept, 0, {0}};
        size_t before = anvil_mir_num_instrs(func);
        bool folded = built && anvil_mir_fold_memory_updates(func, record_update, &hook) && anvil_mir_fold_memory_updates(func, NULL, NULL);
        anvil_mir_instr_info_t store = {0};
        bool found = false;
        for (size_t i = 0; folded && i < anvil_mir_num_instrs(func); i++)
            if (anvil_mir_get_instr_info(func, i, &store) && store.op == ANVIL_MIR_OP_STORE) {
                found = anvil_mir_get_instr_use(func, i, 0) == (accept ? x : r);
                break;
            }
        char error[256] = {0};
        bool ok = folded && found && hook.calls == 1 && hook.last.op == ANVIL_MIR_OP_ADD && hook.last.bits == 32 && hook.last.constant == constant &&
                  hook.last.value == (constant ? 5 : 0) && !hook.last.indexed && hook.last.displacement == 8 &&
                  store.memory_update == (accept ? ANVIL_MIR_OP_ADD : ANVIL_MIR_OP_INVALID) && anvil_mir_num_instrs(func) == before - (accept ? 2u : 0u) &&
                  anvil_mir_verify(func, error, sizeof(error));
        char message[160];
        snprintf(message, sizeof(message), "MIR pass, %s operand, hook %s: %s", constant ? "constant" : "register", accept ? "accepts" : "refuses", error);
        CHECK(ok, message);
        anvil_mir_func_destroy(func);
    }
}

int main(void)
{
    test_mir_pass();
    test_cases();
    test_flags_after_update();
    test_allocation_failures();
    if (failures) {
        fprintf(stderr, "memory_update_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("memory_update_regression: all checks passed\n");
    return 0;
}
