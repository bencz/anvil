/* x86 writes no byte or word register where a 32-bit write gives the same
 * low bytes: narrow copies, logic, additions and left shifts compute at 32
 * bits on x86-64 as on i386 (a narrower write merges into the register's
 * old value); right shifts keep their own width; a narrow value reloads
 * extended (movzbl), and a variadic call's zero vector count is xorl.  A
 * narrow addition computed at 32 bits leaves flags about 32 bits, so a
 * compare of its 8 bits with zero stays.  A narrow memory update whose
 * operand only extends a value of the update's width reads that value.
 *
 * On every target, a value a reload leaves zero above its width (the
 * target's anvil_mir_isel_load_zero_extends_fn) extends as a copy: of bytes
 * and halves computed narrow and live across a call, each extends once at
 * most, in its register or by its reload (SystemZ's narrow loads and
 * reloads mask themselves: one mask more per value at most).  i386 reloads
 * them from 4-byte slots with the bits above, and a zero-extended signed
 * byte still needs its sign extension, so each of those still extends. */
#include "anvil/anvil_internal.h"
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
    COPY,         /* u8 f(u8 a, u8 b) { return b; } */
    AND,          /* a & b */
    ADD,          /* a + b */
    SHL,          /* a << b */
    SHL_IMM,      /* a << 3 */
    SHR,          /* a >> b */
    QUOTIENT,     /* a / b of i8 */
    HALF_REMAINDER, /* a % b of u16 */
    ZERO_TEST,    /* (u8)(a + b) == 0 ? 1 : 2, by a branch */
    VARIADIC,     /* v(a, ...) called with no vector argument */
    RELOADS,        /* RELOADED u8, each + i + 1 at 8 bits, live across a call, zero-extended and summed */
    RELOADS_SIGNED, /* the same of i8, sign-extended */
    RELOADS_HALF,   /* the same of u16 */
    UPDATE,       /* *p = (i16)(*p + (i16)x16), x16 a parameter */
    UPDATE_WIDE,  /* *p = (i16)(i64)(*p + (i64)x32): the truncation of x32 stays */
    UPDATE_NARROW /* *p = (i16)(*p + (i32)x8): x8's extension stays */
} shape_t;

enum { RELOADED = 24 };

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    const char *line;
    const char *holding;
    const char *absent;
    const char *absent_holding;
} partial_case_t;

