/* Instructions folded into the one reading them, on every target that has
 * the form: a load as an x86 memory operand, a shift as an ARM64 shifted
 * register operand, a shift and a mask as one PowerPC rotate-and-mask
 * (rlwinm, rldic*) or SystemZ RISBG (z10 on); SystemZ's distinct-operands
 * forms (z196 on) need no copy of the first operand; x86 stores constants
 * as immediates; vector loops with an accumulator run two body copies
 * per iteration, whose ARM64 accesses pair (ldp/stp). */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_debug.h"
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
    LOAD_ADD,         /* a + *p (32-bit) */
    SHIFT_ADD,        /* a + (b << 3) (64-bit) */
    SHIFT_ADD_WIDE,   /* a + (b << 32) (64-bit) */
    SHIFT_SUB,        /* a - (b >> 2) (64-bit, arithmetic) */
    EXTRACT,          /* (x >> 4) & 15 (32-bit) */
    MASK_SCALE,       /* zext(x & 255) << 2 (32 then 64 bits) */
    KEEP_OPERAND,     /* (a + 5) ^ a (32-bit): the add cannot write a */
    STORE_CONSTANT,   /* *p = 7; return a (32-bit) */
    MUL_THREE,        /* a * 3 (32-bit) */
    MUL_NINE,         /* a * 9 (64-bit) */
    MUL_SEVENTEEN,    /* a * 17 (32-bit) */
    MUL_THIRTY_ONE,   /* a * 31 (32-bit) */
    MUL_SIXTY_THREE,  /* a * 63 (64-bit) */
    MUL_ADD,          /* a * 31 + b (32-bit) */
    SELECT_ADD,       /* a + (b > 9 ? 87 : 48) (32-bit) */
    SELECT_SUB,       /* a - (b > 9 ? 7 : 3) (32-bit) */
    SHIFT_COMPARE,    /* (a >>u 4) > 9 (32-bit signed) */
    SHIFT_COMPARE_FAR, /* (a >>u 20) > 5 (32-bit signed) */
    SHIFT_COMPARE_KEPT, /* ((a >>u 4) > 9) + (a >>u 4) (32-bit signed) */
    SHIFT_COMPARE_SIGNED, /* (a >>s 3) < -2 (32-bit) */
    ABOVE,            /* a u> b (32-bit) */
    SCALED_ADD,       /* a + (b << 2) (32-bit) */
    LOAD_COMPARE,     /* *p > 5 ? a : 9 (32-bit) */
    VARIABLE_SHIFT,   /* a << b (32-bit) */
    VARIABLE_SHIFT_WIDE, /* a >>s b (64-bit) */
    VARIABLE_SHIFT_RIGHT, /* a >>u b (32-bit) */
    VARIABLE_SHIFT_NARROW, /* a << b (16-bit) */
    SCALED_MUL,       /* a + b * 4 (32-bit) */
    LOAD_ABOVE,       /* *p u> 5 ? a : 9 (32-bit) */
    LOAD_BYTE_ABOVE,  /* *p u> 5 ? a : 9 (8-bit load, 32-bit result) */
    PLAIN_ADD,        /* a + b (32-bit) */
    EXTEND,           /* sext(a) (16 to 32 bits) */
    SCALED_TWICE,     /* (a + (b << 2)) ^ (b << 2) (32-bit) */
    SCALED_FAR,       /* 0x123456789ab + (b << 3) (64-bit) */
} shape_t;

static anvil_func_t *build(anvil_ctx_t *ctx, anvil_module_t **module, shape_t shape)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx);
    *module = anvil_module_create(ctx, "fold");
    anvil_type_t *params[2];
    anvil_type_t *result;
    switch (shape) {
    case LOAD_ADD:
    case STORE_CONSTANT:
    case LOAD_COMPARE:
        params[0] = i32, params[1] = anvil_type_ptr(ctx, i32), result = i32;
        break;
    case LOAD_ABOVE:
        params[0] = u32, params[1] = anvil_type_ptr(ctx, u32), result = u32;
        break;
    case LOAD_BYTE_ABOVE:
        params[0] = u32, params[1] = anvil_type_ptr(ctx, anvil_type_u8(ctx)), result = u32;
        break;
    case VARIABLE_SHIFT_NARROW:
        params[0] = anvil_type_u16(ctx), params[1] = anvil_type_u16(ctx), result = anvil_type_u16(ctx);
        break;
    case EXTEND:
        params[0] = anvil_type_i16(ctx), params[1] = anvil_type_i16(ctx), result = i32;
        break;
    case SHIFT_ADD:
    case SHIFT_ADD_WIDE:
    case SHIFT_SUB:
    case VARIABLE_SHIFT_WIDE:
    case SCALED_FAR:
        params[0] = i64, params[1] = i64, result = i64;
        break;
    case EXTRACT:
    case KEEP_OPERAND:
    case MUL_THREE:
    case MUL_SEVENTEEN:
    case MUL_THIRTY_ONE:
    case MUL_ADD:
    case SELECT_ADD:
    case SELECT_SUB:
    case ABOVE:
    case SCALED_ADD:
    case VARIABLE_SHIFT:
    case VARIABLE_SHIFT_RIGHT:
    case SCALED_MUL:
    case PLAIN_ADD:
    case SCALED_TWICE:
        params[0] = u32, params[1] = u32, result = u32;
        break;
    case MUL_NINE:
    case MUL_SIXTY_THREE:
        params[0] = i64, params[1] = i64, result = i64;
        break;
    case SHIFT_COMPARE:
    case SHIFT_COMPARE_FAR:
    case SHIFT_COMPARE_SIGNED:
        params[0] = i32, params[1] = i32, result = u32;
        break;
    case SHIFT_COMPARE_KEPT:
        params[0] = i32, params[1] = i32, result = i32;
        break;
    default:
        params[0] = u32, params[1] = u32, result = u64;
        break;
    }
    anvil_func_t *func = anvil_func_create(*module, "f", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *value = NULL;
    anvil_set_insert_point(ctx, func->entry);
    switch (shape) {
    case LOAD_ADD:
        value = anvil_build_add(ctx, a, anvil_build_load(ctx, i32, b, "x"), "sum");
        break;
    case SHIFT_ADD:
        value = anvil_build_add(ctx, a, anvil_build_shl(ctx, b, anvil_const_i64(ctx, 3), "s"), "sum");
        break;
    case SHIFT_ADD_WIDE:
        value = anvil_build_add(ctx, a, anvil_build_shl(ctx, b, anvil_const_i64(ctx, 32), "s"), "sum");
        break;
    case SHIFT_SUB:
        value = anvil_build_sub(ctx, a, anvil_build_sar(ctx, b, anvil_const_i64(ctx, 2), "s"), "diff");
        break;
    case EXTRACT:
        value = anvil_build_and(ctx, anvil_build_shr(ctx, a, anvil_const_u32(ctx, 4), "s"), anvil_const_u32(ctx, 15), "field");
        break;
    case KEEP_OPERAND:
        value = anvil_build_xor(ctx, anvil_build_add(ctx, a, anvil_const_u32(ctx, 5), "s"), a, "mixed");
        break;
    case STORE_CONSTANT:
        anvil_build_store(ctx, anvil_const_i32(ctx, 7), b);
        value = a;
        break;
    case MUL_THREE:
        value = anvil_build_mul(ctx, a, anvil_const_u32(ctx, 3), "tripled");
        break;
    case MUL_NINE:
        value = anvil_build_mul(ctx, a, anvil_const_i64(ctx, 9), "nine");
        break;
    case MUL_SEVENTEEN:
        value = anvil_build_mul(ctx, a, anvil_const_u32(ctx, 17), "seventeen");
        break;
    case MUL_THIRTY_ONE:
        value = anvil_build_mul(ctx, a, anvil_const_u32(ctx, 31), "thirty_one");
        break;
    case MUL_SIXTY_THREE:
        value = anvil_build_mul(ctx, a, anvil_const_i64(ctx, 63), "sixty_three");
        break;
    case MUL_ADD:
        value = anvil_build_add(ctx, anvil_build_mul(ctx, a, anvil_const_u32(ctx, 31), "scaled"), b, "hash");
        break;
    case SELECT_ADD:
    case SELECT_SUB: {
        anvil_value_t *high = anvil_build_cmp_ugt(ctx, b, anvil_const_u32(ctx, 9), "high");
        bool add = shape == SELECT_ADD;
        anvil_value_t *offset = anvil_build_select(ctx, high, anvil_const_u32(ctx, add ? 87 : 7), anvil_const_u32(ctx, add ? 48 : 3), "offset");
        value = add ? anvil_build_add(ctx, a, offset, "digit") : anvil_build_sub(ctx, a, offset, "less");
        break;
    }
    case SHIFT_COMPARE:
    case SHIFT_COMPARE_FAR: {
        bool far = shape == SHIFT_COMPARE_FAR;
        anvil_value_t *shifted = anvil_build_shr(ctx, a, anvil_const_i32(ctx, far ? 20 : 4), "shifted");
        value = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, shifted, anvil_const_i32(ctx, far ? 5 : 9), "high"), u32, "flag");
        break;
    }
    case ABOVE:
        value = anvil_build_zext(ctx, anvil_build_cmp_ugt(ctx, a, b, "above"), u32, "flag");
        break;
    case SCALED_ADD:
        value = anvil_build_add(ctx, a, anvil_build_shl(ctx, b, anvil_const_u32(ctx, 2), "s"), "sum");
        break;
    case LOAD_COMPARE: {
        anvil_value_t *big = anvil_build_cmp_gt(ctx, anvil_build_load(ctx, i32, b, "x"), anvil_const_i32(ctx, 5), "big");
        value = anvil_build_select(ctx, big, a, anvil_const_i32(ctx, 9), "pick");
        break;
    }
    case VARIABLE_SHIFT:
        value = anvil_build_shl(ctx, a, b, "shifted");
        break;
    case VARIABLE_SHIFT_WIDE:
        value = anvil_build_sar(ctx, a, b, "shifted");
        break;
    case VARIABLE_SHIFT_RIGHT:
        value = anvil_build_shr(ctx, a, b, "shifted");
        break;
    case VARIABLE_SHIFT_NARROW:
        value = anvil_build_shl(ctx, a, b, "shifted");
        break;
    case SCALED_MUL:
        value = anvil_build_add(ctx, a, anvil_build_mul(ctx, b, anvil_const_u32(ctx, 4), "scaled"), "sum");
        break;
    case LOAD_ABOVE:
    case LOAD_BYTE_ABOVE: {
        anvil_type_t *loaded = shape == LOAD_ABOVE ? u32 : anvil_type_u8(ctx);
        anvil_value_t *limit = shape == LOAD_ABOVE ? anvil_const_u32(ctx, 5) : anvil_const_u8(ctx, 5);
        anvil_value_t *big = anvil_build_cmp_ugt(ctx, anvil_build_load(ctx, loaded, b, "x"), limit, "big");
        value = anvil_build_select(ctx, big, a, anvil_const_u32(ctx, 9), "pick");
        break;
    }
    case PLAIN_ADD:
        value = anvil_build_add(ctx, a, b, "sum");
        break;
    case SCALED_TWICE: {
        anvil_value_t *scaled = anvil_build_shl(ctx, b, anvil_const_u32(ctx, 2), "s");
        value = anvil_build_xor(ctx, anvil_build_add(ctx, a, scaled, "sum"), scaled, "mixed");
        break;
    }
    case SCALED_FAR:
        value = anvil_build_add(ctx, anvil_const_i64(ctx, INT64_C(0x123456789ab)), anvil_build_shl(ctx, b, anvil_const_i64(ctx, 3), "s"), "sum");
        break;
    case EXTEND:
        value = anvil_build_sext(ctx, a, i32, "wide");
        break;
    case SHIFT_COMPARE_KEPT: {
        anvil_value_t *shifted = anvil_build_shr(ctx, a, anvil_const_i32(ctx, 4), "shifted");
        anvil_value_t *high = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, shifted, anvil_const_i32(ctx, 9), "high"), i32, "flag");
        value = anvil_build_add(ctx, high, shifted, "sum");
        break;
    }
    case SHIFT_COMPARE_SIGNED: {
        anvil_value_t *shifted = anvil_build_sar(ctx, a, anvil_const_i32(ctx, 3), "shifted");
        value = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, shifted, anvil_const_i32(ctx, -2), "low"), u32, "flag");
        break;
    }
    case MASK_SCALE: {
        anvil_value_t *low = anvil_build_and(ctx, anvil_build_xor(ctx, a, b, "x"), anvil_const_u32(ctx, 255), "low");
        value = anvil_build_shl(ctx, anvil_build_zext(ctx, low, u64, "wide"), anvil_const_u64(ctx, 2), "scaled");
        break;
    }
    }
    anvil_build_ret(ctx, value);
    return func;
}

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    shape_t shape;
    const char *line;      /* a line starting so ... */
    const char *operands;  /* ... and holding this */
    const char *absent;    /* no line starts so (NULL: unchecked) */
} fold_case_t;

static const fold_case_t cases[] = {
    {ANVIL_ARCH_X86_64, 0, LOAD_ADD, "\taddl (%", "), %e", "\tmovl (%"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, LOAD_ADD, "\taddl ", "(%", NULL},
    {ANVIL_ARCH_ARM64, 0, SHIFT_ADD, "\tadd x", ", lsl #3", "\tlsl "},
    {ANVIL_ARCH_ARM64, 0, SHIFT_SUB, "\tsub x", ", asr #2", "\tasr "},
    {ANVIL_ARCH_PPC64LE, 0, EXTRACT, "\trlwinm ", ", 28, 28, 31", "\tsrwi "},
    {ANVIL_ARCH_PPC32, 0, EXTRACT, "\trlwinm ", ", 28, 28, 31", "\tandi. "},
    {ANVIL_ARCH_PPC64, 0, MASK_SCALE, "\trldic ", ", 2, 54", "\tsldi "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, EXTRACT, "         RISBG ", ",60,191,60", "         SRL "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, MASK_SCALE, "         RISBG ", ",54,189,2", "         SLLG "},
    /* Before z10 no RISBG: the shift and the mask stay. */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, EXTRACT, "         SRL ", "4", "         RISBG "},
    /* Distinct operands (z196): no copy before the add (logical under MVS:
     * doc/MAINFRAME.md, "The program mask"). */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, KEEP_OPERAND, "         ALHSIK ", ",5", "         LR "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, KEEP_OPERAND, "         ALFI  ", ",5", "         ALHSIK "},
    /* A stored constant is the store's immediate. */
    {ANVIL_ARCH_X86_64, 0, STORE_CONSTANT, "\tmovl $7, (%", NULL, "\tmovl $7, %"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, STORE_CONSTANT, "\tmovl $7, (%", NULL, "\tmovl $7, %"},
    /* x * (2^k + 1) is x + (x << k): one lea for scales 2, 4, 8 on x86, one
     * add of a shifted register on ARM64; PowerPC's mulli and SystemZ's
     * MHI are one instruction already. */
    {ANVIL_ARCH_X86_64, 0, MUL_THREE, "\tleal (%", ",2), %", "\timul"},
    {ANVIL_ARCH_X86_64, 0, MUL_NINE, "\tleaq (%", ",8), %", "\timul"},
    {ANVIL_ARCH_X86_64, 0, MUL_SEVENTEEN, "\timull $17", NULL, "\tlea"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, MUL_THREE, "\tleal (%", ",2), %", "\timul"},
    {ANVIL_ARCH_ARM64, 0, MUL_THREE, "\tadd w", ", lsl #1", "\tmul "},
    {ANVIL_ARCH_ARM64, 0, MUL_NINE, "\tadd x", ", lsl #3", "\tmul "},
    {ANVIL_ARCH_ARM64, 0, MUL_SEVENTEEN, "\tadd w", ", lsl #4", "\tmul "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_THREE, "\tmulli ", ", 3", NULL},
    {ANVIL_ARCH_PPC32, 0, MUL_NINE, "\t", NULL, NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, MUL_THREE, "         MHI ", ",3", NULL},
    /* x * (2^k - 1) is (x << k) - x where the CPU multiplies slower than
     * it shifts and subtracts: x86, ARM64, POWER8 and later; POWER7,
     * 32-bit PowerPC and SystemZ keep one multiply.  On x86 the copy goes
     * straight into the returned register. */
    {ANVIL_ARCH_X86_64, 0, MUL_THIRTY_ONE, "\tshll $5, %eax", NULL, "\timul"},
    {ANVIL_ARCH_X86_64, 0, MUL_THIRTY_ONE, "\tmovl %edi, %eax", NULL, "\tmovl %eax"},
    {ANVIL_ARCH_X86_64, 0, MUL_SIXTY_THREE, "\tshlq $6, %rax", NULL, "\timul"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, MUL_THIRTY_ONE, "\tshll $5, %eax", NULL, "\timul"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, MUL_THIRTY_ONE, "\tsubl %ecx, %eax", NULL, "\timul"},
    {ANVIL_ARCH_ARM64, 0, MUL_THIRTY_ONE, "\tlsl w", ", #5", "\tmul "},
    {ANVIL_ARCH_ARM64, 0, MUL_SIXTY_THREE, "\tlsl x", ", #6", "\tmul "},
    {ANVIL_ARCH_PPC64LE, 0, MUL_THIRTY_ONE, "\tslwi ", ", 5", "\tmulli"},
    {ANVIL_ARCH_PPC64LE, 0, MUL_SIXTY_THREE, "\tsldi ", ", 6", "\tmulli"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, MUL_THIRTY_ONE, "\tmulli ", ", 31", "\tslwi"},
    {ANVIL_ARCH_PPC32, 0, MUL_THIRTY_ONE, "\tmulli ", ", 31", "\tslwi"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, MUL_THIRTY_ONE, "         MHI ", ",31", NULL},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, MUL_SIXTY_THREE, "         MGHI ", ",63", NULL},
    /* x * 31 + c read once is (c - x) + (x << 5): x reaches the sum in two
     * steps, and ARM64 adds the shift in place. */
    {ANVIL_ARCH_ARM64, 0, MUL_ADD, "\tadd w", ", lsl #5", "\tlsl "},
    {ANVIL_ARCH_X86_64, 0, MUL_ADD, "\tsubl %edi, %", NULL, "\timul"},
    {ANVIL_ARCH_PPC64LE, 0, MUL_ADD, "\tslwi ", ", 5", "\tmulli"},
    {ANVIL_ARCH_PPC32, 0, MUL_ADD, "\tmulli ", ", 31", "\tslwi"},
    /* x +/- (c ? k1 : k2) adds each constant before selecting where a
     * select copies an arm and moves the other from registers and an add
     * of a constant writes any register (x86 lea, SystemZ AHIK, ALHSIK under MVS, from
     * z196); ARM64's csel and PowerPC's isel read both arms in place, so
     * the constants stay (hoisted out of loops). */
    {ANVIL_ARCH_X86_64, 0, SELECT_ADD, "\tleal 87(%", NULL, "\tmovl $87"},
    {ANVIL_ARCH_X86_64, 0, SELECT_SUB, "\tleal -7(%", NULL, "\tmovl $7"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, SELECT_ADD, "\tleal 87(%", NULL, "\tmovl $87"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, SELECT_ADD, "\tcmovbl ", NULL, "\tmovl $87"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, SELECT_ADD, "         ALHSIK ", ",87", "         LGHI "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, SELECT_SUB, "         ALHSIK ", ",-7", "         LGHI "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, SELECT_ADD, "         LGHI  ", ",87", "         ALHSIK "},
    {ANVIL_ARCH_ARM64, 0, SELECT_ADD, "\tmov w", ", #87", NULL},
    {ANVIL_ARCH_PPC64LE, 0, SELECT_ADD, "\tli ", ", 87", NULL},
    {ANVIL_ARCH_PPC32, 0, SELECT_SUB, "\tli ", ", 7", NULL},
    /* On 32-bit targets a 64-bit constant with a zero high word multiplies
     * no cross term by it. */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, MUL_SIXTY_THREE, "\tmull ", NULL, "\timull $0,"},
    {ANVIL_ARCH_PPC32, 0, MUL_SIXTY_THREE, "\tmulhwu ", NULL, NULL},
    /* An order of x >> k against c compares x against c moved left where
     * the compare holds the moved constant: (x >>u 4) > 9 is x >u 159, (x
     * >>s 3) < -2 is x < -16, when nothing else reads the shift.  ARM64's
     * 12-bit and PowerPC's 16-bit fields do not hold 6291455, nor
     * SystemZ's before the extended-immediate facility (z9) 159: the shift
     * stays, as it does where another reader keeps it.  z196 compares the
     * argument in place where the constant fits CLFHSI's 16 bits; m68k's
     * cmp.l (cmpi.l on ColdFire) holds any 32-bit constant.  PowerPC
     * with isel prints the value's compare against the adjacent constant
     * (x >=u 160, (x >> 20) >= 6), which spares the li of r0 (R131). */
    {ANVIL_ARCH_X86_64, 0, SHIFT_COMPARE, "\tcmpl $160, %", NULL, "\tshrl"},
    {ANVIL_ARCH_X86_64, 0, SHIFT_COMPARE_FAR, "\tcmpl $6291456, %", NULL, "\tshrl"},
    {ANVIL_ARCH_X86_64, 0, SHIFT_COMPARE_SIGNED, "\tcmpl $-16, %", NULL, "\tsarl"},
    {ANVIL_ARCH_X86_64, 0, SHIFT_COMPARE_KEPT, "\tcmpl $9, %", NULL, NULL},
    {ANVIL_ARCH_ARM64, 0, SHIFT_COMPARE_KEPT, "\tcmp w", ", #9", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, SHIFT_COMPARE, "\tcmpl $160, ", NULL, "\tshrl"},
    {ANVIL_ARCH_ARM64, 0, SHIFT_COMPARE, "\tcmp w", ", #159", "\tlsr "},
    {ANVIL_ARCH_ARM64, 0, SHIFT_COMPARE_FAR, "\tcmp w", ", #5", "\tmov"},
    {ANVIL_ARCH_ARM64, 0, SHIFT_COMPARE_SIGNED, "\tcmn w", ", #16", "\tasr "},
    {ANVIL_ARCH_PPC64LE, 0, SHIFT_COMPARE, "\tcmplwi ", ", 160", "\tsrwi "},
    {ANVIL_ARCH_PPC64LE, 0, SHIFT_COMPARE_FAR, "\tcmpwi ", ", 6", "\tlis "},
    {ANVIL_ARCH_PPC32, 0, SHIFT_COMPARE_SIGNED, "\tcmpwi ", ", -16", "\tsrawi "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, SHIFT_COMPARE, "         CLFHSI 0(R", ",159", "         SRL "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, SHIFT_COMPARE_FAR, "         CLFI  ", ",6291455", "         SRL "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, SHIFT_COMPARE, "         CHI   ", ",9", "         CL "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, SHIFT_COMPARE_SIGNED, "         CHI   ", ",-16", "         SRA "},
    {ANVIL_ARCH_M68K, 0, SHIFT_COMPARE, "\tcmp.l #159,", NULL, "\tlsr"},
    {ANVIL_ARCH_M68K, 0, SHIFT_COMPARE_FAR, "\tcmp.l #6291455,", NULL, "\tlsr"},
    {ANVIL_ARCH_M68K, 0, SHIFT_COMPARE_SIGNED, "\tcmp.l #-16,", NULL, "\tasr"},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5208, SHIFT_COMPARE, "\tcmp.l #159,", NULL, "\tlsr"},
    /* x86's a and be read CF and ZF (a cmov or set of them a micro-op
     * more on Intel cores): x u> c is x u>= c + 1 (ae), and registers
     * compare the other way round (b); an i386 argument read only by the
     * compare stays in its stack slot, the memory operand. */
    {ANVIL_ARCH_X86_64, 0, SHIFT_COMPARE, "\tsetae ", NULL, "\tseta "},
    {ANVIL_ARCH_X86_64, 0, ABOVE, "\tsetb ", NULL, "\tseta "},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, ABOVE, "\tcmpl ", "(%esp), %e", "\tseta "},
    /* a + (b << k), k 1 to 3, is one lea with b as the scaled index on
     * x86, as ARM64 adds a shifted register (above); PowerPC and SystemZ
     * have no such add and keep the shift.  A shift past 3 stays a shift:
     * its scale is no index's (1 << 32 wraps to 0, which is none). */
    {ANVIL_ARCH_X86_64, 0, SHIFT_ADD, "\tleaq (%", ",8), %", "\tshlq"},
    {ANVIL_ARCH_X86_64, 0, SHIFT_ADD_WIDE, "\tshlq $32, %", NULL, "\tleaq (%rdi,%rsi,"},
    {ANVIL_ARCH_X86_64, 0, SCALED_ADD, "\tleal (%", ",4), %", "\tshll"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, SCALED_ADD, "\tleal (%", ",4), %", "\tshll"},
    {ANVIL_ARCH_ARM64, 0, SCALED_ADD, "\tadd w", ", lsl #2", "\tlsl "},
    {ANVIL_ARCH_PPC64LE, 0, SCALED_ADD, "\tslwi ", ", 2", NULL},
    /* A load read only by a compare with a constant is the compare's
     * memory operand. */
    {ANVIL_ARCH_X86_64, 0, LOAD_COMPARE, "\tcmpl $5, (%", NULL, "\tmovl (%"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, LOAD_COMPARE, "\tcmpl $5, (%", NULL, "\tmovl (%"},
    /* BMI2 shifts by a register without CL; before it the count moves to
     * CL. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT, "\tshlx %esi, %edi, %eax", NULL, "\tmovl %esi, %ecx"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT_WIDE, "\tsarx %rsi, %rdi, %rax", NULL, "\tsarq"},
    {ANVIL_ARCH_X86_64, 0, VARIABLE_SHIFT, "\tshll %cl, %", NULL, "\tshlx"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT, "\tshlx %e", NULL, "\tshll"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, VARIABLE_SHIFT, "\tshll %cl, %", NULL, "\tshlx"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT_RIGHT, "\tshrx %esi, %edi, %eax", NULL, "\tshrl"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT_RIGHT, "\tshrx %e", NULL, "\tshrl"},
    /* BMI2 has no 8- or 16-bit forms: those keep CL. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT_NARROW, "\tshl", " %cl, %", "\tshlx"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, VARIABLE_SHIFT_NARROW, "\tshl", " %cl, %", "\tshlx"},
    /* A multiply by 2, 4 or 8 folds into lea like the shift. */
    {ANVIL_ARCH_X86_64, 0, SCALED_MUL, "\tleal (%", ",4), %", "\timul"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, SCALED_MUL, "\tleal (%", ",4), %", "\tshll"},
    /* No lea for a shift another instruction reads too; a constant beyond
     * a displacement's 32 bits is the lea's base register. */
    {ANVIL_ARCH_X86_64, 0, SCALED_TWICE, "\tshll $2, %", NULL, "\tleal"},
    {ANVIL_ARCH_X86_64, 0, SCALED_FAR, "\tleaq (%r", ",8), %", "\tleaq 1250999896491"},
    /* A shift past 3 is no index scale: one by 32 stays a shift (no lea
     * with a scale of 0, which 1 << 32 truncates to). */
    /* x u> c is x u>= c + 1 with the load as the memory operand too, at
     * any width. */
    {ANVIL_ARCH_X86_64, 0, LOAD_ABOVE, "\tcmpl $6, (%", NULL, "\tmovl (%"},
    {ANVIL_ARCH_X86_64, 0, LOAD_BYTE_ABOVE, "\tcmpb $6, (%", NULL, "\tmovzbl (%"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, LOAD_BYTE_ABOVE, "\tcmpb $6, (%", NULL, "\tmovzbl (%"},
    /* An i386 argument read once from its stack slot is the reader's
     * memory operand: an add's, an extension's. */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, PLAIN_ADD, "\taddl ", "(%esp), %e", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, EXTEND, "\tmovswl ", "(%esp), %e", "\tmovl "},
};

