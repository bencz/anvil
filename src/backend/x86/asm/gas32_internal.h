/* State shared by the i386 GAS printer (gas32.c) and its floating-point
 * units: SSE2 (gas32_sse2.c) and the x87 FPU (gas32_x87.c).  The unit is
 * chosen from the CPU model's features; MachineIR is the same for both. */
#ifndef ANVIL_X86_GAS32_INTERNAL_H
#define ANVIL_X86_GAS32_INTERNAL_H

#include "../x86_32_internal.h"
#include "x86_gas.h"
#include "x86_sse_vector.h"
#include "../../common/print_flags.h"
#include "../../common/mir_isel.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct x86_fp_unit x86_fp_unit_t;

typedef struct {
    x86_gas_t base;
    const anvil_func_t *source_func;
    const anvil_x86_cc_desc_t *desc;
    const anvil_x86_plat_desc_t *plat;
    const x86_fp_unit_t *fp;
    /* The caller's CPU features: they choose the FP unit (SSE2 or x87),
     * its scalar rows and the x87 compare.  Everything else follows the
     * MIR's: SSE encodings (VEX), vector rows, and the general-register
     * forms (bit counts, byte swaps, cmov selects, movbe, fences). */
    anvil_cpu_features_t features;
    anvil_reloc_model_t reloc;      /* STATIC, or position-independent (ELF) */
    unsigned pic_labels;
    int gpr_save_offsets[8];
    int scratch_a_off;
    int scratch_b_off;  /* 8 bytes; its high word is scratch_a */
    int fp_area_off;    /* the FP unit's frame area, at -fp_area_off(%ebp) */
    int num_pushes;     /* callee-saved registers pushed (no frame pointer) */
    /* Without a frame pointer EBP is allocated and the frame is addressed
     * from ESP, which stays frame_size bytes below where EBP would be
     * (the prologue reserves EBP's push slot too). */
    bool frame_pointer;
    /* The alignment the prologue gives the frame slots and spills beyond
     * the stack's (anvil_mir_frame_realignment; 0: none), and the size of
     * their area, ESP's rounded down at the entry: the saves stay below
     * EBP, the slots below the area's end, from ESP or, when the stack
     * pointer moves, from ESI (`realign_based`). */
    uint32_t realign;
    int realign_size;
    bool realign_based;
    bool fp_returns;
    /* RET_VALUE_PART's register, moved to EDX together with RET's EAX. */
    int ret_hi_phys;
    /* The CALL already moved EDX into the following CALL_RESULT. */
    bool call_hi_moved;
} x86_mir_emit_t;

/* XMM registers of the SSE2 unit's printers: XMM4 (x86_gas_t.fp_temp)
 * and XMM7, the vector printer's second temporary, both allocatable: each
 * instruction that may write one declares it as scratch
 * (x86_annotate_printer_registers). */
#define X86_SSE_TEMP 4
#define X86_SSE_TEMP2 7

/* The shared SSE printer over the function's XMM registers, for the
 * MIR's CPU features. */
x86_sse_printer_t x86_sse_unit_printer(x86_mir_emit_t *emit);

/* Every operation names FPR vregs by their assignment; `mem` is an AT&T
 * memory operand such as "8(%ebp)" or "(%eax)". */
struct x86_fp_unit {
    const char *name;
    /* Bytes of private frame area (placed at fp_area_off). */
    int (*frame_bytes)(const x86_mir_emit_t *emit);
    /* FPR <- FPR, and the 32-bit bit moves FPR <-> GPR (BITCAST). */
    void (*copy)(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    void (*constant)(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, uint64_t bits);
    /* ADD, SUB, MUL, DIV/FDIV. */
    void (*binary)(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t a, anvil_mir_vreg_t b);
    /* NEG, FABS. */
    void (*unary)(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    /* dst = MNEMONIC(src): a one-source instruction of the unit named by
     * the scalar table (sqrtsd; fsqrt on ST(0)). */
    void (*apply)(x86_mir_emit_t *emit, const char *mnemonic, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    /* Sets ZF/PF/CF as `ucomis b, a` does (unordered: all three). */
    void (*compare)(x86_mir_emit_t *emit, anvil_mir_vreg_t a, anvil_mir_vreg_t b);
    /* SITOFP, UITOFP (32-bit GPR source), FPTOSI, FPTOUI (truncating, into
     * a 32-bit GPR), FPEXT, FPTRUNC. */
    void (*convert)(x86_mir_emit_t *emit, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    void (*load)(x86_mir_emit_t *emit, anvil_mir_vreg_t dst, const char *mem);
    void (*store)(x86_mir_emit_t *emit, anvil_mir_vreg_t src, const char *mem);
    /* The i386 C conventions return floating values in ST(0). */
    void (*push_result)(x86_mir_emit_t *emit, anvil_mir_vreg_t src);
    void (*pop_result)(x86_mir_emit_t *emit, anvil_mir_vreg_t dst);
};

extern const x86_fp_unit_t x86_fp_sse2_unit;
extern const x86_fp_unit_t x86_fp_x87_unit;

static inline const anvil_mir_vreg_info_t *x86_vreg_info_checked(x86_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->base.mir, vreg);
    if (!info)
        emit->base.failed = true;
    return info;
}

/* Width in bytes of an FPR vreg (4, 8, or 16 and 32 for a vector), or 0 after
 * marking failure (a vector no register holds included). */
static inline int x86_fp_size(x86_mir_emit_t *emit, anvil_mir_vreg_t vreg)
{
    const anvil_mir_vreg_info_t *info = x86_vreg_info_checked(emit, vreg);
    if (info && !x86_sse_register_bytes(info->size_bits)) {
        emit->base.failed = true;
        return 0;
    }
    return info ? anvil_mir_size_bytes(info->size_bits) : 0;
}

/* reg = the GOT address (position-independent ELF code), into `out`;
 * `cfa_on_stack`: the CFA is ESP plus an offset (no frame pointer, or after
 * an epilogue), which the call and pop move. */
void x86_emit_got_pointer(x86_mir_emit_t *emit, anvil_strbuf_t *out, const char *reg, bool cfa_on_stack);

#endif
