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
#include "../../common/mir_cond.h"
#include "../../common/vector_isa.h"

#include <stdbool.h>
#include <stddef.h>

/* The x86 printers' sequences (anvil_vector_isa_t.form). */
enum {
    /* vfmadd132, 213 or 231 by the register assignment, the suffix by the
     * lanes (the row's mnemonic names the 231 form, for its price only). */
    X86_FORM_FMA3 = ANVIL_VECTOR_FORM_PLAIN + 1,
    /* Narrow lanes summed into wider ones (ACCUM_*): the two halves of
     * each wider lane, the high one moved down by the row's right shift; */
    X86_FORM_SUM_HALVES,
    /* unsigned bytes summed by psadbw against zero (each half's sum in its
     * low quadword); */
    X86_FORM_SUM_ABSOLUTE_DIFFERENCES,
    /* signed words by pmaddwd with ones; */
    X86_FORM_MULTIPLY_ADD_WORDS,
    /* signed bytes by pmaddubsw with ones, then pmaddwd; */
    X86_FORM_MULTIPLY_ADD_BYTES,
    /* dwords to quadwords by the row's pmovsxdq/pmovzxdq (SSE4.1); */
    X86_FORM_EXTEND_DWORDS,
    /* dwords to quadwords interleaved with their sign masks or zero. */
    X86_FORM_INTERLEAVE_DWORDS,
};

/* The CPU features an FMA3 row needs: FMA3 itself and the VEX encoding
 * (AVX) it is printed in. */
#define X86_FMA3_FEATURES (ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_AVX)

/* The scalar FMA3 rows, which i386 (x86_32_scalar.c) and x86-64
 * (x86_sse_isa.c) price alike.  AVX requires SSE2 (the catalogue's
 * prerequisites, anvil_cpu_features_dependent), so an i386 CPU with these
 * features keeps FP values in XMM registers, where the printer reads them. */
#define X86_FMA3_SCALAR_ROWS                                                                                                     \
    {ANVIL_OP_FMA, 32, ANVIL_VECTOR_LANES_FP, ANVIL_VECTOR_SHAPE_SCALAR, X86_FMA3_FEATURES, 1, "vfmadd231ss", 0, X86_FORM_FMA3}, \
    {ANVIL_OP_FMA, 64, ANVIL_VECTOR_LANES_FP, ANVIL_VECTOR_SHAPE_SCALAR, X86_FMA3_FEATURES, 1, "vfmadd231sd", 0, X86_FORM_FMA3}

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
    /* A load folded into the instruction (x86_gas_take_fold): its address
     * and the value it would have loaded (memory NULL: none), an operand
     * x86_sse_memory_operand names. */
    const char *memory;
    anvil_mir_vreg_t loaded;
    bool failed;
} x86_sse_printer_t;

/* Whether code for a CPU with `features` prints SSE instructions in their
 * VEX forms (AVX). */
bool x86_sse_vex(anvil_cpu_features_t features);

/* The AVX-512 subsets the EVEX forms here need together: Foundation, VL
 * (its forms on xmm and ymm registers), BW (byte and word lanes, their
 * masks) and DQ (dword and qword masks, FP logic), x86-64-v4's set, with
 * AVX, whose VEX forms the rest of the code keeps printing beside them.
 * Every core with VL has the five; one without them takes the VEX forms. */
#define X86_EVEX_FEATURES \
    (ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_AVX512F | ANVIL_FEATURE_X86_AVX512VL | ANVIL_FEATURE_X86_AVX512BW | ANVIL_FEATURE_X86_AVX512DQ)

/* Whether a CPU with `features` has the EVEX forms (X86_EVEX_FEATURES):
 * on x86-64 the vector registers xmm16 to xmm31 and the compares into a
 * mask register. */
bool x86_sse_evex(anvil_cpu_features_t features);

/* Whether the AT&T operand names a vector register only the EVEX encoding
 * reaches (xmm16 to xmm31 and their ymm forms): an
 * instruction naming one prints its EVEX form. */
bool x86_sse_evex_operand(const char *operand);

/* The mask register the printer forms an EVEX compare's result in, or a
 * vector mask's lane signs, for the instruction that reads it next: no
 * value lives in the mask registers across instructions, and every ABI
 * leaves them to the callee (none saves k0 to k7). */
#define X86_SSE_MASK_TEMP "%k1"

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
 * general register); with `vex` its VEX form, or its EVEX one under the
 * name AVX-512 gives it (vpandq for vpand, vmovdqu64 for vmovdqu) when an
 * operand needs that encoding (x86_sse_evex_operand).  Operands are AT&T
 * texts (registers with their %, or memory); a mnemonic may end in an
 * immediate ("pshufd $0x4e,").  An instruction without an EVEX form never
 * takes such an operand: its callers print the AVX-512 sequence instead. */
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

/* Whether the printer reads use `use` of MIR instruction `info`, as `isa`
 * names it, from memory when a load folds into it: any operand of an FMA3
 * (whose form follows, sse_fma), the right operand of a plain binary lane
 * operation or either of a commutative one.  A legacy SSE form faults on
 * a memory operand not aligned to its 16 bytes; a VEX form takes any
 * address. */
bool x86_sse_memory_operand(const anvil_vector_isa_t *isa, const anvil_mir_instr_info_t *info, size_t use);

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

/* The predicates of cmpps/cmppd and of the scalar cmpss/cmpsd, by their
 * immediate (anvil_mir_vector_fcmp): the legacy forms' or, `vex`, the VEX
 * forms' (every predicate in one compare). */
const anvil_mir_cond_table_t *x86_sse_fp_compares(bool vex);
/* The same compares for a function that keeps the FP environment
 * (anvil_mir_func_fp_environment_kept): only those raising no exception
 * on a quiet NaN, as the branch's ucomiss and ucomisd. */
const anvil_mir_cond_table_t *x86_sse_fp_quiet_compares(bool vex);
/* The one compare giving the mask of `cond` itself (all ones where it
 * holds): of the forms `vex` says, a quiet one (`quiet`, a function that
 * keeps the FP environment); NULL where that takes more. */
const anvil_mir_cond_code_t *x86_sse_fp_mask_compare(bool vex, bool quiet, anvil_mir_cond_t cond);
/* Whether an FP select of the FP compare right before it prints without a
 * branch as a mask (x86_fp_select_plan): one compare for `cond`; with AVX
 * vblendvps picks the arms, without it andps, andnps and orps pick the
 * arm the destination holds, so the inverse compare must take one too and
 * both arms be ready before (`arms_ready`, anvil_mir_fp_select_mask_wanted:
 * an arm computed for the select alone keeps the branch). */
bool x86_sse_fp_select_masks(bool vex, bool quiet, anvil_mir_cond_t cond, bool arms_ready);
/* anvil_backend_ops_t.select_branchless where the CPU's MIR SELECT takes
 * the register classes `classes` (bit per anvil_mir_reg_class_t): CMOVcc
 * for general registers; an FP value only by the FP compare right before
 * (anvil_mir_fp_select) and as x86_sse_fp_select_masks allows (a bound, of
 * the compared operands, takes no computed arm). */
bool x86_select_branchless(const anvil_select_query_t *query, unsigned classes, anvil_cpu_features_t features);

#endif