static void test_folds(void)
{
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const fold_case_t *test = &cases[c];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (test->cpu)
            anvil_ctx_set_cpu(ctx, test->cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = NULL;
        build(ctx, &module, test->shape);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool ok = generated && has_line(assembly, test->line, test->operands) && (!test->absent || !has_line(assembly, test->absent, NULL));
        char message[160];
        snprintf(message, sizeof(message), "case %zu (arch %d, shape %d): `%s...%s` folded", c, (int)test->arch, (int)test->shape, test->line + 1,
                 test->operands ? test->operands : "");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* sum += a[i] over i32: the vector loop keeps two accumulators (PHIs of
 * the vector header besides the index). */
static void test_interleave(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC64LE};
    for (size_t t = 0; t < sizeof(arches) / sizeof(arches[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[t], NULL);
        if (arches[t] == ANVIL_ARCH_X86)
            anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_PENTIUM4);
        if (arches[t] == ANVIL_ARCH_PPC64LE)
            anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER8);
        anvil_module_t *module = anvil_module_create(ctx, "sum");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
        anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *total = anvil_build_phi(ctx, i32, "total");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *lane = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &i, 1, "at"), "lane");
        anvil_value_t *sum = anvil_build_add(ctx, total, lane, "sum");
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_phi_add_incoming(total, anvil_const_i32(ctx, 7), func->entry);
        anvil_phi_add_incoming(total, sum, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, total);

        anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
        size_t phis = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            if (block->name && strncmp(block->name, "vec.header", 10) == 0)
                for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                    phis += instr->op == ANVIL_OP_PHI;
        char error[256] = {0};
        bool valid = anvil_func_verify(func, error, sizeof(error));
        char message[128];
        snprintf(message, sizeof(message), "arch %d: the vector sum keeps two accumulators", (int)arches[t]);
        CHECK(status == ANVIL_PASS_RUN_CHANGED && valid && phis == 3, message);
        if (!valid)
            fprintf(stderr, "verifier: %s\n", error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* c[i] += k * b[i] (32-bit lanes) on ARM64 at O2: the two body copies'
 * accesses of each array share one pointer and pair, the loads and the
 * store written back: ldp q, q, [p], #32 / stp q, q, [p], #32. */
static void test_paired_accesses(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "axpy");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i32), i32, i64};
    anvil_func_t *func = anvil_func_create(module, "axpy", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 3), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *at_c = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &i, 1, "at_c");
    anvil_value_t *at_b = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 1), &i, 1, "at_b");
    anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, 2), anvil_build_load(ctx, i32, at_b, "b"), "product");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, at_c, "c"), product, "sum"), at_c);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i64(ctx, 1), "next");
    anvil_set_no_wrap(next, true);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    CHECK(built && strstr(assembly, "\tldp q") && strstr(assembly, "], #32\n") && strstr(assembly, "\tstp q"),
          "ARM64: the body copies' vector accesses pair (ldp/stp, written back)");
    if (!(built && strstr(assembly, "\tldp q") && strstr(assembly, "\tstp q")) && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* f(n) = n < 2 ? n : f(n - 1) + n: a call and callee-saved registers but
 * no locals.  PowerPC addresses its saves from r1 (no r31 frame pointer);
 * ARM64 pushes its pair (no sub/mov of sp). */
static void test_frames(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *absent;
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, "%r31"},
        {ANVIL_ARCH_PPC64, "%r31"},
        {ANVIL_ARCH_PPC32, "%r31"},
        {ANVIL_ARCH_ARM64, "mov sp, x29"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "frames");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32};
        anvil_type_t *type = anvil_type_func(ctx, i32, params, 1, false);
        anvil_func_t *func = anvil_func_create(module, "f", type, ANVIL_LINK_EXTERNAL);
        anvil_block_t *recurse = anvil_block_create(func, "recurse"), *base = anvil_block_create(func, "base");
        anvil_value_t *n = anvil_func_get_param(func, 0);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 2), "small"), base, recurse);
        anvil_set_insert_point(ctx, recurse);
        anvil_value_t *arg = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "arg");
        anvil_value_t *inner = NULL;
        bool called = anvil_build_call_checked(ctx, anvil_func_get_value(func), &arg, 1, "inner", &inner);
        anvil_build_ret(ctx, called ? anvil_build_add(ctx, inner, n, "sum") : n);
        anvil_set_insert_point(ctx, base);
        anvil_build_ret(ctx, n);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: the frame needs no frame-pointer work (%s)", (int)cases[c].arch, cases[c].absent);
        CHECK(built && !strstr(assembly, cases[c].absent), message);
        if (built && strstr(assembly, cases[c].absent))
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* static int f(int a, int b) called only directly takes the target's
 * local convention (i386: a in ECX, b in EDX, as fastcall); one whose
 * address is stored, or an external one, keeps the default (cdecl: the
 * arguments on the stack). */
static void test_local_convention(void)
{
    for (int variant = 0; variant < 3; variant++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
        /* O1: codegen preparation runs, inlining (O2) would take f. */
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "local");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *pair[] = {i32, i32}, *one[] = {i32};
        anvil_type_t *f_type = anvil_type_func(ctx, i32, pair, 2, false);
        anvil_func_t *f = anvil_func_create(module, "f", f_type, variant == 2 ? ANVIL_LINK_EXTERNAL : ANVIL_LINK_INTERNAL);
        anvil_set_insert_point(ctx, f->entry);
        anvil_value_t *difference = anvil_build_sub(ctx, anvil_func_get_param(f, 0), anvil_func_get_param(f, 1), "d");
        anvil_build_ret(ctx, anvil_build_mul(ctx, difference, anvil_func_get_param(f, 0), "m"));
        anvil_func_t *g = anvil_func_create(module, "g", anvil_type_func(ctx, i32, one, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, g->entry);
        anvil_value_t *args[] = {anvil_func_get_param(g, 0), anvil_const_i32(ctx, 3)};
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(f), args, 2, "r", &result);
        if (variant == 1) {
            anvil_value_t *slot = anvil_module_add_global(module, "slot", anvil_type_ptr(ctx, f_type), ANVIL_LINK_EXTERNAL);
            anvil_build_store(ctx, anvil_func_get_value(f), slot);
        }
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *body = built ? strstr(assembly, "\nf:") : NULL;
        const char *end = body ? strstr(body, ".size") : NULL;
        bool stack_args = false;
        for (const char *at = body; at && end && (at = strstr(at, "(%esp)")) && at < end; at++)
            stack_args = true;
        bool local = variant == 0;
        bool ok = body && end && stack_args != local;
        char message[128];
        snprintf(message, sizeof(message), "i386 variant %d: the function %s its arguments in registers", variant, local ? "takes" : "does not take");
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A byte load tested against zero, through a zero extension and directly:
 * the compare reads the byte in storage (CLI), or IC inserts only the
 * byte, so before a full-register compare the rest is cleared or masked
 * (or the compare tests the byte alone); a model with extending loads
 * loads with LLGC. */
static void test_systemz_byte_zero_test(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } cases[] = {{ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900}, {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10}, {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int direct = 0; direct < 2; direct++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "NONZERO");
            anvil_type_t *i32 = anvil_type_i32(ctx), *u8 = anvil_type_u8(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, u8)};
            anvil_func_t *func = anvil_func_create(module, "NONZERO", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *byte = anvil_build_load(ctx, u8, anvil_func_get_param(func, 0), "byte");
            anvil_value_t *test = direct ? anvil_build_cmp_ne(ctx, byte, anvil_const_u8(ctx, 0), "test")
                                         : anvil_build_cmp_ne(ctx, anvil_build_zext(ctx, byte, i32, "wide"), anvil_const_i32(ctx, 0), "test");
            anvil_build_ret(ctx, anvil_build_zext(ctx, test, i32, "value"));
            char *assembly = NULL;
            size_t length = 0;
            bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            const char *insert = built ? strstr(assembly, " IC    ") : NULL;
            bool in_storage = built && strstr(assembly, " CLI   0(R") && !insert;
            bool ok = in_storage || (built && (insert ? strstr(assembly, " XR    ") || strstr(assembly, " XGR   ") || strstr(assembly, " N     ") ||
                                             strstr(assembly, " TMLL  ") || strstr(assembly, " CLM   ")
                                       : strstr(assembly, " LLGC  ") != NULL));
            char message[128];
            snprintf(message, sizeof(message), "SystemZ arch %d cpu %d %s: a byte's zero test sees the byte alone", (int)cases[c].arch,
                     (int)cases[c].cpu, direct ? "direct" : "extended");
            CHECK(ok, message);
            if (!ok && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* (a < b) as a value on SystemZ: with load on condition (z196 on) no
 * branch, LOCGR picks 1; before it, a branch. */
static void test_systemz_compare_value(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        bool locgr;
    } cases[] = {{ANVIL_CPU_ZARCH_Z196, true}, {ANVIL_CPU_ZARCH_Z10, false}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_ctx_set_cpu(ctx, cases[c].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "LESS");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32, i32};
        anvil_func_t *func = anvil_func_create(module, "LESS", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *less = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "less");
        anvil_build_ret(ctx, anvil_build_zext(ctx, less, i32, "value"));
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool locgr = built && strstr(assembly, " LOCGR ") != NULL;
        char message[128];
        snprintf(message, sizeof(message), "SystemZ cpu %d: a compare's value %s LOCGR", (int)cases[c].cpu, cases[c].locgr ? "uses" : "has no");
        CHECK(built && locgr == cases[c].locgr, message);
        if (!(built && locgr == cases[c].locgr) && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* a < b ? x : y on SystemZ, for an integer and an FP compare: the select
 * reads the compare's condition code (mask 4, low; 2, high, for the integer
 * compare, which reads a in place as its second operand), with no 0/1 value
 * and no test of it: LOCGR under that mask or its complement with load on
 * condition, a branch under it without. */
static void test_systemz_compare_select(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        bool locgr;
    } cases[] = {{ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, true}, {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, false}, {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, false}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int fp = 0; fp < 2; fp++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "PICK");
            anvil_type_t *i32 = anvil_type_i32(ctx), *operand = fp ? anvil_type_f64(ctx) : i32;
            anvil_type_t *params[] = {operand, operand, i32, i32};
            anvil_func_t *func = anvil_func_create(module, "PICK", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
            anvil_value_t *less = fp ? anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, b, "less") : anvil_build_cmp_lt(ctx, a, b, "less");
            anvil_build_ret(ctx, anvil_build_select(ctx, less, anvil_func_get_param(func, 2), anvil_func_get_param(func, 3), "pick"));
            char *assembly = NULL;
            size_t length = 0;
            bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            bool tested = built && (strstr(assembly, " LTR ") || strstr(assembly, " LTGR ") || strstr(assembly, " LA    R1,1\n"));
            const char *locgr = built ? strstr(assembly, " LOCGR ") : NULL;
            const char *mask = locgr ? strchr(locgr, '\n') : NULL;
            /* The integer compare reads a in place (an incoming argument),
             * b in its register first: a < b is b high, mask 2 (13 its
             * complement, JH and JNH) instead of 4 (11, JL and JNL). */
            const char *taken = fp ? "4" : "2", *other = fp ? "11" : "13";
            const char *low = fp ? "L " : "H ", *not_low = fp ? "NL" : "NH";
            char taken_mask[8], other_mask[8], branches[4][16];
            snprintf(taken_mask, sizeof(taken_mask), ",%s\n", taken);
            snprintf(other_mask, sizeof(other_mask), ",%s\n", other);
            snprintf(branches[0], sizeof(branches[0]), " J%s    ", low);
            snprintf(branches[1], sizeof(branches[1]), " B%s    ", low);
            snprintf(branches[2], sizeof(branches[2]), " J%s   ", not_low);
            snprintf(branches[3], sizeof(branches[3]), " B%s   ", not_low);
            bool fused = cases[c].locgr ? mask && (!strncmp(mask + 1 - strlen(taken_mask), taken_mask, strlen(taken_mask)) ||
                                                   !strncmp(mask + 1 - strlen(other_mask), other_mask, strlen(other_mask)))
                                        : !locgr && built && (strstr(assembly, branches[0]) || strstr(assembly, branches[1]) ||
                                                              strstr(assembly, branches[2]) || strstr(assembly, branches[3]));
            bool ok = built && !tested && fused;
            char message[128];
            snprintf(message, sizeof(message), "SystemZ arch %d cpu %d %s: a select reads its compare's condition code", (int)cases[c].arch,
                     (int)cases[c].cpu, fp ? "fp" : "int");
            CHECK(ok, message);
            if (!ok && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* void f(p, lo, hi) { if (lo >= hi) return; f(p, lo + 1, hi); *p = lo; }:
 * the guard runs before the frame (shrink-wrapping): the compare comes
 * before the first frame instruction and the early path returns bare. */
static void test_early_return_before_frame(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *frame;
        const char *compare;
    } cases[] = {
        {ANVIL_ARCH_ARM64, "\tstp x29", "\tcmp "},
        {ANVIL_ARCH_X86_64, "\tpushq %rbp", "\tcmpl "},
        {ANVIL_ARCH_PPC64LE, "\tmflr", "\tcmpw "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "guard");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32, i32};
        anvil_type_t *type = anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false);
        anvil_func_t *func = anvil_func_create(module, "guarded", type, ANVIL_LINK_EXTERNAL);
        anvil_block_t *work = anvil_block_create(func, "work"), *done = anvil_block_create(func, "done");
        anvil_value_t *p = anvil_func_get_param(func, 0), *lo = anvil_func_get_param(func, 1), *hi = anvil_func_get_param(func, 2);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, lo, hi, "more"), work, done);
        anvil_set_insert_point(ctx, work);
        anvil_value_t *args[] = {p, anvil_build_add(ctx, lo, anvil_const_i32(ctx, 1), "next"), hi};
        anvil_build_call_checked(ctx, anvil_func_get_value(func), args, 3, "", NULL);
        anvil_build_store(ctx, lo, p);
        anvil_build_ret_void(ctx);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *compare = built ? strstr(assembly, cases[c].compare) : NULL, *frame = built ? strstr(assembly, cases[c].frame) : NULL;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: the guard's compare runs before the frame", (int)cases[c].arch);
        CHECK(compare && frame && compare < frame, message);
        if (!(compare && frame && compare < frame) && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* if (x & 16) g(): the branch tests the bit without computing x & 16:
 * ARM64 tbz/tbnz #4, x86 test (keeps x), SystemZ test under mask. */
static void test_bit_branch(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *form, *other, *absent;
    } cases[] = {
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "\ttbz w0, #4, ", "\ttbnz w0, #4, ", "\tand "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "\ttestl $16, ", NULL, "\tandl "},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, "\ttestl $16, ", NULL, "\tandl "},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, " TMLL ", NULL, " NILF "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        if (cases[c].cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, cases[c].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "BITS");
        anvil_type_t *u32 = anvil_type_u32(ctx), *void_type = anvil_type_void(ctx);
        anvil_func_t *callee = anvil_func_declare(module, "G", anvil_type_func(ctx, void_type, NULL, 0, false));
        anvil_type_t *params[] = {u32};
        anvil_func_t *func = anvil_func_create(module, "F", anvil_type_func(ctx, void_type, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *call = anvil_block_create(func, "call"), *done = anvil_block_create(func, "done");
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *bit = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_u32(ctx, 16), "bit");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, bit, anvil_const_u32(ctx, 0), "set"), call, done);
        anvil_set_insert_point(ctx, call);
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL);
        anvil_build_br(ctx, done);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool ok = built && (strstr(assembly, cases[c].form) || (cases[c].other && strstr(assembly, cases[c].other))) && !strstr(assembly, cases[c].absent);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a one-bit test branches on the bit (%s)", (int)cases[c].arch, cases[c].form + 1);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* (x & 16) ? a + b : a - b with the add and subtract between the AND and
 * its compare: the branch reads the flags of a test or compare printed right
 * before it, or a compare and branch (SystemZ CIJ, z10 on), never a test
 * at the AND, as the add and subtract after it set the flags. */