static char *generate(anvil_arch_t arch, anvil_cpu_model_t cpu, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "PARTIAL");
    anvil_type_t *u8 = anvil_type_u8(ctx), *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx);
    bool reloads = shape == RELOADS || shape == RELOADS_SIGNED || shape == RELOADS_HALF;
    bool update = shape == UPDATE || shape == UPDATE_WIDE || shape == UPDATE_NARROW;
    anvil_type_t *narrow = shape == QUOTIENT ? anvil_type_i8(ctx) : shape == HALF_REMAINDER ? anvil_type_u16(ctx) : u8;
    anvil_type_t *operand = shape == UPDATE ? i16 : shape == UPDATE_WIDE ? i32 : shape == UPDATE_NARROW ? anvil_type_i8(ctx) : narrow;
    anvil_type_t *element = shape == RELOADS_SIGNED ? anvil_type_i8(ctx) : shape == RELOADS_HALF ? anvil_type_u16(ctx) : u8;
    anvil_type_t *params[] = {update ? anvil_type_ptr(ctx, i16) : reloads ? anvil_type_ptr(ctx, element) : narrow, operand};
    anvil_type_t *result = update || shape == VARIADIC ? anvil_type_void(ctx) : reloads ? i32 : narrow;
    anvil_func_t *func = anvil_func_create(module, "PARTIAL", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
    switch (shape) {
    case COPY:
        anvil_build_ret(ctx, b);
        break;
    case AND:
        anvil_build_ret(ctx, anvil_build_and(ctx, a, b, "r"));
        break;
    case ADD:
        anvil_build_ret(ctx, anvil_build_add(ctx, a, b, "r"));
        break;
    case SHL:
        anvil_build_ret(ctx, anvil_build_shl(ctx, a, b, "r"));
        break;
    case SHL_IMM:
        anvil_build_ret(ctx, anvil_build_shl(ctx, a, anvil_const_u8(ctx, 3), "r"));
        break;
    case SHR:
        anvil_build_ret(ctx, anvil_build_shr(ctx, a, b, "r"));
        break;
    case QUOTIENT:
        anvil_build_ret(ctx, anvil_build_sdiv(ctx, a, b, "r"));
        break;
    case HALF_REMAINDER:
        anvil_build_ret(ctx, anvil_build_umod(ctx, a, b, "r"));
        break;
    case ZERO_TEST: {
        anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum");
        anvil_block_t *zero = anvil_block_create(func, "zero"), *other = anvil_block_create(func, "other");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, sum, anvil_const_u8(ctx, 0), "z"), zero, other);
        anvil_set_insert_point(ctx, zero);
        anvil_build_ret(ctx, anvil_const_u8(ctx, 1));
        anvil_set_insert_point(ctx, other);
        anvil_build_ret(ctx, sum);
        break;
    }
    case VARIADIC: {
        anvil_type_t *fixed[] = {u8};
        anvil_func_t *callee = anvil_func_declare(module, "V", anvil_type_func(ctx, anvil_type_void(ctx), fixed, 1, true));
        anvil_value_t *args[] = {a, anvil_build_zext(ctx, b, i32, "wide")};
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "", NULL);
        anvil_build_ret_void(ctx);
        break;
    }
    case RELOADS:
    case RELOADS_SIGNED:
    case RELOADS_HALF: {
        anvil_value_t *bytes[RELOADED];
        for (int i = 0; i < RELOADED; i++) {
            anvil_value_t *index[] = {anvil_const_i64(ctx, i)};
            anvil_value_t *loaded = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, a, index, 1, "at"), "byte");
            anvil_value_t *step = shape == RELOADS_SIGNED ? anvil_const_i8(ctx, (int8_t)(i + 1))
                                : shape == RELOADS_HALF ? anvil_const_u16(ctx, (uint16_t)(i + 1))
                                                        : anvil_const_u8(ctx, (uint8_t)(i + 1));
            bytes[i] = anvil_build_add(ctx, loaded, step, "wrapped");
        }
        anvil_func_t *callee = anvil_func_declare(module, "G", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL);
        anvil_value_t *sum = anvil_const_i32(ctx, 0);
        for (int i = 0; i < RELOADED; i++)
            sum = anvil_build_add(ctx, anvil_build_mul(ctx, sum, anvil_const_i32(ctx, 3), "scaled"),
                                  (shape == RELOADS_SIGNED ? anvil_build_sext : anvil_build_zext)(ctx, bytes[i], i32, "wide"), "sum");
        anvil_build_ret(ctx, sum);
        break;
    }
    case UPDATE:
    case UPDATE_WIDE:
    case UPDATE_NARROW: {
        anvil_type_t *at = shape == UPDATE_WIDE ? anvil_type_i64(ctx) : i32;
        anvil_value_t *loaded = anvil_build_load(ctx, i16, a, "v");
        anvil_value_t *wide = anvil_build_add(ctx, anvil_build_sext(ctx, loaded, at, "vw"), anvil_build_sext(ctx, b, at, "xw"), "r");
        anvil_build_store(ctx, anvil_build_trunc(ctx, wide, i16, "narrow"), a);
        anvil_build_ret_void(ctx);
        break;
    }
    }
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static const partial_case_t cases[] = {
    {ANVIL_ARCH_X86_64, 0, COPY, "\tmovl %esi, %eax", NULL, "\tmovb ", NULL},
    {ANVIL_ARCH_X86_64, 0, AND, "\tandl %", NULL, "\tandb ", NULL},
    {ANVIL_ARCH_X86_64, 0, ADD, NULL, NULL, "\taddb ", NULL},
    {ANVIL_ARCH_X86_64, 0, SHL, "\tshll %cl, %", NULL, "\tshlb ", NULL},
    {ANVIL_ARCH_X86_64, 0, SHR, "\tshrb %cl, %", NULL, "\tshrl ", NULL},
    {ANVIL_ARCH_X86_64, 0, ZERO_TEST, "\ttestb %", NULL, "\taddb ", NULL},
    {ANVIL_ARCH_X86_64, 0, VARIADIC, "\txorl %eax, %eax", NULL, "\tmovb $0, %al", NULL},
    {ANVIL_ARCH_X86_64, 0, RELOADS, "\tmovzbl -", "(%rbp), %", "\tmovb -", "(%rbp), %"},
    {ANVIL_ARCH_X86_64, 0, UPDATE, "\taddw %si, (%rdi)", NULL, "\tmovswl %si", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE_WIDE, "\taddw %si, (%rdi)", NULL, "\tmovslq %esi", NULL},
    {ANVIL_ARCH_X86_64, 0, UPDATE_NARROW, "\tmovsbl %sil, %", NULL, "\taddw %si,", NULL},
    {ANVIL_ARCH_X86_64, 0, SHL_IMM, "\tshll $3, %", NULL, "\tshlb ", NULL},
    {ANVIL_ARCH_X86_64, 0, QUOTIENT, "\tmovsbl %dil, %eax", NULL, "\tcbtw", NULL},
    {ANVIL_ARCH_X86_64, 0, QUOTIENT, "\tidivb %sil", NULL, "\tmovb ", NULL},
    {ANVIL_ARCH_X86_64, 0, HALF_REMAINDER, "\tdivw %si", NULL, "\tmovw ", NULL},
    {ANVIL_ARCH_X86_64, 0, HALF_REMAINDER, "\tmovl %edi, %eax", NULL, "\tmovzwl %ax", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, COPY, NULL, NULL, "\tmovb %", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, SHL, "\tshll %cl, %", NULL, "\tshlb ", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, SHR, "\tshrb %cl, %", NULL, "\tshrl ", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, ZERO_TEST, "\ttestb %", NULL, "\taddb ", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, UPDATE, "\taddw %", ", (%e", "\tmovswl %", NULL},
};

