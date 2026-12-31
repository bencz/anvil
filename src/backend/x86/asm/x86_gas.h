/* AT&T assembly the i386 (gas32.c) and x86-64 (gas64.c) GAS printers spell
 * alike: condition codes, floating compares on the ucomis/fucomip flags,
 * block labels and conditional branches. */
#ifndef ANVIL_X86_GAS_H
#define ANVIL_X86_GAS_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "../../common/dwarf.h"
#include "../../common/gnu_data.h"
#include "../../common/mir_cond.h"
#include "../../common/mir_isel.h"
#include "../../common/obj_format.h"
#include "../../common/print_flags.h"
#include "../../common/vector_isa.h"

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Integer operations, copies and reloads narrower than this compute and
 * write at this width (the low bytes are the same): writing a byte or a
 * word register merges into the register's old value, a dependency on its
 * last writer (and a merge micro-op), where a 32-bit write replaces the
 * whole register.  Right shifts keep their own width. */
enum { X86_GAS_OPERATION_BYTES = 4 };

/* The bytes an integer operation of `bytes` computes and writes at. */
static inline int x86_gas_operation_bytes(int bytes)
{
    return bytes < X86_GAS_OPERATION_BYTES ? X86_GAS_OPERATION_BYTES : bytes;
}

/* What both printers keep while they print a function, the first member of
 * each one's own state: the allocated function, the text, the frame
 * layout, the blocks' layout and the compare, carry and load folds in
 * progress. */
/* How a load or store reaches a symbol's storage: through a register
 * holding the address, absolutely (`sym+off`, position-dependent i386) or
 * relative to the instruction (`sym+off(%rip)`, which takes no index). */
typedef enum { X86_GAS_SYMBOL_IN_REGISTER, X86_GAS_SYMBOL_ABSOLUTE, X86_GAS_SYMBOL_PC_RELATIVE } x86_gas_symbol_mode_t;