static void test_bit_branch_flags(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *branch;
        const char *tests[3];
        const char *compare_and_branch; /* NULL: none */
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "\tj", {"\ttest", "\tcmp"}, NULL},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, "\tj", {"\ttest", "\tcmp"}, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, "         J", {"         TML", "         CHI ", "         LTR "}, "\n         CIJ"},
        {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, "         J", {"         TML", "         CHI ", "         LTR "}, NULL},
    };
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, levels[l]);
            anvil_module_t *module = anvil_module_create(ctx, "FLAGS");
            anvil_type_t *u32 = anvil_type_u32(ctx);
            anvil_type_t *params[] = {u32, u32, u32};
            anvil_func_t *func = anvil_func_create(module, "F", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *set = anvil_block_create(func, "set"), *clear = anvil_block_create(func, "clear");
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *x = anvil_func_get_param(func, 0), *a = anvil_func_get_param(func, 1), *b = anvil_func_get_param(func, 2);
            anvil_value_t *bit = anvil_build_and(ctx, x, anvil_const_u32(ctx, 16), "bit");
            anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum");
            anvil_value_t *difference = anvil_build_sub(ctx, a, b, "difference");
            anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, bit, anvil_const_u32(ctx, 0), "on"), set, clear);
            anvil_set_insert_point(ctx, set);
            anvil_build_ret(ctx, sum);
            anvil_set_insert_point(ctx, clear);
            anvil_build_ret(ctx, difference);
            char *assembly = NULL;
            size_t length = 0;
            bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            const char *branch = NULL;
            for (const char *line = built ? strchr(assembly, '\n') : NULL; line && !branch; line = strchr(line + 1, '\n'))
                if (strncmp(line + 1, cases[c].branch, strlen(cases[c].branch)) == 0)
                    branch = line + 1;
            const char *previous = branch && branch - 1 > assembly ? branch - 2 : NULL;
            while (previous && previous > assembly && previous[-1] != '\n')
                previous--;
            bool ok = cases[c].compare_and_branch && built && strstr(assembly, cases[c].compare_and_branch) && !strstr(assembly, "TML");
            for (size_t t = 0; previous && t < sizeof(cases[c].tests) / sizeof(cases[c].tests[0]) && cases[c].tests[t]; t++)
                ok |= strncmp(previous, cases[c].tests[t], strlen(cases[c].tests[t])) == 0;
            char message[128];
            snprintf(message, sizeof(message), "arch %d level %d: a test or compare is right before the bit's branch", (int)cases[c].arch, (int)levels[l]);
            CHECK(ok, message);
            if (!ok && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* The last occurrence of `needle` in `text` before `end` (NULL: none). */
static const char *last_before(const char *text, const char *end, const char *needle)
{
    const char *last = NULL;
    for (const char *at = end ? strstr(text, needle) : NULL; at && at < end; at = strstr(at + 1, needle))
        last = at;
    return last;
}

/* x & 1 ? -y : y, the negation computed between the mask and its compare:
 * the flags the select or branch reads are a test's or compare's printed
 * after the negation (x86 neg, SystemZ load complement), which writes them
 * too; the mask is a test only where nothing between writes them.  SystemZ
 * from z10 fuses the compare into its branch (`CIJ`), which reads no flags. */
static void test_bit_test_flags_kept(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *negate, *consumer;
        const char *tests[4];
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "\tneg", "\tcmov", {"\ttest", "\tcmp"}},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "\tneg", "\tcmov", {"\ttest", "\tcmp"}},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, " LC", "         J", {" TMLL ", " CHI ", " LTR "}},
        {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, " LC", "         J", {" TMLL ", " CHI ", " LTR "}},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        if (cases[c].cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, cases[c].cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "SIGNS");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32, i32};
        anvil_func_t *func = anvil_func_create(module, "SIGNED", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *x = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *bit = anvil_build_and(ctx, x, anvil_const_i32(ctx, 1), "bit");
        anvil_value_t *negated = anvil_build_neg(ctx, y, "negated");
        anvil_value_t *odd = anvil_build_cmp_ne(ctx, bit, anvil_const_i32(ctx, 0), "odd");
        if (cases[c].arch == ANVIL_ARCH_ZARCH || cases[c].arch == ANVIL_ARCH_S390) {
            anvil_block_t *flip = anvil_block_create(func, "flip"), *keep = anvil_block_create(func, "keep");
            anvil_build_br_cond(ctx, odd, flip, keep);
            anvil_set_insert_point(ctx, flip);
            anvil_build_ret(ctx, negated);
            anvil_set_insert_point(ctx, keep);
            anvil_build_ret(ctx, y);
        } else {
            anvil_build_ret(ctx, anvil_build_select(ctx, odd, negated, y, "signed"));
        }
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *consumer = built ? strstr(assembly, cases[c].consumer) : NULL;
        const char *negate = last_before(assembly, consumer, cases[c].negate), *test = NULL;
        for (size_t t = 0; t < sizeof(cases[c].tests) / sizeof(cases[c].tests[0]) && cases[c].tests[t]; t++) {
            const char *found = last_before(assembly, consumer, cases[c].tests[t]);
            if (found && (!test || found > test))
                test = found;
        }
        bool ok = test && (!negate || negate < test);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: no negation between the bit test and the instruction reading its flags", (int)cases[c].arch);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* c + (a u< b) adds the condition itself: ARM64 cinc, x86 adc $0 on the
 * compare's carry (no setcc/cset and extension). */
static void test_condition_add(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *form;
        const char *absent;
    } cases[] = {
        {ANVIL_ARCH_ARM64, "\tcinc ", "\tcset "},
        {ANVIL_ARCH_X86_64, "\tadcl $0, ", "\tsetb "},
        {ANVIL_ARCH_X86, "\tadcl $0, ", "\tsetb "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "count");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {u32, u32, u32};
        anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *less = anvil_build_cmp_ult(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "less");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 2), anvil_build_zext(ctx, less, u32, "one"), "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool ok = built && strstr(assembly, cases[c].form) && !strstr(assembly, cases[c].absent);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: x + (a u< b) adds the condition (%s)", (int)cases[c].arch, cases[c].form + 1);
        CHECK(ok, message);
        if (!ok && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* if (x & 16) g() on PowerPC: andi. records CR0, the branch reads it (no
 * cmpwi), for a 32-bit value on a 64-bit target too. */
static void test_record_of_narrow_and(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "bits");
    anvil_type_t *u32 = anvil_type_u32(ctx), *void_type = anvil_type_void(ctx);
    anvil_func_t *callee = anvil_func_declare(module, "g", anvil_type_func(ctx, void_type, NULL, 0, false));
    anvil_type_t *params[] = {u32};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, void_type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *call = anvil_block_create(func, "call"), *done = anvil_block_create(func, "done");
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *bit = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_u32(ctx, 16), "bit");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, bit, anvil_const_u32(ctx, 0), "set"), call, done);
    anvil_set_insert_point(ctx, call);
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL);
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool ok = built && strstr(assembly, "\tandi. ") && !strstr(assembly, "\tcmpwi ");
    CHECK(ok, "PowerPC: andi. answers the branch's test with zero");
    if (!ok && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* c >= 97 && c <= 122, as an i1 `and` or as select(t1, zext(t2), 0): one
 * unsigned compare of c - 97 with 25 after optimization. */
static void test_range_check(void)
{
    for (int form = 0; form < 2; form++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "range");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32};
        anvil_func_t *func = anvil_func_create(module, "lower", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *c = anvil_func_get_param(func, 0);
        anvil_value_t *ge = anvil_build_cmp_ge(ctx, c, anvil_const_i32(ctx, 97), "ge"), *le = anvil_build_cmp_le(ctx, c, anvil_const_i32(ctx, 122), "le");
        anvil_value_t *result = form == 0 ? anvil_build_zext(ctx, anvil_build_and(ctx, ge, le, "both"), i32, "value")
                                          : anvil_build_select(ctx, ge, anvil_build_zext(ctx, le, i32, "wide"), anvil_const_i32(ctx, 0), "value");
        anvil_build_ret(ctx, result);
        bool optimized = anvil_module_optimize(module) == ANVIL_OK;
        size_t unsigned_compares = 0, signed_compares = 0;
        for (anvil_block_t *b = func->blocks; b; b = b->next)
            for (anvil_instr_t *instr = b->first; instr; instr = instr->next) {
                unsigned_compares += instr->op == ANVIL_OP_CMP_ULE && instr->operands[1]->kind == ANVIL_VAL_CONST_INT && instr->operands[1]->data.i == 25;
                signed_compares += instr->op == ANVIL_OP_CMP_GE || instr->op == ANVIL_OP_CMP_LE;
            }
        char message[96];
        snprintf(message, sizeof(message), "range check form %d: one unsigned compare (x - lo) u<= hi - lo", form);
        CHECK(optimized && unsigned_compares == 1 && signed_compares == 0, message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A clamp's second test reads the first select, so x's last reader is the
 * first select (strength reduction, chain_clamp); forms the rule must
 * leave alone keep the test on x. */
typedef enum { CLAMP_I32, CLAMP_U32, CLAMP_U64, CLAMP_I8, CLAMP_U8, CLAMP_F64 } clamp_type_t;

typedef struct {
    const char *name;
    clamp_type_t type;
    anvil_op_t outer_op;    /* outer = select(v outer_op outer_k, outer_value, inner) */
    int64_t outer_k, outer_value;
    bool constant_first;    /* the outer test written outer_k op' v */
    bool inner_on_true;     /* outer = select(test, inner, outer_value) */
    anvil_op_t inner_op;    /* inner = select(v inner_op inner_k, inner_value, v) */
    int64_t inner_k, inner_value;
    bool x_on_true;         /* inner = select(test, v, inner_value) */
    bool shared;            /* the outer test has another reader */
    bool chained;
} clamp_case_t;

static const clamp_case_t clamp_cases[] = {
    {"v < -1000 ? -1000 : v > 1000 ? 1000 : v", CLAMP_I32, ANVIL_OP_CMP_LT, -1000, -1000, false, false, ANVIL_OP_CMP_GT, 1000, 1000, false, false, true},
    {"v > 1000 ? 1000 : v < -1000 ? -1000 : v", CLAMP_I32, ANVIL_OP_CMP_GT, 1000, 1000, false, false, ANVIL_OP_CMP_LT, -1000, -1000, false, false, true},
    {"v u< 10 ? 10 : v u> 200 ? 200 : v", CLAMP_U32, ANVIL_OP_CMP_ULT, 10, 10, false, false, ANVIL_OP_CMP_UGT, 200, 200, false, false, true},
    {"v < -1000 ? -1000 : (v <= 1000 ? v : 1000)", CLAMP_I32, ANVIL_OP_CMP_LT, -1000, -1000, false, false, ANVIL_OP_CMP_LE, 1000, 1000, true, false, true},
    {"-1000 > v ? -1000 : v > 1000 ? 1000 : v", CLAMP_I32, ANVIL_OP_CMP_GT, -1000, -1000, true, false, ANVIL_OP_CMP_GT, 1000, 1000, false, false, true},
    {"v >= -1000 ? (v > 1000 ? 1000 : v) : -1000", CLAMP_I32, ANVIL_OP_CMP_GE, -1000, -1000, false, true, ANVIL_OP_CMP_GT, 1000, 1000, false, false, true},
    {"v > 500 ? 500 : v > 1000 ? 1000 : v (inside)", CLAMP_I32, ANVIL_OP_CMP_GT, 500, 500, false, false, ANVIL_OP_CMP_GT, 1000, 1000, false, false, true},
    {"u64 v u< 10 ? 10 : v u> 2^64-16 ? 2^64-16 : v", CLAMP_U64, ANVIL_OP_CMP_ULT, 10, 10, false, false, ANVIL_OP_CMP_UGT, -16, -16, false, false, true},
    {"i8 v < -100 ? -100 : v > 100 ? 100 : v", CLAMP_I8, ANVIL_OP_CMP_LT, -100, -100, false, false, ANVIL_OP_CMP_GT, 100, 100, false, false, true},
    {"v < 10 ? 10 : v > 5 ? 5 : v (overlap)", CLAMP_I32, ANVIL_OP_CMP_LT, 10, 10, false, false, ANVIL_OP_CMP_GT, 5, 5, false, false, false},
    {"v < -1000 ? -1000 : v > 1000 ? -2000 : v (constant inside)", CLAMP_I32, ANVIL_OP_CMP_LT, -1000, -1000, false, false, ANVIL_OP_CMP_GT, 1000, -2000, false,
     false, false},
    {"v > 500 ? 500 : v > 1000 ? 7 : v (constant outside)", CLAMP_I32, ANVIL_OP_CMP_GT, 500, 500, false, false, ANVIL_OP_CMP_GT, 1000, 7, false, false, false},
    {"the clamp with a shared outer test", CLAMP_I32, ANVIL_OP_CMP_LT, -1000, -1000, false, false, ANVIL_OP_CMP_GT, 1000, 1000, false, true, false},
    {"i8 v < 5 ? 5 : v > 5 ? 5 : v (lo == hi)", CLAMP_I8, ANVIL_OP_CMP_LT, 5, 5, false, false, ANVIL_OP_CMP_GT, 5, 5, false, false, true},
    {"u8 v u< 10 ? 10 : v u> 200 ? 200 : v", CLAMP_U8, ANVIL_OP_CMP_ULT, 10, 10, false, false, ANVIL_OP_CMP_UGT, 200, 200, false, false, true},
    {"u8 v u< 200 ? 200 : v u> 200 ? 200 : v (lo == hi)", CLAMP_U8, ANVIL_OP_CMP_ULT, 200, 200, false, false, ANVIL_OP_CMP_UGT, 200, 200, false, false, true},
    /* As signed bytes 200 is -56: v < -56 and v > 100 would be apart. */
    {"u8 v u< 200 ? 200 : v u> 100 ? 100 : v (overlap)", CLAMP_U8, ANVIL_OP_CMP_ULT, 200, 200, false, false, ANVIL_OP_CMP_UGT, 100, 100, false, false,
     false},
    {"f64 v < -1000 ? -1000 : v > 1000 ? 1000 : v", CLAMP_F64, ANVIL_OP_CMP_LT, -1000, -1000, false, false, ANVIL_OP_CMP_GT, 1000, 1000, false, false, false},
};

static anvil_value_t *clamp_compare(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *a, anvil_value_t *b, const char *name)
{
    if (anvil_type_is_floating(a->type))
        return anvil_build_fcmp(ctx, op == ANVIL_OP_CMP_LT ? ANVIL_FCMP_OLT : ANVIL_FCMP_OGT, a, b, name);
    switch (op) {
    case ANVIL_OP_CMP_LT: return anvil_build_cmp_lt(ctx, a, b, name);
    case ANVIL_OP_CMP_LE: return anvil_build_cmp_le(ctx, a, b, name);
    case ANVIL_OP_CMP_GT: return anvil_build_cmp_gt(ctx, a, b, name);
    case ANVIL_OP_CMP_GE: return anvil_build_cmp_ge(ctx, a, b, name);
    case ANVIL_OP_CMP_ULT: return anvil_build_cmp_ult(ctx, a, b, name);
    default: return anvil_build_cmp_ugt(ctx, a, b, name);
    }
}

static anvil_value_t *clamp_constant(anvil_ctx_t *ctx, clamp_type_t type, int64_t value)
{
    switch (type) {
    case CLAMP_U32: return anvil_const_u32(ctx, (uint32_t)value);
    case CLAMP_U64: return anvil_const_u64(ctx, (uint64_t)value);
    case CLAMP_I8: return anvil_const_i8(ctx, (int8_t)value);
    case CLAMP_U8: return anvil_const_u8(ctx, (uint8_t)value);
    case CLAMP_F64: return anvil_const_f64(ctx, (double)value);
    default: return anvil_const_i32(ctx, (int32_t)value);
    }
}

/* The function of a case, optimized (or, with an allocation allowance,
 * strength reduction alone) for `cpu`; whether the outer test reads the
 * inner select. */
static bool clamp_case(anvil_arch_t arch, anvil_cpu_model_t cpu, const clamp_case_t *test, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "clamp");
    anvil_type_t *type = test->type == CLAMP_U32 ? anvil_type_u32(ctx) : test->type == CLAMP_U64 ? anvil_type_u64(ctx)
                       : test->type == CLAMP_I8 ? anvil_type_i8(ctx) : test->type == CLAMP_U8 ? anvil_type_u8(ctx)
                       : test->type == CLAMP_F64 ? anvil_type_f64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {type};
    anvil_func_t *func = anvil_func_create(module, "clamp", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *v = anvil_func_get_param(func, 0);
    anvil_value_t *outer_k = clamp_constant(ctx, test->type, test->outer_k), *inner_k = clamp_constant(ctx, test->type, test->inner_k);
    anvil_value_t *outer_test = test->constant_first ? clamp_compare(ctx, test->outer_op, outer_k, v, "outer.test")
                                                     : clamp_compare(ctx, test->outer_op, v, outer_k, "outer.test");
    anvil_value_t *inner_test = clamp_compare(ctx, test->inner_op, v, inner_k, "inner.test");
    anvil_value_t *inner_value = clamp_constant(ctx, test->type, test->inner_value), *outer_value = clamp_constant(ctx, test->type, test->outer_value);
    anvil_value_t *inner = test->x_on_true ? anvil_build_select(ctx, inner_test, v, inner_value, "inner")
                                           : anvil_build_select(ctx, inner_test, inner_value, v, "inner");
    anvil_value_t *result = test->inner_on_true ? anvil_build_select(ctx, outer_test, inner, outer_value, "outer")
                                                : anvil_build_select(ctx, outer_test, outer_value, inner, "outer");
    if (test->shared)
        result = anvil_build_add(ctx, result, anvil_build_zext(ctx, outer_test, type, "flag"), "sum");
    anvil_build_ret(ctx, result);
    bool ok;
    if (allowance == SIZE_MAX) {
        ok = anvil_module_optimize(module) == ANVIL_OK;
        *completed = true;
    } else {
        anvil_test_fail_alloc_after(ctx, allowance);
        *completed = anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        ok = anvil_func_verify(func, error, sizeof(error));
    }
    size_t chained = 0, selects = 0;
    for (anvil_block_t *b = func->blocks; b; b = b->next)
        for (anvil_instr_t *instr = b->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_SELECT || instr->num_operands != 3)
                continue;
            selects++;
            const anvil_value_t *condition = instr->operands[0];
            for (size_t operand = 0; condition->kind == ANVIL_VAL_INSTR && operand < condition->data.instr->num_operands; operand++) {
                const anvil_value_t *read = condition->data.instr->operands[operand];
                chained += read->kind == ANVIL_VAL_INSTR && read->data.instr->op == ANVIL_OP_SELECT;
            }
        }
    if (allowance == SIZE_MAX) {
        char *assembly = NULL;
        size_t length = 0;
        /* A clamp to one value (lo == hi) is that value: the value facts
         * of v between the tests leave it no other. */
        bool single = test->outer_k == test->inner_k && test->outer_value == test->outer_k && test->inner_value == test->inner_k && !test->shared;
        const anvil_value_t *returned = func->entry->last->num_operands ? func->entry->last->operands[0] : NULL;
        bool shape = single ? selects == 0 && returned && returned->kind == ANVIL_VAL_CONST_INT && returned->data.i == test->outer_k
                            : selects == 2 && chained == (test->chained ? 1u : 0u);
        ok = ok && shape && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        free(assembly);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

static void test_clamp_chain(void)
{
    /* i386 as the Pentium 4 (SSE2) and the i486 (the x87 FPU, no CMOVcc). */
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
    } targets[] = {{ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC}, {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4}, {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486},
                   {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC}, {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC}, {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC},
                   {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC}, {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC}, {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC},
                   {ANVIL_ARCH_ZARCH, ANVIL_CPU_GENERIC}};
    bool completed = false;
    for (size_t a = 0; a < sizeof(targets) / sizeof(targets[0]); a++)
        for (size_t c = 0; c < sizeof(clamp_cases) / sizeof(clamp_cases[0]); c++) {
            char message[160];
            snprintf(message, sizeof(message), "clamp %s on arch %d cpu %d: the outer test reads the inner select only when sound", clamp_cases[c].name,
                     (int)targets[a].arch, (int)targets[a].cpu);
            CHECK(clamp_case(targets[a].arch, targets[a].cpu, &clamp_cases[c], SIZE_MAX, &completed), message);
        }
    completed = false;
    for (size_t allowance = 0; !completed && allowance < 1000; allowance++)
        CHECK(clamp_case(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, &clamp_cases[0], allowance, &completed), "clamp chaining leaves valid IR when an allocation fails");
    CHECK(completed, "clamp chaining completes once allocations succeed");
}

/* A 32-bit operation takes any 32-bit constant as its immediate (modulo
 * 2^32) on x86-64 as on i386: x + 0xFFFFFFF0 and x * 0x92492493 need no
 * register for the constant. */
static void test_wide_32bit_immediates(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t a = 0; a < 2; a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "immediates");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {u32};
        anvil_func_t *func = anvil_func_create(module, "mix", anvil_type_func(ctx, u32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *sum = anvil_build_add(ctx, x, anvil_const_u32(ctx, 0xFFFFFFF0u), "sum");
        anvil_build_ret(ctx, anvil_build_mul(ctx, sum, anvil_const_u32(ctx, 0x92492493u), "product"));
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[128];
        snprintf(message, sizeof(message), "arch %d: 32-bit constants above INT32_MAX are immediates", (int)arches[a]);
        CHECK(built && (strstr(assembly, "$-16,") || strstr(assembly, "-16(%")) && strstr(assembly, "imull $-1840700269") && !strstr(assembly, "movl $4294967280") &&
                  !strstr(assembly, "movl $-1840700269"),
              message);
        if (built && !strstr(assembly, "imull $-1840700269"))
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A move of a register onto itself in the function `name` ("mov w9, w9",
 * "movl %edi, %edi", "fmov d0, d0", "mr %r3, %r3", "fmr %f1, %f1"). */
static bool has_self_move(const char *assembly, const char *name)
{
    char label[64];
    snprintf(label, sizeof(label), "\n%s:\n", name);
    const char *line = strstr(assembly, label);
    for (line = line ? strchr(line + 1, '\n') : NULL; line && line[1] != '\0'; line = strchr(line + 1, '\n')) {
        char first[16], second[16];
        if (strncmp(line + 1, "\t.size", 7) == 0)
            break;
        static const char *const moves[] = {"\tmov %15[^,], %15s", "\tmovl %15[^,], %15s", "\tfmov %15[^,], %15s", "\tmr %15[^,], %15s", "\tfmr %15[^,], %15s"};
        for (size_t m = 0; m < sizeof(moves) / sizeof(moves[0]); m++) {
            if (sscanf(line + 1, moves[m], first, second) == 2 && strcmp(first, second) == 0)
                return true;
        }
    }
    return false;
}

/* r = x - y * 3 (32-bit, optimized), then z * r + r in 64 bits:
 * zero-extending r costs nothing on x86-64 and ARM64, whose 32-bit
 * operations clear the upper half.  A signed word load in its place, also
 * stored (so not one extending load; unoptimized, so ARM64 prints ldrsw x),
 * keeps the zero extension. */
static bool free_zero_extension_case(anvil_arch_t arch, bool loaded)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!loaded)
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "extension");
    anvil_type_t *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = {u32, u32, u64};
    anvil_type_t *load_params[] = {anvil_type_ptr(ctx, i32), u64};
    anvil_func_t *func = loaded ? anvil_func_create(module, "loaded", anvil_type_func(ctx, u64, load_params, 2, false), ANVIL_LINK_EXTERNAL)
                                : anvil_func_create(module, "remainder", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *narrow;
    if (loaded) {
        narrow = anvil_build_load(ctx, i32, anvil_func_get_param(func, 0), "narrow");
    } else {
        anvil_value_t *tripled = anvil_build_mul(ctx, anvil_func_get_param(func, 1), anvil_const_u32(ctx, 3), "tripled");
        narrow = anvil_build_sub(ctx, anvil_func_get_param(func, 0), tripled, "narrow");
    }
    /* A second reader keeps the load from extending into the zext. */
    if (loaded)
        anvil_build_store(ctx, narrow, anvil_func_get_param(func, 0));
    anvil_value_t *wide = anvil_build_zext(ctx, narrow, u64, "wide");
    anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, loaded ? 1 : 2), wide, "product");
    anvil_build_ret(ctx, anvil_build_add(ctx, product, wide, "result"));
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool signed_load = built && strstr(assembly, "ldrsw");
    bool valid = built && (loaded ? !signed_load || has_self_move(assembly, "loaded") : !has_self_move(assembly, "remainder"));
    if (!valid && built)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid && (!loaded || arch != ANVIL_ARCH_ARM64 || signed_load);
}

static void test_free_zero_extension(void)
{
    CHECK(free_zero_extension_case(ANVIL_ARCH_X86_64, false) && free_zero_extension_case(ANVIL_ARCH_ARM64, false),
          "x86-64, ARM64: a 32-bit difference is zero-extended for free");
    CHECK(free_zero_extension_case(ANVIL_ARCH_ARM64, true), "ARM64: a signed word load (ldrsw x) keeps its zero extension");
}

/* t[((x & 15) << 4) + (x & 15)] = 0 with a signed 32-bit index: the index
 * is known non-negative and zero above its bits (masks, shifts and sums of
 * such values), so its sign extension to the pointer width is a copy; with
 * t[x + 1] it stays.  (ARM64 folds either extension into the address.) */
static bool known_index_case(anvil_arch_t arch, bool known, const char *extension)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "index");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, "index", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 1), *index;
    if (known) {
        anvil_value_t *low = anvil_build_and(ctx, x, anvil_const_i32(ctx, 15), "low");
        index = anvil_build_add(ctx, anvil_build_shl(ctx, low, anvil_const_i32(ctx, 4), "row"), low, "index");
    } else {
        index = anvil_build_add(ctx, x, anvil_const_i32(ctx, 1), "index");
    }
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "address"));
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && !strstr(assembly, extension) == known;
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_known_index_extension(void)
{
    CHECK(known_index_case(ANVIL_ARCH_X86_64, true, "movslq") && known_index_case(ANVIL_ARCH_X86_64, false, "movslq"),
          "x86-64: a masked, shifted and summed index needs no sign extension; x + 1 does");
    CHECK(known_index_case(ANVIL_ARCH_PPC64LE, true, "extsw") && known_index_case(ANVIL_ARCH_PPC64LE, false, "extsw"),
          "PowerPC 64: a masked, shifted and summed index needs no sign extension; x + 1 does");
}

/* The selects an x86 printer wrote: conditional moves, and branches over
 * the move of a constant arm (to a `_skip_` label, one per select). */
static size_t x86_selects(const char *text)
{
    size_t labels = 0;
    for (const char *at = text ? strstr(text, "_skip_") : NULL; at; at = strstr(at + 1, "_skip_")) {
        const char *end = at + strlen("_skip_");
        while (*end >= '0' && *end <= '9')
            end++;
        labels += *end == ':';
    }
    return count_occurrences(text, "\tcmov") + labels;
}

/* for (j = start; j <= limit; j += 3) n++ in 64 bits on word-pair
 * targets: the loop's compare, read only by its branch, is branches on the
 * high words, then the low words, never a boolean (i386: no setcc; ppc32:
 * no condition register copied out for it; S/390: it builds). */