/* How many extensions the RELOADED values may or must take. */
typedef enum {
    ONCE,         /* reloads + extensions at most RELOADED */
    MASKED_ONCE,  /* extensions at most RELOADED: each reload masks itself */
    MASKED_LOADS, /* extensions at most twice RELOADED: each load and reload masks itself */
    EACH          /* extensions at least RELOADED: nothing known zero */
} reload_rule_t;

/* The reloads of a shape, and the extensions of a value in a register. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    const char *reload;
    const char *reload_holding;
    const char *extension;
    const char *extension_holding;
    reload_rule_t rule;
} reload_case_t;

#define SYSTEMZ_BYTES(arch, cpu) {arch, cpu, RELOADS, "         IC    ", "(,R11)", "         N     ", "=X'000000FF'", ONCE}
#define PPC_CASES(arch) \
    {arch, 0, RELOADS, "\tlbz ", "(%r1)", "\trlwinm ", "0, 24, 31", ONCE}, {arch, 0, RELOADS_HALF, "\tlhz ", "(%r1)", "\trlwinm ", "0, 16, 31", ONCE}, \
    {arch, 0, RELOADS_SIGNED, "\tlbz ", "(%r1)", "\textsb ", NULL, EACH}

static const reload_case_t reload_cases[] = {
    {ANVIL_ARCH_X86_64, 0, RELOADS, "\tmovzbl -", "(%rbp), %", "\tmovzbl %", NULL, ONCE},
    {ANVIL_ARCH_X86_64, 0, RELOADS_HALF, "\tmovzwl -", "(%rbp), %", "\tmovzwl %", NULL, ONCE},
    {ANVIL_ARCH_X86_64, 0, RELOADS_SIGNED, "\tmovsbl -", "(%rbp), %", "\tmovsbl %", NULL, EACH},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, RELOADS, "\tmovl ", "(%esp), %", "\tmovzbl %", NULL, EACH},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, RELOADS_HALF, "\tmovl ", "(%esp), %", "\tmovzwl %", NULL, EACH},
    {ANVIL_ARCH_ARM64, 0, RELOADS, "\tldrb w", "[x29", "\t", "uxtb", ONCE},
    {ANVIL_ARCH_ARM64, 0, RELOADS_HALF, "\tldrh w", "[x29", "\t", "uxth", ONCE},
    {ANVIL_ARCH_ARM64, 0, RELOADS_SIGNED, "\tldrb w", "[x29", "\t", "sxtb", EACH},
    PPC_CASES(ANVIL_ARCH_PPC32),
    PPC_CASES(ANVIL_ARCH_PPC64),
    PPC_CASES(ANVIL_ARCH_PPC64LE),
    SYSTEMZ_BYTES(ANVIL_ARCH_S370, 0),
    SYSTEMZ_BYTES(ANVIL_ARCH_S370_XA, 0),
    SYSTEMZ_BYTES(ANVIL_ARCH_S390, 0),
    SYSTEMZ_BYTES(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900),
    SYSTEMZ_BYTES(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196),
    {ANVIL_ARCH_S390, 0, RELOADS_HALF, "         LH    ", "(,R11)", "         N     ", "=X'0000FFFF'", MASKED_LOADS},
    {ANVIL_ARCH_S390, 0, RELOADS_SIGNED, "         IC    ", "(,R11)", "         SRA   ", NULL, EACH},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, RELOADS_HALF, "         LH    ", "(,R11)", "         N     ", "=X'0000FFFF'", MASKED_ONCE},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, RELOADS_SIGNED, "         IC    ", "(,R11)", "         SRA   ", NULL, EACH},
};

int main(void)
{
    for (size_t c = 0; c < sizeof(reload_cases) / sizeof(reload_cases[0]); c++) {
        const reload_case_t *test = &reload_cases[c];
        char *assembly = generate(test->arch, test->cpu, test->shape);
        size_t reloads = assembly ? count_lines(assembly, test->reload, test->reload_holding) : 0;
        size_t extensions = assembly ? count_lines(assembly, test->extension, test->extension_holding) : 0;
        bool ruled = test->rule == ONCE           ? reloads + extensions <= RELOADED
                     : test->rule == MASKED_ONCE  ? extensions <= RELOADED
                     : test->rule == MASKED_LOADS ? extensions <= 2 * RELOADED
                                                  : extensions >= RELOADED;
        bool ok = assembly && reloads > 0 && ruled;
        char message[200];
        snprintf(message, sizeof(message), "reload case %zu (arch %d, shape %d): %zu reloads, %zu extensions of %d values", c, (int)test->arch,
                 (int)test->shape, reloads, extensions, (int)RELOADED);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const partial_case_t *test = &cases[c];
        char *assembly = generate(test->arch, test->cpu, test->shape);
        bool ok = assembly && (!test->line || has_line(assembly, test->line, test->holding)) &&
                  (!test->absent || !has_line(assembly, test->absent, test->absent_holding));
        char message[200];
        snprintf(message, sizeof(message), "case %zu (arch %d, shape %d): `%s%s` and no `%s%s`", c, (int)test->arch, (int)test->shape,
                 test->line ? test->line + 1 : "-", test->holding ? test->holding : "", test->absent ? test->absent + 1 : "-",
                 test->absent_holding ? test->absent_holding : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
    if (failures) {
        fprintf(stderr, "partial_register_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("partial_register_regression: all checks passed\n");
    return 0;
}
