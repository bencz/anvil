/* i386 floating point in SSE/SSE2 registers (Pentium 4 and later). */
#include "gas32_internal.h"

#include <stdio.h>

/* An FP vreg's register as an operand at its width. */
static const char *xmm(x86_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    int phys = x86_gas_phys_of(&emit->base, vreg), size = x86_fp_size(emit, vreg);
    return phys >= 0 && phys < X86_NUM_FPR ? x86_gas_vector_operand(phys, (unsigned)size) : "?";
}

static int frame_bytes(const x86_mir_emit_t *emit)
{
    (void)emit;
    return 0;
}

static void copy(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const anvil_mir_vreg_info_t *dst_info = x86_vreg_info_checked(emit, dst);
    const anvil_mir_vreg_info_t *src_info = x86_vreg_info_checked(emit, src);
    int dst_phys = x86_gas_phys_of(&emit->base, dst);
    int src_phys = x86_gas_phys_of(&emit->base, src);
    if (!dst_info || !src_info || emit->base.failed)
        return;

    bool vex = emit->base.vex;
    if (dst_info->reg_class == ANVIL_MIR_REG_FPR && src_info->reg_class == ANVIL_MIR_REG_FPR) {
        if (dst_phys != src_phys)
            x86_sse_print2(&emit->base.code, vex, X86_SSE_COPY, xmm(emit, src), xmm(emit, dst));
    } else if (dst_info->reg_class == ANVIL_MIR_REG_FPR) {
        x86_sse_print2(&emit->base.code, vex, "movd", x86_gas_gpr_operand(src_phys, 4), x86_gas_vector_operand(dst_phys, 16));
    } else {
        x86_sse_print2(&emit->base.code, vex, "movd", x86_gas_vector_operand(src_phys, 16), x86_gas_gpr_operand(dst_phys, 4));
    }
}

/* The bits of a `size`-byte FP constant stored in the frame's scratch, as
 * the operand that reads them. */
static const char *scratch_constant(x86_mir_emit_t *emit, uint64_t bits, int size)
{
    if (size <= 4) {
        const char *slot = x86_gas_frame(&emit->base, -(emit->scratch_a_off));
        anvil_strbuf_appendf(&emit->base.code, "\tmovl $%u, %s\n", (uint32_t)bits, slot);
        return slot;
    }
    anvil_strbuf_appendf(&emit->base.code, "\tmovl $%u, %s\n", (uint32_t)(bits & 0xffffffffu), x86_gas_frame(&emit->base, -(emit->scratch_b_off)));
    anvil_strbuf_appendf(&emit->base.code, "\tmovl $%u, %s\n", (uint32_t)(bits >> 32), x86_gas_frame(&emit->base, -(emit->scratch_b_off - 4)));
    return x86_gas_frame(&emit->base, -(emit->scratch_b_off));
}

/* +0.0 by xorps; position-dependent code loads others from the literal
 * pool, position-independent code (no register for the GOT pointer) builds
 * them in the frame. */
static void constant(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, uint64_t bits)
{
    const anvil_mir_vreg_info_t *info = x86_vreg_info_checked(emit, dst);
    const char *reg = xmm(emit, dst);
    if (!info || emit->base.failed)
        return;
    int size = anvil_mir_size_bytes(info->size_bits);
    bits = anvil_mir_isel_fp_bits(info->size_bits, (int64_t)bits);
    if (bits == 0) {
        x86_gas_print3(&emit->base, "xorps", reg, reg, reg);
        return;
    }
    if (emit->reloc == ANVIL_RELOC_STATIC) {
        const char *label = x86_gas_literal(&emit->base, bits, 0, (unsigned)size);
        if (label)
            x86_sse_print2(&emit->base.code, emit->base.vex, x86_sse_move_op((unsigned)size), label, reg);
        return;
    }
    const char *slot = scratch_constant(emit, bits, size);
    x86_sse_print2(&emit->base.code, emit->base.vex, size <= 4 ? "movss" : "movsd", slot, reg);
}

static void binary(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    int size = x86_fp_size(emit, dst);
    const char *name = op == ANVIL_MIR_OP_ADD ? "add" : op == ANVIL_MIR_OP_SUB ? "sub" : op == ANVIL_MIR_OP_MUL ? "mul"
                     : op == ANVIL_MIR_OP_DIV || op == ANVIL_MIR_OP_FDIV ? "div" : NULL;
    if (!name)
        emit->base.failed = true;
    if (emit->base.failed)
        return;
    char mnemonic[8];
    snprintf(mnemonic, sizeof(mnemonic), "%s%s", name, size <= 4 ? "ss" : "sd");
    x86_sse_printer_t printer = x86_sse_unit_printer(emit);
    x86_sse_emit_destructive(&printer, mnemonic, dst, a, b, op == ANVIL_MIR_OP_ADD || op == ANVIL_MIR_OP_MUL);
    emit->base.failed |= printer.failed;
}