static bool pair_branch_case(anvil_arch_t arch, const char *absent, size_t most)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "pair_branch");
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i64, i64};
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *j = anvil_build_phi(ctx, i64, "j"), *n = anvil_build_phi(ctx, i32, "n");
    anvil_build_br_cond(ctx, anvil_build_cmp_le(ctx, j, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *next_j = anvil_build_add(ctx, j, anvil_const_i64(ctx, 3), "next.j");
    anvil_value_t *next_n = anvil_build_add(ctx, n, anvil_const_i32(ctx, 1), "next.n");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(j, anvil_func_get_param(func, 0), func->entry);
    anvil_phi_add_incoming(j, next_j, body);
    anvil_phi_add_incoming(n, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(n, next_n, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, n);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!absent || count_occurrences(assembly, absent) <= most);
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_pair_compare_branch(void)
{
    CHECK(pair_branch_case(ANVIL_ARCH_X86, "\tset", 0), "i386: a 64-bit loop compare is branches, no setcc");
    /* The carry of j + 3 may still go through the condition register. */
    CHECK(pair_branch_case(ANVIL_ARCH_PPC32, "mfcr", 1), "ppc32: a 64-bit loop compare is branches on cmpw/cmplw");
    CHECK(pair_branch_case(ANVIL_ARCH_S390, NULL, 0), "S/390: a 64-bit loop compare as branches builds");
}

/* ext(load p) to 64 bits, signed and unsigned, from a byte, a halfword and
 * a word: one load that extends on every 64-bit target (no separate
 * extension). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *loads[6]; /* sbyte, ubyte, shalf, uhalf, sword, uword */
    const char *absent[3];
} extending_load_case_t;

static const extending_load_case_t extending_load_cases[] = {
    {ANVIL_ARCH_X86_64, 0, {"movsbq (", "movzbl (", "movswq (", "movzwl (", "movslq (", "movl ("}, {"movsbq %", "movslq %", "movzbl %"}},
    {ANVIL_ARCH_ARM64, 0, {"ldrsb x", "ldrb w", "ldrsh x", "ldrh w", "ldrsw x", "ldr w"}, {"sxt", "uxt", "mov w"}},
    {ANVIL_ARCH_PPC64LE, 0, {"lbz", "lbz", "lha", "lhz", "lwa", "lwz"}, {"extsw", "rldicl", "clrldi"}},
    /* z900: LGB needs the long-displacement facility; the signed byte is
     * inserted and extended in place. */
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, {"IC ", "LLGC ", "LGH ", "LLGH ", "LGF ", "LLGF "}, {"LGFR ", "LLGFR ", "\x01"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z990, {"LGB ", "LLGC ", "LGH ", "LLGH ", "LGF ", "LLGF "}, {"LGFR ", "LLGFR ", "SLL "}},
};

static void test_extending_loads(void)
{
    for (size_t t = 0; t < sizeof(extending_load_cases) / sizeof(extending_load_cases[0]); t++) {
        const extending_load_case_t *test = &extending_load_cases[t];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (test->cpu)
            anvil_ctx_set_cpu(ctx, test->cpu);
        anvil_type_t *narrow[6] = {anvil_type_i8(ctx), anvil_type_u8(ctx), anvil_type_i16(ctx), anvil_type_u16(ctx), anvil_type_i32(ctx), anvil_type_u32(ctx)};
        for (size_t k = 0; k < 6; k++) {
            anvil_module_t *module = anvil_module_create(ctx, "extending");
            bool sign = k % 2 == 0;
            anvil_type_t *wide = sign ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
            anvil_type_t *params[] = {anvil_type_ptr(ctx, narrow[k])};
            anvil_func_t *func = anvil_func_create(module, "widen", anvil_type_func(ctx, wide, params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *value = anvil_build_load(ctx, narrow[k], anvil_func_get_param(func, 0), "value");
            anvil_build_ret(ctx, sign ? anvil_build_sext(ctx, value, wide, "wide") : anvil_build_zext(ctx, value, wide, "wide"));
            char *assembly = NULL;
            size_t length = 0;
            bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            bool valid = built && strstr(assembly, test->loads[k]);
            for (size_t a = 0; valid && a < 3; a++)
                valid = !strstr(assembly, test->absent[a]) || (test->arch == ANVIL_ARCH_ZARCH && k == 0 && test->cpu == ANVIL_CPU_ZARCH_Z900);
            char message[128];
            snprintf(message, sizeof(message), "arch %d cpu %d load %zu: one extending load (%s)", (int)test->arch, (int)test->cpu, k, test->loads[k]);
            CHECK(valid, message);
            if (!valid && built)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
        }
        anvil_ctx_destroy(ctx);
    }
}

/* Constants stored to a record {i64, i64, i32, i32, i16, i8}: zeros and
 * small values need no register where the target stores them directly
 * (ARM64 the zero register, in pairs; SystemZ MVI on every model and
 * MVGHI/MVHI/MVHHI with the general-instructions extension).  S/390 loads
 * -3 with LHI (the relative-and-immediate facility), S/370 from the pool. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    int64_t value;
    const char *present[4];
    const char *absent[2];
} constant_store_case_t;

static const constant_store_case_t constant_store_cases[] = {
    {ANVIL_ARCH_ARM64, 0, 0, {"stp xzr, xzr", "stp wzr, wzr", "strh wzr", "strb wzr"}, {"mov x", "mov w"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 0, {"MVGHI 0(", "MVHI  16(", "MVHHI 24(", "MVI   26("}, {"LGHI", "\x01"}},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 0, {"MVI   26(", "STG", "\x01", "\x01"}, {"MVHI", "MVGHI"}},
    {ANVIL_ARCH_S390, 0, -3, {"MVI   26(", "LHI", "\x01", "\x01"}, {"=F'-3'", "\x01"}},
    {ANVIL_ARCH_S370, 0, -3, {"MVI   26(", "=F'-3'", "\x01", "\x01"}, {"LHI", "\x01"}},
};

static void test_constant_stores(void)
{
    for (size_t t = 0; t < sizeof(constant_store_cases) / sizeof(constant_store_cases[0]); t++) {
        const constant_store_case_t *test = &constant_store_cases[t];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (test->cpu)
            anvil_ctx_set_cpu(ctx, test->cpu);
        anvil_module_t *module = anvil_module_create(ctx, "stores");
        anvil_type_t *fields[] = {anvil_type_i64(ctx), anvil_type_i64(ctx), anvil_type_i32(ctx), anvil_type_i32(ctx), anvil_type_i16(ctx), anvil_type_i8(ctx)};
        anvil_type_t *record = anvil_type_struct(ctx, "record", fields, 6);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, record)};
        anvil_func_t *func = anvil_func_create(module, "fill", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        for (unsigned f = 0; f < 6; f++) {
            anvil_value_t *field = anvil_build_struct_gep(ctx, record, anvil_func_get_param(func, 0), f, "field");
            anvil_value_t *constant = f < 2 ? anvil_const_i64(ctx, test->value) : f < 4 ? anvil_const_i32(ctx, (int32_t)test->value)
                                    : f == 4  ? anvil_const_i16(ctx, (int16_t)test->value)
                                              : anvil_const_i8(ctx, (int8_t)test->value);
            anvil_build_store(ctx, constant, field);
        }
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        for (size_t k = 0; valid && k < 4; k++)
            valid = test->present[k][0] == '\x01' || strstr(assembly, test->present[k]);
        for (size_t k = 0; valid && k < 2; k++)
            valid = !strstr(assembly, test->absent[k]);
        char message[128];
        snprintf(message, sizeof(message), "arch %d cpu %d: constants stored without a register where the target can", (int)test->arch, (int)test->cpu);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A byte constant stored at a constant displacement on SystemZ: MVI within
 * 12 bits, MVIY within 20 signed bits with the long-displacement facility
 * (z990 on), else the address in a register first; never MVIY beyond its
 * reach. */
static void test_systemz_byte_store_reach(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        int32_t displacement;
        const char *expected;
        const char *absent;
    } cases[] = {
        {ANVIL_CPU_ZARCH_Z10, 4000, "MVI   4000(", "MVIY"},
        {ANVIL_CPU_ZARCH_Z10, 5000, "MVIY  5000(", "STC"},
        {ANVIL_CPU_ZARCH_Z10, -10, "MVIY  -10(", "STC"},
        {ANVIL_CPU_ZARCH_Z10, 600000, NULL, "MVIY  600000("},
        {ANVIL_CPU_ZARCH_Z900, 5000, NULL, "MVIY"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_ctx_set_cpu(ctx, cases[c].cpu);
        anvil_module_t *module = anvil_module_create(ctx, "byte_store");
        anvil_type_t *i8 = anvil_type_i8(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i8)};
        anvil_func_t *func = anvil_func_create(module, "mark", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *index[] = {anvil_const_i32(ctx, cases[c].displacement)};
        anvil_build_store(ctx, anvil_const_i8(ctx, 5), anvil_build_gep(ctx, i8, anvil_func_get_param(func, 0), index, 1, "at"));
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!cases[c].expected || strstr(assembly, cases[c].expected)) &&
                     !strstr(assembly, cases[c].absent);
        char message[128];
        snprintf(message, sizeof(message), "SystemZ cpu %d: a byte stored at displacement %d", (int)cases[c].cpu, (int)cases[c].displacement);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ARM64 bitfield moves from two shifts or a shift and a mask:
 * (x >> 4) & 15 is ubfx #4, #4; (x & 255) << 3 ubfiz #3, #8; with an
 * arithmetic right shift, (x << 20) >> 26 is sbfx #6, #6 and (x << 26) >> 20
 * sbfiz #6, #6. */
static void test_arm64_bitfields(void)
{
    static const struct {
        anvil_op_t first, second;
        int a, b;
        bool sign;
        const char *expected;
    } cases[] = {
        {ANVIL_OP_SHR, ANVIL_OP_AND, 4, 15, false, "ubfx w0, w0, #4, #4"},
        {ANVIL_OP_AND, ANVIL_OP_SHL, 255, 3, false, "ubfiz w0, w0, #3, #8"},
        {ANVIL_OP_SHL, ANVIL_OP_SHR, 20, 26, true, "sbfx w0, w0, #6, #6"},
        {ANVIL_OP_SHL, ANVIL_OP_SHR, 26, 20, true, "sbfiz w0, w0, #6, #6"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "fields");
        anvil_type_t *type = cases[c].sign ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = {type};
        anvil_func_t *func = anvil_func_create(module, "field", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *values[2];
        anvil_op_t ops[2] = {cases[c].first, cases[c].second};
        int amounts[2] = {cases[c].a, cases[c].b};
        for (size_t k = 0; k < 2; k++) {
            anvil_value_t *amount = cases[c].sign ? anvil_const_i32(ctx, amounts[k]) : anvil_const_u32(ctx, (uint32_t)amounts[k]);
            x = values[k] = ops[k] == ANVIL_OP_SHR ? (cases[c].sign ? anvil_build_sar(ctx, x, amount, "step") : anvil_build_shr(ctx, x, amount, "step"))
                          : ops[k] == ANVIL_OP_SHL ? anvil_build_shl(ctx, x, amount, "step")
                                                   : anvil_build_and(ctx, x, amount, "step");
        }
        anvil_build_ret(ctx, values[1]);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].expected);
        char message[128];
        snprintf(message, sizeof(message), "ARM64: %s", cases[c].expected);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* x & 0xff, x & 0xffff and (64-bit) x & 0xffffffff are one zero-extending
 * move on x86 (movzbl, movzwl, movl), into another register too; a loaded
 * x is not folded into an and with the constant, which has no register. */
static void test_x86_zero_extending_masks(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t a = 0; a < 2; a++)
        for (int k = 0; k < 4; k++) {
            if (k >= 2 && arches[a] == ANVIL_ARCH_X86)
                continue;
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "masks");
            anvil_type_t *type = k >= 2 ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
            anvil_type_t *params[] = {k == 3 ? anvil_type_ptr(ctx, type) : type};
            anvil_func_t *func = anvil_func_create(module, "mask", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *mask = k >= 2 ? anvil_const_u64(ctx, UINT32_MAX) : anvil_const_u32(ctx, k ? 0xffff : 0xff);
            anvil_value_t *x = k == 3 ? anvil_build_load(ctx, type, anvil_func_get_param(func, 0), "x") : anvil_func_get_param(func, 0);
            anvil_build_ret(ctx, anvil_build_and(ctx, x, mask, "low"));
            char *assembly = NULL;
            size_t length = 0;
            static const char *const moves[] = {"movzbl %", "movzwl %", "movl %edi, %eax", "movl %"};
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, moves[k]) && !strstr(assembly, "\tand");
            char message[128];
            snprintf(message, sizeof(message), "arch %d: a %s mask is %s", (int)arches[a], k == 0 ? "byte" : k == 1 ? "halfword" : k == 2 ? "word" : "loaded word", moves[k]);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* Accesses through a frame slot's address or a global's need no register
 * for it on x86: a local array's elements are frame operands (no lea), a
 * global's a displacement from the symbol (absolute on i386, RIP-relative
 * on x86-64). */
static void test_x86_address_operands(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    static const char *const globals[] = {"table+8(%rip)", "table+8,"};
    for (size_t a = 0; a < 2; a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "addresses");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *array = anvil_type_array(ctx, i32, 4);
        anvil_value_t *table = anvil_module_add_global(module, "table", array, ANVIL_LINK_EXTERNAL);
        anvil_type_t *params[] = {i32};
        anvil_func_t *func = anvil_func_create(module, "touch", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *slots = anvil_build_alloca(ctx, array, "slots");
        anvil_value_t *x = anvil_func_get_param(func, 0);
        for (int k = 0; k < 4; k++) {
            anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, k)};
            anvil_build_store(ctx, x, anvil_build_gep(ctx, array, slots, index, 2, "slot"));
        }
        anvil_value_t *third[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 2)};
        anvil_value_t *global = anvil_build_load(ctx, i32, anvil_build_gep(ctx, array, table, third, 2, "cell"), "global");
        anvil_value_t *local = anvil_build_load(ctx, i32, anvil_build_gep(ctx, array, slots, third, 2, "slot"), "local");
        anvil_build_ret(ctx, anvil_build_add(ctx, global, local, "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && !strstr(assembly, "\tlea") &&
                     strstr(assembly, globals[a]);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: frame and global addresses are memory operands", (int)arches[a]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* use(a); use(&a[7]) with `a` a local array: the second address is the
 * frame slot's plus 28 in one instruction (a FRAME_ADDR with an addend,
 * mir_fold_frame_offsets), not the slot's address and an add of 28.  In a
 * frame past the target's reach (70000 bytes) the slot's address stays
 * shared and 1000 is added to it: a FRAME_ADDR of its own would build its
 * far offset again.  Without `base_used` only &a[offset] is taken. */
static void frame_address_offsets_of(anvil_arch_t arch, unsigned elements, int64_t offset, bool base_used, const char *present, const char *absent)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "frame");
    anvil_type_t *i8 = anvil_type_i8(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *array = anvil_type_array(ctx, i8, elements), *pointer = anvil_type_ptr(ctx, i8);
    anvil_func_t *use = anvil_func_declare(module, "use", anvil_type_func(ctx, void_type, &pointer, 1, false));
    anvil_func_t *func = anvil_func_create(module, "frame", anvil_type_func(ctx, void_type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *slots = anvil_build_alloca(ctx, array, "slots");
    anvil_value_t *first[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 0)};
    anvil_value_t *inner[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, (int32_t)offset)};
    anvil_value_t *args[] = {anvil_build_gep(ctx, array, slots, first, 2, "base")};
    if (base_used)
        anvil_build_call_checked(ctx, anvil_func_get_value(use), args, 1, "", NULL);
    args[0] = anvil_build_gep(ctx, array, slots, inner, 2, "cell");
    anvil_build_call_checked(ctx, anvil_func_get_value(use), args, 1, "", NULL);
    anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!present || strstr(assembly, present)) &&
                 (!absent || !strstr(assembly, absent));
    char message[128];
    snprintf(message, sizeof(message), "arch %d: a frame slot's address plus %lld in a %u-byte frame", (int)arch, (long long)offset, elements);
    CHECK(valid, message);
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void frame_address_offsets(anvil_arch_t arch, unsigned elements, int64_t offset, const char *present, const char *absent)
{
    frame_address_offsets_of(arch, elements, offset, true, present, absent);
}

static void test_frame_address_offsets(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *add;
    } cases[] = {
        {ANVIL_ARCH_X86_64, "$28"},  {ANVIL_ARCH_X86, "$28"},      {ANVIL_ARCH_ARM64, "#28\n"},
        {ANVIL_ARCH_PPC32, ", 28\n"}, {ANVIL_ARCH_PPC64, ", 28\n"}, {ANVIL_ARCH_PPC64LE, ", 28\n"},
        {ANVIL_ARCH_ZARCH, "HI "},   {ANVIL_ARCH_S390, "HI "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
        frame_address_offsets(cases[c].arch, 64, 28, NULL, cases[c].add);
    frame_address_offsets(ANVIL_ARCH_X86_64, 70000, 1000, "\tleaq -69000(%rbp)", NULL);
    frame_address_offsets(ANVIL_ARCH_ARM64, 70000, 1000, ", #1000\n", NULL);
    frame_address_offsets(ANVIL_ARCH_PPC64LE, 70000, 1000, ", 1000\n", NULL);
    frame_address_offsets(ANVIL_ARCH_ZARCH, 70000, 1000, " LA    R2,1000(,R2)\n", NULL);
    /* An address only &a[k] reads: folded while twice the slots and the sum
     * stay within 32 bits (the printers add spills and saves to the slot's
     * offset), an add past that. */
    static const struct {
        anvil_arch_t arch;
        const char *folded, *added;
    } bounds[] = {
        {ANVIL_ARCH_X86_64, "\tleaq -671088640(%rbp)", "\taddq $402653184"},
        {ANVIL_ARCH_X86, "\tleal 134217752(%esp)", "\taddl $402653184, %e"},
        {ANVIL_ARCH_ARM64, "#671088640\n\tsub x0, x29, x16\n", "\tadd x0, x"},
        {ANVIL_ARCH_PPC32, "\taddis %r3, %r1, 2048\n", "\taddis %r3, %r11, 6144\n"},
        {ANVIL_ARCH_PPC64, "\taddis %r3, %r1, 2048\n", "\taddis %r3, %r11, 6144\n"},
        {ANVIL_ARCH_PPC64LE, "\taddis %r3, %r1, 2048\n", "\taddis %r3, %r11, 6144\n"},
        {ANVIL_ARCH_ZARCH, "=F'134217888'", "=F'402653184'"},
        {ANVIL_ARCH_S390, "=F'134217816'", "=F'402653184'"},
    };
    for (size_t c = 0; c < sizeof(bounds) / sizeof(bounds[0]); c++) {
        frame_address_offsets_of(bounds[c].arch, 0x30000000, 0x8000000, false, bounds[c].folded, NULL);
        frame_address_offsets_of(bounds[c].arch, 0x30000000, 0x18000000, false, bounds[c].added, NULL);
    }
}

/* (u64)x << 3 of a 32-bit x, (i64)x << 5 and (u32)h << 4 of a halfword on
 * ARM64: one bitfield insert in zeros (ubfiz, sbfiz), no extension then
 * shift. */
static void test_extension_shift(void)
{
    static const struct {
        unsigned from, to;
        bool sign;
        int amount;
        const char *expected;
    } cases[] = {
        {32, 64, false, 3, "\tubfiz x0, x0, #3, #32\n"},
        {32, 64, true, 5, "\tsbfiz x0, x0, #5, #32\n"},
        {16, 32, false, 4, "\tubfiz w0, w0, #4, #16\n"},
        {8, 64, true, 60, "\tsbfiz x0, x0, #60, #4\n"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "field");
        anvil_type_t *from = cases[c].from == 32 ? anvil_type_i32(ctx) : cases[c].from == 16 ? anvil_type_i16(ctx) : anvil_type_i8(ctx);
        anvil_type_t *to = cases[c].to == 64 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
        anvil_func_t *func = anvil_func_create(module, "field", anvil_type_func(ctx, to, &from, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *wide = cases[c].sign ? anvil_build_sext(ctx, x, to, "wide") : anvil_build_zext(ctx, x, to, "wide");
        anvil_value_t *amount = cases[c].to == 64 ? anvil_const_i64(ctx, cases[c].amount) : anvil_const_i32(ctx, cases[c].amount);
        anvil_build_ret(ctx, anvil_build_shl(ctx, wide, amount, "shifted"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].expected) &&
                     !strstr(assembly, "\tlsl ");
        char message[128];
        snprintf(message, sizeof(message), "ARM64: an extension from %u bits shifted left %d is one bitfield insert", cases[c].from, cases[c].amount);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }

    /* (u64)(x * y) << 3 of 32-bit x and y, and (u32)(x * y) << 3 of bytes,
     * the product not known to be extended: the extension is a mask the
     * rotate-and-mask composes with the shift (anvil_mir_rotate_mask_pair),
     * PowerPC rldic or rlwinm and SystemZ RISBG (general-instructions
     * extension). */
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        bool bytes;
        const char *expected;
        const char *absent;
    } masks[] = {
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, false, "\trldic %r3, %r", "sldi"},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, false, "\trldic %r3, %r", "sldi"},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, true, "\trlwinm %r3, %r", "slwi"},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, false, "RISBG R", "SLLG"},
    };
    for (size_t c = 0; c < sizeof(masks) / sizeof(masks[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(masks[c].arch, NULL);
        if (masks[c].cpu != ANVIL_CPU_GENERIC)
            CHECK(anvil_ctx_set_cpu(ctx, masks[c].cpu) == ANVIL_OK, "the CPU model should be selectable");
        anvil_module_t *module = anvil_module_create(ctx, "mask");
        anvil_type_t *narrow = masks[c].bytes ? anvil_type_i8(ctx) : anvil_type_i32(ctx);
        anvil_type_t *result = masks[c].bytes ? anvil_type_i32(ctx) : anvil_type_i64(ctx);
        anvil_type_t *params[] = {narrow, narrow};
        anvil_func_t *func = anvil_func_create(module, "mask", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "product");
        anvil_value_t *wide = anvil_build_zext(ctx, product, result, "wide");
        anvil_value_t *amount = masks[c].bytes ? anvil_const_i32(ctx, 3) : anvil_const_i64(ctx, 3);
        anvil_build_ret(ctx, anvil_build_shl(ctx, wide, amount, "shifted"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, masks[c].expected) &&
                     !strstr(assembly, masks[c].absent);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a zero extension shifted left is one rotate-and-mask", (int)masks[c].arch);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* a[i] + a[i + 1] + a[i + 2]: where the indexed form takes no displacement
 * (ARM64, PowerPC) the three loads share one address register and differ
 * in their displacements (mir_distribute_address_constants); x86 keeps
 * the indexed form with each displacement, and an ARM64 index of 32 bits
 * stays extended by the indexed form (no `sxtw` instruction). */
static void test_neighbour_accesses(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *first, *second;
        const char *scaled;
        int most_scaled;
        bool narrow;
    } cases[] = {
        {ANVIL_ARCH_ARM64, ", #4]", ", #8]", "lsl #2", 1, false},
        {ANVIL_ARCH_ARM64, "w1, sxtw #2]", "#8", "\tsxtw", 0, true},
        {ANVIL_ARCH_PPC64LE, " 4(%r", " 8(%r", "sldi", 1, false},
        {ANVIL_ARCH_PPC32, " 4(%r", " 8(%r", "slwi", 1, false},
        {ANVIL_ARCH_PPC64, " 4(%r", " 8(%r", "sldi", 1, false},
        {ANVIL_ARCH_X86_64, "4(%rdi,%rsi,4)", "8(%rdi,%rsi,4)", "\tshl", 0, false},
        {ANVIL_ARCH_X86, " 4(%e", " 8(%e", "\tshl", 0, false},
        {ANVIL_ARCH_ZARCH, ",4(R", ",8(R", "SLLG", 1, false},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "neighbours");
        bool narrow_pointer = cases[c].arch == ANVIL_ARCH_PPC32 || cases[c].arch == ANVIL_ARCH_X86;
        anvil_type_t *i32 = anvil_type_i32(ctx), *word = narrow_pointer ? i32 : anvil_type_i64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), cases[c].narrow ? i32 : word};
        anvil_func_t *func = anvil_func_create(module, "neighbours", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *base = anvil_func_get_param(func, 0), *index = anvil_func_get_param(func, 1), *sum = NULL;
        if (cases[c].narrow)
            index = anvil_build_sext(ctx, index, word, "wide");
        /* &a[k][i]: the element k on, then the index (how the optimizer
         * leaves a[i + k]). */
        for (int k = 0; k < 3; k++) {
            anvil_value_t *offset = word == i32 ? anvil_const_i32(ctx, k) : anvil_const_i64(ctx, k);
            anvil_value_t *row = k ? anvil_build_gep(ctx, i32, base, &offset, 1, "row") : base;
            anvil_value_t *element = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, row, &index, 1, "element"), "value");
            sum = sum ? anvil_build_add(ctx, sum, element, "sum") : element;
        }
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].first) &&
                     strstr(assembly, cases[c].second);
        int scaled = 0;
        for (const char *at = assembly ? strstr(assembly, cases[c].scaled) : NULL; at; at = strstr(at + 1, cases[c].scaled))
            scaled++;
        valid = valid && scaled <= cases[c].most_scaled;
        char message[128];
        snprintf(message, sizeof(message), "arch %d%s: neighbouring loads share one address", (int)cases[c].arch, cases[c].narrow ? " (32-bit index)" : "");
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Neighbouring stores to a local array through the frame base pair on
 * ARM64: `stp` at [x29, #-off] (mir_emit_pair), as they would through a
 * register holding the array's address. */
static void test_arm64_frame_pairs(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "pairs");
    anvil_type_t *i64 = anvil_type_i64(ctx), *ptr = anvil_type_ptr(ctx, i64);
    anvil_func_t *sink = anvil_func_declare(module, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &ptr, 1, false));
    anvil_type_t *params[] = {i64, i64};
    anvil_func_t *func = anvil_func_create(module, "pairs", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *array = anvil_build_alloca(ctx, anvil_type_array(ctx, i64, 2), "array");
    anvil_value_t *first = anvil_build_bitcast(ctx, array, ptr, "first");
    anvil_value_t *one = anvil_const_i64(ctx, 1);
    anvil_value_t *second = anvil_build_gep(ctx, i64, first, &one, 1, "second");
    anvil_build_store(ctx, anvil_func_get_param(func, 0), first);
    anvil_build_store(ctx, anvil_func_get_param(func, 1), second);
    anvil_value_t *ignored = NULL;
    bool built = anvil_build_call_checked(ctx, anvil_func_get_value(sink), &first, 1, NULL, &ignored);
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_load(ctx, i64, first, "a"), anvil_build_load(ctx, i64, second, "b"), "sum");
    built = built && anvil_build_ret(ctx, sum);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = built && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool stored = false;
    for (const char *line = valid ? assembly : NULL; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        size_t span = strchr(line, '\n') ? (size_t)(strchr(line, '\n') - line) : strlen(line);
        char text[128];
        snprintf(text, sizeof(text), "%.*s", (int)(span < sizeof(text) - 1 ? span : sizeof(text) - 1), line);
        stored = stored || (strstr(text, "\tstp x") && strstr(text, "[x29, #-"));
    }
    valid = stored;
    CHECK(valid, "ARM64: neighbouring frame stores pair as stp at the frame base");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* (p[3] + x * x) - p[2] on x86: an SSE arithmetic instruction reads the
 * load of its right operand as its memory operand, on x86-64 and on i386
 * with SSE2 or AVX (a double is wider than an i386 general register); the
 * x87 unit (i486) keeps the loads. */
static void test_x86_fp_memory_operands(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *folded; /* the subtract reading memory, NULL: none */
    } targets[] = {
        {ANVIL_ARCH_X86_64, 0, "\tsubsd 16(%"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "\tsubsd 16(%"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, "\tvsubsd 16(%"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, NULL},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        if (targets[t].cpu)
            anvil_ctx_set_cpu(ctx, targets[t].cpu);
        anvil_module_t *module = anvil_module_create(ctx, "fp_operands");
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, f64), f64};
        anvil_func_t *func = anvil_func_create(module, "fp_operands", anvil_type_func(ctx, f64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *p = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1);
        anvil_value_t *third = anvil_const_i64(ctx, 3), *second = anvil_const_i64(ctx, 2);
        anvil_value_t *left = anvil_build_load(ctx, f64, anvil_build_gep(ctx, f64, p, &third, 1, "at3"), "left");
        anvil_value_t *sum = anvil_build_fadd(ctx, left, anvil_build_fmul(ctx, x, x, "square"), "sum");
        anvil_value_t *right = anvil_build_load(ctx, f64, anvil_build_gep(ctx, f64, p, &second, 1, "at2"), "right");
        anvil_build_ret(ctx, anvil_build_fsub(ctx, sum, right, "difference"));
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool valid = generated && (targets[t].folded ? strstr(assembly, targets[t].folded) != NULL : strstr(assembly, "\tfsub") && !strstr(assembly, "sd 16(%"));
        char message[128];
        snprintf(message, sizeof(message), "arch %d cpu %d: SSE arithmetic takes FP loads as memory operands", (int)targets[t].arch, (int)targets[t].cpu);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* p[i + i] = c on x86: the doubled index is the access's scaled index
 * (`(%rdi,%rsi,2)`), no add. */
static void test_x86_doubled_index(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t a = 0; a < 2; a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "doubled");
        anvil_type_t *byte = anvil_type_i8(ctx), *word = arches[a] == ANVIL_ARCH_X86_64 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, byte), word, byte};
        anvil_func_t *func = anvil_func_create(module, "put", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *i = anvil_func_get_param(func, 1);
        anvil_value_t *index[] = {anvil_build_add(ctx, i, i, "twice")};
        anvil_build_store(ctx, anvil_func_get_param(func, 2), anvil_build_gep(ctx, byte, anvil_func_get_param(func, 0), index, 1, "at"));
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, ",2)") && !strstr(assembly, "\tadd");
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a doubled index is scaled by 2 in the address", (int)arches[a]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* out[2 * i] = a; out[2 * i + 1] = b: the two stores share the scaled
 * address.  x86 folds it into both stores (`(%rdi,%rsi,2)`,
 * `1(%rdi,%rsi,2)`) and drops the arithmetic; ARM64's indexed form takes
 * no displacement, so neither store folds and the address stays one
 * register (`add x9, x0, x1, lsl #1`, the stores at [x9] and [x9, #1]).
 * The fold through a copy of the address is machine_regalloc_regression's. */
static void test_shared_scaled_address(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64};
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "pairs");
        anvil_type_t *byte = anvil_type_u8(ctx), *word = arches[a] == ANVIL_ARCH_X86 ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, byte), word, byte, byte};
        anvil_func_t *func = anvil_func_create(module, "put_pair", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *out = anvil_func_get_param(func, 0), *i = anvil_func_get_param(func, 1);
        anvil_value_t *first[] = {anvil_build_shl(ctx, i, arches[a] == ANVIL_ARCH_X86 ? anvil_const_u32(ctx, 1) : anvil_const_u64(ctx, 1), "twice")};
        anvil_build_store(ctx, anvil_func_get_param(func, 2), anvil_build_gep(ctx, byte, out, first, 1, "even"));
        anvil_value_t *second[] = {anvil_build_shl(ctx, i, arches[a] == ANVIL_ARCH_X86 ? anvil_const_u32(ctx, 1) : anvil_const_u64(ctx, 1), "again")};
        anvil_value_t *one[] = {arches[a] == ANVIL_ARCH_X86 ? anvil_const_u32(ctx, 1) : anvil_const_u64(ctx, 1)};
        anvil_value_t *pair = anvil_build_gep(ctx, byte, out, second, 1, "pair");
        anvil_build_store(ctx, anvil_func_get_param(func, 3), anvil_build_gep(ctx, byte, pair, one, 1, "odd"));
        anvil_build_ret_void(ctx);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        if (valid && arches[a] == ANVIL_ARCH_ARM64)
            valid = has_line(assembly, "\tadd x", ", lsl #1") && has_line(assembly, "\tstrb w", ", #1]") && !strstr(assembly, "lsl #1]");
        else if (valid)
            valid = has_line(assembly, "\tmovb %", ",2)") && has_line(assembly, "\tmovb %", ", 1(%") && !has_line(assembly, "\tadd", NULL) &&
                    !has_line(assembly, "\tlea", NULL) && !has_line(assembly, "\tshl", NULL);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: two stores share a scaled address", (int)arches[a]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Codegen preparation's rewrites stay in the block of what they replace:
 * a * 31 read by an add in another block (a product hoisted out of a loop)
 * is (a << 5) - a there, and the add's block gains no subtract; a select of
 * constants in another block (hoisted) is not spread into the add's.  In
 * one block both rewrite (the add reads a shift; no select of constants). */
static void test_rewrites_stay_in_block(void)
{
    for (int shape = 0; shape < 4; shape++) {
        bool select = shape >= 2, split = shape % 2 == 0;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "blocks");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {u32, u32};
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *operand = select ? anvil_build_select(ctx, anvil_build_cmp_ugt(ctx, b, anvil_const_u32(ctx, 9), "high"), anvil_const_u32(ctx, 87),
                                                             anvil_const_u32(ctx, 48), "offset")
                                        : anvil_build_mul(ctx, a, anvil_const_u32(ctx, 31), "scaled");
        anvil_block_t *sum_block = func->entry;
        if (split) {
            sum_block = anvil_block_create(func, "sum");
            anvil_build_br(ctx, sum_block);
            anvil_set_insert_point(ctx, sum_block);
        }
        anvil_build_ret(ctx, anvil_build_add(ctx, operand, select ? a : b, "total"));
        CHECK(anvil_opt_prepare_codegen(module), "codegen preparation should run");
        size_t subtracts = 0, selects = 0, shifts = 0;
        for (anvil_instr_t *instr = sum_block->first; instr; instr = instr->next) {
            subtracts += instr->op == ANVIL_OP_SUB;
            selects += instr->op == ANVIL_OP_SELECT;
            shifts += instr->op == ANVIL_OP_SHL;
        }
        char message[128];
        snprintf(message, sizeof(message), "shape %d: the rewrite %s the add's block", shape, split ? "adds nothing to" : "happens in");
        if (select)
            CHECK(split ? selects == 0 : selects == 1 && func->entry->first->op != ANVIL_OP_SELECT, message);
        else
            CHECK(split ? subtracts == 0 && shifts == 0 : subtracts == 1 && shifts == 1, message);
        char error[192] = {0};
        CHECK(anvil_module_verify(module, error, sizeof(error)), "prepared IR should verify");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ARM64 multiply-add: a * b + c is madd, c - a * b msub, and a * b + c * d
 * one madd over the product of c * d (one product pending at a time). */
static void test_arm64_multiply_add(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "madd");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = {i64, i64, i64, i64};
        anvil_func_t *func = anvil_func_create(module, "combine", anvil_type_func(ctx, i64, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *c = anvil_func_get_param(func, 2), *d = anvil_func_get_param(func, 3);
        anvil_value_t *product = anvil_build_mul(ctx, a, b, "product");
        anvil_value_t *result = shape == 0   ? anvil_build_add(ctx, product, c, "sum")
                                : shape == 1 ? anvil_build_sub(ctx, c, product, "difference")
                                             : anvil_build_add(ctx, product, anvil_build_mul(ctx, c, d, "other"), "sum");
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        if (valid && shape == 0)
            valid = strstr(assembly, "\tmadd x") && !strstr(assembly, "\tmul ");
        else if (valid && shape == 1)
            valid = strstr(assembly, "\tmsub x") && !strstr(assembly, "\tmul ");
        else if (valid)
            valid = strstr(assembly, "\tmadd x") && strstr(assembly, "\tmul x");
        char message[128];
        snprintf(message, sizeof(message), "ARM64 shape %d: a product folds into its add or subtract", shape);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* PowerPC ISA 3.0 adds a product in one maddld (POWER9 on, words and
 * doublewords); POWER8 keeps mulld/mullw and add. */
static void test_ppc_multiply_add(void)
{
    for (int model = 0; model < 2; model++) {
        for (int wide = 0; wide < 2; wide++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
            anvil_ctx_set_cpu(ctx, model ? ANVIL_CPU_PPC64_POWER9 : ANVIL_CPU_PPC64_POWER8);
            anvil_module_t *module = anvil_module_create(ctx, "maddld");
            anvil_type_t *type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
            anvil_type_t *params[] = {type, type, type};
            anvil_func_t *func = anvil_func_create(module, "combine", anvil_type_func(ctx, type, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "product");
            anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 2), product, "sum"));
            char *assembly = NULL;
            size_t length = 0;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                         (model ? strstr(assembly, "\tmaddld ") && !strstr(assembly, "\tmull") : !strstr(assembly, "maddld"));
            char message[128];
            snprintf(message, sizeof(message), "PowerPC %s %s: multiply-add only with ISA 3.0", model ? "POWER9" : "POWER8", wide ? "doubleword" : "word");
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* SystemZ unsigned division and remainder: one DLR/DLGR on the R0:R1 pair
 * on z/Architecture (quotient R1, remainder R0); S/390 shifts and subtracts
 * bit by bit (no logical divide there). */
static void test_systemz_logical_divide(void)
{
    static const struct {
        anvil_arch_t arch;
        bool wide;
        const char *expected;
    } cases[] = {
        {ANVIL_ARCH_ZARCH, false, "DLR   R0,R"},
        {ANVIL_ARCH_ZARCH, true, "DLGR  R0,R"},
        {ANVIL_ARCH_S390, false, "SLDL  R0,1"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "divide");
        anvil_type_t *type = cases[c].wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = {type, type};
        anvil_func_t *func = anvil_func_create(module, "quotient", anvil_type_func(ctx, type, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_udiv(ctx, a, b, "q"), anvil_build_umod(ctx, a, b, "r"), "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].expected) &&
                     (cases[c].arch == ANVIL_ARCH_S390 || !strstr(assembly, "UDIV_"));
        char message[128];
        snprintf(message, sizeof(message), "arch %d: unsigned division %s", (int)cases[c].arch, cases[c].expected);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

enum {
    WIDE_FULL,
    WIDE_EXTENDED,
    WIDE_SELECTED,
    WIDE_SELECTED_ZERO,
    WIDE_SELECTED_MIXED,
    WIDE_CONSTANT_FIRST,
    WIDE_ZERO_MINUS_ONE,
    WIDE_WIDTHS,
    WIDE_NESTED,
};

/* The factors of each shape over i32 parameters x and y:
 *   EXTENDED       sext x * sext y
 *   SELECTED       sext x * (y > 7 ? sext y : 1)
 *   SELECTED_ZERO  zext x * (y > 7 ? zext y : 1)
 *   SELECTED_MIXED sext x * (y > 7 ? sext y : zext x)     a full product
 *   CONSTANT_FIRST sext x * (y > 7 ? 1 : sext y)
 *   ZERO_MINUS_ONE zext x * (y > 7 ? zext y : -1)         a full product
 *   WIDTHS         sext (i16) x * (y > 7 ? sext y : 1)
 *   NESTED         sext x * (y > 7 ? (x > 3 ? sext y : 1) : sext x) */
static anvil_value_t *wide_factors(anvil_ctx_t *ctx, int shape, anvil_value_t *x, anvil_value_t *y, anvil_value_t **a)
{
    anvil_type_t *i64 = anvil_type_i64(ctx);
    bool zero = shape == WIDE_SELECTED_ZERO || shape == WIDE_ZERO_MINUS_ONE;
    anvil_value_t *narrow_x = shape == WIDE_WIDTHS ? anvil_build_trunc(ctx, x, anvil_type_i16(ctx), "short_x") : x;
    *a = zero ? anvil_build_zext(ctx, narrow_x, i64, "wide_x") : anvil_build_sext(ctx, narrow_x, i64, "wide_x");
    anvil_value_t *wide_y = zero ? anvil_build_zext(ctx, y, i64, "wide_y") : anvil_build_sext(ctx, y, i64, "wide_y");
    if (shape == WIDE_EXTENDED)
        return wide_y;
    anvil_value_t *large = anvil_build_cmp_gt(ctx, y, anvil_const_i32(ctx, 7), "large"), *one = anvil_const_i64(ctx, 1);
    switch (shape) {
    case WIDE_SELECTED_MIXED:
        return anvil_build_select(ctx, large, wide_y, anvil_build_zext(ctx, x, i64, "zero_x"), "factor");
    case WIDE_CONSTANT_FIRST:
        return anvil_build_select(ctx, large, one, wide_y, "factor");
    case WIDE_ZERO_MINUS_ONE:
        return anvil_build_select(ctx, large, wide_y, anvil_const_i64(ctx, -1), "factor");
    case WIDE_NESTED: {
        anvil_value_t *inner = anvil_build_select(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 3), "small"), wide_y, one, "inner");
        return anvil_build_select(ctx, large, inner, anvil_build_sext(ctx, x, i64, "sign_x"), "factor");
    }
    default:
        return anvil_build_select(ctx, large, wide_y, one, "factor");
    }
}

/* A 64-bit multiply on 32-bit targets: inline where the target prices a
 * word product's high word as a scalar (i386 `mull`/`imull`, ppc32
 * `mulhwu`/`mulhw`), one high-word product for two
 * extensions of one kind (a select of extensions of one kind, or of one and
 * a constant that fits it, is one: its high word then enters no product,
 * and its select goes), a full product otherwise (S/370 and S/390: `MR`,
 * corrected for an unsigned high word).  On i386 the count of printed
 * selects tells (x86_selects): one for the low words' select of an
 * extension, two for a full product's (per select); zero extensions
 * multiply their low words alone (one `imull`, the high word's product, and
 * no cross term). */
static void test_wide_multiply(void)
{
    static const struct {
        anvil_arch_t arch;
        int shape;
        const char *expected;
        const char *absent;
        size_t selects;
    } cases[] = {
        {ANVIL_ARCH_X86, WIDE_FULL, "\tmull ", "__muldi3", 0},
        {ANVIL_ARCH_X86, WIDE_EXTENDED, "\timull %", "\tmull ", 0},
        {ANVIL_ARCH_X86, WIDE_SELECTED, "\timull %", "\tmull ", 1},
        {ANVIL_ARCH_X86, WIDE_SELECTED_ZERO, "\tmull ", "__muldi3", 1},
        {ANVIL_ARCH_X86, WIDE_SELECTED_MIXED, "\tmull ", "__muldi3", 2},
        {ANVIL_ARCH_X86, WIDE_CONSTANT_FIRST, "\timull %", "\tmull ", 1},
        {ANVIL_ARCH_X86, WIDE_ZERO_MINUS_ONE, "\tmull ", "__muldi3", 2},
        {ANVIL_ARCH_X86, WIDE_WIDTHS, "\timull %", "\tmull ", 1},
        {ANVIL_ARCH_X86, WIDE_NESTED, "\timull %", "\tmull ", 2},
        {ANVIL_ARCH_PPC32, WIDE_FULL, "mulhwu ", "__muldi3", 0},
        {ANVIL_ARCH_PPC32, WIDE_EXTENDED, "mulhw ", "mulhwu ", 0},
        {ANVIL_ARCH_PPC32, WIDE_SELECTED, "mulhw ", "mulhwu ", 0},
        {ANVIL_ARCH_PPC32, WIDE_SELECTED_ZERO, "mulhwu ", "mulhw ", 0},
        {ANVIL_ARCH_PPC32, WIDE_SELECTED_MIXED, "mulhwu ", "__muldi3", 0},
        {ANVIL_ARCH_PPC32, WIDE_CONSTANT_FIRST, "mulhw ", "mulhwu ", 0},
        {ANVIL_ARCH_PPC32, WIDE_ZERO_MINUS_ONE, "mulhwu ", "__muldi3", 0},
        {ANVIL_ARCH_PPC32, WIDE_WIDTHS, "mulhw ", "mulhwu ", 0},
        {ANVIL_ARCH_PPC32, WIDE_NESTED, "mulhw ", "mulhwu ", 0},
        {ANVIL_ARCH_S390, WIDE_FULL, "         MR    R0,", "__MULDI3", 0},
        {ANVIL_ARCH_S390, WIDE_EXTENDED, "         MR    R0,", "SRA   R1,31", 0},
        {ANVIL_ARCH_S370, WIDE_FULL, "         SRA   R1,31\n         NR    R1,", "__MULDI3", 0},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        if (cases[c].arch == ANVIL_ARCH_X86)
            anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_PENTIUM4);
        anvil_module_t *module = anvil_module_create(ctx, "wide_multiply");
        anvil_type_t *i64 = anvil_type_i64(ctx), *operand = cases[c].shape != WIDE_FULL ? anvil_type_i32(ctx) : i64;
        anvil_type_t *params[] = {operand, operand};
        anvil_func_t *func = anvil_func_create(module, "product", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        if (cases[c].shape != WIDE_FULL)
            b = wide_factors(ctx, cases[c].shape, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), &a);
        anvil_build_ret(ctx, anvil_build_mul(ctx, a, b, "product"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].expected) &&
                     (!cases[c].absent || !strstr(assembly, cases[c].absent)) && x86_selects(assembly) == cases[c].selects;
        if (valid && cases[c].arch == ANVIL_ARCH_X86 && cases[c].shape == WIDE_SELECTED_ZERO)
            valid = count_occurrences(assembly, "\timull ") == 1;
        char message[128];
        snprintf(message, sizeof(message), "arch %d shape %d: 64-bit product %s", (int)cases[c].arch, cases[c].shape, cases[c].expected);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

typedef enum {
    PAIR_ADD,          /* a + b */
    PAIR_SUB,          /* a - b */
    PAIR_NEG,          /* -a */
    PAIR_ADD_WORD,     /* a + zext(w) */
    PAIR_SUB_CONSTANT, /* a - 5 */
    PAIR_ADD_SELECT,   /* a + (c ? zext(w) : 5): no high word either way */
    PAIR_SUB_SELECT,   /* a - (c ? zext(w) : 5) */
    PAIR_SUB_TESTED,   /* d = a - b; (uint32_t)d == 0 ? a : d: the low word's subtract tested against zero stays by its borrow */
    PAIR_SHAPES
} pair_shape_t;

/* 64-bit adds, subtracts and negations on the word-pair targets: the low
 * halves' operation sets the carry (borrow) the high halves' add with
 * carry reads, nothing between; S/390 before z/Architecture has no add
 * with carry and keeps the compare.  A low word tested against zero keeps
 * its subtract after the borrow compare (anvil_mir_sink_tested_operations
 * leaves a carry chain's subtract in place). */
static void test_wide_carry_chains(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *forms[PAIR_SHAPES][2];
        const char *absent;
        const char *tested_absent; /* PAIR_SUB_TESTED: the borrow's own compare, or the low words' subtract twice */
    } cases[] = {
        {ANVIL_ARCH_X86,
         {{"\taddl ", "\tadcl %"}, {"\tsubl ", "\tsbbl %"}, {"\tnegl ", "\tadcl $0, %"}, {"\taddl ", "\tadcl $0, %"}, {"\tsubl $5, %", "\tsbbl $0, %"},
          {"\taddl ", "\tadcl $0, %"}, {"\tsubl ", "\tsbbl $0, %"}, {"\tsubl ", "\tsbbl %"}},
         "\tset", "\tcmpl"},
        {ANVIL_ARCH_PPC32,
         {{"\taddc ", "\tadde "}, {"\tsubfc ", "\tsubfe "}, {"\tsubfic ", "\tsubfze "}, {"\taddc ", "\taddze "}, {"\taddic ", "\taddme "},
          {"\taddc ", "\taddze "}, {"\tsubfc ", "\taddme "}, {"\tsubfc ", "\tsubfe "}},
         "\tmfcr", "\tsubf."},
        {ANVIL_ARCH_S390,
         {{" ALR ", " CLR "}, {" SLR ", " CLR "}, {" SLR ", " CL"}, {" ALR ", " CLR "}, {" SLR ", " CL"}, {" ALR ", " CLR "}, {" SLR ", " CLR "}, {" SLR ", " CLR "}},
         " ALCR ", NULL},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int shape = 0; shape < PAIR_SHAPES; shape++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "PAIRS");
            anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
            bool word = shape == PAIR_ADD_WORD || shape == PAIR_ADD_SELECT || shape == PAIR_SUB_SELECT;
            anvil_type_t *params[] = {u64, word ? u32 : u64, u32};
            anvil_func_t *func = anvil_func_create(module, "PAIR", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *result = NULL;
            switch ((pair_shape_t)shape) {
            case PAIR_ADD:
                result = anvil_build_add(ctx, a, b, "sum");
                break;
            case PAIR_SUB:
                result = anvil_build_sub(ctx, a, b, "difference");
                break;
            case PAIR_NEG:
                result = anvil_build_neg(ctx, a, "negation");
                break;
            case PAIR_ADD_WORD:
                result = anvil_build_add(ctx, a, anvil_build_zext(ctx, b, u64, "word"), "sum");
                break;
            case PAIR_ADD_SELECT:
            case PAIR_SUB_SELECT: {
                anvil_value_t *taken = anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 2), anvil_const_u32(ctx, 0), "taken");
                anvil_value_t *chosen = anvil_build_select(ctx, taken, anvil_build_zext(ctx, b, u64, "word"), anvil_const_u64(ctx, 5), "chosen");
                result = shape == PAIR_ADD_SELECT ? anvil_build_add(ctx, a, chosen, "sum") : anvil_build_sub(ctx, a, chosen, "difference");
                break;
            }
            case PAIR_SUB_TESTED: {
                anvil_value_t *difference = anvil_build_sub(ctx, a, b, "difference");
                anvil_value_t *low = anvil_build_trunc(ctx, difference, u32, "low");
                anvil_value_t *zero = anvil_build_cmp_eq(ctx, low, anvil_const_u32(ctx, 0), "zero");
                result = anvil_build_select(ctx, zero, a, difference, "chosen");
                break;
            }
            default:
                result = anvil_build_sub(ctx, a, anvil_const_u64(ctx, 5), "difference");
                break;
            }
            anvil_build_ret(ctx, result);
            char *assembly = NULL;
            size_t length = 0;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            for (int f = 0; f < 2; f++)
                valid = valid && strstr(assembly, cases[c].forms[shape][f]);
            valid = valid && !strstr(assembly, cases[c].absent);
            valid = valid && (shape != PAIR_SUB_TESTED || !cases[c].tested_absent || !strstr(assembly, cases[c].tested_absent));
            char message[160];
            snprintf(message, sizeof(message), "arch %d, pair shape %d: low then high halves (%s, %s)", (int)cases[c].arch, shape,
                     cases[c].forms[shape][0], cases[c].forms[shape][1]);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* s = a + b, then x + (s u< b) + y (x - (a u< b) - y for the subtract,
 * whose borrow compare comes first, its extension after the subtract or
 * before it as C code orders them): one add (subtract) with carry after
 * the full-register add or subtract, on every target with one. */
static void test_full_register_carry_chains(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        bool word; /* 32-bit values on a 64-bit target */
        const char *add[2], *sub[2], *absent;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, false, {"\taddq ", "\tadcq %"}, {"\tsubq ", "\tsbbq %"}, "\tset"},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, true, {"\taddl ", "\tadcl %"}, {"\tsubl ", "\tsbbl %"}, "\tset"},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, true, {"\taddl ", "\tadcl %"}, {"\tsubl ", "\tsbbl %"}, "\tset"},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, false, {"\tadds x", "\tadc x"}, {"\tsubs x", "\tsbc x"}, "\tcmp "},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, true, {"\tadds w", "\tadc w"}, {"\tsubs w", "\tsbc w"}, "\tcmp "},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, false, {"\taddc ", "\tadde "}, {"\tsubfc ", "\tsubfe "}, "\tcmpl"},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, false, {"\taddc ", "\tadde "}, {"\tsubfc ", "\tsubfe "}, "\tcmpl"},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, true, {"\taddc ", "\tadde "}, {"\tsubfc ", "\tsubfe "}, "\tcmpl"},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_GENERIC, false, {" ALGR ", " ALCGR "}, {" SLGR ", " SLBGR "}, " CLGR "},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_GENERIC, true, {" ALR ", " ALCR "}, {" SLR ", " SLBR "}, " CLR "},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, false, {" ALG", " ALCGR "}, {" SLG", " SLBGR "}, " CLGR "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int shape = 0; shape < 3; shape++) {
            bool subtract = shape > 0;
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "CHAIN");
            anvil_type_t *word = cases[c].word ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
            anvil_type_t *params[] = {word, word, word, word, anvil_type_ptr(ctx, word)};
            anvil_func_t *func = anvil_func_create(module, "CHAIN", anvil_type_func(ctx, word, params, 5, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
            anvil_value_t *x = anvil_func_get_param(func, 2), *y = anvil_func_get_param(func, 3);
            anvil_value_t *low, *high;
            if (subtract) {
                anvil_value_t *below = anvil_build_cmp_ult(ctx, a, b, "below");
                anvil_value_t *borrow = shape == 2 ? anvil_build_zext(ctx, below, word, "borrow") : NULL;
                low = anvil_build_sub(ctx, a, b, "low");
                if (!borrow)
                    borrow = anvil_build_zext(ctx, below, word, "borrow");
                high = anvil_build_sub(ctx, anvil_build_sub(ctx, x, borrow, "partial"), y, "high");
            } else {
                low = anvil_build_add(ctx, a, b, "low");
                anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, b, "carried"), word, "carry");
                high = anvil_build_add(ctx, anvil_build_add(ctx, x, carry, "partial"), y, "high");
            }
            anvil_build_store(ctx, low, anvil_func_get_param(func, 4));
            anvil_build_ret(ctx, high);
            char *assembly = NULL;
            size_t length = 0;
            const char *const *forms = subtract ? cases[c].sub : cases[c].add;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, forms[0]) &&
                         strstr(assembly, forms[1]) && !strstr(assembly, cases[c].absent);
            char message[160];
            snprintf(message, sizeof(message), "arch %d: a full-register %d-bit %s chains its carry (%s, %s)", (int)cases[c].arch,
                     cases[c].word ? 32 : 64, shape == 2 ? "subtract (extension first)" : subtract ? "subtract" : "add", forms[0], forms[1]);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* low = a + k, high = x + (low u< k) (or low u< a), and low = a - k,
 * high = x - (a u< k):
 * chains whose add or subtract takes a constant, of 16 bits or past them.
 * PowerPC's addic takes 16 bits (the rest is in a register for addc);
 * SystemZ with the extended-immediate facility adds the constant with
 * ALGFI or subtracts it with SLGFI (AGHI's and AGFI's arithmetic condition
 * code holds no carry); without it a constant past 16 bits is in a
 * register for ALGR, and a halfword's add (AGHI, or LA under the MVS
 * linkage) leaves the compare to set the carry.  The
 * 32-bit targets chain words.  PowerPC builds a constant addis or POWER10's
 * paddi would take in r0 for addc, also when the compare is against that
 * constant: the compare's own move of it is left out with the compare, so
 * POWER10 builds it once (`once`). */