typedef struct {
    const anvil_mir_func_t *mir;
    anvil_syntax_t syntax;
    anvil_strbuf_t code;
    anvil_dwarf_lines_t lines;
    int *spill_offsets;
    size_t num_spill_offsets;
    int *frame_slot_offsets;
    size_t num_frame_slot_offsets;
    int outgoing_size;
    int frame_size;
    /* The prologue at the MIR's frame block (anvil_mir_isel_frameless_prefix). */
    bool wrapped;
    bool failed;
    /* The constants the function's code loads from memory (FP values, sign
     * masks), emitted after it, and the label of the last one asked for. */
    anvil_gnu_literal_pool_t literals;
    anvil_mir_isel_facts_t isel;
    anvil_mir_layout_t layout; /* blocks printed, and where branches land */
    anvil_mir_block_t block;   /* being emitted (blocks print in order) */
    /* A compare whose flags the BR_COND and SELECT instructions after it
     * read (anvil_mir_isel_flag_readers): its condition, until the reader
     * at fused_last. */
    bool fused;
    anvil_mir_cond_t fused_cond;
    size_t fused_last;
    /* Carry chains and steps (anvil_mir_isel_carry_next): CF of an add,
     * sub or cmp is the carry (borrow); the step is adc $0 (sbb $0), or
     * adc y (sbb y) into the chained instruction's register. */
    anvil_mir_isel_carry_state_t carry;
    /* x & c read only by `== 0` / `!= 0` feeding the branch: printed as
     * test, the compare at test_at prints nothing (SIZE_MAX: none). */
    size_t test_at;
    anvil_print_flags_t flags; /* what the flags tell */
    /* A load folded into a later instruction as its memory operand: that
     * instruction's index and the address. */
    size_t fold_target, fold_load;
    char fold_address[400];
    /* The load reached that compare through its extension at
     * fold_extension, which prints nothing: the compare reads the storage
     * at its own width, against fold_storage under fold_storage_op
     * (anvil_mir_isel_storage_compare; SIZE_MAX: no such fold). */
    size_t fold_extension;
    int64_t fold_storage;
    anvil_mir_opcode_t fold_storage_op;
    /* A shift by 1 to 3 folded into the add reading its result
     * (scaled_value): the add at scaled_add prints lea with the shift's
     * source (scaled_index) times `scale` (SIZE_MAX: none). */
    size_t scaled_add;
    anvil_mir_vreg_t scaled_value, scaled_index;
    unsigned scale;
    /* With BMI1: a complement read only by an AND prints nothing, the AND
     * at complement_at (SIZE_MAX: none) andn of complement_source. */
    size_t complement_at;
    anvil_mir_vreg_t complement_source, complement_other;
    /* The mode, as each printer states it: the pointer width, the stack
     * pointer, the register frame displacements count from and what is
     * added to them (set once the frame is laid out), the narrowest move of
     * a general register to or from a spill slot or a stack argument, the
     * bytes below the outgoing stack arguments (Win64's home area), which
     * registers have a byte form (NULL: all), and the FP unit's moves
     * between a register and memory. */
    int pointer_bytes;
    const char *symbol_prefix;
    x86_gas_symbol_mode_t symbol_operands;
    /* Constants live in 32-bit registers: an immediate takes any value
     * modulo 2^32 (else only a value of 32 bits or less does, and a wider
     * one must fit a sign-extended imm32). */
    bool wraps_imm32;
    /* SSE arithmetic takes a folded load as its memory operand. */
    bool fp_memory_operands;
    /* SSE instructions print in their VEX forms (AVX), and the function
     * writes vector registers above 128 bits (x86_gas_init_cpu). */
    bool vex;
    bool upper_vectors;
    /* The X86_LCP_* forms whose 16-bit immediates stall the CPU model's
     * decoder (x86_tuning_length_changing_prefixes). */
    unsigned length_changing_prefixes;
    const char *stack_reg;
    const char *frame_reg;
    unsigned frame_dwarf_register; /* frame_reg's number in the psABI's DWARF register mapping */
    int frame_bias;
    /* The register a realigned frame's own slots and spills are addressed
     * from, with its DWARF number and bias (NULL: frame_reg's, as the
     * saves and the incoming slots always are). */
    const char *slot_reg;
    unsigned slot_dwarf_register;
    int slot_bias;
    int min_gpr_move;
    /* Integer operations and copies narrower than this compute at this
     * width (the low bytes are the same; a 32-bit write defines the whole
     * register, so what the isel facts know above a narrow value holds);
     * shifts keep their own width. */
    int min_operation_bytes;
    int outgoing_base;
    /* Where the incoming stack arguments start from the frame base, and
     * the register a dynamic allocation computes its size in. */
    int incoming_base;
    int alloca_scratch;
    /* The temporary of an atomic read-modify-write loop
     * (x86_gas_atomic_loops), kept free around it as a clobber of the
     * instruction, or (`atomic_temp_scratch`, a callee-saved register) as
     * its printer scratch, which the prologue then saves with its unwind
     * rule. */
    int atomic_temp;
    bool atomic_temp_scratch;
    /* The XMM register the printer may overwrite, -1 where FP values are
     * not in XMM registers (x87): at any instruction, or where one declares
     * it as scratch when it is in the allocator's pool. */
    int fp_temp;
    bool fp_temp_allocatable;
    /* The FP select the FP compare before it planned (x86_fp_select_plan;
     * select SIZE_MAX: none). */
    anvil_mir_fp_select_t fp_select;
    bool (*has_byte)(int phys);
    void (*fp_load)(void *gas, anvil_mir_vreg_t vreg, const char *mem);
    void (*fp_store)(void *gas, anvil_mir_vreg_t vreg, const char *mem);
    /* The FP unit's compare of `a` with `b` into the flags (as ucomis b, a). */
    void (*fp_compare)(void *gas, anvil_mir_vreg_t a, anvil_mir_vreg_t b);
    /* The FP unit's ADD, SUB, MUL and DIV, and the printer's integer
     * division (the operands' registers given). */
    void (*fp_binary)(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t lhs, anvil_mir_vreg_t rhs);
    void (*gpr_divide)(void *gas, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size);
    /* The FP unit's copies (to, from or between FP registers) and FP
     * constants (their bits). */
    void (*fp_copy)(void *gas, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    void (*fp_constant)(void *gas, anvil_mir_vreg_t dst, uint64_t bits);
    /* The FP unit's NEG and FABS. */
    void (*fp_unary)(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    /* The FP unit's conversions: SITOFP, UITOFP, FPTOSI, FPTOUI, FPEXT,
     * FPTRUNC. */
    void (*fp_convert)(void *gas, anvil_mir_opcode_t op, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
    /* The printer's own instructions (atomics, vector and scalar forms,
     * conversions, symbol addresses, VA_START, dynamic allocation, incoming
     * arguments, calls, returns and their pseudos); false for one it does
     * not print. */
    bool (*target_instr)(void *gas, size_t index, const anvil_mir_instr_info_t *info);
    /* Lowers the stack pointer by the size in alloca_scratch (which it may
     * change), touching each page it crosses in order (NULL: the system
     * grows the stack on any access, a subtraction does). */
    void (*stack_probe)(void *gas, size_t index);
    /* The object format (NULL in the registerless marking, which prints
     * nothing). */
    const anvil_obj_format_t *format;
    /* The table of the mode's scalar forms (byte-reversed accesses). */
    const anvil_vector_isa_t *scalar_isa;
    size_t scalar_isa_count;
    /* Frame operands formatted for the instruction being printed. */
    char frame_text[8][24];
    unsigned frame_next;
} x86_gas_t;

/* The vector registers x86 names (xmm0 to xmm31; x86-64 allocates the
 * upper sixteen with the EVEX forms, x86_sse_evex). */
#define X86_GAS_VECTOR_REGS 32

/* A general register's name at `bytes` (1, 2, 4 or 8; "?" out of range). */
const char *x86_gas_gpr(int phys, int bytes);
/* The same as AT&T operands (with their %): a general register, and the
 * vector register `phys` at `bytes` (16 or less: xmm, 32: ymm; "?" for a
 * wider one, which the caller refuses). */
const char *x86_gas_gpr_operand(int phys, int bytes);
const char *x86_gas_vector_operand(int phys, unsigned bytes);
/* Sets what follows from the function's CPU (its features and model:
 * `vex`, `length_changing_prefixes`) and its vregs (`upper_vectors`). */
void x86_gas_init_cpu(x86_gas_t *gas);
/* The SSE temporary (-1: none), allocatable where the `count` registers of
 * the FP allocation `pool` hold it. */
void x86_gas_set_fp_temp(x86_gas_t *gas, int temp, const int *pool, int count);
/* vzeroupper where the function wrote vector registers above 128 bits:
 * before every call (a sibling call's jump too) and return, so neither the
 * callee's nor the caller's legacy SSE code pays for their dirty upper
 * halves (the ABIs keep them clean at function boundaries). */
void x86_gas_clear_upper_vectors(x86_gas_t *gas);
/* x86_sse_print3 in the function's encoding; printing fails when the
 * legacy form cannot keep src (it shares dst's register, not src1's). */
void x86_gas_print3(x86_gas_t *gas, const char *mnemonic, const char *src, const char *src1, const char *dst);
/* The AT&T operand-size suffix of `bytes` (1, 2, 4 or 8). */
const char *x86_gas_size_suffix(int bytes);
/* The register an allocated vreg holds (-1, marking the printing failed,
 * when it was spilled or not allocated). */
int x86_gas_phys_of(x86_gas_t *gas, anvil_mir_vreg_t vreg);

/* The prefix a reference to `symbol` takes (none for a local label). */
const char *x86_gas_symbol_ref_prefix(const x86_gas_t *gas, const char *symbol);
/* The label of the function's literal holding `size` bytes (4, 8 or 16,
 * anvil_gnu_literal); NULL, the printing failed, when memory runs out.
 * The label stays valid until the next literal is asked for. */
const char *x86_gas_literal(x86_gas_t *gas, uint64_t low, uint64_t high, unsigned size);
/* The 16-byte mask that flips (`negate`) or clears the sign bit of the low
 * single or double lane: xorps/andps and their pd forms read it. */
const char *x86_gas_sign_mask(x86_gas_t *gas, bool negate, bool single);
/* The function's literals, after its code; frees the pool. */
void x86_gas_emit_literals(x86_gas_t *gas);
/* The isel facts' address hook: a load's or store's base that is a frame
 * slot's address, or a symbol's as symbol_operands allows, needs no
 * register (x86_gas_memory_operand spells it). */
bool x86_gas_takes_address(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, const char *symbol, int64_t offset, uint32_t address_align);
/* A vreg the isel facts know as a constant that fits an instruction's
 * immediate: a value of 32 bits or less (or any, when `wraps_imm32`)
 * modulo 2^32, a wider one when it fits a sign-extended imm32. */
bool x86_gas_facts_imm(const anvil_mir_func_t *mir, const anvil_mir_isel_facts_t *facts, bool wraps_imm32, anvil_mir_vreg_t vreg, int64_t *out);
bool x86_gas_known_imm(const x86_gas_t *gas, anvil_mir_vreg_t vreg, int64_t *out);
/* The register a division or a high product forms its general-register
 * result in before copying it out (anvil_mir_set_instr_result_reg): a
 * quotient in EAX/RAX, a remainder and a high half in EDX/RDX; with
 * `byte_division` (a printer dividing bytes in AX) a byte remainder in AL,
 * shifted down from AH.  -1 for other instructions.  The annotation before
 * allocation records it; the emitters read it back from the instruction
 * (anvil_mir_instr_info_t.result_reg). */
int x86_gas_result_register(const anvil_mir_func_t *mir, const anvil_mir_instr_info_t *info, bool byte_division);
/* A shift or rotation whose `gpr_scratch` (its printer scratch) holds CL
 * reads its count from there: marks that operand so
 * (anvil_mir_set_instr_operand_reg). */
bool x86_gas_annotate_count(anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, uint64_t gpr_scratch);
/* The FP select the FP compare at `index` leaves to the next instruction
 * (anvil_mir_fp_select, exact zeros), no bound where the function keeps the
 * FP environment: maxss and minss raise the invalid exception on a quiet
 * NaN, the branch's ucomiss does not. */
bool x86_fp_select_read(const anvil_mir_isel_facts_t *facts, size_t index, const anvil_mir_instr_info_t *info, anvil_mir_fp_select_t *plan);
/* Whether a shift of the general-register value `def` by a register count
 * reads the count from CL (a printer temporary): BMI2's shlx/shrx/sarx
 * take it in any register, for 32- and 64-bit values. */
bool x86_gas_shift_count_in_cl(const anvil_mir_func_t *mir, const anvil_mir_vreg_info_t *def);
/* The isel facts' callback: whether the printers encode operand `use` of
 * the instruction as an immediate (`ctx` is the printer state). */
bool x86_gas_use_takes_immediate(void *ctx, size_t index, const anvil_mir_instr_info_t *info, size_t use, int64_t value);
/* The AT&T memory operand of the access at `index` whose base is use
 * `base_use` (an absolute symbol where the isel facts fold it). */
bool x86_gas_memory_operand(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, size_t base_use, char *out, size_t out_len);
/* Folds the load (or incoming stack argument) at `index` into the
 * instruction reading it, a few instructions on (a compare, or an
 * arithmetic operation's second operand), as its memory operand; false
 * when it does not fold. */
bool x86_gas_fold_load(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def_info);
/* The address of the load folded into instruction `index`, and in
 * `loaded` the value it defined; the fold is then done (NULL: none). */
const char *x86_gas_take_fold(x86_gas_t *gas, size_t index, anvil_mir_vreg_t *loaded);
/* Marks the operands the printers encode with no register (immediates
 * only: symbols stay materialized), for a mode set up by `mode`. */
bool x86_gas_mark_registerless(anvil_mir_func_t *mir, void (*mode)(x86_gas_t *gas, const void *user), const void *user);
/* ADD, SUB, MUL, AND, OR, XOR and the shifts on general registers: lea
 * and shift forms where they do the work in one instruction, an
 * immediate where the facts give one; false for any other operation (the
 * printer's division). */
bool x86_gas_emit_gpr_arith(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, int dst_phys, int a_phys, int b_phys, int size);
/* Whether the BR_COND and SELECT instructions reading the compare at
 * `index` read its flags (anvil_mir_isel_flag_readers). */
bool x86_gas_fuses(const x86_gas_t *gas, size_t index);
/* An integer or FP compare: the flags for a fused branch or select, a
 * carry for an add of the condition (adc), or a 0/1 register. */
void x86_gas_emit_cmp(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* A binary operation: into a folded load's reader, as a test feeding the
 * next branch (x & c compared with zero), on the FP unit, or on general
 * registers. */
void x86_gas_emit_binary(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* COPY (a general register at least 32 bits wide; the FP
 * unit's otherwise) and MOV of a constant (xor for zero, the shortest
 * move otherwise). */
void x86_gas_emit_copy(x86_gas_t *gas, anvil_mir_vreg_t dst, anvil_mir_vreg_t src);
/* anvil_mir_isel_load_zero_extends_fn (`ctx` the printer or its probe):
 * an unsigned load, and an unsigned reload that extends or moves exactly
 * the value's width. */
bool x86_gas_load_zero_extends(void *ctx, const anvil_mir_instr_info_t *info, const anvil_mir_vreg_info_t *def);
void x86_gas_emit_mov(x86_gas_t *gas, const anvil_mir_instr_info_t *info);
/* ABS from the scalar table's row (`mnemonic`): mov, neg, cmovs, or the
 * sign-spread form (sar, xor, sub); `scratch` a register the instruction
 * declares as printer scratch where x86_gas_abs_scratch says so. */
bool x86_gas_abs_scratch(const anvil_mir_func_t *mir, size_t index, const char *mnemonic);
void x86_gas_emit_abs(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const char *mnemonic, int scratch);
/* NEG, NOT and FABS. */
void x86_gas_emit_unary(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* ZEXT and SEXT of a general register: nothing or a copy where the value
 * is already extended (a narrow load of its signedness, a value known zero
 * above its width, a 32-bit operation's result on x86-64), movz/movs
 * otherwise. */
void x86_gas_emit_gpr_extend(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, bool sign_extend);
/* One MIR instruction: the shared forms here, the printer's own through
 * target_instr. */
void x86_gas_emit_instr(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* An incoming stack argument's offset `imm` past the area's base, for
 * x86_gas_frame, which adds the frame's bias (-4 on i386 without a frame
 * and nothing pushed, the frame's bytes on i386 without a frame pointer
 * and on Win64): refused where the base and `imm`, or those and the bias,
 * pass INT32_MAX. */
bool x86_gas_incoming_offset(const x86_gas_t *gas, int64_t imm, int *offset);
/* INCOMING_STACK_ARG and DYN_ALLOCA (the outgoing area moved below the
 * new block). */
void x86_gas_emit_incoming_stack_arg(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* The label `role` of stack probe `id` (a dynamic allocation's index,
 * SIZE_MAX the frame's), between `before` and `after`. */
void x86_gas_probe_label(x86_gas_t *gas, const char *before, size_t id, const char *role, const char *after);
void x86_gas_emit_dyn_alloca(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* STACK_SAVE and STACK_RESTORE: the stack pointer copied to or from a
 * register. */
void x86_gas_emit_stack_extent(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* A conversion: integer extensions, truncations and bitcasts here, those
 * to, from or between FP values on the FP unit. */
void x86_gas_emit_cast(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* An atomic access, read-modify-write or fence: the address in EDX/RDX,
 * the operand in ECX, the result in EAX (lock-prefixed or xchg forms, a
 * cmpxchg loop for AND, OR and XOR). */
void x86_gas_emit_atomic(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* Whether atomic `info` prints as the cmpxchg loop, which forms each new
 * value in the atomic temporary: an AND, OR or XOR whose previous value is
 * read (`previous_read`). */
static inline bool x86_gas_atomic_loops(const anvil_mir_instr_info_t *info, bool previous_read)
{
    return info->ir_op == ANVIL_OP_ATOMIC_RMW && info->atomic.rmw >= ANVIL_ATOMIC_AND && info->atomic.rmw <= ANVIL_ATOMIC_XOR && previous_read;
}
/* A SCALAR ROTL with `mnemonic` (roll, rolq): by an immediate count, or
 * by CL (the printer's temporary). */
void x86_gas_emit_rotate(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const char *mnemonic);
/* Whether instruction `index` of `mir`, a SCALAR CTLZ or CTTZ whose entry
 * of `table` the function's CPU features choose, is bsr or bsf, which leave
 * zero's count to a fix-up, and counts a zero (not no_zero_case). */
bool x86_gas_bit_scan_at(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info, const anvil_vector_isa_t *table, size_t count);
/* A SCALAR CTPOP, CTLZ, CTTZ or BSWAP by table entry `isa`.  bsr and bsf
 * take zero's count from `temp` by cmov (it holds no operand), or branch
 * around it when `temp` is negative. */
void x86_gas_emit_bit_operation(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info, const anvil_vector_isa_t *isa, int temp);
/* LOAD (narrow integers extended to 32 bits) and STORE (an immediate
 * where it takes one); byte-reversed ones by movbe. */
void x86_gas_emit_load(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
void x86_gas_emit_store(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);

/* The frame operand `disp` bytes from the frame base (negative: locals,
 * spills and saves; positive: incoming arguments), from a small ring of
 * buffers (several per instruction). */
const char *x86_gas_frame(x86_gas_t *gas, int disp);
/* Whether the address of the access at `address_index` reads `phys`. */
bool x86_gas_address_reads(x86_gas_t *gas, size_t address_index, const anvil_mir_instr_info_t *address, int phys);
/* The anvil_parallel_move_ops_t moves of pointer-wide registers (`user`
 * is the printer state). */
void x86_gas_parallel_move(void *user, int dst, int src);
void x86_gas_parallel_swap(void *user, int a, int b);
/* Moves registers `src` to `dst` at once (cycles swapped). */
void x86_gas_parallel_moves(x86_gas_t *gas, const int *dst, const int *src, size_t count);
/* FRAME_ADDR, SPILL_LOAD, SPILL_STORE, SELECT (CMOVcc on the flags a fused
 * compare left, else on the condition register) and CALL_STACK_ARG. */
void x86_gas_emit_frame_addr(x86_gas_t *gas, const anvil_mir_instr_info_t *info);
void x86_gas_emit_spill_load(x86_gas_t *gas, const anvil_mir_instr_info_t *info);
void x86_gas_emit_spill_store(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
void x86_gas_emit_select(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);
/* anvil_mir_keeps_flags_fn of both x86 printers (`user`: the printer, or
 * NULL before allocation). */
bool x86_gas_keeps_flags(void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
/* anvil_mir_tests_result_fn of both x86 printers: add, sub, and, or and
 * xor set ZF from their result (and with a constant prints as test). */
bool x86_gas_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info);
void x86_gas_emit_call_stack_arg(x86_gas_t *gas, size_t index, const anvil_mir_instr_info_t *info);

/* "<prefix><function>_<block name>", as a definition or a reference. */
bool x86_gas_emit_label(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block);
/* The frame registers' DWARF numbers (the x86-64 and i386 psABIs). */
enum { X86_64_DWARF_RBP = 6, X86_64_DWARF_RSP = 7, X86_32_DWARF_ESP = 4, X86_32_DWARF_EBP = 5, X86_32_DWARF_ESI = 6 };

/* anvil_dwarf_slot_location_fn of the printers (an x86_gas_t). */
bool x86_gas_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset);
bool x86_gas_emit_branch_target(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block);

/* An unconditional jump, omitted to the next printed block. */
bool x86_gas_emit_jump(anvil_strbuf_t *code, const char *label_prefix, const anvil_mir_func_t *mir, const anvil_mir_layout_t *layout,
                       anvil_mir_block_t current, anvil_mir_block_t target);

#endif