static void unary(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    int size = x86_fp_size(emit, dst);
    const char *d = xmm(emit, dst), *s = xmm(emit, src);
    bool vex = emit->base.vex;
    if (emit->base.failed)
        return;
    if (op != ANVIL_MIR_OP_NEG && op != ANVIL_MIR_OP_FABS) {
        emit->base.failed = true;
        return;
    }
    bool neg = op == ANVIL_MIR_OP_NEG;
    if (emit->reloc != ANVIL_RELOC_STATIC) {
        /* No absolute mask address: flip the sign bit in a stack copy. */
        int high = size <= 4 ? 0 : 4;
        anvil_strbuf_append(&emit->base.code, "\tsubl $8, %esp\n");
        x86_sse_print2(&emit->base.code, vex, x86_sse_move_op((unsigned)size), s, "(%esp)");
        anvil_strbuf_appendf(&emit->base.code, neg ? "\txorl $0x80000000, %d(%%esp)\n" : "\tandl $0x7fffffff, %d(%%esp)\n", high);
        x86_sse_print2(&emit->base.code, vex, x86_sse_move_op((unsigned)size), "(%esp)", d);
        anvil_strbuf_append(&emit->base.code, "\taddl $8, %esp\n");
        return;
    }
    const char *mask = x86_gas_sign_mask(&emit->base, neg, size <= 4);
    if (mask)
        x86_gas_print3(&emit->base, neg ? (size <= 4 ? "xorps" : "xorpd") : (size <= 4 ? "andps" : "andpd"), mask, s, d);
}

static void apply(x86_mir_emit_t *emit, const char *mnemonic, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    const char *d = xmm(emit, dst), *s = xmm(emit, src);
    if (!emit->base.failed)
        x86_sse_print_low_lane(&emit->base.code, emit->base.vex, mnemonic, s, d);
}

static void compare(x86_mir_emit_t *emit, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    int size = x86_fp_size(emit, a);
    const char *ra = xmm(emit, a), *rb = xmm(emit, b);
    if (!emit->base.failed)
        x86_sse_print2(&emit->base.code, emit->base.vex, size <= 4 ? "ucomiss" : "ucomisd", rb, ra);
}