static void test_constant_carry_chains(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *source[7], *step[7], *absent, *once;
        bool words;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, {"\taddq $100,", "\taddq $74565,", "\tsubq $74565,", "\taddq $20480,", "\taddq $196608,", "\taddq $74565,", "\taddq $196608,"},
         {"\tadcq ", "\tadcq ", "\tsbbq ", "\tadcq ", "\tadcq ", "\tadcq ", "\tadcq "},
         "\tset", NULL, false},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, {"\taddl $100,", "\taddl $74565,", "\tsubl $74565,", "\taddl $20480,", "\taddl $196608,", "\taddl $74565,", "\taddl $196608,"},
         {"\tadcl ", "\tadcl ", "\tsbbl ", "\tadcl ", "\tadcl ", "\tadcl ", "\tadcl "},
         "\tset", NULL, true},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, {"\tadds x", "\tadds x", "\tsubs x", ", #5, lsl #12", ", #48, lsl #12", "\tadds x", ", #48, lsl #12"},
         {"\tadc", "\tadc", "\tsbc", "\tadc", "\tadc", "\tadc", "\tadc"}, "\tcset", NULL, false},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, {"\taddic ", "\taddc ", "\tsubfc ", "\taddic ", "\tlis %r0, 3\n\taddc ", "\taddc ", "\tlis %r0, 3\n\taddc "},
         {"\taddze ", "\taddze ", "\taddme ", "\taddze ", "\taddze ", "\taddze ", "\taddze "}, "\tcmpl", NULL, true},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, {"\taddic ", "\taddc ", "\tsubfc ", "\taddic ", "\tlis %r0, 3\n\taddc ", "\taddc ", "\tlis %r0, 3\n\taddc "},
         {"\taddze ", "\taddze ", "\taddme ", "\taddze ", "\taddze ", "\taddze ", "\taddze "}, "\tcmpl", NULL, false},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, {"\taddic ", "\taddc ", "\tsubfc ", "\taddic ", "\tlis %r0, 3\n\taddc ", "\taddc ", "\tlis %r0, 3\n\taddc "},
         {"\taddze ", "\taddze ", "\taddme ", "\taddze ", "\taddze ", "\taddze ", "\taddze "}, "\tcmpl", NULL, false},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10,
         {"\taddic ", "\tpli %r0, 74565\n\taddc ", "\tpli %r0, -74565\n\taddc ", "\taddic ", "\tlis %r0, 3\n\taddc ", "\tpli %r0, 74565\n\taddc ",
          "\tlis %r0, 3\n\taddc "},
         {"\taddze ", "\taddze ", "\taddme ", "\taddze ", "\taddze ", "\taddze ", "\taddze "}, "\tcmpl", "\tpli ", false},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER10,
         {"\taddic ", "\tpli %r0, 74565\n\taddc ", "\tpli %r0, -74565\n\taddc ", "\taddic ", "\tlis %r0, 3\n\taddc ", "\tpli %r0, 74565\n\taddc ",
          "\tlis %r0, 3\n\taddc "},
         {"\taddze ", "\taddze ", "\taddme ", "\taddze ", "\taddze ", "\taddze ", "\taddze "}, "\tcmpl", "\tpli ", false},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, {" ALGFI R", " ALGFI R", " SLGFI R", " ALGFI R", " ALGFI R", " ALGFI R", " ALGFI R"},
         {" ALCGR ", " ALCGR ", " SLBGR ", " ALCGR ", " ALCGR ", " ALCGR ", " ALCGR "}, " CLG", NULL, false},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, {" ALFI  R", " ALFI  R", " SLFI  R", " ALFI  R", " ALFI  R", " ALFI  R", " ALFI  R"},
         {" ALCR  ", " ALCR  ", " SLBR  ", " ALCR  ", " ALCR  ", " ALCR  ", " ALCR  "}, " CL", NULL, true},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, {" LA    R2,100(,R2)\n", " ALGR ", " SLGR ", " ALGR ", " ALGR ", " ALGR ", " ALGR "},
         {" ALCGR ", " ALCGR ", " SLBGR ", " ALCGR ", " ALCGR ", " ALCGR ", " ALCGR "}, " JL ", NULL, false},
    };
    static const int64_t constants[] = {100, 0x12345, 0x12345, 0x5000, 0x30000, 0x12345, 0x30000};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (size_t k = 0; k < sizeof(constants) / sizeof(constants[0]); k++) {
            bool subtract = k == 2;
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "KCHAIN");
            anvil_type_t *word = cases[c].words ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
            anvil_type_t *params[] = {word, word, anvil_type_ptr(ctx, word)};
            anvil_func_t *func = anvil_func_create(module, "KCHAIN", anvil_type_func(ctx, word, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1);
            anvil_value_t *constant = cases[c].words ? anvil_const_u32(ctx, (uint32_t)constants[k]) : anvil_const_u64(ctx, (uint64_t)constants[k]);
            anvil_value_t *low, *high;
            if (subtract) {
                anvil_value_t *below = anvil_build_cmp_ult(ctx, a, constant, "below");
                low = anvil_build_sub(ctx, a, constant, "low");
                high = anvil_build_sub(ctx, x, anvil_build_zext(ctx, below, word, "borrow"), "high");
            } else {
                low = anvil_build_add(ctx, a, constant, "low");
                anvil_value_t *bound = k == 4 || k == 5 ? a : constant;
                anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, bound, "carried"), word, "carry");
                high = anvil_build_add(ctx, x, carry, "high");
            }
            anvil_build_store(ctx, low, anvil_func_get_param(func, 2));
            anvil_build_ret(ctx, high);
            char *assembly = NULL;
            size_t length = 0;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].source[k]) &&
                         strstr(assembly, cases[c].step[k]) && !strstr(assembly, cases[c].absent);
            const char *first = valid && cases[c].once ? strstr(assembly, cases[c].once) : NULL;
            if (first && strstr(first + 1, cases[c].once))
                valid = false;
            char message[160];
            snprintf(message, sizeof(message), "arch %d cpu %d: %s %lld, compared with %s, chains its carry (%s, %s)", (int)cases[c].arch,
                     (int)cases[c].cpu, subtract ? "a subtract of" : "an add of", (long long)constants[k], k == 4 || k == 5 ? "the operand" : "the constant",
                     cases[c].source[k], cases[c].step[k]);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* A 64-bit add or subtract of k = -2^28 compared with k: x86-64 adds the
 * sign-extended immediate, SystemZ (z9) subtracts or adds its magnitude
 * logically (CLGFI takes no negative constant, so the compare's own move
 * of k is left out with the compare), ARM64 builds k once (`once`), as
 * PowerPC does in r0 (lis of k, or of -k for the subtract) and the z900 in
 * a register from its literal (no ALGFI before the z9). */
static void test_wide_constant_carry_chains(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *source[2], *step[2], *absent[2], *once;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, {"\taddq $-268435456,", "\tsubq $-268435456,"}, {"\tadcq ", "\tsbbq "}, {"\tcmp", "\tset"}, NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, {" SLGFI R", " ALGFI R"}, {" ALCGR ", " SLBGR "}, {" CL", " LGFI "}, NULL},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, {"\tadds x", "\tsubs x"}, {"\tadc x", "\tsbc x"}, {"\tcmp", "\tcset"}, "\torr x"},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, {"\tlis %r0, 61440\n\taddc ", "\tlis %r0, 4096\n\taddc "}, {"\taddze ", "\taddme "}, {"\tcmpl", "\tsubfe"}, "\tlis "},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, {"\tlis %r0, 61440\n\taddc ", "\tlis %r0, 4096\n\taddc "}, {"\taddze ", "\taddme "}, {"\tcmpl", "\tsubfe"},
         "\tlis "},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, {" ALGR ", " SLGR "}, {" ALCGR ", " SLBGR "}, {" CL", " JL "}, " LGF "},
    };
    const uint64_t constant = 0xFFFFFFFFF0000000ull;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int subtract = 0; subtract < 2; subtract++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                anvil_ctx_set_cpu(ctx, cases[c].cpu);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "KWIDE");
            anvil_type_t *word = anvil_type_u64(ctx);
            anvil_type_t *params[] = {word, word, anvil_type_ptr(ctx, word)};
            anvil_func_t *func = anvil_func_create(module, "KWIDE", anvil_type_func(ctx, word, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *x = anvil_func_get_param(func, 1);
            anvil_value_t *k = anvil_const_u64(ctx, constant), *low, *high;
            if (subtract) {
                anvil_value_t *below = anvil_build_cmp_ult(ctx, a, k, "below");
                low = anvil_build_sub(ctx, a, k, "low");
                high = anvil_build_sub(ctx, x, anvil_build_zext(ctx, below, word, "borrow"), "high");
            } else {
                low = anvil_build_add(ctx, a, k, "low");
                high = anvil_build_add(ctx, x, anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, k, "carried"), word, "carry"), "high");
            }
            anvil_build_store(ctx, low, anvil_func_get_param(func, 2));
            anvil_build_ret(ctx, high);
            char *assembly = NULL;
            size_t length = 0;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].source[subtract]) &&
                         strstr(assembly, cases[c].step[subtract]) && !strstr(assembly, cases[c].absent[0]) && !strstr(assembly, cases[c].absent[1]);
            const char *first = valid && cases[c].once ? strstr(assembly, cases[c].once) : NULL;
            if (first && strstr(first + 1, cases[c].once))
                valid = false;
            char message[160];
            snprintf(message, sizeof(message), "arch %d cpu %d: a 64-bit %s of -2^28, compared with it, chains its carry (%s, %s)", (int)cases[c].arch,
                     (int)cases[c].cpu, subtract ? "subtract" : "add", cases[c].source[subtract], cases[c].step[subtract]);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* n = 0 - a, then 0 - (0 u< a) - y: the compare's 0 and the subtracts'
 * are constants of their own, and the members are apart by the moves of
 * those constants, which print nothing; still one negation setting the
 * borrow and one subtract with borrow on every 64-bit target. */
static void test_negation_carry_chains(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *forms[2], *absent;
    } cases[] = {
        {ANVIL_ARCH_X86_64, {"\tnegq ", "\tsbbq %"}, "\tset"},
        {ANVIL_ARCH_ARM64, {"\tsubs x", "\tsbc x"}, "\tcset"},
        {ANVIL_ARCH_PPC64, {"\tsubfic ", "\tsubfze "}, "\tmfcr"},
        {ANVIL_ARCH_PPC64LE, {"\tsubfic ", "\tsubfze "}, "\tmfcr"},
        {ANVIL_ARCH_ZARCH, {" SLGR ", " SLBGR "}, " CLGR "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "NEGATE");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {u64, u64, anvil_type_ptr(ctx, u64)};
        anvil_func_t *func = anvil_func_create(module, "NEGATE", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1);
        anvil_value_t *borrow = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, anvil_const_u64(ctx, 0), a, "below"), u64, "borrow");
        anvil_value_t *negation = anvil_build_sub(ctx, anvil_const_u64(ctx, 0), a, "negation");
        anvil_value_t *high = anvil_build_sub(ctx, anvil_build_sub(ctx, anvil_const_u64(ctx, 0), borrow, "partial"), y, "high");
        anvil_build_store(ctx, negation, anvil_func_get_param(func, 2));
        anvil_build_ret(ctx, high);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].forms[0]) &&
                     strstr(assembly, cases[c].forms[1]) && !strstr(assembly, cases[c].absent);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: a 64-bit negation chains its borrow (%s, %s)", (int)cases[c].arch, cases[c].forms[0], cases[c].forms[1]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* x - (a u< b) - y and x + (a u< b) + y with no subtract or add before:
 * the compare's own flags are the borrow (carry) where a compare leaves
 * it, read by one subtract (add) with carry.  ARM64 and PowerPC have no
 * compare whose carry is a u< b (an add of the condition is cinc there, or
 * the condition as a value). */
static void test_carry_steps(void)
{
    static const struct {
        anvil_arch_t arch;
        bool subtract;
        const char *forms[2], *absent;
    } cases[] = {
        {ANVIL_ARCH_X86_64, true, {"\tcmpq ", "\tsbbq %"}, "\tset"},
        {ANVIL_ARCH_X86_64, false, {"\tcmpq ", "\tadcq %"}, "\tset"},
        {ANVIL_ARCH_X86, true, {"\tcmpl ", "\tsbbl %"}, "\tset"},
        {ANVIL_ARCH_ARM64, true, {"\tcmp x", "\tsbc x"}, "\tcset"},
        {ANVIL_ARCH_PPC64, true, {"\tsubfc %r0, ", "\tsubfe "}, "\tmfcr"},
        {ANVIL_ARCH_PPC64LE, true, {"\tsubfc %r0, ", "\tsubfe "}, "\tmfcr"},
        {ANVIL_ARCH_ZARCH, true, {" SLGR  R0,", " SLBGR "}, " CLGR "},
        {ANVIL_ARCH_ZARCH, false, {" CLGR  ", " ALCGR "}, " SLBGR "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "STEP");
        anvil_type_t *word = cases[c].arch == ANVIL_ARCH_X86 ? anvil_type_u32(ctx) : anvil_type_u64(ctx);
        anvil_type_t *params[] = {word, word, word, word};
        anvil_func_t *func = anvil_func_create(module, "STEP", anvil_type_func(ctx, word, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *x = anvil_func_get_param(func, 2), *y = anvil_func_get_param(func, 3);
        anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, a, b, "below"), word, "carry");
        anvil_value_t *high = cases[c].subtract ? anvil_build_sub(ctx, anvil_build_sub(ctx, x, carry, "partial"), y, "high")
                                                : anvil_build_add(ctx, anvil_build_add(ctx, x, carry, "partial"), y, "high");
        anvil_build_ret(ctx, high);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].forms[0]) &&
                     strstr(assembly, cases[c].forms[1]) && !strstr(assembly, cases[c].absent);
        char message[160];
        snprintf(message, sizeof(message), "arch %d: x %s (a u< b) %s y reads the compare's carry (%s, %s)", (int)cases[c].arch,
                 cases[c].subtract ? "-" : "+", cases[c].subtract ? "-" : "+", cases[c].forms[0], cases[c].forms[1]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Chains and steps with constants, each target's form for them:
 * x86 x + (a u> 5) + y compares a u>= 6, whose carry is not the condition,
 * so it is set and added; ARM64 a chain from a + 5 (adds #5), from a - 5
 * (subs #5, the same carry as adding -5) and a step on a u< -5 (cmn #5);
 * PowerPC 5 - (a u< b) - y (5 in r0), x + carry (addze) and x + carry - 1
 * (addme). */
static void test_carry_constant_forms(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *forms[2], *absent, *what;
    } cases[] = {
        {ANVIL_ARCH_X86_64, {"\tset", "\taddq "}, "\tadc", "x86-64: x + (a u> 5) + y sets the condition (its compare's carry is a u< 6)"},
        {ANVIL_ARCH_ARM64, {"\tadds x", "\tadc x"}, "\tcset", "ARM64: a chain from a + 5 is adds #5 then adc"},
        {ANVIL_ARCH_ARM64, {"\tsubs x", "\tadc x"}, "\tcset", "ARM64: a chain from a - 5 is subs #5 then adc"},
        {ANVIL_ARCH_ARM64, {"\tcmn x", "\tsbc x"}, "\tcset", "ARM64: x - (a u< -5) - y is cmn #5 then sbc"},
        {ANVIL_ARCH_PPC64, {"\tli %r0, 5", "\tsubfe "}, "\tmfcr", "PPC64: 5 - (a u< b) - y takes 5 in r0 for subfe"},
        {ANVIL_ARCH_PPC64, {"\taddc ", "\taddze "}, "\tmfcr", "PPC64: x + carry is addze"},
        {ANVIL_ARCH_PPC64, {"\taddc ", "\taddme "}, "\tmfcr", "PPC64: x + carry - 1 is addme"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "CONSTANTS");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {u64, u64, u64, u64, anvil_type_ptr(ctx, u64)};
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, params, 5, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *x = anvil_func_get_param(func, 2), *y = anvil_func_get_param(func, 3), *low = NULL, *high = NULL;
        anvil_value_t *five = anvil_const_u64(ctx, 5), *minus_five = anvil_const_u64(ctx, (uint64_t)-5);
        switch (c) {
        case 0: {
            anvil_value_t *flag = anvil_build_zext(ctx, anvil_build_cmp_ugt(ctx, a, five, "above"), u64, "flag");
            high = anvil_build_add(ctx, anvil_build_add(ctx, x, flag, "partial"), y, "high");
            break;
        }
        case 1:
        case 2: {
            anvil_value_t *c_value = c == 1 ? five : minus_five;
            low = anvil_build_add(ctx, a, c_value, "low");
            anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, c == 1 ? anvil_const_u64(ctx, 5) : anvil_const_u64(ctx, (uint64_t)-5),
                                                                             "carried"), u64, "carry");
            high = anvil_build_add(ctx, anvil_build_add(ctx, x, carry, "partial"), y, "high");
            break;
        }
        case 3:
        case 4: {
            anvil_value_t *below = c == 3 ? anvil_build_cmp_ult(ctx, a, minus_five, "below") : anvil_build_cmp_ult(ctx, a, b, "below");
            anvil_value_t *borrow = anvil_build_zext(ctx, below, u64, "borrow");
            high = anvil_build_sub(ctx, anvil_build_sub(ctx, c == 3 ? x : five, borrow, "partial"), y, "high");
            break;
        }
        default: {
            low = anvil_build_add(ctx, a, b, "low");
            anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, b, "carried"), u64, "carry");
            high = anvil_build_add(ctx, x, carry, "partial");
            if (c == 6)
                high = anvil_build_add(ctx, high, anvil_const_u64(ctx, (uint64_t)-1), "high");
            break;
        }
        }
        if (low)
            anvil_build_store(ctx, low, anvil_func_get_param(func, 4));
        anvil_build_ret(ctx, high);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].forms[0]) &&
                     strstr(assembly, cases[c].forms[1]) && !strstr(assembly, cases[c].absent);
        CHECK(valid, cases[c].what);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* z/Architecture x - (*p u< b) - y and x + (*p u< b) + y: the load stays
 * a load, so the step reads the borrow (carry) of its own subtract
 * (compare) instead of a compare from storage. */
