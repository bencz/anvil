/* SSE and AVX lane-wise operations (and the scalar FP ones the operation
 * table prices) as the i386 (gas32.c) and x86-64 (gas64.c) GAS printers both
 * spell them: one table (x86_sse_isa), one printer, parameterized by the
 * register count and the printer's vector temporaries.
 *
 * With AVX every SSE instruction prints in its VEX form ("v" prefixed): it
 * takes a destination apart from its sources and zeroes the register above
 * the width it writes, so no legacy SSE instruction ever follows a 256-bit
 * one (the state transition, or the merge of the upper half, would cost
 * cycles at each). */
#ifndef ANVIL_X86_SSE_VECTOR_H
#define ANVIL_X86_SSE_VECTOR_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "../../common/vector_isa.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    anvil_strbuf_t *code;
    const anvil_mir_func_t *mir;
    int num_xmm;                /* vector registers the printer may name */
    bool gpr64;                 /* 64-bit general registers exist */
    /* The CPU features the function was lowered for (VEX forms with AVX,
     * x86_sse_vex). */
    anvil_cpu_features_t features;
    /* Vector registers the printer may overwrite at any instruction
     * (`temp`) and at those declaring it as scratch (`temp2`: reductions
     * and accumulations). */
    int temp, temp2;
    bool failed;
} x86_sse_printer_t;

/* Whether code for a CPU with `features` prints SSE instructions in their
 * VEX forms (AVX). */
bool x86_sse_vex(anvil_cpu_features_t features);

/* The register file width, in bytes, holding a vreg of `size_bits`: 16
 * (xmm) up to 128 bits, 32 (ymm) up to 256; 0 for a wider one, which no
 * register holds (the printers fail). */
unsigned x86_sse_register_bytes(unsigned size_bits);

/* An FP value of `bytes` between a register and memory: the scalar move,
 * or a whole vector unaligned (element-aligned streams). */
const char *x86_sse_move_op(unsigned bytes);

/* Register copies move the whole register: movss/movsd between registers
 * merge into the destination's low lane, so they would depend on its old
 * value (a loop-carried chain when it was last written in the previous
 * iteration). */
#define X86_SSE_COPY "movaps"

/* `mnemonic src, dst` for an instruction that writes only dst (a move, a
 * compare into the flags, a shuffle by an immediate, a conversion into a
 * general register); with `vex` its VEX form.  Operands are AT&T texts
 * (registers with their %, or memory); a mnemonic may end in an immediate
 * ("pshufd $0x4e,"). */
void x86_sse_print2(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *dst);

/* dst = src1 OP src: with `vex` the three-operand form (`vOP src, src1,
 * dst`), otherwise the legacy form, which overwrites its first source,
 * after a copy of src1 into dst.  False, printing nothing, when that copy
 * would overwrite src (the caller keeps them apart). */
bool x86_sse_print3(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *src1, const char *dst);

/* dst = OP(src) for a scalar instruction that writes only the low lane of
 * dst: the VEX form takes the rest from src, the legacy one keeps the rest
 * of dst, zeroed first (no dependency on its old value). */
void x86_sse_print_low_lane(anvil_strbuf_t *code, bool vex, const char *mnemonic, const char *src, const char *dst);

/* `dst = a OP b` from registers: the VEX form takes any; the legacy
 * destructive one (`OP b, dst`) copies a into dst first, a commutative
 * operation whose result shares b's register applies a to it, any other
 * goes through `temp`. */
void x86_sse_emit_destructive(x86_sse_printer_t *p, const char *mnemonic, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs,
                              bool commutative);

/* MIR VECTOR or SCALAR instruction `index` (an FP or lane operation of the
 * table, not the general-register ones such as rotates or MULH), as `isa`
 * names it. */
void x86_sse_emit_vector(x86_sse_printer_t *p, const anvil_vector_isa_t *isa, size_t index, const anvil_mir_instr_info_t *info);

/* The operations, lane widths and CPU features of SSE through SSE4.2,
 * AVX, AVX2 and FMA3 on 128 and 256-bit vectors, and the scalar rows
 * x86-64 prices. */
extern const anvil_vector_isa_t x86_sse_isa[];
extern const size_t x86_sse_isa_count;

/* Whether the function's SSE arithmetic overwrites its first operand (the
 * FPR class's two_address): without AVX; the VEX forms take a separate
 * destination. */
bool x86_sse_two_address(const anvil_mir_func_t *mir);

/* Adds to `target` (a MIR legality description) the vector widths the
 * function's CPU loads and stores with the table's rows (YMM with AVX). */
struct anvil_mir_legal_target;
void x86_sse_legal_widths(struct anvil_mir_legal_target *target, const anvil_mir_func_t *mir);

#endif