static void convert(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    anvil_strbuf_t *code = &emit->base.code;
    bool vex = emit->base.vex;
    char mnemonic[16];
    switch (op) {
    case ANVIL_MIR_OP_SITOFP: {
        int size = x86_fp_size(emit, dst);
        const char *d = xmm(emit, dst), *s = x86_gas_gpr_operand(x86_gas_phys_of(&emit->base, src), 4);
        if (emit->base.failed)
            break;
        /* Conversions into an XMM register merge into its upper bits:
         * zeroing it first breaks the dependency on its old value. */
        snprintf(mnemonic, sizeof(mnemonic), "cvtsi2s%sl", size <= 4 ? "s" : "d");
        x86_gas_print3(&emit->base, "xorps", d, d, d);
        x86_gas_print3(&emit->base, mnemonic, s, d, d);
        break;
    }
    case ANVIL_MIR_OP_UITOFP: {
        /* As the 64-bit value (0, src): exact, then one rounding. */
        int size = x86_fp_size(emit, dst);
        const char *d = xmm(emit, dst), *s = x86_gas_gpr(x86_gas_phys_of(&emit->base, src), 4);
        if (emit->base.failed)
            break;
        const char *low = x86_gas_frame(&emit->base, -(emit->scratch_b_off)), *high = x86_gas_frame(&emit->base, -(emit->scratch_b_off - 4));
        anvil_strbuf_appendf(code, "\tmovl %%%s, %s\n\tmovl $0, %s\n", s, low, high);
        anvil_strbuf_appendf(code, "\tfildll %s\n\tfstp%s %s\n", low, size <= 4 ? "s" : "l", low);
        x86_sse_print2(code, vex, x86_sse_move_op((unsigned)size), low, d);
        break;
    }
    case ANVIL_MIR_OP_FPTOSI:
    case ANVIL_MIR_OP_FPTOUI: {
        int size = x86_fp_size(emit, src);
        const char *s = xmm(emit, src), *d = x86_gas_gpr_operand(x86_gas_phys_of(&emit->base, dst), 4);
        const char *sd = size <= 4 ? "s" : "d";
        if (emit->base.failed)
            break;
        char convert[16];
        snprintf(convert, sizeof(convert), "cvtts%s2si", sd);
        if (op == ANVIL_MIR_OP_FPTOSI) {
            x86_sse_print2(code, vex, convert, s, d);
            break;
        }
        /* From 2^31 up the signed conversion overflows, raising the
         * invalid exception: compare with 2^31 first (a quiet compare, as
         * clang does), and from there convert x - 2^31 (exact) and set bit
         * 31.  2^31 is built in the frame's scratch, the difference in
         * XMM4, scratch here (x86_annotate_printer_registers). */
        const char *limit = scratch_constant(emit, anvil_fp_ieee_bits(0x1p31, size <= 4 ? sizeof(float) : sizeof(double)), size);
        snprintf(mnemonic, sizeof(mnemonic), "ucomis%s", sd);
        x86_sse_print2(code, vex, mnemonic, limit, s);
        anvil_strbuf_append(code, "\tjae 1f\n");
        x86_sse_print2(code, vex, convert, s, d);
        anvil_strbuf_append(code, "\tjmp 2f\n1:\n");
        const char *temp = x86_gas_vector_operand(X86_SSE_TEMP, 16);
        snprintf(mnemonic, sizeof(mnemonic), "subs%s", sd);
        x86_gas_print3(&emit->base, mnemonic, limit, s, temp);
        x86_sse_print2(code, vex, convert, temp, d);
        anvil_strbuf_appendf(code, "\txorl $0x80000000, %s\n2:\n", d);
        break;
    }
    case ANVIL_MIR_OP_FPEXT:
    case ANVIL_MIR_OP_FPTRUNC: {
        const char *d = xmm(emit, dst), *s = xmm(emit, src);
        if (!emit->base.failed)
            x86_sse_print_low_lane(code, vex, op == ANVIL_MIR_OP_FPEXT ? "cvtss2sd" : "cvtsd2ss", s, d);
        break;
    }
    default:
        emit->base.failed = true;
        break;
    }
}

static void load(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, const char *mem)
{
    int size = x86_fp_size(emit, dst);
    const char *d = xmm(emit, dst);
    if (!emit->base.failed)
        x86_sse_print2(&emit->base.code, emit->base.vex, x86_sse_move_op((unsigned)size), mem, d);
}

static void store(x86_mir_emit_t *emit, anvil_mir_vreg_t src, const char *mem)
{
    int size = x86_fp_size(emit, src);
    const char *s = xmm(emit, src);
    if (!emit->base.failed)
        x86_sse_print2(&emit->base.code, emit->base.vex, x86_sse_move_op((unsigned)size), s, mem);
}

static void push_result(x86_mir_emit_t *emit, anvil_mir_vreg_t src)
{
    int size = x86_fp_size(emit, src);
    const char *s = xmm(emit, src);
    if (emit->base.failed)
        return;
    x86_sse_print2(&emit->base.code, emit->base.vex, x86_sse_move_op((unsigned)size), s, x86_gas_frame(&emit->base, -(emit->scratch_b_off)));
    anvil_strbuf_appendf(&emit->base.code, "\t%s %s\n", size <= 4 ? "flds" : "fldl", x86_gas_frame(&emit->base, -(emit->scratch_b_off)));
}

static void pop_result(x86_mir_emit_t *emit, anvil_mir_vreg_t dst)
{
    int size = x86_fp_size(emit, dst);
    const char *d = xmm(emit, dst);
    if (emit->base.failed)
        return;
    anvil_strbuf_appendf(&emit->base.code, "\t%s %s\n", size <= 4 ? "fstps" : "fstpl", x86_gas_frame(&emit->base, -(emit->scratch_b_off)));
    x86_sse_print2(&emit->base.code, emit->base.vex, x86_sse_move_op((unsigned)size), x86_gas_frame(&emit->base, -(emit->scratch_b_off)), d);
}

const x86_fp_unit_t x86_fp_sse2_unit = {
    .name = "sse2",
    .frame_bytes = frame_bytes,
    .copy = copy,
    .constant = constant,
    .binary = binary,
    .unary = unary,
    .apply = apply,
    .compare = compare,
    .convert = convert,
    .load = load,
    .store = store,
    .push_result = push_result,
    .pop_result = pop_result,
};