static void test_systemz_carry_step_keeps_its_load(void)
{
    for (int subtract = 0; subtract < 2; subtract++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "LOADSTEP");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u64), u64, u64, u64};
        anvil_func_t *func = anvil_func_create(module, "LOADSTEP", anvil_type_func(ctx, u64, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_build_load(ctx, u64, anvil_func_get_param(func, 0), "a");
        anvil_value_t *b = anvil_func_get_param(func, 1), *x = anvil_func_get_param(func, 2), *y = anvil_func_get_param(func, 3);
        anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, a, b, "below"), u64, "carry");
        anvil_value_t *high = subtract ? anvil_build_sub(ctx, anvil_build_sub(ctx, x, carry, "partial"), y, "high")
                                       : anvil_build_add(ctx, anvil_build_add(ctx, x, carry, "partial"), y, "high");
        anvil_build_ret(ctx, high);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, subtract ? " SLBGR " : " ALCGR ") &&
                     !strstr(assembly, " CLG ");
        CHECK(valid, subtract ? "z/Architecture: x - (*p u< b) - y keeps the load for SLBGR" : "z/Architecture: x + (*p u< b) + y keeps the load for ALCGR");
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* z/Architecture: a word zero-extended for a 64-bit add (either operand)
 * or subtract (the right one) is ALGFR or SLGFR of its 32-bit register,
 * no LLGFR of its own.  With the word stored after the add the other
 * operand is stored too, so it is in a register rather than read in place. */
static void test_systemz_widened_operands(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "WIDEN");
        anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {u64, u32, anvil_type_ptr(ctx, u32), anvil_type_ptr(ctx, u64)};
        anvil_func_t *func = anvil_func_create(module, "WIDEN", anvil_type_func(ctx, u64, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *wide = anvil_build_zext(ctx, anvil_func_get_param(func, 1), u64, "wide");
        anvil_value_t *result = shape == 0 ? anvil_build_add(ctx, a, wide, "sum") : shape == 1 ? anvil_build_add(ctx, wide, a, "sum")
                                                                                             : anvil_build_sub(ctx, a, wide, "difference");
        /* The word stays live past the add, so the sum has a register of its own. */
        if (shape == 1)
            anvil_build_store(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 2));
        if (shape == 1)
            anvil_build_store(ctx, a, anvil_func_get_param(func, 3));
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        const char *form = shape == 2 ? " SLGFR " : " ALGFR ";
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, form) && !strstr(assembly, " LLGFR ");
        char message[128];
        snprintf(message, sizeof(message), "z/Architecture: a widened word is the%s operand of%s", shape == 1 ? " left" : "", form);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* What a chain must not take: a step that is ARM64's multiply-add or
 * shifted-operand add still computes its product or shift; PowerPC's
 * a - 0 borrows nothing, which addic 0 (CA clear: a borrow) would not
 * tell. */
static void test_carry_chain_exclusions(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_arch_t arch = shape == 2 ? ANVIL_ARCH_PPC64 : ANVIL_ARCH_ARM64;
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
        anvil_ctx_set_opt_level(ctx, shape == 2 ? ANVIL_OPT_NONE : ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "EXCLUDE");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {u64, u64, u64, u64, anvil_type_ptr(ctx, u64)};
        anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, params, 5, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *p = anvil_func_get_param(func, 2), *q = anvil_func_get_param(func, 3);
        anvil_value_t *high, *low;
        if (shape < 2) {
            anvil_value_t *x = shape == 0 ? anvil_build_mul(ctx, p, q, "product") : anvil_build_shl(ctx, p, anvil_const_u64(ctx, 3), "scaled");
            low = anvil_build_add(ctx, a, b, "low");
            high = anvil_build_add(ctx, x, anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, low, b, "carried"), u64, "carry"), "high");
        } else {
            anvil_value_t *zero = anvil_const_u64(ctx, 0);
            anvil_value_t *below = anvil_build_cmp_ult(ctx, a, zero, "below");
            low = anvil_build_sub(ctx, a, zero, "low");
            anvil_value_t *borrow = anvil_build_zext(ctx, below, u64, "borrow");
            high = anvil_build_sub(ctx, anvil_build_sub(ctx, p, borrow, "partial"), q, "high");
        }
        anvil_build_store(ctx, low, anvil_func_get_param(func, 4));
        anvil_build_ret(ctx, high);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        if (shape == 0)
            valid = valid && (strstr(assembly, "\tmul x") || strstr(assembly, "\tmadd x"));
        else if (shape == 1)
            valid = valid && strstr(assembly, "lsl");
        else
            valid = valid && !strstr(assembly, ", 0\n\tsubfe") && !strstr(assembly, "\taddic %r3, %r3, 0\n");
        static const char *const what[] = {"ARM64: a step that is a multiply-add computes the product",
                                           "ARM64: a step reading a shifted operand computes the shift", "PPC64: a - 0 starts no chain (addic 0)"};
        CHECK(valid, what[shape]);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* i386 and PPC32 64-bit adds, subtracts and negations under allocation
 * failures: codegen fails cleanly (an error, no output) or succeeds with
 * the chain. */
static void test_wide_carry_allocation_failures(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86, ANVIL_ARCH_PPC32};
    for (size_t c = 0; c < sizeof(arches) / sizeof(arches[0]); c++) {
        bool succeeded = false, clean = true;
        for (size_t successes = 0; successes < 4096 && !succeeded && clean; successes++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[c], NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "PAIRS");
            anvil_type_t *u64 = anvil_type_u64(ctx);
            anvil_type_t *params[] = {u64, u64};
            anvil_func_t *func = anvil_func_create(module, "PAIRS", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
            anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_add(ctx, a, b, "sum"), anvil_build_sub(ctx, a, b, "difference"), "mixed");
            anvil_build_ret(ctx, anvil_build_xor(ctx, mixed, anvil_build_neg(ctx, b, "negation"), "result"));
            anvil_test_fail_alloc_after(ctx, successes);
            char *assembly = NULL;
            size_t length = 0;
            anvil_error_t error = anvil_module_codegen(module, &assembly, &length);
            anvil_test_disable_alloc_fail(ctx);
            if (error == ANVIL_OK)
                succeeded = assembly && (strstr(assembly, "\tadcl ") || strstr(assembly, "\tadde "));
            else
                clean = assembly == NULL;
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
        char message[128];
        snprintf(message, sizeof(message), "arch %d: 64-bit pairs fail cleanly under allocation failures, then chain", (int)arches[c]);
        CHECK(succeeded && clean, message);
    }
}

/* m = p * q, s = a + b, then m + (s u< b) on POWER9: the product the step
 * adds may be one multiply-add at the step; the chain then does not take
 * the step, which must still read the product (computed, by mulld or
 * maddld). */
static void test_ppc_carry_step_of_product(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_PPC64_POWER9);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "carry_product");
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = {u64, u64, u64, u64, anvil_type_ptr(ctx, u64)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
    anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(func, 2), anvil_func_get_param(func, 3), "product");
    anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum");
    anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, sum, b, "carried"), u64, "carry");
    anvil_value_t *high = anvil_build_add(ctx, product, carry, "high");
    anvil_build_store(ctx, sum, anvil_func_get_param(func, 4));
    anvil_build_ret(ctx, high);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (strstr(assembly, "\tmulld ") || strstr(assembly, "\tmaddld "));
    CHECK(valid, "POWER9: a carry step that adds a product computes the product");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* ARM64: an extended 8-, 16- or 32-bit value an add or subtract reads is
 * its extended register operand (`add x, x, w, sxtw`), no extension of its
 * own. */
static void test_arm64_extended_operands(void)
{
    static const struct {
        int bits;
        bool sign, subtract;
        const char *form;
    } cases[] = {
        {32, true, false, ", sxtw\n"}, {32, false, false, ", uxtw\n"}, {16, true, true, ", sxth\n"}, {8, false, false, ", uxtb\n"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "extend");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_type_t *narrow = cases[c].bits == 32 ? (cases[c].sign ? anvil_type_i32(ctx) : anvil_type_u32(ctx))
                               : cases[c].bits == 16 ? (cases[c].sign ? anvil_type_i16(ctx) : anvil_type_u16(ctx))
                                                    : (cases[c].sign ? anvil_type_i8(ctx) : anvil_type_u8(ctx));
        anvil_type_t *params[] = {i64, narrow};
        anvil_func_t *func = anvil_func_create(module, "widen", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *b = anvil_func_get_param(func, 1);
        anvil_value_t *wide = cases[c].sign ? anvil_build_sext(ctx, b, i64, "wide") : anvil_build_zext(ctx, b, i64, "wide");
        anvil_value_t *a = anvil_func_get_param(func, 0);
        anvil_build_ret(ctx, cases[c].subtract ? anvil_build_sub(ctx, a, wide, "difference") : anvil_build_add(ctx, a, wide, "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].form) &&
                     strstr(assembly, cases[c].subtract ? "\tsub x0, x0, w1" : "\tadd x0, x0, w1") && !strstr(assembly, "\tsxt") &&
                     !strstr(assembly, "\tuxt") && !strstr(assembly, "\tand ");
        char message[128];
        snprintf(message, sizeof(message), "ARM64: an extended operand is the add's (%s)", cases[c].form + 2);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ARM64: a word a 32-bit add wrote, zero-extended in its own register
 * (the extension prints nothing), is read by the 64-bit add as a plain
 * register, not as an extended operand (`uxtw`, a cycle slower on some
 * cores); its sign extension, an instruction, is still the add's `sxtw`. */
static void test_arm64_extension_in_place(void)
{
    for (int sign = 0; sign < 2; sign++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "extend");
        anvil_type_t *i64 = anvil_type_i64(ctx), *word = sign ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = {i64, word, word};
        anvil_func_t *func = anvil_func_create(module, "widen", anvil_type_func(ctx, i64, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *sum = anvil_build_add(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), "sum");
        anvil_value_t *wide = sign ? anvil_build_sext(ctx, sum, i64, "wide") : anvil_build_zext(ctx, sum, i64, "wide");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 0), wide, "total"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                     (sign ? strstr(assembly, ", sxtw\n") != NULL : !strstr(assembly, "uxtw") && strstr(assembly, "\tadd x0, x0, x"));
        CHECK(valid, sign ? "ARM64: a sign-extended word is the add's sxtw operand" : "ARM64: a word zero-extended in place is a plain add operand");
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ARM64: x + (a u< b) where x is a widened word or a shifted value, the
 * compare before or after x: the add is either the extended (shifted)
 * operand form or the conditional increment, never both, so x is read. */
static void test_arm64_condition_add_of_folded_operand(void)
{
    for (int form = 0; form < 3; form++) {
        for (int compare_first = 0; compare_first < 2; compare_first++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "cinc");
            anvil_type_t *u64 = anvil_type_u64(ctx);
            anvil_type_t *params[] = {u64, u64, u64};
            anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *x = anvil_func_get_param(func, 2);
            anvil_value_t *below = compare_first ? anvil_build_cmp_ult(ctx, a, b, "below") : NULL;
            anvil_value_t *operand;
            if (form == 0)
                operand = anvil_build_zext(ctx, anvil_build_trunc(ctx, x, anvil_type_u32(ctx), "word"), u64, "wide");
            else if (form == 1)
                operand = anvil_build_sext(ctx, anvil_build_trunc(ctx, x, anvil_type_i32(ctx), "word"), u64, "wide");
            else
                operand = anvil_build_shl(ctx, x, anvil_const_u64(ctx, 3), "scaled");
            if (!below)
                below = anvil_build_cmp_ult(ctx, a, b, "below");
            anvil_build_ret(ctx, anvil_build_add(ctx, operand, anvil_build_zext(ctx, below, u64, "carry"), "sum"));
            char *assembly = NULL;
            size_t length = 0;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                         (strstr(assembly, ", x2") || strstr(assembly, ", w2"));
            char message[128];
            snprintf(message, sizeof(message), "ARM64: %s + (a u< b), compare %s: the operand is read",
                     form == 0 ? "zext" : form == 1 ? "sext" : "shl", compare_first ? "first" : "last");
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* ARM64: x < 0 and x >= 0 feeding a branch test the sign bit (tbnz, tbz
 * #31 or #63), no compare. */
static void test_arm64_sign_branch(void)
{
    for (int wide = 0; wide < 2; wide++) {
        for (int at_least = 0; at_least < 2; at_least++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
            anvil_module_t *module = anvil_module_create(ctx, "sign");
            anvil_type_t *type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
            anvil_func_t *callee = anvil_func_declare(module, "g", anvil_type_func(ctx, void_type, NULL, 0, false));
            anvil_type_t *params[] = {type};
            anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, void_type, params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_block_t *call = anvil_block_create(func, "call"), *done = anvil_block_create(func, "done");
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *x = anvil_func_get_param(func, 0), *zero = wide ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0);
            anvil_value_t *test = at_least ? anvil_build_cmp_ge(ctx, x, zero, "positive") : anvil_build_cmp_lt(ctx, x, zero, "negative");
            anvil_build_br_cond(ctx, test, call, done);
            anvil_set_insert_point(ctx, call);
            anvil_build_call_checked(ctx, anvil_func_get_value(callee), NULL, 0, "", NULL);
            anvil_build_br(ctx, done);
            anvil_set_insert_point(ctx, done);
            anvil_build_ret_void(ctx);
            char *assembly = NULL;
            size_t length = 0;
            const char *bit = wide ? ", #63, " : ", #31, ";
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, bit) &&
                         (strstr(assembly, "\ttbz ") || strstr(assembly, "\ttbnz ")) && !strstr(assembly, "\tcmp ");
            char message[128];
            snprintf(message, sizeof(message), "ARM64: %d-bit x %s 0 branches on the sign bit", wide ? 64 : 32, at_least ? ">=" : "<");
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* ARM64: a signed word load is ldrsw x, already the 64-bit value: its
 * sign extension, when the load has other readers too, is no sxtw. */
static void test_arm64_word_load_extended(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "ldrsw");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i32)};
    anvil_func_t *func = anvil_func_create(module, "widen", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *value = anvil_build_load(ctx, i32, anvil_func_get_param(func, 0), "value");
    anvil_build_store(ctx, anvil_build_add(ctx, value, value, "twice"), anvil_func_get_param(func, 1));
    anvil_build_ret(ctx, anvil_build_sext(ctx, value, i64, "wide"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "ldrsw x") && !strstr(assembly, "sxtw");
    CHECK(valid, "ARM64: a signed word load needs no sxtw");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* PowerPC64 doubleword constants: a high word of zero needs no shift (li 0,
 * oris, ori; li and clrldi for a word from 0xffff8000 up), a small one
 * starts with li. */
static void test_ppc_doubleword_constants(void)
{
    static const struct {
        uint64_t value;
        const char *expected;
        bool shifted;
    } cases[] = {
        {UINT64_C(0xCCCCCCCD), "li %r3, 0\n\toris %r3, %r3, 52428\n\tori %r3, %r3, 52429", false},
        {UINT64_C(0x123456789), "li %r3, 1\n\tsldi %r3, %r3, 32\n\toris %r3, %r3, 9029", true},
        {UINT64_C(0xFFFFFFFE), "li %r3, -2\n\tclrldi %r3, %r3, 32\n", false},
        {UINT64_C(0xFFFF8000), "li %r3, -32768\n\tclrldi %r3, %r3, 32\n", false},
        {UINT64_C(0xFFFF7FFF), "li %r3, 0\n\toris %r3, %r3, 65535\n\tori %r3, %r3, 32767", false},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "constant");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_func_t *func = anvil_func_create(module, "constant", anvil_type_func(ctx, u64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_ret(ctx, anvil_const_u64(ctx, cases[c].value));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, cases[c].expected) &&
                     (cases[c].shifted || !strstr(assembly, "sldi"));
        char message[128];
        snprintf(message, sizeof(message), "PowerPC64 constant %llx", (unsigned long long)cases[c].value);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* x + c, x - c and x == c with a constant the add-immediate instruction
 * takes in its wider form: ARM64's 12-bit field shifted left 12, PowerPC's
 * addis (a multiple of 2^16), SystemZ's AFI/AGFI on Linux s390x and the
 * logical ALFI/SLFI under the MVS linkage, which promises no masked
 * fixed-point overflow (extended immediates, z9 on: none on a z900, which
 * builds the constant), x86's 32 bits. */
static void test_add_immediate_forms(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        unsigned bits;
        int64_t addend;
        const char *add;
        const char *sub;
        const char *absent;
        anvil_abi_t abi;
    } cases[] = {
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, 64, 0x5000, "\tadd x0, x0, #5, lsl #12\n", "\tsub x0, x0, #5, lsl #12\n", "mov x", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, 32, 0xfff000, "\tadd w0, w0, #4095, lsl #12\n", "\tsub w0, w0, #4095, lsl #12\n", "mov w", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_GENERIC, 64, 0x30000, "\taddis %r3, %r3, 3\n", "\taddis %r3, %r3, -3\n", "lis", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, 64, 0x70000000, "\taddis %r3, %r3, 28672\n", "\taddis %r3, %r3, -28672\n", "lis", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, 32, -0x7fff0000, "\taddis %r3, %r3, -32767\n", "\taddis %r3, %r3, 32767\n", "lis", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, 64, 100000, "\tagfi\t%r2,100000\n", "\tagfi\t%r2,-100000\n", ".quad", ANVIL_ABI_SYSV},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 32, -100000, "\tafi\t%r2,-100000\n", "\tafi\t%r2,100000\n", ".long", ANVIL_ABI_SYSV},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z196, 64, 100000, "ALGFI ", "SLGFI ", "AGFI", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z9, 32, -100000, "SLFI  ", "ALFI  ", " AFI ", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 64, 100000, NULL, NULL, "AGFI", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, 64, 100000, "\tleaq 100000(%", "\tleaq -100000(%", "movabs", ANVIL_ABI_DEFAULT},
        {ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, 32, 100000, "\taddl $100000, %", "\tsubl $100000, %", "movl $100000", ANVIL_ABI_DEFAULT},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
        for (int subtract = 0; subtract < 2; subtract++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
            if (cases[c].cpu != ANVIL_CPU_GENERIC)
                CHECK(anvil_ctx_set_cpu(ctx, cases[c].cpu) == ANVIL_OK, "the CPU model should be selectable");
            if (cases[c].abi != ANVIL_ABI_DEFAULT)
                CHECK(anvil_ctx_set_abi(ctx, cases[c].abi) == ANVIL_OK, "the ABI should be selectable");
            anvil_module_t *module = anvil_module_create(ctx, "addend");
            anvil_type_t *type = cases[c].bits == 64 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
            anvil_func_t *func = anvil_func_create(module, "addend", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *x = anvil_func_get_param(func, 0);
            anvil_value_t *constant = cases[c].bits == 64 ? anvil_const_i64(ctx, cases[c].addend) : anvil_const_i32(ctx, (int32_t)cases[c].addend);
            anvil_build_ret(ctx, subtract ? anvil_build_sub(ctx, x, constant, "sum") : anvil_build_add(ctx, x, constant, "sum"));
            char *assembly = NULL;
            size_t length = 0;
            const char *expected = subtract ? cases[c].sub : cases[c].add;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!expected || strstr(assembly, expected)) &&
                         !strstr(assembly, cases[c].absent);
            char message[160];
            snprintf(message, sizeof(message), "arch %d cpu %d: %s of %lld takes the add-immediate form", (int)cases[c].arch, (int)cases[c].cpu,
                     subtract ? "a subtract" : "an add", (long long)cases[c].addend);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }

    /* ARM64 compares take the shifted field as well. */
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "compare");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_func_t *func = anvil_func_create(module, "compare", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *equal = anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_const_i64(ctx, 0x7000), "equal");
    anvil_build_ret(ctx, anvil_build_zext(ctx, equal, i64, "wide"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "\tcmp x0, #7, lsl #12\n");
    CHECK(valid, "ARM64: a compare with 0x7000 takes the shifted field");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);

    /* ... and cmn its negation. */
    ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    module = anvil_module_create(ctx, "compare");
    i64 = anvil_type_i64(ctx);
    func = anvil_func_create(module, "compare", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    equal = anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_const_i64(ctx, -0x7000), "equal");
    anvil_build_ret(ctx, anvil_build_zext(ctx, equal, i64, "wide"));
    assembly = NULL;
    valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "\tcmn x0, #7, lsl #12\n");
    CHECK(valid, "ARM64: a compare with -0x7000 takes cmn's shifted field");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);

    /* SystemZ: AFI's condition code tells a zero result but for an add of
     * -2^31 to a word, which overflows to zero from -2^31 with condition
     * code 3; the logical SLFI of the MVS linkage gives a zero result code
     * 2.  The compare with zero stays under both. */
    static const struct {
        anvil_abi_t abi;
        const char *add, *compares[3];
    } minimum[] = {
        {ANVIL_ABI_SYSV, "\tafi\t%r", {"\tltr\t%r", "\tchi\t%r", "\tcij"}},
        {ANVIL_ABI_DEFAULT, " SLFI  R", {" LTR   R", " CHI   R", " CIJ"}},
    };
    for (size_t m = 0; m < sizeof(minimum) / sizeof(minimum[0]); m++) {
        ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        CHECK(anvil_ctx_set_cpu(ctx, ANVIL_CPU_ZARCH_Z9) == ANVIL_OK, "the CPU model should be selectable");
        CHECK(anvil_ctx_set_abi(ctx, minimum[m].abi) == ANVIL_OK, "the ABI should be selectable");
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        module = anvil_module_create(ctx, "MINADD");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        func = anvil_func_create(module, "MINADD", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *sum = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, INT32_MIN), "sum");
        anvil_block_t *was_zero = anvil_block_create(func, "was_zero"), *other = anvil_block_create(func, "other");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, sum, anvil_const_i32(ctx, 0), "zero"), was_zero, other);
        anvil_set_insert_point(ctx, was_zero);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 5));
        anvil_set_insert_point(ctx, other);
        anvil_build_ret(ctx, sum);
        assembly = NULL;
        valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *added = valid ? strstr(assembly, minimum[m].add) : NULL;
        valid = added && (strstr(added, minimum[m].compares[0]) || strstr(added, minimum[m].compares[1]) || strstr(added, minimum[m].compares[2]));
        CHECK(valid, "z9: an add of -2^31 to a word keeps its compare with zero");
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A boolean's sign extension is -1 or 0: its zero extension negated
 * (booleans live as bytes holding 0 or 1, which a byte sign extension
 * would leave 1), to 32 bits and, on i386, to a 64-bit pair. */
static void test_boolean_sign_extension(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t a = 0; a < 2; a++)
        for (int wide = 0; wide < 2; wide++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "boolean");
            anvil_type_t *i32 = anvil_type_i32(ctx), *result = wide ? anvil_type_i64(ctx) : i32;
            anvil_type_t *params[] = {i32, i32};
            anvil_func_t *func = anvil_func_create(module, "mask", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *below = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "below");
            anvil_build_ret(ctx, anvil_build_sext(ctx, below, result, "mask"));
            char *assembly = NULL;
            size_t length = 0;
            /* A pair negates as 0 - pair (sub and borrow), no neg. */
            bool pair = wide && arches[a] == ANVIL_ARCH_X86;
            bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (pair || strstr(assembly, "\tneg")) &&
                         !strstr(assembly, "movsb");
            char message[128];
            snprintf(message, sizeof(message), "arch %d: a boolean sign-extends to %d bits as a negation", (int)arches[a], wide ? 64 : 32);
            CHECK(valid, message);
            if (!valid && assembly)
                fprintf(stderr, "%s\n", assembly);
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* Without a conditional select (PowerPC without isel, SystemZ before
 * load on condition): one conditional branch around one copy, no
 * unconditional branch. */
static void test_branch_selects(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *jump;
    } cases[] = {{ANVIL_ARCH_PPC32, "\tb .L"}, {ANVIL_ARCH_S390, "         B     "}};
    for (size_t c = 0; c < 2; c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "select");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32, i32, i32};
        anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *flag = anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "flag");
        anvil_build_ret(ctx, anvil_build_select(ctx, flag, anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), "chosen"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && !strstr(assembly, cases[c].jump);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: a select is one branch around one copy", (int)cases[c].arch);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* PowerPC64: a signed word whose sign nothing observes (an add, then a
 * compare at its width) loads with lwz, which has an update form, not lwa;
 * extended to 64 bits it keeps lwa. */
static void test_ppc_unobserved_sign(void)
{
    for (int widened = 0; widened < 2; widened++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "sign");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
        anvil_func_t *func = anvil_func_create(module, "below", anvil_type_func(ctx, widened ? i64 : i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *next = anvil_build_add(ctx, anvil_build_load(ctx, i32, anvil_func_get_param(func, 0), "value"), anvil_const_i32(ctx, 1), "next");
        if (widened)
            anvil_build_ret(ctx, anvil_build_sext(ctx, next, i64, "wide"));
        else
            anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, next, anvil_func_get_param(func, 1), "below"), i32, "flag"));
        char *assembly = NULL;
        size_t length = 0;
        bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        bool valid = built && (widened ? strstr(assembly, "\tlwa ") != NULL : strstr(assembly, "\tlwz ") && !strstr(assembly, "\tlwa "));
        CHECK(valid, widened ? "PowerPC64: a word extended to 64 bits loads with lwa" : "PowerPC64: a word whose sign nothing observes loads with lwz");
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* SystemZ reads a load its only operation takes as a storage operand:
 * x + p[k] is AL (ALY past 4095 bytes with long displacements, else AL
 * with the displacement in an index register), x ^ q[k] on 64 bits XG, a
 * double product MDB (BFP) or MD (HFP). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    int index;
    bool wide;
    bool fp;
    const char *expected;
} storage_operand_case_t;

static const storage_operand_case_t storage_operand_cases[] = {
    {ANVIL_ARCH_ZARCH, 0, 2, false, false, "AL    R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z990, 2000, false, false, "ALY   R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 2000, false, false, "AL    R3,0(R"},
    {ANVIL_ARCH_ZARCH, 0, 3, true, false, "XG    R"},
    {ANVIL_ARCH_ZARCH, 0, 2, false, true, "MDB   F"},
    {ANVIL_ARCH_S390, 0, 2, false, true, "MD    F"},
    {ANVIL_ARCH_S370, 0, 2, false, false, "AL    R"},
};

static void test_systemz_storage_operands(void)
{
    for (size_t t = 0; t < sizeof(storage_operand_cases) / sizeof(storage_operand_cases[0]); t++) {
        const storage_operand_case_t *test = &storage_operand_cases[t];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (test->cpu)
            anvil_ctx_set_cpu(ctx, test->cpu);
        anvil_module_t *module = anvil_module_create(ctx, "storage");
        anvil_type_t *type = test->fp ? anvil_type_f64(ctx) : test->wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, type), type};
        anvil_func_t *func = anvil_func_create(module, "operand", anvil_type_func(ctx, type, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *index[] = {anvil_const_i32(ctx, test->index)};
        anvil_value_t *loaded = anvil_build_load(ctx, type, anvil_build_gep(ctx, type, anvil_func_get_param(func, 0), index, 1, "at"), "loaded");
        anvil_value_t *x = anvil_func_get_param(func, 1);
        anvil_value_t *result = test->fp ? anvil_build_fmul(ctx, x, loaded, "r") : test->wide ? anvil_build_xor(ctx, x, loaded, "r") : anvil_build_add(ctx, x, loaded, "r");
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, test->expected);
        char message[128];
        snprintf(message, sizeof(message), "arch %d cpu %d: storage operand %s", (int)test->arch, (int)test->cpu, test->expected);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* SystemZ compares a loaded word or doubleword from storage (C, CL, CG,
 * CLG): the other operand in its register is the first operand, so a load
 * on the left swaps the condition (p[k] < x branches on x high; JH, or
 * BH where relative branches are missing).  x is stored after the compare
 * too, so it is in a register rather than read in place. */
typedef struct {
    anvil_arch_t arch;
    bool wide;
    bool is_unsigned;
    bool load_is_lhs;
    const char *compare;
    const char *branch;
} storage_compare_case_t;

static const storage_compare_case_t storage_compare_cases[] = {
    {ANVIL_ARCH_ZARCH, false, false, true, "C     R", "H    BELOW"},
    {ANVIL_ARCH_ZARCH, false, true, false, "CL    R", "L    BELOW"},
    {ANVIL_ARCH_ZARCH, true, false, false, "CG    R", "L    BELOW"},
    {ANVIL_ARCH_ZARCH, true, true, true, "CLG   R", "H    BELOW"},
    /* Assembler XF numbers the local labels (#...). */
    {ANVIL_ARCH_S370, false, true, true, "CL    R", "H    #"},
};

/* SystemZ reads an incoming argument with a single reader in place: the
 * argument's register receives its address from the parameter list (L or
 * LG of the entry from R1, the end-of-list bit cleared) and the reader
 * takes the storage through it (`0(,Rn)`, a storage-immediate compare
 * `0(Rn)`), with no load of the value.  f(a, b) = a OP b; an FP argument
 * keeps its load (its register cannot hold the address). */
typedef enum { ARGUMENT_ADD, ARGUMENT_SUB, ARGUMENT_LESS, ARGUMENT_MUL64, ARGUMENT_EQ7, ARGUMENT_BYTE7, ARGUMENT_HALF7, ARGUMENT_WIDE7, ARGUMENT_FADD } argument_shape_t;

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    argument_shape_t shape;
    const char *reader; /* the reader's line start; NULL: no argument read in place */
} argument_case_t;

/* The argument a shape reads in place: the second, but the first for the
 * compare, whose first operand is read from storage with the condition
 * swapped. */
static int argument_read_in_place(argument_shape_t shape)
{
    return shape == ARGUMENT_LESS ? 0 : 1;
}

static const argument_case_t argument_cases[] = {
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_ADD, "         AL    R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_SUB, "         SL    R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_LESS, "         C     R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_MUL64, "         MSG   R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_EQ7, "         CHSI  0(R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_BYTE7, "         CLI   0(R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_HALF7, "         CHHSI 0(R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_WIDE7, "         CGHSI 0(R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ARGUMENT_FADD, NULL},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, ARGUMENT_ADD, "         AL    R"},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, ARGUMENT_LESS, "         C     R"},
    {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, ARGUMENT_BYTE7, "         CLI   0(R"},
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, ARGUMENT_SUB, "         SL    R"},
    {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, ARGUMENT_BYTE7, "         CLI   0(R"},
};

/* Whether the base register named at `base_at` (in the reader's line, which
 * starts at `reader`) received the address in the parameter-list entry at
 * `displacement` (`L` or `LG` of it from R1, then its end-of-list bit
 * cleared) with nothing else naming it as a first operand between. */
static bool argument_address_loaded(const char *assembly, const char *reader, const char *base_at, int displacement)
{
    char reg[8] = {0}, first[16], entry[24];
    if (sscanf(base_at, "%7[R0-9]", reg) != 1)
        return false;
    snprintf(first, sizeof(first), " %s,", reg);
    snprintf(entry, sizeof(entry), ",%d(,R1)", displacement);
    bool loaded = false;
    for (const char *line = assembly; line && line < reader; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        const char *operand = strstr(line, first);
        if (line[0] != ' ' || !operand || (end && operand > end))
            continue;
        const char *list = strstr(line, entry);
        bool from_list = (strncmp(line, "         L     ", 15) == 0 || strncmp(line, "         LG    ", 15) == 0) && list && (!end || list < end);
        bool clears = strncmp(line, "         N     ", 15) == 0 || strncmp(line, "         NIHH  ", 15) == 0;
        loaded = from_list || (loaded && clears);
    }
    return loaded;
}

static void test_systemz_arguments_in_place(void)
{
    for (size_t t = 0; t < sizeof(argument_cases) / sizeof(argument_cases[0]); t++) {
        const argument_case_t *test = &argument_cases[t];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        if (test->cpu != ANVIL_CPU_GENERIC)
            anvil_ctx_set_cpu(ctx, test->cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "ARGS");
        argument_shape_t shape = test->shape;
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *type = shape == ARGUMENT_BYTE7 ? anvil_type_i8(ctx) : shape == ARGUMENT_HALF7 ? anvil_type_i16(ctx)
                           : shape == ARGUMENT_MUL64 || shape == ARGUMENT_WIDE7 ? anvil_type_i64(ctx) : shape == ARGUMENT_FADD ? anvil_type_f64(ctx) : i32;
        bool flag = shape == ARGUMENT_LESS || shape == ARGUMENT_EQ7 || shape == ARGUMENT_BYTE7 || shape == ARGUMENT_HALF7 || shape == ARGUMENT_WIDE7;
        anvil_type_t *params[] = {type, type};
        anvil_func_t *func = anvil_func_create(module, "ARGS", anvil_type_func(ctx, flag ? i32 : type, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *result;
        switch (shape) {
        case ARGUMENT_ADD:
            result = anvil_build_add(ctx, a, b, "r");
            break;
        case ARGUMENT_SUB:
            result = anvil_build_sub(ctx, a, b, "r");
            break;
        case ARGUMENT_LESS:
            result = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, a, b, "c"), i32, "r");
            break;
        case ARGUMENT_MUL64:
            result = anvil_build_mul(ctx, a, b, "r");
            break;
        case ARGUMENT_EQ7:
            result = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, b, anvil_const_i32(ctx, 7), "c"), i32, "r");
            break;
        case ARGUMENT_BYTE7:
            result = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, b, anvil_const_i8(ctx, 7), "c"), i32, "r");
            break;
        case ARGUMENT_HALF7:
            result = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, b, anvil_const_i16(ctx, 7), "c"), i32, "r");
            break;
        case ARGUMENT_WIDE7:
            result = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, b, anvil_const_i64(ctx, 7), "c"), i32, "r");
            break;
        default:
            result = anvil_build_fadd(ctx, a, b, "r");
            break;
        }
        anvil_build_ret(ctx, result);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        if (valid && test->reader) {
            const char *line = strstr(assembly, test->reader);
            const char *base = line ? strstr(line, "0(") : NULL;
            const char *end = line ? strchr(line, '\n') : NULL;
            if (base && end && base < end)
                base += base[2] == ',' ? 3 : 2;
            int displacement = argument_read_in_place(shape) * (test->arch == ANVIL_ARCH_ZARCH ? 8 : 4);
            valid = base && end && base < end && argument_address_loaded(assembly, line, base, displacement);
        } else if (valid) {
            /* Both arguments' values are loaded through R14. */
            valid = count_occurrences(assembly, ",0(,R14)\n") == 2;
        }
        char message[128];
        snprintf(message, sizeof(message), "SystemZ arch %d cpu %d shape %d: the argument %s", (int)test->arch, (int)test->cpu, (int)shape,
                 test->reader ? "read in place" : "loaded");
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* f(a, p) = (zext(a) == 7) + zext(*p) on z10 with a an i8 argument: a load
 * extending into its extension's register (LLGC) between the argument and
 * the extension its storage-immediate compare reads through leaves that
 * extension skipped, so the compare's base keeps the argument's address
 * (the argument's entry, the first). */
static void test_systemz_argument_extension_kept(void)
{
    for (int level = ANVIL_OPT_NONE; level <= ANVIL_OPT_BASIC; level++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_ctx_set_cpu(ctx, ANVIL_CPU_ZARCH_Z10);
        anvil_ctx_set_opt_level(ctx, (anvil_opt_level_t)level);
        anvil_module_t *module = anvil_module_create(ctx, "ARGS");
        anvil_type_t *i8 = anvil_type_i8(ctx), *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {i8, anvil_type_ptr(ctx, i8)};
        anvil_func_t *func = anvil_func_create(module, "ARGS", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *loaded = anvil_build_zext(ctx, anvil_build_load(ctx, i8, anvil_func_get_param(func, 1), "byte"), u64, "wide");
        anvil_value_t *widened = anvil_build_zext(ctx, anvil_func_get_param(func, 0), anvil_type_u32(ctx), "a32");
        anvil_value_t *seven = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, widened, anvil_const_u32(ctx, 7), "seven"), u64, "flag");
        anvil_build_ret(ctx, anvil_build_add(ctx, seven, loaded, "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *compares[] = {"         CLI   0(R", "         CLFHSI 0(R", "         CHSI  0(R"};
        bool folded = false;
        for (size_t c = 0; valid && c < sizeof(compares) / sizeof(compares[0]); c++) {
            const char *line = strstr(assembly, compares[c]);
            if (line)
                valid = argument_address_loaded(assembly, line, strstr(line, "0(R") + 2, 0);
            folded |= line != NULL;
        }
        valid = valid && folded;
        char message[96];
        snprintf(message, sizeof(message), "SystemZ level %d: an argument's storage compare keeps its base", level);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* z/Architecture: zext(a + b) + *q, the word sum widened for a 64-bit add
 * that a load could also take as its storage operand: one fold prints the
 * add (ALGFR of the word, or the load's ALG with the word zero-extended
 * first), never both, which would add a word never extended. */
static void test_systemz_widening_or_load(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "WIDE");
    anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = {u32, u32, anvil_type_ptr(ctx, u64)};
    anvil_func_t *func = anvil_func_create(module, "WIDE", anvil_type_func(ctx, u64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *sum = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "sum");
    anvil_value_t *wide = anvil_build_zext(ctx, sum, u64, "wide");
    anvil_value_t *loaded = anvil_build_load(ctx, u64, anvil_func_get_param(func, 2), "loaded");
    anvil_build_ret(ctx, anvil_build_add(ctx, wide, loaded, "total"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                 (count_occurrences(assembly, "         ALGFR ") + count_occurrences(assembly, "         LLGFR ") + count_occurrences(assembly, "         LLGF  ")) >= 1;
    CHECK(valid, "z/Architecture: a widened word added to a load is zero-extended");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static void test_systemz_storage_compares(void)
{
    for (size_t t = 0; t < sizeof(storage_compare_cases) / sizeof(storage_compare_cases[0]); t++) {
        const storage_compare_case_t *test = &storage_compare_cases[t];
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "compare");
        anvil_type_t *type = test->wide ? (test->is_unsigned ? anvil_type_u64(ctx) : anvil_type_i64(ctx)) : (test->is_unsigned ? anvil_type_u32(ctx) : anvil_type_i32(ctx));
        anvil_type_t *params[] = {anvil_type_ptr(ctx, type), type};
        anvil_func_t *func = anvil_func_create(module, "below", anvil_type_func(ctx, anvil_type_i32(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *index[] = {anvil_const_i32(ctx, 2)};
        anvil_value_t *loaded = anvil_build_load(ctx, type, anvil_build_gep(ctx, type, anvil_func_get_param(func, 0), index, 1, "at"), "loaded");
        anvil_value_t *x = anvil_func_get_param(func, 1);
        anvil_value_t *lhs = test->load_is_lhs ? loaded : x, *rhs = test->load_is_lhs ? x : loaded;
        anvil_value_t *flag = test->is_unsigned ? anvil_build_cmp_ult(ctx, lhs, rhs, "below") : anvil_build_cmp_lt(ctx, lhs, rhs, "below");
        anvil_build_store(ctx, x, anvil_func_get_param(func, 0));
        anvil_build_ret(ctx, anvil_build_zext(ctx, flag, anvil_type_i32(ctx), "result"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, test->compare) && strstr(assembly, test->branch);
        char message[128];
        snprintf(message, sizeof(message), "arch %d: storage compare %s then %s", (int)test->arch, test->compare, test->branch);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* SystemZ compares a load with a constant in storage (the load printed
 * nothing): CLI a byte on every model (CLIY past a 12-bit displacement),
 * a halfword, word or doubleword with the general-instructions extension
 * (z10: CHHSI/CHSI/CGHSI signed, CLHHSI/CLFHSI/CLGHSI unsigned), as the
 * value read, extended or not, and its order allow; any other constant,
 * order, model or a volatile load keeps the load, and so do an indexed
 * address and a store between the load and the compare.  x86 compares an
 * extended load at the storage's width by the same rule (`cmpb`, `cmpw`,
 * `cmpl $imm, mem`, the condition in the storage's order: a zero-extended
 * byte below 100 is `setb`), indexed addresses included; not with the
 * constant on the left, nor when the extended value has another reader.
 * At the standard level strength reduction already compares most of these
 * on the narrow values (by the same rule, anvil_narrow_compare_constant),
 * so the level without optimization is the one that reaches the printers'
 * fold through the extension. */
typedef enum { STORAGE_EQ, STORAGE_LT, STORAGE_ULT, STORAGE_UGT } storage_immediate_op_t;

/* What reads the flag, and what lies between: its value returned, a branch
 * on it, the load at a variable index, a store through another pointer
 * after the load, or after its extension, the constant on the compare's
 * left, the extended value also added to the result (a second reader), a
 * zero extension whatever the storage's signedness, the load from a global
 * (which z10 reads relative-long: no storage-immediate form takes a
 * symbol), the load's bytes swapped before the compare (a byte-reversed
 * load: the storage is not the value compared). */
typedef enum {
    STORAGE_VALUE,
    STORAGE_BRANCH,
    STORAGE_INDEXED,
    STORAGE_STORE_BETWEEN,
    STORAGE_STORE_AFTER_EXTENSION,
    STORAGE_CONSTANT_LEFT,
    STORAGE_EXTENSION_READ,
    STORAGE_ZERO_EXTENDED,
    STORAGE_GLOBAL,
    STORAGE_REVERSED
} storage_immediate_shape_t;

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    bool is_signed;
    unsigned extend; /* compared as an extension to this width (by the loaded type's sign), 0: as loaded */
    bool wide_signed; /* the extension's type */
    storage_immediate_op_t op;
    int64_t constant;
    int32_t index;
    bool is_volatile;
    storage_immediate_shape_t shape;
    const char *expected;
    const char *absent;
} storage_immediate_case_t;

static const storage_immediate_case_t storage_immediate_cases[] = {
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 97, 3, false, STORAGE_VALUE, "CLI   3(R", "LLGC"},
    {ANVIL_ARCH_S370, 0, 8, false, 32, false, STORAGE_ULT, 200, 0, false, STORAGE_VALUE, "CLI   0(R", "IC "},
    {ANVIL_ARCH_S390, 0, 8, false, 0, false, STORAGE_UGT, 7, 0, false, STORAGE_VALUE, "CLI   0(R", "IC "},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, true, 32, true, STORAGE_EQ, -1, 0, false, STORAGE_VALUE, "CLI   0(R2),255", "LGB"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, true, 32, true, STORAGE_LT, 5, 0, false, STORAGE_VALUE, "CHI   R", "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, true, STORAGE_LT, 100, 0, false, STORAGE_VALUE, "CLI   0(R2),100", "LLGC"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 300, 0, false, STORAGE_VALUE, NULL, "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, true, 32, false, STORAGE_ULT, 200, 0, false, STORAGE_VALUE, NULL, "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, true, 32, true, STORAGE_LT, 200, 0, false, STORAGE_VALUE, NULL, "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, true, 32, true, STORAGE_LT, 40000, 0, false, STORAGE_VALUE, NULL, "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 9, 5000, false, STORAGE_VALUE, "CLIY  5000(R", "LLGC"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 9, -10, false, STORAGE_VALUE, "CLIY  -10(R", "LLGC"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 8, false, 32, false, STORAGE_EQ, 9, -10, false, STORAGE_VALUE, NULL, "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 9, 0, false, STORAGE_INDEXED, NULL, "CLI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, false, 32, false, STORAGE_UGT, 60000, 0, false, STORAGE_VALUE, "CLHHSI 0(R2),60000", "LLGH"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, false, 32, false, STORAGE_EQ, 32768, 0, false, STORAGE_VALUE, "CHHSI 0(R2),-32768", "LLGH"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, true, 32, true, STORAGE_LT, -3, 0, false, STORAGE_VALUE, "CHHSI 0(R2),-3", "LGH"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_LT, -3, 2, false, STORAGE_VALUE, "CHSI  8(R2),-3", "L     R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_LT, -3, 0, false, STORAGE_BRANCH, "CHSI  0(R", "CHI   R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 64, true, STORAGE_LT, -3, 0, false, STORAGE_VALUE, "CHSI  0(R2),-3", "LGF"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, false, 0, false, STORAGE_UGT, 60000, 0, false, STORAGE_VALUE, "CLFHSI 0(R2),60000", "L     R"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, false, 0, false, STORAGE_ULT, -1, 0, false, STORAGE_VALUE, NULL, "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 100000, 0, false, STORAGE_VALUE, "CFI   R", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 7, 1100, false, STORAGE_VALUE, NULL, "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 7, 0, true, STORAGE_VALUE, "L     R", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 7, 0, false, STORAGE_STORE_BETWEEN, NULL, "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 64, true, 0, false, STORAGE_EQ, 12345, 1, false, STORAGE_VALUE, "CGHSI 8(R2),12345", "LG    R2,8"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 64, false, 0, false, STORAGE_UGT, 40000, 0, false, STORAGE_VALUE, "CLGHSI 0(R2),40000", "LG    R2,0(,R2)"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, 32, true, 0, false, STORAGE_LT, -3, 0, false, STORAGE_VALUE, "CHI   R", "HSI"},
    {ANVIL_ARCH_S390, 0, 32, true, 0, false, STORAGE_LT, -3, 0, false, STORAGE_VALUE, "CHI   R", "HSI"},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_UGT, 200, 0, false, STORAGE_VALUE, "cmpb $-55, (%rdi)\n\tsetae", "movzbl ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, true, STORAGE_LT, 100, 0, false, STORAGE_VALUE, "cmpb $100, (%rdi)\n\tsetb", "movzbl ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 200, 3, false, STORAGE_VALUE, "cmpb $-56, 3(%rdi)", "movzbl ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 9, 0, false, STORAGE_INDEXED, "cmpb $9, (%rdi,%rsi,1)", "movzbl ("},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN, 16, false, 32, false, STORAGE_EQ, 60000, 0, false, STORAGE_VALUE, "cmpw $-5536, (%rdi)", "movzwl ("},
    {ANVIL_ARCH_X86_64, 0, 32, true, 64, true, STORAGE_LT, -3, 0, false, STORAGE_VALUE, "cmpl $-3, (%rdi)\n\tsetl", "movslq ("},
    {ANVIL_ARCH_X86_64, 0, 32, false, 64, false, STORAGE_ULT, 60000, 0, false, STORAGE_BRANCH, "cmpl $60000, (%rdi)\n\tjae", "movl (%rdi)"},
    {ANVIL_ARCH_X86, 0, 8, true, 32, true, STORAGE_LT, -5, 0, false, STORAGE_BRANCH, "cmpb $-5, (%e", "movsbl ("},
    {ANVIL_ARCH_X86, 0, 16, true, 32, true, STORAGE_LT, -3, 1, false, STORAGE_VALUE, "cmpw $-3, 2(%e", "movswl ("},
    {ANVIL_ARCH_X86, 0, 8, false, 32, false, STORAGE_UGT, 7, 0, false, STORAGE_VALUE, "cmpb $8, (%e", "movzbl ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 300, 0, false, STORAGE_VALUE, NULL, "cmpb"},
    {ANVIL_ARCH_X86_64, 0, 8, true, 32, false, STORAGE_ULT, 200, 0, false, STORAGE_VALUE, "movsbl (%rdi)", "cmpb"},
    {ANVIL_ARCH_X86_64, 0, 8, true, 32, true, STORAGE_LT, 200, 0, false, STORAGE_VALUE, NULL, "cmpb"},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, true, STORAGE_LT, -1, 0, false, STORAGE_VALUE, NULL, "cmpb"},
    {ANVIL_ARCH_X86_64, 0, 16, true, 32, true, STORAGE_LT, 40000, 0, false, STORAGE_VALUE, NULL, "cmpw"},
    {ANVIL_ARCH_X86_64, 0, 32, false, 64, false, STORAGE_ULT, -1, 0, false, STORAGE_VALUE, NULL, "cmpl $"},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 7, 0, true, STORAGE_VALUE, "movzbl (%rdi)", "cmpb $7, ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 7, 0, false, STORAGE_STORE_BETWEEN, "movzbl (%rdi)", "cmpb $7, ("},
    {ANVIL_ARCH_X86, 0, 8, true, 32, false, STORAGE_UGT, 7, 0, false, STORAGE_VALUE, "movsbl (%e", "cmpb"},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_UGT, 0, 0, false, STORAGE_VALUE, "cmpb $0, (%rdi)\n\tsetne", "movzbl ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_UGT, 255, 0, false, STORAGE_VALUE, NULL, "cmpl $255"},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_ULT, 200, 0, false, STORAGE_CONSTANT_LEFT, "movzbl (%rdi)", "cmpb $-56, ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, true, STORAGE_EQ, 7, 0, false, STORAGE_EXTENSION_READ, "movzbl (%rdi)", "cmpb $7, ("},
    {ANVIL_ARCH_X86_64, 0, 8, false, 32, false, STORAGE_EQ, 7, 0, false, STORAGE_STORE_AFTER_EXTENSION, "movzbl (%rdi)", "cmpb $7, ("},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, false, 32, false, STORAGE_EQ, 7, 0, false, STORAGE_STORE_AFTER_EXTENSION, NULL, "CLI"},
    {ANVIL_ARCH_X86_64, 0, 8, true, 32, true, STORAGE_LT, 5, 0, false, STORAGE_ZERO_EXTENDED, "cmpb $5, (%rdi)\n\tsetb", "setl"},
    {ANVIL_ARCH_X86, 0, 8, true, 32, true, STORAGE_LT, 5, 0, false, STORAGE_ZERO_EXTENDED, "cmpb $5, (%e", "setl"},
    {ANVIL_ARCH_X86_64, 0, 8, true, 32, true, STORAGE_LT, -1, 0, false, STORAGE_ZERO_EXTENDED, NULL, "cmpb $-1, ("},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 8, true, 32, true, STORAGE_LT, 5, 0, false, STORAGE_ZERO_EXTENDED, "CLI   0(R2),5", "LGB"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, true, 32, true, STORAGE_LT, -3, 0, false, STORAGE_GLOBAL, "LGHRL R2,CELL\n         CHI   R2,-3", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 16, false, 32, false, STORAGE_UGT, 60000, 0, false, STORAGE_GLOBAL, "LLGHRL R2,CELL\n         CLFI  R2,60000", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 7, 0, false, STORAGE_GLOBAL, "LRL   R2,CELL\n         CHI   R2,7", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 32, true, 0, false, STORAGE_EQ, 7, 0, false, STORAGE_REVERSED, "LRV   R", "HSI"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 64, false, 0, false, STORAGE_UGT, 40000, 0, false, STORAGE_REVERSED, "LRVG  R", "HSI"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, true, 0, false, STORAGE_EQ, 7, 0, false, STORAGE_REVERSED, "movbel (%rdi)", "cmpl $7, ("},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 64, false, 0, false, STORAGE_UGT, 40000, 0, false, STORAGE_REVERSED, "movbeq (%rdi)", "cmpq $40001, ("},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, 64, false, 0, false, STORAGE_UGT, 40000, 0, false, STORAGE_GLOBAL, "LGRL  R2,CELL\n         CLGFI R2,40000", "HSI"},
};

static anvil_type_t *storage_int_type(anvil_ctx_t *ctx, unsigned bits, bool is_signed)
{
    return bits == 8    ? (is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx))
           : bits == 16 ? (is_signed ? anvil_type_i16(ctx) : anvil_type_u16(ctx))
           : bits == 32 ? (is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx))
                        : (is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx));
}

static anvil_value_t *storage_int_constant(anvil_ctx_t *ctx, unsigned bits, bool is_signed, int64_t value)
{
    return bits == 8    ? (is_signed ? anvil_const_i8(ctx, (int8_t)value) : anvil_const_u8(ctx, (uint8_t)value))
           : bits == 16 ? (is_signed ? anvil_const_i16(ctx, (int16_t)value) : anvil_const_u16(ctx, (uint16_t)value))
           : bits == 32 ? (is_signed ? anvil_const_i32(ctx, (int32_t)value) : anvil_const_u32(ctx, (uint32_t)value))
                        : (is_signed ? anvil_const_i64(ctx, value) : anvil_const_u64(ctx, (uint64_t)value));
}

static bool storage_immediate_case(const storage_immediate_case_t *test, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_ctx_set_opt_level(ctx, level);
    anvil_module_t *module = anvil_module_create(ctx, "storage_immediate");
    anvil_type_t *type = storage_int_type(ctx, test->bits, test->is_signed), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, type), anvil_type_i64(ctx), anvil_type_ptr(ctx, i32)};
    anvil_func_t *func = anvil_func_create(module, "test", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *index[] = {test->shape == STORAGE_INDEXED ? anvil_func_get_param(func, 1) : anvil_const_i32(ctx, test->index)};
    anvil_memory_access_t access = {.is_volatile = test->is_volatile};
    anvil_value_t *base = test->shape == STORAGE_GLOBAL ? anvil_module_add_global(module, "cell", type, ANVIL_LINK_EXTERNAL) : anvil_func_get_param(func, 0);
    anvil_value_t *value = anvil_build_load_ex(ctx, type, anvil_build_gep(ctx, type, base, index, 1, "at"), &access, "value");
    if (test->shape == STORAGE_REVERSED)
        value = anvil_build_bswap(ctx, value, "swapped");
    if (test->shape == STORAGE_STORE_BETWEEN)
        anvil_build_store(ctx, anvil_const_i32(ctx, 0), anvil_func_get_param(func, 2));
    unsigned bits = test->extend ? test->extend : test->bits;
    bool is_signed = test->extend ? test->wide_signed : test->is_signed;
    if (test->extend) {
        anvil_type_t *wide = storage_int_type(ctx, bits, is_signed);
        value = test->is_signed && test->shape != STORAGE_ZERO_EXTENDED ? anvil_build_sext(ctx, value, wide, "wide") : anvil_build_zext(ctx, value, wide, "wide");
    }
    if (test->shape == STORAGE_STORE_AFTER_EXTENSION)
        anvil_build_store(ctx, anvil_const_i32(ctx, 0), anvil_func_get_param(func, 2));
    anvil_value_t *constant = storage_int_constant(ctx, bits, is_signed, test->constant);
    anvil_value_t *lhs = test->shape == STORAGE_CONSTANT_LEFT ? constant : value, *rhs = test->shape == STORAGE_CONSTANT_LEFT ? value : constant;
    anvil_value_t *flag = test->op == STORAGE_EQ    ? anvil_build_cmp_eq(ctx, lhs, rhs, "flag")
                          : test->op == STORAGE_LT  ? anvil_build_cmp_lt(ctx, lhs, rhs, "flag")
                          : test->op == STORAGE_ULT ? anvil_build_cmp_ult(ctx, lhs, rhs, "flag")
                                                    : anvil_build_cmp_ugt(ctx, lhs, rhs, "flag");
    if (test->shape == STORAGE_BRANCH) {
        anvil_block_t *yes = anvil_block_create(func, "yes"), *no = anvil_block_create(func, "no");
        anvil_build_br_cond(ctx, flag, yes, no);
        anvil_set_insert_point(ctx, yes);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 11));
        anvil_set_insert_point(ctx, no);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 22));
    } else if (test->shape == STORAGE_EXTENSION_READ) {
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_zext(ctx, flag, i32, "result"), value, "total"));
    } else {
        anvil_build_ret(ctx, anvil_build_zext(ctx, flag, i32, "result"));
    }
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!test->expected || strstr(assembly, test->expected)) &&
                 !strstr(assembly, test->absent);
    if (!valid)
        fprintf(stderr, "%s\n", assembly ? assembly : anvil_ctx_get_error(ctx));
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static void test_storage_immediate_compares(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t t = 0; t < sizeof(storage_immediate_cases) / sizeof(storage_immediate_cases[0]); t++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            const storage_immediate_case_t *test = &storage_immediate_cases[t];
            char message[128];
            snprintf(message, sizeof(message), "storage compare case %zu level %d: %s, not %s", t, (int)levels[l], test->expected ? test->expected : "-",
                     test->absent);
            CHECK(storage_immediate_case(test, levels[l]), message);
        }
    }
}

/* z/Architecture: x + (a u< b) and x + (a u> b) add the carry a logical
 * compare leaves (CLR/CLGR then ALCR/ALCGR), and a multiply by 2^k into
 * another register is one SLLG from the source. */
static void test_systemz_carry_and_shift(void)
{
    for (int wide = 0; wide < 2; wide++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "carry");
        anvil_type_t *type = wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = {type, type, type};
        anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, type, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 1), *b = anvil_func_get_param(func, 2);
        anvil_value_t *flag = wide ? anvil_build_cmp_ugt(ctx, a, b, "above") : anvil_build_cmp_ult(ctx, a, b, "below");
        anvil_value_t *sum = anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_build_zext(ctx, flag, type, "carry"), "sum");
        anvil_value_t *eight = wide ? anvil_const_u64(ctx, 8) : anvil_const_u32(ctx, 8);
        anvil_value_t *scaled = anvil_build_mul(ctx, a, eight, "scaled");
        anvil_build_ret(ctx, anvil_build_xor(ctx, sum, scaled, "mixed"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, wide ? "ALCGR R" : "ALCR  R") &&
                     strstr(assembly, wide ? "CLGR  R" : "CLR   R") && (!wide || strstr(assembly, "SLLG  R"));
        char message[128];
        snprintf(message, sizeof(message), "z/Architecture %s: carry added by ALC, multiply by 8 one shift", wide ? "64-bit" : "32-bit");
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* *p + (a u< b) on x86-64: the add prints as adc on the compare's carry,
 * so the load stays a load (folded into the add, nothing printed it). */
static void test_x86_carry_add_keeps_its_load(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "carry_load");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32, u32};
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_build_load(ctx, u32, anvil_func_get_param(func, 0), "x");
    anvil_value_t *below = anvil_build_cmp_ult(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 2), "below");
    anvil_build_ret(ctx, anvil_build_add(ctx, x, anvil_build_zext(ctx, below, u32, "carry"), "sum"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "adcl $0") && strstr(assembly, "movl (%rdi), %");
    CHECK(valid, "x86-64: the load an adc adds stays a load");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* x + (a u< *p) on x86: a load folds into the compare, a memory operand
 * of cmp (on i386 *p or the incoming argument a), and the add still takes
 * the compare's carry (adc $0, no setb). */
static void test_x86_carry_compare_keeps_its_folded_load(void)
{
    static const anvil_arch_t archs[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t a = 0; a < sizeof(archs) / sizeof(archs[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(archs[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "carry_compare_load");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32, u32};
        anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *bound = anvil_build_load(ctx, u32, anvil_func_get_param(func, 0), "bound");
        anvil_value_t *below = anvil_build_cmp_ult(ctx, anvil_func_get_param(func, 1), bound, "below");
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 2), anvil_build_zext(ctx, below, u32, "carry"), "sum"));
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "\tadcl $0, ") &&
                     !strstr(assembly, "\tsetb ") && (strstr(assembly, "\tcmpl (") || (archs[a] == ANVIL_ARCH_X86 && strstr(assembly, ", 8(%esp)\n\tadcl")));
        CHECK(valid, archs[a] == ANVIL_ARCH_X86 ? "i386: a compare with a folded load still feeds adc" : "x86-64: a compare with a folded load still feeds adc");
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* i386 passes constant arguments on the stack as immediates: callee(7, 0)
 * stores $7 and $0 into the outgoing area, with no register for them. */
static void test_x86_constant_stack_arguments(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "arguments");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_type_t *callee_type = anvil_type_func(ctx, i32, params, 2, false);
    anvil_func_t *callee = anvil_func_declare(module, "callee", callee_type);
    anvil_func_t *func = anvil_func_create(module, "caller", anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *args[] = {anvil_const_i32(ctx, 7), anvil_const_i32(ctx, 0)};
    anvil_value_t *result = NULL;
    bool built = anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2, "result", &result) && result;
    anvil_build_ret(ctx, result);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = built && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, "movl $7, 0(%esp)") &&
                 strstr(assembly, "movl $0, 4(%esp)");
    CHECK(valid, "i386: constant stack arguments are stored as immediates");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* An operation whose result lands in its operand's register prints no copy
 * of the register onto itself: x86 neg and not of an argument, a negated
 * or absolute double (xorps/andps in place), and a dynamic allocation's
 * scaled size (imul straight into the scratch register). */
typedef enum { IN_PLACE_NEG, IN_PLACE_NOT, IN_PLACE_FNEG, IN_PLACE_FABS, IN_PLACE_ALLOCATION, IN_PLACE_SHAPES } in_place_shape_t;

static bool in_place_case(anvil_arch_t arch, anvil_cpu_model_t cpu, in_place_shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "in_place");
    anvil_type_t *i32 = anvil_type_i32(ctx), *f64 = anvil_type_f64(ctx);
    anvil_type_t *type = shape == IN_PLACE_FNEG || shape == IN_PLACE_FABS ? f64 : i32;
    anvil_type_t *params[] = {type};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 0), *value = NULL;
    if (shape == IN_PLACE_NEG) {
        value = anvil_build_neg(ctx, x, "negated");
    } else if (shape == IN_PLACE_NOT) {
        value = anvil_build_not(ctx, x, "inverted");
    } else if (shape == IN_PLACE_FNEG) {
        value = anvil_build_fneg(ctx, x, "negated");
    } else if (shape == IN_PLACE_FABS) {
        value = anvil_build_fabs(ctx, x, "magnitude");
    } else {
        anvil_value_t *area = anvil_build_alloca_dyn(ctx, i32, anvil_build_mul(ctx, x, x, "count"), "area");
        anvil_build_store(ctx, x, area);
        value = anvil_build_load(ctx, i32, area, "first");
    }
    anvil_build_ret(ctx, value);
    char *assembly = NULL;
    size_t length = 0;
    bool built = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool valid = built && !has_self_move(assembly, "f") && !strstr(assembly, "movaps %xmm0, %xmm0") && !strstr(assembly, "movapd %xmm0, %xmm0");
    if (!valid && built)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* i << 2 read by an add after i + 1 overwrote i's register: the shift
 * stays (lea would read the incremented index). */
static void test_scaled_index_rewritten(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "rewritten");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {u32, u32};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *acc = anvil_build_phi(ctx, u32, "acc");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *scaled = anvil_build_shl(ctx, i, anvil_const_u32(ctx, 2), "s");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_mul(ctx, acc, anvil_func_get_param(func, 1), "product"), scaled, "sum");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, next, body);
    anvil_phi_add_incoming(acc, anvil_const_u32(ctx, 3), func->entry);
    anvil_phi_add_incoming(acc, sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, acc);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, "\tshll $2, %", NULL) &&
                 !has_line(assembly, "\tleal", ",4), %");
    CHECK(valid, "x86-64: no lea of an index written after the shift");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* An x86-64 argument past the sixth register, read once, is the reader's
 * memory operand in its stack slot, addressed from %rsp in a leaf that
 * keeps no frame record (R239). */
static void test_x86_64_stack_argument_fold(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "seventh");
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {i64, i64, i64, i64, i64, i64, i64};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, i64, params, 7, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 6), "sum"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, "\taddq ", "(%rsp), %r") &&
                 !has_line(assembly, "\tmovq ", "(%rsp), %r") && !has_line(assembly, "\tpushq %rbp", NULL);
    CHECK(valid, "x86-64: the seventh argument is the add's memory operand");
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* x u> c is x u>= c + 1 only below the width's maximum: at 64 bits
 * c + 1 wraps to 0, and x u> max (x u<= max) is never (always) true.
 * Register and memory forms, at -O0 and -O1; and a volatile load compared
 * with a constant stays a load. */
typedef enum { MAXIMUM_ABOVE, MAXIMUM_AT_MOST, MAXIMUM_LOAD_ABOVE, MAXIMUM_LOAD_AT_MOST, VOLATILE_LOAD_ABOVE, MAXIMUM_SHAPES } maximum_shape_t;

static bool maximum_compare_case(anvil_opt_level_t level, maximum_shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, level);
    anvil_module_t *module = anvil_module_create(ctx, "maximum");
    anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {u64, anvil_type_ptr(ctx, u64)};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 0), *p = anvil_func_get_param(func, 1);
    anvil_memory_access_t access = {.is_volatile = shape == VOLATILE_LOAD_ABOVE};
    if (shape >= MAXIMUM_LOAD_ABOVE)
        x = anvil_build_load_ex(ctx, u64, p, &access, "x");
    anvil_value_t *limit = anvil_const_u64(ctx, shape == VOLATILE_LOAD_ABOVE ? 5 : UINT64_MAX), *flag;
    if (shape == MAXIMUM_AT_MOST || shape == MAXIMUM_LOAD_AT_MOST)
        flag = anvil_build_cmp_ule(ctx, x, limit, "flag");
    else
        flag = anvil_build_cmp_ugt(ctx, x, limit, "flag");
    anvil_build_ret(ctx, anvil_build_zext(ctx, flag, u32, "result"));
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    if (valid && shape == VOLATILE_LOAD_ABOVE)
        valid = has_line(assembly, "\tmovq (%", NULL) && !has_line(assembly, "\tcmpq $", ", (%");
    else if (valid)
        valid = !has_line(assembly, "\tcmpq $0,", NULL) && !has_line(assembly, "\ttestq ", NULL) && !has_line(assembly, "\tsetae ", NULL) &&
                !has_line(assembly, "\tsetb ", NULL);
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* A byte sign-extended to 16 bits on x86-64, summed in a loop (the load
 * folded into the extension, at -O0 and -O2): movsbl into the 32-bit
 * register, never into a 16-bit one, which no assembler takes. */
static void test_byte_to_halfword_extension(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_opt_level(ctx, levels[l]);
        anvil_module_t *module = anvil_module_create(ctx, "halfword");
        anvil_type_t *i8 = anvil_type_i8(ctx), *i16 = anvil_type_i16(ctx), *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i8), u64};
        anvil_func_t *func = anvil_func_create(module, "widen", anvil_type_func(ctx, i16, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
        anvil_set_insert_point(ctx, func->entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u64, "i"), *sum = anvil_build_phi(ctx, i16, "sum");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_func_get_param(func, 1), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *index[] = {i};
        anvil_value_t *byte = anvil_build_load(ctx, i8, anvil_build_gep(ctx, i8, anvil_func_get_param(func, 0), index, 1, "at"), "byte");
        anvil_value_t *next = anvil_build_add(ctx, sum, anvil_build_sext(ctx, byte, i16, "wide"), "next");
        anvil_value_t *step = anvil_build_add(ctx, i, anvil_const_u64(ctx, 1), "step");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_u64(ctx, 0), func->entry);
        anvil_phi_add_incoming(i, step, body);
        anvil_phi_add_incoming(sum, anvil_const_i16(ctx, 0), func->entry);
        anvil_phi_add_incoming(sum, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret(ctx, sum);
        char *assembly = NULL;
        size_t length = 0;
        bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && has_line(assembly, "\tmovsbl ", NULL);
        for (const char *line = valid ? strstr(assembly, "\tmovsbl ") : NULL; line; line = strstr(line + 1, "\tmovsbl ")) {
            /* The destination, the last operand: %eXX or %rNd. */
            const char *end = strchr(line, '\n'), *target = line;
            for (const char *at = line; end && at < end; at++)
                target = *at == '%' ? at : target;
            valid &= end && (strncmp(target, "%e", 2) == 0 || end[-1] == 'd');
        }
        char message[96];
        snprintf(message, sizeof(message), "x86-64 level %d: a byte sign-extended to 16 bits is movsbl into a 32-bit register", (int)levels[l]);
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

static void test_compare_with_maximum(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_BASIC, ANVIL_OPT_STANDARD};
    for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
        for (maximum_shape_t shape = MAXIMUM_ABOVE; shape < MAXIMUM_SHAPES; shape++) {
            char message[96];
            snprintf(message, sizeof(message), "x86-64 level %d shape %d: compare with the maximum kept exact", (int)levels[l], (int)shape);
            CHECK(maximum_compare_case(levels[l], shape), message);
        }
    }
}

static void test_in_place_unary(void)
{
    for (in_place_shape_t shape = IN_PLACE_NEG; shape < IN_PLACE_SHAPES; shape++) {
        bool fp = shape == IN_PLACE_FNEG || shape == IN_PLACE_FABS;
        CHECK(in_place_case(ANVIL_ARCH_X86_64, 0, shape), "x86-64: no copy of a register onto itself");
        CHECK(in_place_case(ANVIL_ARCH_X86, fp ? ANVIL_CPU_X86_PENTIUM4 : ANVIL_CPU_X86_I486, shape),
              "i386: no copy of a register onto itself");
        /* Three-operand forms: nothing to copy (neg, mvn, fneg, fabs; neg, not, fneg, fabs). */
        CHECK(in_place_case(ANVIL_ARCH_ARM64, 0, shape), "ARM64: no copy of a register onto itself");
        CHECK(in_place_case(ANVIL_ARCH_PPC64LE, 0, shape), "PPC64LE: no copy of a register onto itself");
        CHECK(in_place_case(ANVIL_ARCH_PPC32, 0, shape), "PPC32: no copy of a register onto itself");
    }
}

/* Compares of extensions compare the narrow values when the extension's
 * kind agrees with the order (any kind for eq/ne) and the narrow type's
 * signedness with the narrow order; a mixed one stays wide.  A zero
 * extension of a signed byte under a signed order stays wide: its narrow
 * order is unsigned (zext(-1) s< 5 is 255 s< 5, false), which the signed
 * byte type does not hold.  A constant narrows when it lies in the
 * extended value's range. */
static void test_narrow_extended_compare(void)
{
    static const struct {
        int op;             /* 0 eq, 1 lt (signed, i32), 2 ult (u32) */
        bool zero_extend;   /* zext of u8 instead of sext of i8 */
        bool opposite_type; /* the narrow type of the other signedness */
        int constant;       /* compared with this i32 constant (0: with the second parameter) */
        bool narrows;
    } cases[] = {
        {0, false, false, 0, true},    {0, true, false, 0, true},    {1, false, false, 0, true},  {2, true, false, 0, true},
        {1, true, false, 0, true},     {2, false, false, 0, false},  {1, true, true, 0, false},   {1, true, true, 5, false},
        {1, true, false, 5, true},     {0, true, true, 200, true},   {1, false, false, -5, true}, {2, false, true, 0, false},
        {1, false, true, 0, false},
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *module = anvil_module_create(ctx, "narrow");
        anvil_type_t *i32 = anvil_type_i32(ctx), *wide_type = cases[index].op == 2 ? anvil_type_u32(ctx) : i32;
        anvil_type_t *narrow = cases[index].zero_extend != cases[index].opposite_type ? anvil_type_u8(ctx) : anvil_type_i8(ctx);
        anvil_type_t *params[] = {narrow, narrow};
        anvil_func_t *func = anvil_func_create(module, "compare", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *wide[2];
        for (size_t side = 0; side < 2; side++) {
            anvil_value_t *param = anvil_func_get_param(func, side);
            wide[side] = cases[index].zero_extend ? anvil_build_zext(ctx, param, wide_type, "w") : anvil_build_sext(ctx, param, wide_type, "w");
        }
        if (cases[index].constant)
            wide[1] = wide_type == i32 ? anvil_const_i32(ctx, cases[index].constant) : anvil_const_u32(ctx, (uint32_t)cases[index].constant);
        anvil_value_t *cmp = cases[index].op == 0   ? anvil_build_cmp_eq(ctx, wide[0], wide[1], "c")
                             : cases[index].op == 1 ? anvil_build_cmp_lt(ctx, wide[0], wide[1], "c")
                                                    : anvil_build_cmp_ult(ctx, wide[0], wide[1], "c");
        anvil_build_ret(ctx, anvil_build_zext(ctx, cmp, i32, "r"));
        bool optimized = anvil_module_optimize(module) == ANVIL_OK;
        size_t narrow_compares = 0, wide_compares = 0;
        for (anvil_block_t *b = func->blocks; b; b = b->next)
            for (anvil_instr_t *instr = b->first; instr; instr = instr->next)
                if (anvil_op_is_compare(instr->op)) {
                    bool is_narrow = anvil_type_bit_width(instr->operands[0]->type) == 8;
                    /* the constant in the byte type's own reading: 200 as an i8 is -56 */
                    int64_t expected = narrow->is_signed ? (int8_t)cases[index].constant : (uint8_t)cases[index].constant;
                    is_narrow &= !cases[index].constant || (instr->operands[1]->kind == ANVIL_VAL_CONST_INT && instr->operands[1]->data.i == expected);
                    /* the signed order of zero-extended bytes is their unsigned order */
                    is_narrow &= !cases[index].zero_extend || cases[index].op != 1 || instr->op == ANVIL_OP_CMP_ULT;
                    narrow_compares += is_narrow;
                    wide_compares += !is_narrow;
                }
        char message[96];
        snprintf(message, sizeof(message), "extended compare case %zu: %s", index, cases[index].narrows ? "compares bytes" : "stays wide");
        if (!(optimized && narrow_compares == (cases[index].narrows ? 1u : 0u) && wide_compares == (cases[index].narrows ? 0u : 1u)))
            anvil_dump_module(stderr, module);
        CHECK(optimized && narrow_compares == (cases[index].narrows ? 1u : 0u) && wide_compares == (cases[index].narrows ? 0u : 1u), message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The integer width helpers every pass and lowering shares, at the edges:
 * no bits, one bit, a byte, 63 bits and the full 64. */
static void test_integer_width_helpers(void)
{
    static const struct {
        unsigned bits;
        uint64_t mask, sign;
        int64_t signed_min, signed_max;
    } widths[] = {
        {0, 0, 0, 0, 0},
        {1, 1, 1, -1, 0},
        {8, 0xff, 0x80, -128, 127},
        {63, UINT64_MAX >> 1, UINT64_C(1) << 62, -(INT64_C(1) << 62), (INT64_C(1) << 62) - 1},
        {64, UINT64_MAX, UINT64_C(1) << 63, INT64_MIN, INT64_MAX},
    };
    for (size_t index = 0; index < sizeof(widths) / sizeof(widths[0]); index++) {
        unsigned bits = widths[index].bits;
        int64_t min, max;
        CHECK(anvil_opt_width_mask(bits) == widths[index].mask && anvil_opt_sign_bit(bits) == widths[index].sign, "width mask and sign bit");
        anvil_opt_int_limits(bits, false, &min, &max);
        CHECK(min == widths[index].signed_min && max == widths[index].signed_max, "signed limits");
        anvil_opt_int_limits(bits, true, &min, &max);
        CHECK(min == 0 && max == (int64_t)widths[index].mask, "unsigned limits");
        CHECK(anvil_opt_sign_extend(UINT64_MAX, bits) == (bits ? -1 : 0), "all ones read as signed");
        CHECK(anvil_opt_sign_extend(widths[index].mask >> 1, bits) == widths[index].signed_max, "the greatest signed value stays");
        CHECK(anvil_opt_sign_extend(widths[index].sign, bits) == widths[index].signed_min, "the sign bit alone is the least value");
        CHECK(anvil_opt_extend(UINT64_MAX, bits, false) == (int64_t)widths[index].mask, "zero extension keeps the low bits");
    }
}

/* Whether an x86 line writes EFLAGS: arithmetic and logic, shifts, compares
 * and tests (not mov, lea, cmov, set or the branches). */
static bool x86_writes_flags(const char *line)
{
    static const char *const writers[] = {"add", "sub", "imul", "and", "or", "xor", "neg", "inc", "dec", "shl", "shr", "sar", "adc", "sbb", "cmp", "test"};
    if (line[0] != '\t')
        return false;
    for (size_t w = 0; w < sizeof(writers) / sizeof(writers[0]); w++)
        if (strncmp(line + 1, writers[w], strlen(writers[w])) == 0)
            return true;
    return false;
}

/* s = a < b ? x : y; t = s + z, z a stack argument (i386: every
 * argument; x86-64: the seventh); then a branch on a < b returning t or 1
 * (`branch`), or a select of t and t * 3.  The add sits between the
 * compare and the reader of its flags; folded with its stack argument it is
 * `add mem, r`, which writes EFLAGS, so the reader cannot take the
 * compare's flags past it (anvil_mir_isel_reads_folded_load): every
 * conditional branch, cmov or set reads a < b, so the last instruction
 * before it in its block that writes the flags is a compare or a test. */
static void test_stack_argument_flags(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_opt_level_t level, bool branch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx) {
        CHECK(false, "target context");
        return;
    }
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_ctx_set_opt_level(ctx, level);
    bool wide = arch == ANVIL_ARCH_X86_64;
    anvil_type_t *word = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {word, word, word, word, word, word, word};
    size_t count = wide ? 7 : 5;
    anvil_module_t *module = anvil_module_create(ctx, "flags");
    anvil_func_t *func = anvil_func_create(module, "pick", anvil_type_func(ctx, word, params, count, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *less = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "less");
    anvil_value_t *picked = anvil_build_select(ctx, less, anvil_func_get_param(func, 2), anvil_func_get_param(func, 3), "picked");
    anvil_value_t *sum = anvil_build_add(ctx, picked, anvil_func_get_param(func, count - 1), "sum");
    if (branch) {
        anvil_block_t *yes = anvil_block_create(func, "yes"), *no = anvil_block_create(func, "no");
        anvil_build_br_cond(ctx, less, yes, no);
        anvil_set_insert_point(ctx, yes);
        anvil_build_ret(ctx, sum);
        anvil_set_insert_point(ctx, no);
        anvil_build_ret(ctx, wide ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1));
    } else {
        anvil_value_t *tripled = anvil_build_mul(ctx, sum, wide ? anvil_const_i64(ctx, 3) : anvil_const_i32(ctx, 3), "tripled");
        anvil_build_ret(ctx, anvil_build_select(ctx, less, sum, tripled, "result"));
    }
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    bool clean = generated;
    /* x86-64 reads the seventh argument from the frame in the add itself
     * (i386 loads its arguments into registers first): the shape the
     * check is about. */
    bool folded = false;
    for (const char *line = assembly; generated && line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
        folded |= strncmp(line, "\tadd", 4) == 0 && strchr(line, '(') && strchr(line, '(') < strchr(line, '\n');
    for (const char *line = assembly; clean && line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        bool reads = line[0] == '\t' && ((line[1] == 'j' && strncmp(line + 1, "jmp", 3) != 0) || strncmp(line + 1, "cmov", 4) == 0 || strncmp(line + 1, "set", 3) == 0);
        if (!reads)
            continue;
        /* Back to the line that last wrote the flags in this block. */
        const char *at = line;
        while (at > assembly) {
            const char *start = at - 1;
            while (start > assembly && start[-1] != '\n')
                start--;
            if (start[0] != '\t' || start[strcspn(start, "\n") - 1] == ':')
                break;
            if (x86_writes_flags(start)) {
                clean = strncmp(start + 1, "cmp", 3) == 0 || strncmp(start + 1, "test", 4) == 0;
                break;
            }
            at = start;
        }
    }
    char message[128];
    snprintf(message, sizeof(message), "stack argument add keeps the compare's flags (arch %d, level %d, %s)", (int)arch, (int)level, branch ? "branch" : "select");
    CHECK(clean && (folded || !wide), message);
    if (!(clean && (folded || !wide)) && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (int level = ANVIL_OPT_BASIC; level <= ANVIL_OPT_STANDARD; level++) {
        for (int branch = 0; branch < 2; branch++) {
            test_stack_argument_flags(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, (anvil_opt_level_t)level, branch);
            test_stack_argument_flags(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, (anvil_opt_level_t)level, branch);
            test_stack_argument_flags(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, (anvil_opt_level_t)level, branch);
        }
    }
    test_local_convention();
    test_systemz_byte_zero_test();
    test_narrow_extended_compare();
    test_range_check();
    test_clamp_chain();
    test_integer_width_helpers();
    test_wide_32bit_immediates();
    test_free_zero_extension();
    test_known_index_extension();
    test_pair_compare_branch();
    test_extending_loads();
    test_constant_stores();
    test_systemz_byte_store_reach();
    test_arm64_bitfields();
    test_x86_zero_extending_masks();
    test_x86_address_operands();
    test_x86_fp_memory_operands();
    test_x86_doubled_index();
    test_shared_scaled_address();
    test_rewrites_stay_in_block();
    test_arm64_multiply_add();
    test_ppc_multiply_add();
    test_systemz_logical_divide();
    test_wide_multiply();
    test_wide_carry_chains();
    test_full_register_carry_chains();
    test_constant_carry_chains();
    test_wide_constant_carry_chains();
    test_negation_carry_chains();
    test_carry_steps();
    test_carry_constant_forms();
    test_systemz_carry_step_keeps_its_load();
    test_systemz_widened_operands();
    test_carry_chain_exclusions();
    test_wide_carry_allocation_failures();
    test_ppc_carry_step_of_product();
    test_arm64_extended_operands();
    test_arm64_extension_in_place();
    test_arm64_condition_add_of_folded_operand();
    test_arm64_sign_branch();
    test_arm64_word_load_extended();
    test_ppc_doubleword_constants();
    test_add_immediate_forms();
    test_frame_address_offsets();
    test_extension_shift();
    test_neighbour_accesses();
    test_arm64_frame_pairs();
    test_boolean_sign_extension();
    test_branch_selects();
    test_ppc_unobserved_sign();
    test_systemz_storage_operands();
    test_systemz_storage_compares();
    test_systemz_arguments_in_place();
    test_systemz_argument_extension_kept();
    test_systemz_widening_or_load();
    test_storage_immediate_compares();
    test_systemz_carry_and_shift();
    test_x86_carry_add_keeps_its_load();
    test_x86_carry_compare_keeps_its_folded_load();
    test_x86_constant_stack_arguments();
    test_in_place_unary();
    test_x86_64_stack_argument_fold();
    test_compare_with_maximum();
    test_byte_to_halfword_extension();
    test_scaled_index_rewritten();
    test_condition_add();
    test_record_of_narrow_and();
    test_bit_branch();
    test_bit_test_flags_kept();
    test_bit_branch_flags();
    test_early_return_before_frame();
    test_systemz_compare_value();
    test_systemz_compare_select();
    test_frames();
    test_paired_accesses();
    test_folds();
    test_interleave();
    if (failures) {
        fprintf(stderr, "operand_fold_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("operand_fold_regression: all checks passed\n");
    return 0;
}
